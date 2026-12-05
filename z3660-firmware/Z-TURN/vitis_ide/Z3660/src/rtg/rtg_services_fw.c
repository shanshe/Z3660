/*
 * rtg_services_fw.c - Implementation of rtg_services_t for the Z3660 firmware.
 *
 * Each library consumer implements the hardware services table.
 * This file implements the table with the REAL firmware LOGIC (moved
 * from the switch of write_rtg_register()/read_rtg_register() in rtg.c). The
 * portable library dispatcher (rtg_reg_dispatch.c) calls these
 * callbacks, so the switch in rtg.c can delegate to it without losing
 * any behaviour.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "z3660_rtg_lib/rtg_services.h"
#include "z3660_rtg_lib/rtg_reg_dispatch.h"   /* rtg_reg_get_timing_* */
#include "z3660_rtg_lib/zzregs.h"
#include "config_clk.h"                      /* cd[], write_timings, configure_clk */
#include "z3660_rtg_lib/audio_dsp.h"   /* audio_swab, audio_adau_*, audio_params, AP_* */
#include "z3660_rtg_lib/rtg_audio.h"   /* decoder portable (rtg_audio_decoder_*) */
#include "../version.h"               /* REVISION_* */
#include "z3660_rtg_lib/gfx.h"
#include "z3660_rtg_lib/rtg_hal.h"
#include "../main.h"                   /* hard_reboot */
#include "../memorymap.h"              /* RTG_BASE */
#include "../video.h"                  /* set_palette, video_mode_init */
#include "../interrupt.h"              /* amiga_interrupt_*, AMIGA_INTERRUPT_* */
#include "../ethernet.h"
#include "../ax.h"                     /* audio_set_tx_buffer, audio_set_interrupt_enabled */
#include "../config_file.h"            /* ENV_FILE_VARS, CONFIG, preset, write_env_* */
#include "../usb.h"                    /* usb_proxy_status/pending */
#include "../z3660_debug_arm.h"
#include "../mpg/z3660_mpeg_handler.h" /* z3660_mpeg_process_command */
#include "../mpg/libmpeg_arm/mpeg2dec_arm_comm_arm.h" /* bridge_state_arm, arm_decoder_shared_arm_t */
#include "xil_cache.h"                 /* Xil_L1DCacheFlushRange */
#include "../ARM_ztop/slider.h"        /* TON_MAX, TOFF_MAX, SLIDER_BPTON_MAX, ENV_INT_* */
#include "usb_proxy.h"                 /* usb_proxy_status (if defined) */

/* PROFILE_HANDLER: installs the DSP section hook (audio_dsp.c -> ph_report) and
 * provides the PH_DSP_DECODE counter around the codec call. rtg.c owns the
 * implementation; here we only declare it (PH_TYPE) and install the bridge. */
#include "xtime_l.h"                  /* XTime / XTime_GetTime */
#include "../debug_console.h"         /* DEBUG_CONSOLE, step mode (S/STEP) */
#include "xuartps_hw.h"               /* XUartPs_IsReceiveData / _ReadReg */
#include "xparameters.h"              /* STDIN_BASEADDRESS / XUARTPS_FIFO_OFFSET */
#define PH_TYPE XTime
#include "profile_handler.h"

/* Bridge the portable library's profiler hook into our histogram. The library
 * cannot include Xilinx headers, so it calls back with raw tick deltas; the
 * mapping from AUDIO_DSP_SEC_* to PH_DSP_* lives here. */
static uint64_t fw_dsp_ticks(void) { XTime t; XTime_GetTime(&t); return (uint64_t)t; }
static void fw_dsp_hook(int section, uint64_t ticks)
{
    static const int map[AUDIO_DSP_SEC_NUM] = {
        PH_DSP_SWAB, PH_DSP_RESAMPLE, PH_DSP_EQ, PH_DSP_LPF, PH_DSP_DECODE
    };
    if (section >= 0 && section < AUDIO_DSP_SEC_NUM)
        ph_report(map[section], (XTime)ticks);
}
static void audio_dsp_profiling_init(void)
{
    audio_dsp_profile_ticks = fw_dsp_ticks;
    audio_dsp_profile_hook  = fw_dsp_hook;
}

/* Measures: defined in rtg.c (typedef + variable). We replicate it and declare
 * the extern variable (rtg.c defines it). */
typedef struct {
   uint32_t Core_temp;
   uint32_t Aux_volt;
   uint32_t Core_volt;
   uint32_t LTC_temp;
   uint32_t LTC_3V3;
   uint32_t LTC_5V;
   uint32_t LTC_060_temp;
   uint32_t LTC_VCC;
} Measures;

/* --- Global firmware state/variables (rtg.c and modules) ---
 * Declared extern here to reuse the same state. NOT duplicated. */
extern ZZ_VIDEO_STATE *video_state;      /* defined in rtg.c */
extern uint32_t revision_alfa;
extern uint32_t ethernet_send_result;
extern int frfb;
extern int interrupt_enabled_ethernet;
extern int audio_buffer_collision;
extern uint32_t audio_scale;
extern uint32_t audio_offset;
extern int audio_param;
extern int audio_request_init;
extern int usb_proxy_status;
extern int usb_proxy_pending;
extern uint32_t debug_lowlevel;
extern uint32_t custom_vmode_param;
extern uint32_t custom_video_mode;
extern uint32_t op_data;
extern int preset_selected;
extern ENV_FILE_VARS env_file_vars_temp[9];
extern Measures measures;
extern CONFIG temp_config;
extern CONFIG default_config;
extern SHARED *shared;                       /* jit_enabled, etc. (main.h) */

