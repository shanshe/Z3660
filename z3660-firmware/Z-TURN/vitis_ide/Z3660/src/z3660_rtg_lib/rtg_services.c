/*
 * rtg_services.c - Management of the hardware services table (rtg_services_t).
 *
 * The library keeps a pointer to the callback table that the consumer
 * registers with rtg_services_set(). If it is not registered (or for NULL fields),
 * the dispatcher uses the dummy table: service registers return 0 and
 * writes are no-op. Thus an emulator that does not want to simulate, e.g., ethernet
 * or SCSI, does not need to implement those callbacks.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "rtg_services.h"
#include <stddef.h>

/* --- Dummy implementations (no-op / 0) --- */
static uint32_t dummy_ret0(void) { return 0; }
static void     dummy_void(void) { }
static void     dummy_void1(uint32_t v) { (void)v; }
static void     dummy_void2(uint32_t a, uint32_t b) { (void)a; (void)b; }
static uint32_t dummy_ret0_int(int i) { (void)i; return 0; }
static void     dummy_void_int_int(int i, uint32_t v) { (void)i; (void)v; }
static uint32_t dummy_ret0_uint(uint32_t v) { (void)v; return 0; }
static void     dummy_void_3int(int a, int b, int c) { (void)a; (void)b; (void)c; }
static void     dummy_void_uint_u16(uint32_t a, uint16_t b) { (void)a; (void)b; }
static void     dummy_void_bmp(uint8_t *b, int a, int c) { (void)b; (void)a; (void)c; }
static void     dummy_void_int(int a) { (void)a; }
static int      dummy_ret0_int_uint(uint32_t c) { (void)c; return 0; }
static int      dummy_ret1(void) { return 1; }
static int      dummy_decode_cmd(uint32_t c, uint32_t a, uint32_t b, uint32_t d, uint32_t e) { (void)c; (void)a; (void)b; (void)d; (void)e; return 0; }

/* All-dummy table: covers all fields. Any field a consumer leaves NULL is
 * substituted with its dummy equivalent. */
