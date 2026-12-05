/*
 * rtg_services.h - External hardware services that the RTG dispatcher needs.
 *
 * The portable register dispatcher (rtg_reg_dispatch.c, in the library) does NOT
 * access hardware directly: it delegates to this callback table that each
 * consumer implements. Thus an emulator (Amiberry, Copperline, WinUAE) can
 * handle all REG_ZZ_* registers without loading the real firmware drivers
 * — implementing with dummy functions the services it does not want to
 * simulate (e.g. ethernet, temperature, SCSI).
 *
 *  - Z3660 firmware: implements the table with its real logic (rtg_services_fw.c).
 *  - Emulator: implements the table against its simulated memory, or dummies.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef RTG_SERVICES_H_
#define RTG_SERVICES_H_

#include <stdint.h>

typedef struct rtg_services {
    /* --- Firmware version (REG_ZZ_FW_VERSION/_BETA/_ALFA) --- */
    uint32_t (*fw_version)(void);
    uint32_t (*fw_beta)(void);
    uint32_t (*fw_alfa)(void);

    /* --- Interrupts (REG_ZZ_INT_STATUS) --- */
    uint32_t (*interrupt_get)(void);
    /* REG_ZZ_CONFIG: zdata&1 = enable ethernet IRQ; bits to clear. */
    void (*interrupt_config)(uint32_t zdata);

    /* --- Ethernet (REG_ZZ_ETH_*) --- */
    uint32_t (*eth_send_result)(void);          /* read REG_ZZ_ETH_TX: result of the last send */
    void     (*eth_send_frame)(uint32_t size);  /* write REG_ZZ_ETH_TX */
    uint32_t (*eth_rx_address)(void);           /* read REG_ZZ_ETH_RX_ADDRESS */
    void     (*eth_receive_frame)(void);        /* write REG_ZZ_ETH_RX */
    void     (*eth_set_mac_hi)(uint32_t v);     /* write REG_ZZ_ETH_MAC_HI */
    void     (*eth_set_mac_lo)(uint32_t v);     /* write REG_ZZ_ETH_MAC_LO */
    uint32_t (*eth_mac_hi)(void);               /* read REG_ZZ_ETH_MAC_HI */
    uint32_t (*eth_mac_lo)(void);               /* read REG_ZZ_ETH_MAC_LO */

    /* --- AHI / audio (REG_ZZ_AUDIO_*) --- */
    uint32_t (*audio_swab)(uint32_t zdata);     /* write REG_ZZ_AUDIO_SWAB: returns buffer_collision */
    void     (*audio_set_scale)(uint32_t v);    /* write REG_ZZ_AUDIO_SCALE */
    void     (*audio_set_param)(uint32_t v);    /* write REG_ZZ_AUDIO_PARAM (select) */
    void     (*audio_set_val)(uint32_t v);      /* write REG_ZZ_AUDIO_VAL */
    uint32_t (*audio_val)(void);                /* read REG_ZZ_AUDIO_VAL */
    uint32_t (*audio_config)(void);             /* read REG_ZZ_AUDIO_CONFIG (1 = AX present) */
    void     (*audio_config_write)(uint32_t v); /* write REG_ZZ_AUDIO_CONFIG */

    /* --- Audio decoder (REG_ZZ_DECODER_*) ---
     * The PORTABLE audio decode (rtg_audio_decoder_*) already lives in the library
     * and is used by the dispatcher directly (no callback). The callbacks here
     * are only for the circular MP3 FIFO managed by the consumer. */
    uint32_t (*decoder_fiforx)(void);           /* read REG_ZZ_DECODER_FIFORX */
    void     (*decoder_fifotx)(uint32_t v);     /* write REG_ZZ_DECODER_FIFOTX */

    /* --- Audio decoder (REG_ZZ_DECODER_* / REG_ZZ_DECODE) ---
     * PLUGGABLE BACKEND. The portable dispatcher does NOT depend on rtg_audio.c
     * (which only compiles on host): the real decoding is provided by the
     * consumer. This callback receives the MA_DECODE_* command and the 4 decoder
     * parameters (input/output offset and size), already resolved by the
     * dispatcher. Firmware and host: rtg_audio_decoder_*. Returns the bytes
     * decoded in RUN (0/negative = end or error), which the dispatcher exposes
     * in REG_ZZ_DECODE. */
    int      (*audio_decode_command)(uint32_t cmd,
                                     uint32_t in_off, uint32_t in_size,
                                     uint32_t out_off, uint32_t out_size);

    /* --- MPEG video decoder (REG_ZZ_MPEG_*) ---
     * PLUGGABLE BACKEND. The portable dispatcher keeps the input FIFO and the
     * streaming state (backpressure), and delegates the real decoding to these
     * callbacks. Host: rtg_video_* (library, host only). Firmware: its ARM
     * handler (z3660_mpeg_process_command / bridge_state_arm). */
    int      (*mpeg_process_command)(uint32_t cmd);      /* INIT/PROCESS/RESET/CLOSE */
    uint32_t (*mpeg_status)(void);                       /* read REG_ZZ_MPEG_STATUS */
    uint32_t (*mpeg_param)(int idx);                     /* read REG_ZZ_MPEG_PARAM0-4 */
    void     (*mpeg_param_write)(int idx, uint32_t v);   /* write REG_ZZ_MPEG_PARAM0-4 */
    uint32_t (*mpeg_fifo_write_index)(void);             /* read REG_ZZ_MPEG_FIFOTX */
    void     (*mpeg_fifo_write_index_set)(uint32_t v);   /* write REG_ZZ_MPEG_FIFOTX */

    /* --- Boot config / preset (config_file) --- */
    uint32_t (*boot_cpu_freq)(void);
    void     (*boot_cpu_freq_write)(uint32_t v);
    uint32_t (*boot_emulation_used)(void);
    uint32_t (*boot_scsiboot)(void);
    void     (*boot_scsiboot_write)(uint32_t v);
    uint32_t (*boot_autoc_ram)(void);
    void     (*boot_autoc_ram_write)(uint32_t v);
    uint32_t (*boot_autoc_rtg)(void);
    void     (*boot_autoc_rtg_write)(uint32_t v);
    uint32_t (*boot_cpu_ram)(void);
    void     (*boot_cpu_ram_write)(uint32_t v);
    uint32_t (*boot_mount_sd_0x76)(void);
    void     (*boot_mount_sd_0x76_write)(uint32_t v);
    uint32_t (*boot_mount_sd_root)(void);
    void     (*boot_mount_sd_root_write)(uint32_t v);
    uint32_t (*boot_monitor_switch)(void);
    void     (*boot_monitor_switch_write)(uint32_t v);
    uint32_t (*boot_enable_test)(void);
    void     (*boot_enable_test_write)(uint32_t v);
    uint32_t (*boot_jit_enable)(void);
    void     (*boot_jit_enable_write)(uint32_t v);
    uint32_t (*boot_bootmode)(void);
    void     (*boot_bootmode_write)(uint32_t v);
    uint32_t (*boot_kickstart_sel)(void);
    void     (*boot_kickstart_sel_write)(uint32_t v);
    uint32_t (*boot_ext_kickstart_sel)(void);
    void     (*boot_ext_kickstart_sel_write)(uint32_t v);
    uint32_t (*boot_scsi_sel)(int idx);
    void     (*boot_scsi_sel_write)(int idx, uint32_t v);
    uint32_t (*boot_adf_sel)(int idx);
    void     (*boot_adf_sel_write)(int idx, uint32_t v);
    uint32_t (*boot_bpton)(void);
    void     (*boot_bpton_write)(uint32_t v);
    uint32_t (*boot_bptoff)(void);
    void     (*boot_bptoff_write)(uint32_t v);
    uint32_t (*boot_preset_sel)(void);
    void     (*boot_preset_sel_write)(uint32_t v);
    /* Apply preset (REG_ZZ_APPLY_*): zdata==0x55AA applies and reboots. */
    void     (*boot_apply_bootmode)(uint32_t zdata);
    void     (*boot_apply_scsi)(uint32_t zdata);
    void     (*boot_apply_adf)(uint32_t zdata);
    void     (*boot_apply_misc)(uint32_t zdata);
    void     (*boot_apply_preset)(uint32_t zdata);
    void     (*boot_apply_all)(uint32_t zdata);
    void     (*boot_delete_preset)(uint32_t zdata);
    /* ZTop timings: the dispatcher stores the values (s_state); this
     * callback is invoked when writing REG_ZZ_APPLY_TIMINGS (magic 0x55AA) so
     * that the firmware reads the getters and applies (cd[] + write_timings + clk). */
    void     (*boot_apply_timings)(uint32_t zdata);
    /* ZTop timings: invoked when the Amiga writes REG_ZZ_TIMING_INDEX so the
     * firmware re-seeds REG_ZZ_TIMING_* with the newly selected cd[index]
     * (the Amiga then reads the values back to fill its widgets). */
    void     (*boot_timing_index_write)(uint32_t index);
    /* ZTop Info (tab Info): the Amiga writes the values; this callback is
     * invoked when writing REG_ZZ_APPLY_INFO (magic 0x55AA) so that the firmware
     * applies screen_res / doubled_cursor / arm_freq (ps7_init + hard_reboot). */
    void     (*boot_apply_info)(uint32_t zdata);

    /* --- HW measurements (temperature/voltage, REG_ZZ_TEMPERATURE, VOLTAGE_*, LTC_*) --- */
    uint32_t (*hwinfo_core_temp)(void);
    uint32_t (*hwinfo_aux_volt)(void);
    uint32_t (*hwinfo_core_volt)(void);
    uint32_t (*hwinfo_ltc_temp)(void);
    uint32_t (*hwinfo_ltc_3v3)(void);
    uint32_t (*hwinfo_ltc_5v)(void);
    uint32_t (*hwinfo_ltc_060_temp)(void);
    uint32_t (*hwinfo_ltc_vcc)(void);

    /* --- USB (REG_ZZ_USB_STATUS, _USB_PROXY_CMD) --- */
    uint32_t (*usb_status)(void);
    void     (*usb_proxy_cmd)(uint32_t v);

    /* --- Debug (REG_ZZ_DEBUG) --- */
    void     (*debug_message)(uint32_t v);

    /* --- Step mode (firmware console 'S'/'STEP') ---
     * Called by the dispatcher on every RTG register write when the runtime
     * debug flag (DRTG) is on. The consumer blocks the CPU until a key arrives
     * on its console; returning 0 cancels step mode. NULL/absent = never step.
     * Kept as a callback so the portable core never touches the UART. */
    int      (*debug_step)(void);

    /* --- Palette (REG_ZZ_OP / REG_ZZ_OP_DATA) ---
     * Writes a palette color to the video formatter. In firmware it uses
     * video_formatter_write; in emulator, its palette simulator. */
    void     (*palette_set)(uint32_t zdata, uint16_t op_palette);

    /* --- Video source (REG_ZZ_OP_CAPTUREMODE) ---
     * The p96/Z3660 driver writes this register when switching the source
     * (gfx.c SetSwitch): enabled==0 (NATIVE window) -> 1; RTG -> 0. In fs-uae
     * it is the ONLY signal that the native AGA video must be shown: the host does
     * zz_set_monswitch(!zdata) (1 -> OFF, show native; 0 -> ON, RTG). Without
     * this the RTG stays active and the native window is not seen (only gfxboard_refresh
     * and never "monitor switch OFF"). The name is inherited from the zz9000, but its
     * semantics in this firmware/driver is the RTG<->AGA switching. */
    void     (*capture_mode)(uint32_t zdata);

    /* --- Video mode (REG_ZZ_MODE, ZZ_CUSTOM_VIDMODE*) --- */
    void     (*video_mode_set)(int mode, int colormode, int scalemode);
    void     (*custom_vmode_set)(uint32_t param, uint32_t data);

    /* --- FPGA sprites (REG_ZZ_SPRITE_*) ---
     * The switch logic (combining rect_*, blitter_*, video_state) is handled by
     * the dispatcher (which keeps rtg_state_t and vs); these callbacks only touch
     * the sprite hardware. sprite_update receives the bitmap data. */
    void     (*sprite_show)(int show);        /* hw_sprite_show */
    void     (*sprite_update)(uint8_t *bmp_data, int double_sprite, int hires_sprite); /* update_hw_sprite + pos */
    void     (*sprite_update_pos)(void);       /* update_hw_sprite_pos */
    void     (*sprite_clear)(void);            /* clear_hw_sprite */

    /* --- Card feature (REG_ZZ_SET_FEATURE) ---
     * feature = index (REG_ZZ_USER1), value = zdata. */
    void     (*feature_set)(uint32_t feature, uint32_t value);

    /* --- Text selector (REG_ZZ_KS_SEL_TXT / EXT_KS_SEL_TXT / SCSI_SEL_TXT /
     * ADF_SEL_TXT / PRESET_SEL_TXT): writes the selected item string into the
     * SEL_* area of RTG memory. kind indicates the selector register (0..4). */
    void     (*sel_txt)(uint32_t kind, uint32_t zdata);

    /* --- Overlay (REG_ZZ_OVERLAY_*) --- */
    void     (*overlay_enable)(void);           /* refresh overlay when configured */

    /* --- Various video state registers (REG_ZZ_PAN, _ORIG_RES) ---
     * These touch video_state->framebuffer_pan_*. They are kept in the dispatcher
     * (local state) unless the consumer wants to intervene. Optional callback. */
    void     (*pan_updated)(void);
    /* REG_ZZ_ORIG_RES: notifies the consumer with the original resolution
     * (bits 31..16 = width, 15..0 = height) so it can size the drawing.
     * Optional callback. */
    void     (*orig_res_updated)(uint32_t orig_res);

} rtg_services_t;

/* The library gets the global table. The consumer registers it once in the
 * init with rtg_services_set(). If not registered, the dispatcher assumes
 * dummies (service registers return 0 / no-op). */
void rtg_services_set(const rtg_services_t *services);
const rtg_services_t *rtg_services_get(void);

/* Returns a pointer to an "all dummy" table (no-op / 0). Useful for a
 * consumer to start with dummies and only override what it cares about. */
const rtg_services_t *rtg_services_dummy(void);

#endif /* RTG_SERVICES_H_ */