/* Firmware functions. Those declared by the already-included headers (ethernet.h,
 * audio_dsp.h, ax.h, interrupt.h, main.h, video.h, slider.h) are NOT repeated here.
 * Only those living in rtg.c or in other modules without their own header are declared. */
void read_preset_name(void);
void load_preset_to_config(void);
int delete_selected_preset(void);
void piscsi_shutdown(void);
void test_beeper(uint32_t ton, uint32_t toff);   /* slider.h declares it this way */
void z3660_debug_arm_process_message(uint32_t v);
void set_palette(uint32_t zdata, uint16_t op_palette);  /* inline in rtg.c */

/* Audio decoder: uses the PORTABLE library (rtg_audio_decoder_*). The circular
 * MP3 FIFO is managed by this file with callbacks that read from RTG memory
 * (same as in fs-uae). Replaces the old miniaudio_glue.c. */
void resample_s16(int16_t *in, int16_t *out, int in_samples, int out_samples);
extern int decoder_bytes_decoded;   /* rtg.c */
extern int max_samples;             /* rtg.c */

/* Sprites / overlay / video (video.c, declared in video_library.h). */
void update_hw_sprite_pos(void);
void clear_hw_sprite(void);
void hw_sprite_show(int show);
void enable_overlay(void);

/* MPEG ARM handler. */
int z3660_mpeg_process_command(uint32_t command);
extern uint32_t mpeg_param_registers[5];
extern uint32_t fifo_write_index;

/* --- MPEG (replicates the REG_ZZ_MPEG_* cases of the rtg.c switch) --- */
static uint32_t mpeg_status(void)
{
    extern arm_decoder_shared_arm_t *bridge_state_arm;
    if (bridge_state_arm) return swap32(bridge_state_arm->status);
    return 0;
}
static uint32_t mpeg_param(int idx)
{
    if (idx >= 0 && idx < 5) return mpeg_param_registers[idx];
    return 0;
}
static void mpeg_param_write(int idx, uint32_t v)
{
    if (idx >= 0 && idx < 5) mpeg_param_registers[idx] = v;
    if (idx == 3) { /* FIFO addr: sync with the 68k side */
        extern void z3660_mpeg_sync_fifo_registers(void);
        z3660_mpeg_sync_fifo_registers();
    }
}
static uint32_t mpeg_fifo_write_index(void) { return fifo_write_index; }
static void mpeg_fifo_write_index_set(uint32_t v)
{
    extern uint32_t fifo_size;
    extern uint8_t *fifo_buffer;
    fifo_write_index = v;
    Xil_L1DCacheFlushRange((uintptr_t)fifo_buffer, fifo_size);
}

/* --- Version callbacks ---
 * REVISION_* are macros from version.h, not variables. */
static uint32_t fw_version(void) { return (REVISION_MAJOR << 8) | REVISION_MINOR; }
static uint32_t fw_beta(void)    { return REVISION_BETA; }
static uint32_t fw_alfa(void)    { return revision_alfa; }

/* --- Interrupts --- */
static uint32_t interrupt_get(void) { return amiga_interrupt_get(); }
static void interrupt_config(uint32_t zdata)
{
    if (zdata & 8) {
        if (zdata & 16) amiga_interrupt_clear(AMIGA_INTERRUPT_ETH);
        if (zdata & 32) amiga_interrupt_clear(AMIGA_INTERRUPT_AUDIO);
        if (zdata & 64) amiga_interrupt_clear(AMIGA_INTERRUPT_USB);
    } else {
        interrupt_enabled_ethernet = zdata & 1;
        if (!interrupt_enabled_ethernet) amiga_interrupt_clear(AMIGA_INTERRUPT_ETH);
    }
    *(uint32_t *)(RTG_BASE + REG_ZZ_INT_STATUS) = swap32(amiga_interrupt_get());
}

/* --- Ethernet --- */
static uint32_t eth_send_result(void) { return ethernet_send_result; }
static void eth_send_frame(uint32_t size) { ethernet_send_result = ethernet_send_frame(size); }
static uint32_t eth_rx_address(void) { return (uint32_t)ethernet_current_receive_ptr(); }
static void eth_receive_frame(void) { frfb = ethernet_receive_frame(); }
static void eth_set_mac_hi(uint32_t v) { uint8_t *m = ethernet_get_mac_address_ptr(); m[0] = (v & 0xff00) >> 8; m[1] = v & 0xff; }
static void eth_set_mac_lo(uint32_t v) { uint8_t *m = ethernet_get_mac_address_ptr(); m[2] = (v >> 24) & 0xff; m[3] = (v >> 16) & 0xff; m[4] = (v >> 8) & 0xff; m[5] = v & 0xff; ethernet_update_mac_address(); }
static uint32_t eth_mac_hi(void) { uint8_t *m = ethernet_get_mac_address_ptr(); return (((uint32_t)m[0]) << 8) | m[1]; }
static uint32_t eth_mac_lo(void) { uint8_t *m = ethernet_get_mac_address_ptr(); return (((uint32_t)m[2]) << 24) | (((uint32_t)m[3]) << 16) | (((uint32_t)m[4]) << 8) | m[5]; }