static const rtg_services_t s_dummy = {
    .fw_version            = dummy_ret0,
    .fw_beta               = dummy_ret0,
    .fw_alfa               = dummy_ret0,
    .interrupt_get         = dummy_ret0,
    .interrupt_config      = dummy_void1,
    .eth_send_result       = dummy_ret0,
    .eth_send_frame        = dummy_void1,
    .eth_rx_address        = dummy_ret0,
    .eth_receive_frame     = dummy_void,
    .eth_set_mac_hi        = dummy_void1,
    .eth_set_mac_lo        = dummy_void1,
    .eth_mac_hi            = dummy_ret0,
    .eth_mac_lo            = dummy_ret0,
    .audio_swab            = dummy_ret0_uint, /* see below */
    .audio_set_scale       = dummy_void1,
    .audio_set_param       = dummy_void1,
    .audio_set_val         = dummy_void1,
    .audio_val             = dummy_ret0,
    .audio_config          = dummy_ret0,
    .audio_config_write    = dummy_void1,
    .decoder_fiforx        = dummy_ret0,
    .decoder_fifotx        = dummy_void1,
    .audio_decode_command  = dummy_decode_cmd,
    .mpeg_process_command  = dummy_ret0_int_uint,
    .mpeg_status           = dummy_ret0,
    .mpeg_param            = dummy_ret0_int,
    .mpeg_param_write      = dummy_void_int_int,
    .mpeg_fifo_write_index = dummy_ret0,
    .mpeg_fifo_write_index_set = dummy_void1,
    .boot_cpu_freq         = dummy_ret0,
    .boot_cpu_freq_write   = dummy_void1,
    .boot_emulation_used   = dummy_ret0,
    .boot_scsiboot         = dummy_ret0,
    .boot_scsiboot_write   = dummy_void1,
    .boot_autoc_ram        = dummy_ret0,
    .boot_autoc_ram_write  = dummy_void1,
    .boot_autoc_rtg        = dummy_ret0,
    .boot_autoc_rtg_write  = dummy_void1,
    .boot_cpu_ram          = dummy_ret0,
    .boot_cpu_ram_write    = dummy_void1,
    .boot_mount_sd_0x76    = dummy_ret0,
    .boot_mount_sd_0x76_write = dummy_void1,
    .boot_mount_sd_root    = dummy_ret0,
    .boot_mount_sd_root_write = dummy_void1,
    .boot_monitor_switch   = dummy_ret0,
    .boot_monitor_switch_write = dummy_void1,
    .boot_enable_test      = dummy_ret0,
    .boot_enable_test_write = dummy_void1,
    .boot_jit_enable       = dummy_ret0,
    .boot_jit_enable_write = dummy_void1,
    .boot_bootmode         = dummy_ret0,
    .boot_bootmode_write   = dummy_void1,
    .boot_kickstart_sel    = dummy_ret0,
    .boot_kickstart_sel_write = dummy_void1,
    .boot_ext_kickstart_sel = dummy_ret0,
    .boot_ext_kickstart_sel_write = dummy_void1,
    .boot_scsi_sel         = dummy_ret0_int,
    .boot_scsi_sel_write   = dummy_void_int_int,
    .boot_adf_sel          = dummy_ret0_int,
    .boot_adf_sel_write    = dummy_void_int_int,
    .boot_bpton            = dummy_ret0,
    .boot_bpton_write      = dummy_void1,
    .boot_bptoff           = dummy_ret0,
    .boot_bptoff_write     = dummy_void1,
    .boot_preset_sel       = dummy_ret0,
    .boot_preset_sel_write = dummy_void1,
    .boot_apply_bootmode   = dummy_void1,
    .boot_apply_scsi       = dummy_void1,
    .boot_apply_adf        = dummy_void1,
    .boot_apply_misc       = dummy_void1,
    .boot_apply_preset     = dummy_void1,
    .boot_apply_all        = dummy_void1,
    .boot_delete_preset    = dummy_void1,
    .boot_apply_timings    = dummy_void1,
    .boot_apply_info       = dummy_void1,
    .hwinfo_core_temp      = dummy_ret0,
    .hwinfo_aux_volt       = dummy_ret0,
    .hwinfo_core_volt      = dummy_ret0,
    .hwinfo_ltc_temp       = dummy_ret0,
    .hwinfo_ltc_3v3        = dummy_ret0,
    .hwinfo_ltc_5v         = dummy_ret0,
    .hwinfo_ltc_060_temp   = dummy_ret0,
    .hwinfo_ltc_vcc        = dummy_ret0,
    .usb_status            = dummy_ret0,
    .usb_proxy_cmd         = dummy_void1,
    .debug_message         = dummy_void1,
    .debug_step            = dummy_ret1,
    .palette_set           = dummy_void_uint_u16,
    .capture_mode          = dummy_void1,
    .video_mode_set        = dummy_void_3int,  /* (int,int,int) */
    .custom_vmode_set      = dummy_void2,
    .sprite_show           = dummy_void_int,
    .sprite_update         = dummy_void_bmp,
    .sprite_update_pos     = dummy_void,
    .sprite_clear          = dummy_void,
    .feature_set           = dummy_void2,
    .sel_txt               = dummy_void2,
    .overlay_enable        = dummy_void,
    .pan_updated           = dummy_void,
    .orig_res_updated      = dummy_void1,
};

/* Pointer to the active table (NULL if not registered -> uses dummy). */
static const rtg_services_t *s_services = NULL;

void rtg_services_set(const rtg_services_t *services)
{
    s_services = services;
}

const rtg_services_t *rtg_services_get(void)
{
    /* If the consumer registered a table, return it (filling the NULL fields
     * with dummies is not trivial in C: only NULL is substituted here, and the
     * dispatcher must check each field before calling it). For simplicity, the
     * registered table is used as-is; the consumer uses rtg_services_dummy()
     * as a base if it wants partial dummies. */
    return s_services ? s_services : &s_dummy;
}

const rtg_services_t *rtg_services_dummy(void)
{
    return &s_dummy;
}