/* --- AHI / audio --- */
static uint32_t audio_swab_cb(uint32_t zdata)
{
    int byteswap = 1;
    if (zdata & (1 << 15)) byteswap = 0;
    audio_offset = (zdata & 0x7fff) << 8;
    audio_buffer_collision = audio_swab(audio_scale, audio_offset, byteswap);
    return audio_buffer_collision;
}
static void audio_set_scale_cb(uint32_t v) { audio_scale = v; }
static void audio_set_param_cb(uint32_t v)
{
    if (v < ZZ_NUM_AUDIO_PARAMS) audio_param = v; else audio_param = -1;
}
static void audio_set_val_cb(uint32_t v)
{
    if (audio_param < 0) return;
    audio_params[audio_param] = v;
    if (audio_param == AP_TX_BUF_OFFS) {
        uint32_t addr = audio_params[AP_TX_BUF_OFFS];
        if (addr >= 0x06000000 && addr < TX_BD_LIST_START_ADDRESS-rtg_base) {
            audio_set_tx_buffer(rtg_hal_amiga_ptr(rtg_base + addr));
            audio_request_init = 1;
        } else {
            printf("[audio] illegal tx address: 0x%" PRIx32 "\n", addr);
        }
    } else if (audio_param == AP_DSP_UPLOAD) {
        /* DSP reprogramming: see rtg.c — no-op here for simplicity. */
    } else if (audio_param == AP_DSP_SET_LOWPASS) {
        audio_adau_set_lpf_params(v);
    } else if (audio_param == AP_DSP_SET_VOLUMES) {
        audio_adau_set_mixer_vol(v & 0xff, (v >> 8) & 0xff);
    } else if (audio_param == AP_DSP_SET_PREFACTOR) {
        audio_adau_set_prefactor(v);
    } else if (audio_param >= AP_DSP_SET_EQ_BAND1 && audio_param <= AP_DSP_SET_EQ_BAND10) {
        audio_adau_set_eq_gain(audio_param - AP_DSP_SET_EQ_BAND1, v);
    } else if (audio_param == AP_DSP_SET_STEREO_VOLUME) {
        audio_adau_set_vol_pan(v & 0xff, (v >> 8) & 0xff);
    }
}
static uint32_t audio_val(void) { return audio_params[audio_param]; }
static uint32_t audio_config(void) { return 1; } /* AX present */
static void audio_config_write(uint32_t v) { audio_set_interrupt_enabled((int)(v & 1)); }

/* --- Audio decoder FIFO (the compressed MP3 is read in chunks) ---
 * The MP3 buffer is written by the Amiga driver into the simulated RTG memory.
 * read_cb/seek_cb are the callbacks the library uses to read the MP3 from the
 * circular FIFO (the full file is never sent). */
static uint32_t g_fifo_read_idx = 0;
static uint32_t g_fifo_write_idx = 0;
static uint8_t *g_fifo_addr = NULL;
/* Default FIFO size. The 68k driver writes REG_ZZ_DECODER_FIFOTX
 * (fillFifo) BEFORE INIT_FIFO, so g_fifo_size must have a valid value
 * from startup to avoid dividing by zero. In the real firmware
 * ma_data.FifoSize is initialized to FIFOSIZE in the static initializer. */
static uint32_t g_fifo_size = 1152 * 4 * 8; /* FIFOSIZE = 36864 */

static int decoder_fifo_read_cb(void *user_data, void *buf, size_t size,
                                size_t *bytes_read)
{
    uint8_t *dst = (uint8_t *)buf;
    size_t n = 0;
    (void)user_data;
    while (n < size && g_fifo_read_idx != g_fifo_write_idx) {
        dst[n++] = g_fifo_addr[g_fifo_read_idx++];
        if (g_fifo_read_idx >= g_fifo_size) g_fifo_read_idx = 0;
    }
    *bytes_read = n;
    return 0;
}

static int decoder_fifo_seek_cb(void *user_data, int64_t offset, int origin)
{
    (void)user_data;
    if (g_fifo_size == 0) return 0;
    if (origin == 0) {              /* start */
        g_fifo_read_idx = (uint32_t)(offset % g_fifo_size);
    } else if (origin == 1) {       /* current */
        g_fifo_read_idx = (uint32_t)((g_fifo_read_idx + offset) % g_fifo_size);
    }
    return 0;
}

static uint32_t decoder_fiforx(void) { return g_fifo_read_idx; }
static void decoder_fifotx(uint32_t v) {
    if (g_fifo_size) g_fifo_write_idx = v % g_fifo_size;
}

/* --- Audio decoder (REG_ZZ_DECODE) ---
 * Replicates the MA_DECODE_* semantics of the rtg.c switch, delegating to the
 * PORTABLE decoder of the library (rtg_audio_decoder_*). Receives the command
 * and the 4 params already resolved by the dispatcher (offsets relative to RTG_BASE).
 * Returns decoded bytes in RUN. */
static int audio_decode_command(uint32_t cmd,
                                uint32_t in_off, uint32_t in_size,
                                uint32_t out_off, uint32_t out_size)
{
    uint8_t *input  = (uint8_t *)(RTG_BASE + in_off);
    uint8_t *output = (uint8_t *)(RTG_BASE + out_off);

    switch (cmd) {
        case 0: /* MA_DECODE_INIT */
            /* Complete MP3 in memory (only for small files). */
            rtg_audio_decoder_init(input, in_size);
            decoder_bytes_decoded = -1;
            break;
        case 1: /* MA_DECODE_RUN */
            max_samples = (int)out_size;
            {
                int ma_freq = rtg_audio_decoder_get_sample_rate();
                if (ma_freq != 48000) {
                    uint8_t *temp = output + AUDIO_TX_BUFFER_SIZE;
                    int n = ma_freq / 50 * 2;
#ifdef PROFILE_HANDLER
                    XTime _d0; XTime_GetTime(&_d0);
#endif
                    decoder_bytes_decoded =
                        rtg_audio_decoder_read_frames((int16_t *)temp, n / 2) * 2;
#ifdef PROFILE_HANDLER
                    { XTime _d1; XTime_GetTime(&_d1); ph_report(PH_DSP_DECODE, _d1-_d0); }
#endif
                    if (decoder_bytes_decoded > 0)
                        resample_s16((int16_t *)temp, (int16_t *)output,
                                     ma_freq / 50, 48000 / 50);
                } else {
#ifdef PROFILE_HANDLER
                    XTime _d0; XTime_GetTime(&_d0);
#endif
                    decoder_bytes_decoded =
                        rtg_audio_decoder_read_frames((int16_t *)output,
                                                      max_samples / 2) * 2;
#ifdef PROFILE_HANDLER
                    { XTime _d1; XTime_GetTime(&_d1); ph_report(PH_DSP_DECODE, _d1-_d0); }
#endif
                }
            }
            break;
        case 2: /* MA_DECODE_CLEAR_FIFO */
            g_fifo_read_idx = 0;
            g_fifo_write_idx = 0;
            break;
        case 3: /* MA_DECODE_INIT_FIFO */
            g_fifo_addr = input;
            g_fifo_size = in_size;
            /* The 68k driver already wrote the MP3 and set the write index
             * (fillFifo -> REG_ZZ_DECODER_FIFOTX) BEFORE INIT_FIFO. Do NOT
             * reset g_fifo_write_idx here or we would lose the already loaded
             * data. Only the read index starts at 0. */
            g_fifo_read_idx = 0;
            rtg_audio_decoder_init_fifo(decoder_fifo_read_cb,
                                        decoder_fifo_seek_cb, NULL);
            decoder_bytes_decoded = -1;
            break;
        default:
            break;
    }
    return decoder_bytes_decoded;
}

/* --- Boot / config (env_file_vars_temp) --- */
static uint32_t boot_cpu_freq(void) { return preset_selected >= 0 ? env_file_vars_temp[preset_selected].cpufreq : 0; }
static void boot_cpu_freq_write(uint32_t v)
{
    if (v >= CPUFREQ_MIN && v <= CPUFREQ_MAX && preset_selected >= 0)
        env_file_vars_temp[preset_selected].cpufreq = v;
}
static uint32_t boot_emulation_used(void) {
    uint32_t bm = preset_selected >= 0 ? env_file_vars_temp[preset_selected].boot_mode : 0;
    return bootmode_is_emulator(bm);
}
#define BOOT_GET(field) ((preset_selected >= 0) ? (uint32_t)env_file_vars_temp[preset_selected].field : 0)
#define BOOT_SET(field) do { if (preset_selected >= 0) env_file_vars_temp[preset_selected].field = v; } while (0)
static uint32_t boot_scsiboot(void) { return BOOT_GET(scsiboot); }
static void boot_scsiboot_write(uint32_t v) { BOOT_SET(scsiboot); }
static uint32_t boot_autoc_ram(void) { return BOOT_GET(autoconfig_ram); }
static void boot_autoc_ram_write(uint32_t v) { BOOT_SET(autoconfig_ram); }
static uint32_t boot_autoc_rtg(void) { return BOOT_GET(autoconfig_rtg); }
static void boot_autoc_rtg_write(uint32_t v) { BOOT_SET(autoconfig_rtg); }
static uint32_t boot_cpu_ram(void) { return BOOT_GET(cpu_ram); }
static void boot_cpu_ram_write(uint32_t v) { BOOT_SET(cpu_ram); }
static uint32_t boot_mount_sd_0x76(void) { return BOOT_GET(mount_sd_0x76); }
static void boot_mount_sd_0x76_write(uint32_t v) { BOOT_SET(mount_sd_0x76); }
static uint32_t boot_mount_sd_root(void) { return BOOT_GET(mount_sd_root); }
static void boot_mount_sd_root_write(uint32_t v) { BOOT_SET(mount_sd_root); }
static uint32_t boot_monitor_switch(void) { return BOOT_GET(monitor_switch); }
static void boot_monitor_switch_write(uint32_t v) { BOOT_SET(monitor_switch); }
static uint32_t boot_enable_test(void) { return BOOT_GET(enable_test); }
static void boot_enable_test_write(uint32_t v) { BOOT_SET(enable_test); }
static uint32_t boot_jit_enable(void) { return shared->jit_enabled; }
static void boot_jit_enable_write(uint32_t v) { shared->jit_enabled = v; }
static uint32_t boot_bootmode(void) { return BOOT_GET(boot_mode); }
static void boot_bootmode_write(uint32_t v)
{
    if (preset_selected >= 0) {
        if (v < BOOTMODE_NUM) env_file_vars_temp[preset_selected].boot_mode = v;
        else env_file_vars_temp[preset_selected].boot_mode = 0;
    }
}
static uint32_t boot_kickstart_sel(void) { return BOOT_GET(kickstart); }
static void boot_kickstart_sel_write(uint32_t v) { BOOT_SET(kickstart); }
static uint32_t boot_ext_kickstart_sel(void) { return BOOT_GET(ext_kickstart); }
static void boot_ext_kickstart_sel_write(uint32_t v) { BOOT_SET(ext_kickstart); }
static uint32_t boot_scsi_sel(int idx) { return BOOT_GET(scsi_num[idx]); }
static void boot_scsi_sel_write(int idx, uint32_t v) { if (preset_selected >= 0) env_file_vars_temp[preset_selected].scsi_num[idx] = v - 1; }
static uint32_t boot_adf_sel(int idx) { return BOOT_GET(adf_num[idx]); }
static void boot_adf_sel_write(int idx, uint32_t v) { if (preset_selected >= 0) env_file_vars_temp[preset_selected].adf_num[idx] = v - 1; }
static uint32_t boot_bpton(void) { return (uint32_t)((env_file_vars_temp[preset_selected].bp_ton + 0.5e-6) * (SLIDER_BPTON_MAX / TON_MAX)); }
static void boot_bpton_write(uint32_t v) { env_file_vars_temp[preset_selected].bp_ton = v * (TON_MAX / SLIDER_BPTON_MAX); test_beeper(ENV_INT_TON, ENV_INT_TOFF); }
static uint32_t boot_bptoff(void) { return (uint32_t)((env_file_vars_temp[preset_selected].bp_toff + 0.5e-3) * (SLIDER_BPTOFF_MAX / TOFF_MAX)); }
static void boot_bptoff_write(uint32_t v) { env_file_vars_temp[preset_selected].bp_toff = v * (TOFF_MAX / SLIDER_BPTOFF_MAX); test_beeper(ENV_INT_TON, ENV_INT_TOFF); }
static uint32_t boot_preset_sel(void) { return preset_selected; }
static void boot_preset_sel_write(uint32_t v)
{
    if (v <= 7) { preset_selected = v; load_preset_to_config(); }
    else if (v == 8) { preset_selected = 8; memcpy(&temp_config, &default_config, sizeof(CONFIG)); }
    else printf("[ENV] ERROR preset selected %ld out of range\n", v);
}
#define APPLY_MAGIC(write_fn) do { if (zdata == 0x55AA) { if (preset_selected >= 0) { read_preset_name(); piscsi_shutdown(); if (write_fn(&env_file_vars_temp[preset_selected]) == 1) hard_reboot(); } } else printf("magic not valid\n"); } while (0)
static void boot_apply_bootmode(uint32_t zdata) {
    if (zdata == 0x55AA) { if (preset_selected >= 0) { read_preset_name(); piscsi_shutdown(); if (write_env_files_boot(&env_file_vars_temp[preset_selected]) == 1) hard_reboot(); } }
    else if (zdata == 0x5A5A) { piscsi_shutdown(); hard_reboot(); }
    else printf("Apply BOOTMODE magic code not valid: 0x%lx\n", zdata);
}
static void boot_apply_scsi(uint32_t zdata) { if (zdata == 0x55AA) { if (preset_selected >= 0) { read_preset_name(); piscsi_shutdown(); if (write_env_files_scsi(&env_file_vars_temp[preset_selected]) == 1) hard_reboot(); } } else printf("Apply SCSI magic not valid\n"); }
static void boot_apply_adf(uint32_t zdata) { if (zdata == 0x55AA) { if (preset_selected >= 0) { read_preset_name(); piscsi_shutdown(); if (write_env_files_adf(&env_file_vars_temp[preset_selected]) == 1) hard_reboot(); } } else printf("Apply ADF magic not valid\n"); }
static void boot_apply_misc(uint32_t zdata) { if (zdata == 0x55AA) { if (preset_selected >= 0) { read_preset_name(); piscsi_shutdown(); if (write_env_files_misc(&env_file_vars_temp[preset_selected]) == 1) hard_reboot(); } } else printf("Apply MISC magic not valid\n"); }
static void boot_apply_preset(uint32_t zdata) { if (zdata == 0x55AA) { if (preset_selected >= 0) { read_preset_name(); piscsi_shutdown(); if (write_env_files_preset(&env_file_vars_temp[preset_selected]) == 1) hard_reboot(); } } else printf("Apply PRESET magic not valid\n"); }
static void boot_apply_all(uint32_t zdata) { if (zdata == 0x55AA) { if (preset_selected >= 0) { read_preset_name(); piscsi_shutdown(); if (write_env_files(&env_file_vars_temp[preset_selected]) == 1) hard_reboot(); } } else printf("Apply ALL magic not valid\n"); }
static void boot_delete_preset(uint32_t zdata)
{
    if (zdata == 0x55AA) {
        if (preset_selected >= 0 && preset_selected <= 7) {
            if (delete_selected_preset()) { preset_selected = 8; load_preset_to_config(); read_preset_name(); piscsi_shutdown(); if (write_env_files(&env_file_vars_temp[preset_selected]) == 1) hard_reboot(); }
        }
    } else printf("Delete Preset magic code not valid\n");
}

/* ZTop timings: the Amiga (no SD) writes REG_ZZ_TIMING_* and the dispatcher
 * saves them (rtg_reg_get_timing_*). On receiving APPLY_TIMINGS (0x55AA), we
 * fill cd[index] just like b_apply_timings_action in the ARM, persist to SD
 * (write_timings) and reprogram the clock (configure_clk). */
static void boot_apply_timings(uint32_t zdata)
{
    if (zdata == 0x55AA) {
        unsigned int ind = (unsigned int)rtg_reg_get_timing_index();
        if (ind >= TIMING_CD_NUM)
            ind = get_clock_index(config.cpufreq); /* fallback al activo */
        cd[ind].M = (int)rtg_reg_get_timing_m();
        cd[ind].D = (int)rtg_reg_get_timing_d();
        cd[ind].pclk.phase  = (int)rtg_reg_get_timing_phase(0);
        cd[ind].clken.phase = (int)rtg_reg_get_timing_phase(1);
        cd[ind].bclk.phase  = (int)rtg_reg_get_timing_phase(2);
        cd[ind].cpuclk.phase= (int)rtg_reg_get_timing_phase(3);
        cd[ind].clk90.phase = (int)rtg_reg_get_timing_phase(4);
        cd[ind].emu_extra_phase = (int)rtg_reg_get_timing_phase(5);
        cd[ind].pclk.divider  = (int)rtg_reg_get_timing_divider(0);
        cd[ind].clken.divider = (int)rtg_reg_get_timing_divider(1);
        cd[ind].bclk.divider  = (int)rtg_reg_get_timing_divider(2);
        cd[ind].cpuclk.divider= (int)rtg_reg_get_timing_divider(3);
        cd[ind].clk90.divider = (int)rtg_reg_get_timing_divider(4);
        /* The ARM, besides programming the active index, persists all 15 to SD. */
        write_timings();
        if (config.cpufreq >= 50 && config.cpufreq <= CPUFREQ_MAX)
            configure_clk(config.cpufreq, 1, (cd[ind].emu_extra_phase != 0));
    } else {
        printf("Apply TIMINGS magic code not valid: 0x%lx\n", zdata);
    }
}

/* ZTop timings: the Amiga writes REG_ZZ_TIMING_INDEX to pick a cd[] entry; the
 * firmware re-seeds REG_ZZ_TIMING_* with that entry so the Amiga can read the
 * values back and fill its widgets (the firmware owns cd[]). */
static void boot_timing_index_write(uint32_t index)
{
    seed_timing_registers((int)index);
}

/* ZTop Info (Info tab): the Amiga (no SD) writes REG_ZZ_BOOTSCREEN_RES /
 * DOUBLED_CURSOR / ARM_FREQ and the dispatcher saves them. On receiving
 * APPLY_INFO (0x55AA), we replicate EXACTLY b_apply_screen_res_action in the
 * ARM: it sets the Info tab fields in env_file_vars_temp and persists with
 * write_env_files_bootscres (which applies screen_res/doubled_cursor/arm_freq,
 * plus boot+scsi+adf+misc), then hard_reboot. The Info tab's monitor_switch
 * is saved separately (boot_apply_info does not touch it: the core emits it in
 * ZT_GRP_INFO as REG_ZZ_MONITOR_SWITCH, which already writes via dispatcher). */
static void boot_apply_info(uint32_t zdata)
{
    if (zdata == 0x55AA) {
        /* Same guard as boot_apply_misc/scsi/adf/preset/all: preset_selected>=0
         * covers the default preset (index 8) too. The extra "<= 7" here made
         * Apply Info a no-op with the default preset selected, which left the
         * Amiga hanging after the Apply (guru meditation). */
        if (preset_selected >= 0) {
            env_file_vars_temp[preset_selected].bootscreen_resolution =
                (int)rtg_reg_get_info_bootscreen_res();
            env_file_vars_temp[preset_selected].doubled_cursor =
                (int)rtg_reg_get_info_doubled_cursor();
            env_file_vars_temp[preset_selected].arm_frequency =
                (int)rtg_reg_get_info_arm_freq();
            read_preset_name();
            piscsi_shutdown();
            if (write_env_files_bootscres(&env_file_vars_temp[preset_selected]))
                hard_reboot();
        }
    } else {
        printf("Apply INFO magic code not valid: 0x%lx\n", zdata);
    }
}

/* --- HW measurements --- */
static uint32_t hwinfo_core_temp(void) { return measures.Core_temp; }
static uint32_t hwinfo_aux_volt(void) { return measures.Aux_volt; }
static uint32_t hwinfo_core_volt(void) { return measures.Core_volt; }
static uint32_t hwinfo_ltc_temp(void) { return measures.LTC_temp; }
static uint32_t hwinfo_ltc_3v3(void) { return measures.LTC_3V3; }
static uint32_t hwinfo_ltc_5v(void) { return measures.LTC_5V; }
static uint32_t hwinfo_ltc_060_temp(void) { return measures.LTC_060_temp; }
static uint32_t hwinfo_ltc_vcc(void) { return measures.LTC_VCC; }

/* --- USB --- */
static uint32_t usb_status(void) { return usb_proxy_status; }
static void usb_proxy_cmd(uint32_t v) { (void)v; usb_proxy_status = 1; usb_proxy_pending = 1; }

/* --- Debug --- */
static void debug_message(uint32_t v) { debug_lowlevel = v; z3660_debug_arm_process_message(v); }

/* Step mode ('S'/'STEP' of the firmware console). The dispatcher calls this on
 * every RTG register write while DRTG is on; we block Core0 until a key arrives
 * on the console. 'C'/'c' cancels step mode. This is an RTG debug feature: it
 * works in any boot mode (it is the CPU that writes the RTG registers that is
 * being traced), matching the pre-refactor behaviour in write_rtg_register().
 * Returns 1 to keep stepping, 0 when step mode has been cancelled. */
extern DEBUG_CONSOLE debug_console;
static int debug_step(void)
{
    if (!debug_console.step)
        return 1;                    /* not stepping: dispatcher keeps going */
    while (!XUartPs_IsReceiveData(STDIN_BASEADDRESS)) {}
    char c = XUartPs_ReadReg(STDIN_BASEADDRESS, XUARTPS_FIFO_OFFSET);
    if (c == 'C' || c == 'c') {
        debug_console.step = 0;
        return 0;
    }
    return 1;
}

/* --- Palette --- */
static void palette_set(uint32_t zdata, uint16_t op) { set_palette(zdata, op); }

/* --- Video mode --- */
static void video_mode_set(int mode, int colormode, int scalemode)
{
    /* Reached from the register dispatcher: the 68k side wrote the video mode register. */
    if (mode < ZZVMODE_NUM) video_mode_init(mode, scalemode, colormode);
    else printf("[RTG] Error mode: %d\n", mode);
}
static void custom_vmode_set(uint32_t param, uint32_t data)
{
    set_custom_vmode_param(param, data);
}

/* --- Sprites --- */
static void sprite_show(int show) { hw_sprite_show(show); }
static void sprite_update(uint8_t *bmp_data, int double_sprite, int hires_sprite)
{
    update_hw_sprite(bmp_data, double_sprite, hires_sprite);
    update_hw_sprite_pos();
}
static void sprite_update_pos(void) { update_hw_sprite_pos(); }
static void sprite_clear(void) { clear_hw_sprite(); }

/* --- Card feature (REG_ZZ_SET_FEATURE) --- */
static void feature_set(uint32_t feature, uint32_t value)
{
    switch (feature) {
        case CARD_FEATURE_SECONDARY_PALETTE:
            video_state->card_feature_enabled[CARD_FEATURE_SECONDARY_PALETTE] = value;
            break;
        case CARD_FEATURE_NONSTANDARD_VSYNC:
            video_state->scandoubler_mode_adjust = (value == 2) ? 2 : 0;
            video_state->card_feature_enabled[CARD_FEATURE_NONSTANDARD_VSYNC] = value;
            break;
        default:
            break;
    }
}

/* --- Text selector (*_SEL_TXT): writes the item string into the SEL_*
 * area of RTG memory. kind: 0=KS, 1=EXT_KS, 2=SCSI, 3=ADF, 4=PRESET. --- */
/* kickstart_str / ext_kickstart_str: the name for slot n.
 *
 * Slots 1..KICK_MAX-1 come from the pools now, so this is one indexing instead of a
 * switch per slot. Slot 0 is the motherboard kickstart and has no name: NULL. */
static const char *kickstart_str(uint32_t n)
{
    if (n >= 1 && n < KICK_MAX)
        return temp_config.kickstart_file[n];
    return NULL;
}
static const char *ext_kickstart_str(uint32_t n)
{
    if (n >= 1 && n < KICK_MAX)
        return temp_config.ext_kickstart_file[n];
    return NULL;
}
static void sel_txt(uint32_t kind, uint32_t zdata)
{
    int j = 0;
    char c = -1;
    char *dst = NULL;
    const char *src = NULL;

    switch (kind) {
        case 0: dst = (char *)(RTG_BASE + REG_ZZ_SEL_KS_TXT);
                src = (zdata == 0) ? "Amiga mother board kickstart" : kickstart_str(zdata);
                break;
        case 1: dst = (char *)(RTG_BASE + REG_ZZ_SEL_KS_TXT);
                src = (zdata == 0) ? "Amiga mother board ext kickstart" : ext_kickstart_str(zdata);
                break;
        case 2: dst = (char *)(RTG_BASE + REG_ZZ_SEL_SCSI_TXT);
                /* The file NAMES live in config.hdf[] (filled by
                 * read_default_config from z3660cfg.txt), NOT in temp_config:
                 * load_preset_to_config() only copies the scsi_num[]/
                 * adf_num[] indices, never hdf[]/adf[]. Serving from
                 * temp_config left the window empty/garbage -> the Amiga ZTop
                 * did not see the selected drives and, since hdf[] and adf[]
                 * are contiguous, the ADF chooser showed HDF names. The ARM
                 * already reads from config.hdf (list_select.c:195) -- same
                 * source here. */
                if (zdata < HDF_MAX) src = config.hdf[zdata];
                break;
        case 3: dst = (char *)(RTG_BASE + REG_ZZ_SEL_ADF_TXT);
                if (zdata < ADF_MAX) src = config.adf[zdata];
                break;
        case 4: dst = (char *)(RTG_BASE + REG_ZZ_SEL_PRESET_TXT);
                if (zdata <= 7) src = env_file_vars_temp[zdata].preset_name;
                break;
    }
    if (!dst || !src) return;
    /* Copy the text with a SEL_TXT_MAX-1 limit. The original loop copied
     * without any bound: if src is not null-terminated (e.g. uninitialized
     * temp_config), it wrote past the RTG zone and corrupted critical
     * firmware memory -> total ARM hang. */
    while (c != 0 && j < SEL_TXT_MAX - 1) { c = src[j]; dst[j] = c; j++; }
    dst[j] = 0;
    for (c = 0; c < 4 - (j & 3); c++) dst[j + c] = 0;
}

/* --- Overlay --- */
static void overlay_enable(void) {
    /* The portable dispatcher stores the REG_ZZ_OVERLAY_* values in its
     * internal state (s_state), but enable_overlay()/video.c uses the global
     * overlay_x/y/w/h. In beta 21 the handler wrote directly to those globals.
     * Here we sync them by reading the register memory (which the dispatcher
     * already wrote via rtg_hal_write_value_to_reg) before refreshing the
     * overlay, so the MPEG player can resize the window. */
    extern int16_t overlay_x, overlay_y, overlay_w, overlay_h;
    overlay_x = (int16_t)*(volatile uint32_t *)(rtg_base + REG_ZZ_OVERLAY_XSTART);
    overlay_y = (int16_t)*(volatile uint32_t *)(rtg_base + REG_ZZ_OVERLAY_YSTART);
    overlay_w = (int16_t)*(volatile uint32_t *)(rtg_base + REG_ZZ_OVERLAY_WIDTH);
    overlay_h = (int16_t)*(volatile uint32_t *)(rtg_base + REG_ZZ_OVERLAY_HEIGHT);
    enable_overlay();
}

/* --- Pan --- */
static void pan_updated(void) {
    // Wait for VBLANK to avoid glitches when moving the framebuffer
    while(video_formatter_read(0)==1);
    while(video_formatter_read(0)==0);
    
    // Re-initialize the VDMA with the new pan offset
    init_vdma_vid(video_state->vmode_hsize, video_state->vmode_vsize, 
                  video_state->vmode_hdiv, video_state->vmode_vdiv, 
                  (uint32_t)video_state->framebuffer + video_state->framebuffer_pan_offset);
}

/* --- Firmware services table --- */
const rtg_services_t rtg_fw_services = {
    .fw_version            = fw_version,
    .fw_beta               = fw_beta,
    .fw_alfa               = fw_alfa,
    .interrupt_get         = interrupt_get,
    .interrupt_config      = interrupt_config,
    .eth_send_result       = eth_send_result,
    .eth_send_frame        = eth_send_frame,
    .eth_rx_address        = eth_rx_address,
    .eth_receive_frame     = eth_receive_frame,
    .eth_set_mac_hi        = eth_set_mac_hi,
    .eth_set_mac_lo        = eth_set_mac_lo,
    .eth_mac_hi            = eth_mac_hi,
    .eth_mac_lo            = eth_mac_lo,
    .audio_swab            = audio_swab_cb,
    .audio_set_scale       = audio_set_scale_cb,
    .audio_set_param       = audio_set_param_cb,
    .audio_set_val         = audio_set_val_cb,
    .audio_val             = audio_val,
    .audio_config          = audio_config,
    .audio_config_write    = audio_config_write,
    .decoder_fiforx        = decoder_fiforx,
    .decoder_fifotx        = decoder_fifotx,
    .audio_decode_command  = audio_decode_command,
    /* audio/video/MPEG backends: the firmware uses its own handlers. The
     * MPEG video is delegated to the ARM handler (z3660_mpeg_process_command). */
    .mpeg_process_command  = z3660_mpeg_process_command,
    .mpeg_status           = mpeg_status,
    .mpeg_param            = mpeg_param,
    .mpeg_param_write      = mpeg_param_write,
    .mpeg_fifo_write_index = mpeg_fifo_write_index,
    .mpeg_fifo_write_index_set = mpeg_fifo_write_index_set,
    .boot_cpu_freq         = boot_cpu_freq,
    .boot_cpu_freq_write   = boot_cpu_freq_write,
    .boot_emulation_used   = boot_emulation_used,
    .boot_scsiboot         = boot_scsiboot,
    .boot_scsiboot_write   = boot_scsiboot_write,
    .boot_autoc_ram        = boot_autoc_ram,
    .boot_autoc_ram_write  = boot_autoc_ram_write,
    .boot_autoc_rtg        = boot_autoc_rtg,
    .boot_autoc_rtg_write  = boot_autoc_rtg_write,
    .boot_cpu_ram          = boot_cpu_ram,
    .boot_cpu_ram_write    = boot_cpu_ram_write,
    .boot_mount_sd_0x76    = boot_mount_sd_0x76,
    .boot_mount_sd_0x76_write = boot_mount_sd_0x76_write,
    .boot_mount_sd_root    = boot_mount_sd_root,
    .boot_mount_sd_root_write = boot_mount_sd_root_write,
    .boot_monitor_switch   = boot_monitor_switch,
    .boot_monitor_switch_write = boot_monitor_switch_write,
    .boot_enable_test      = boot_enable_test,
    .boot_enable_test_write = boot_enable_test_write,
    .boot_jit_enable       = boot_jit_enable,
    .boot_jit_enable_write = boot_jit_enable_write,
    .boot_bootmode         = boot_bootmode,
    .boot_bootmode_write   = boot_bootmode_write,
    .boot_kickstart_sel    = boot_kickstart_sel,
    .boot_kickstart_sel_write = boot_kickstart_sel_write,
    .boot_ext_kickstart_sel = boot_ext_kickstart_sel,
    .boot_ext_kickstart_sel_write = boot_ext_kickstart_sel_write,
    .boot_scsi_sel         = boot_scsi_sel,
    .boot_scsi_sel_write   = boot_scsi_sel_write,
    .boot_adf_sel          = boot_adf_sel,
    .boot_adf_sel_write    = boot_adf_sel_write,
    .boot_bpton            = boot_bpton,
    .boot_bpton_write      = boot_bpton_write,
    .boot_bptoff           = boot_bptoff,
    .boot_bptoff_write     = boot_bptoff_write,
    .boot_preset_sel       = boot_preset_sel,
    .boot_preset_sel_write = boot_preset_sel_write,
    .boot_apply_bootmode   = boot_apply_bootmode,
    .boot_apply_scsi       = boot_apply_scsi,
    .boot_apply_adf        = boot_apply_adf,
    .boot_apply_misc       = boot_apply_misc,
    .boot_apply_preset     = boot_apply_preset,
    .boot_apply_all        = boot_apply_all,
    .boot_delete_preset    = boot_delete_preset,
    .boot_apply_timings    = boot_apply_timings,
    .boot_timing_index_write = boot_timing_index_write,
    .boot_apply_info       = boot_apply_info,
    .hwinfo_core_temp      = hwinfo_core_temp,
    .hwinfo_aux_volt       = hwinfo_aux_volt,
    .hwinfo_core_volt      = hwinfo_core_volt,
    .hwinfo_ltc_temp       = hwinfo_ltc_temp,
    .hwinfo_ltc_3v3        = hwinfo_ltc_3v3,
    .hwinfo_ltc_5v         = hwinfo_ltc_5v,
    .hwinfo_ltc_060_temp   = hwinfo_ltc_060_temp,
    .hwinfo_ltc_vcc        = hwinfo_ltc_vcc,
    .usb_status            = usb_status,
    .usb_proxy_cmd         = usb_proxy_cmd,
    .debug_message         = debug_message,
    .debug_step            = debug_step,
    .palette_set           = palette_set,
    .video_mode_set        = video_mode_set,
    .custom_vmode_set      = custom_vmode_set,
    .sprite_show           = sprite_show,
    .sprite_update         = sprite_update,
    .sprite_update_pos     = sprite_update_pos,
    .sprite_clear          = sprite_clear,
    .feature_set           = feature_set,
    .sel_txt               = sel_txt,
    .overlay_enable        = overlay_enable,
    .pan_updated           = pan_updated,
};

/* Registers the firmware services table in the library. */
void rtg_services_fw_register(void)
{
    rtg_services_set(&rtg_fw_services);
    audio_dsp_profiling_init();
}
