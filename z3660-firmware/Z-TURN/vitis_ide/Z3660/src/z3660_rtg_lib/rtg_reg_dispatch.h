/*
 * rtg_reg_dispatch.h - RTG card register dispatcher (library)
 *
 * SWITCH REGISTER INVENTORY (Phase 0, validated 2026-08-13).
 *
 * The switch of write_rtg_register()/read_rtg_register() of the firmware
 * (Z3660/src/rtg/rtg.c) is consolidated into a portable dispatcher in the library.
 * This header documents the classification of the 148 unique registers of the switch
 * into 4 categories:
 *
 *   P (Portable):    the handler already lives in the library (handle_*, gfx, decoders).
 *   S (HW service):  needs external hardware -> rtg_services_t callback.
 *   M (Simple memory): only stores a value -> stored in the HAL.
 *   C (Commented):   case inside a block comment, inactive -> ignored.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef RTG_REG_DISPATCH_H_
#define RTG_REG_DISPATCH_H_

#include <stdint.h>

/* --- Dispatcher API (portable) --- */

/* Writes a card register (replicates the firmware write_rtg_register). */
void rtg_reg_write(uint32_t addr, uint32_t val);

/* Reads a card register (replicates the firmware read_rtg_register). */
uint32_t rtg_reg_read(uint32_t addr);

/* Returns the last REG_ZZ_ORIG_RES received (original framebuffer resolution:
 * bits 31..16 = width, 15..0 = height). The dispatcher keeps it in its local
 * state; the consumer uses it to size the drawing. */
uint32_t rtg_reg_get_orig_res(void);

/* ZTop timings (REG_ZZ_TIMING_*): the dispatcher stores the values written by
 * the Amiga; the firmware reads these in boot_apply_timings to fill cd[] and
 * apply. */
uint32_t rtg_reg_get_timing_index(void);
uint32_t rtg_reg_get_timing_m(void);
uint32_t rtg_reg_get_timing_d(void);
uint32_t rtg_reg_get_timing_phase(int idx);
uint32_t rtg_reg_get_timing_divider(int idx);

/* ZTop Info (tab Info): the dispatcher stores the values written by the
 * Amiga; the firmware reads these in boot_apply_info. */
uint32_t rtg_reg_get_info_bootscreen_res(void);
uint32_t rtg_reg_get_info_doubled_cursor(void);
uint32_t rtg_reg_get_info_arm_freq(void);
/* Pointer (68k) to the preset name sent by the Amiga (0 = not sent). */
uint32_t rtg_reg_get_preset_name_ptr(void);

/* Initializes the dispatcher (points data3d, etc.). */
void rtg_reg_dispatch_init(void);

/* Pump of asynchronous operations (MPEG/audio/future SCSI). No-op for now. */
void rtg_reg_poll(void);

/* Pointer to the RTG memory (offset relative to the base). */
void *rtg_reg_mem_ptr(uintptr_t offset);

/* Translates a 32-bit Amiga pointer to a host pointer (RTG or CPURAM). */
void *rtg_reg_amiga_ptr(uint32_t amiga_addr);

/* Inverse translation: host pointer -> 32-bit Amiga address. */
uint32_t rtg_reg_amiga_ptr_inv(const void *ptr);

/* ---------------------------------------------------------------------------
 * REGISTER CLASSIFICATION (Phase 0 documentation)
 * ---------------------------------------------------------------------------
 *
 * P (24): go to the dispatcher switch and delegate to library handlers.
 *   Soft3D:        REG_ZZ_SOFT3D_OP                      -> handle_soft3d_op()
 *   Blitter:       REG_ZZ_BLITTER_DMA_OP                 -> handle_blitter_dma_op()
 *                  REG_ZZ_FILLRECT  -> fill_rect*()
 *                  REG_ZZ_COPYRECT  -> copy_rect*()
 *                  REG_ZZ_FILLTEMPLATE -> pattern_fill_rect/template_fill_rect
 *                  REG_ZZ_P2C       -> p2c_rect()
 *                  REG_ZZ_P2D       -> p2d_rect()
 *                  REG_ZZ_DRAWLINE
 *                  REG_ZZ_INVERTRECT
 *                  REG_ZZ_OP        -> set_palette()
 *   Acc:           REG_ZZ_ACC_OP                         -> handle_acc_op()
 *   Audio decoder: REG_ZZ_DECODER_PARAM / _VAL / _FIFORX / _FIFOTX
 *                  REG_ZZ_DECODE                          -> rtg_audio_decoder_*
 *   Video MPEG:    REG_ZZ_MPEG_CMD_OP / _PARAM0-4 / _FIFOTX / _STATUS
 *                  -> PLUGGABLE MPEG backend (fw: ARM handler; host: rtg_video_*)
 *
 * S (85): go behind rtg_services_t callbacks.
 *   Boot config: REG_ZZ_BOOTMODE, APPLY_BOOTMODE/_SCSI/_ADF/_MISC/_PRESET/_ALL,
 *     KS_SEL, EXT_KS_SEL, KS_SEL_TXT, EXT_KS_SEL_TXT, SCSI_SEL_0-6(+_TXT),
 *     ADF_SEL_0-7(+_TXT), BPTON, BPTOFF, PRESET_SEL(+_TXT), DELETE_PRESET,
 *     JIT_ENABLE, EMULATION_USED, SCSIBOOT_EN, AUTOC_RAM_EN, AUTOC_RTG_EN,
 *     CPU_RAM_EN, MOUNT_SD_ROOT, MONITOR_SWITCH, TEST_ENABLE, CPU_FREQ
 *   Ethernet: REG_ZZ_ETH_TX, _RX, _RX_ADDRESS, _MAC_HI, _MAC_LO
 *   AHI/audio: REG_ZZ_AUDIO_SWAB, _SCALE, _PARAM, _VAL, _CONFIG
 *   Interrupts: REG_ZZ_INT_STATUS, _CONFIG
 *   HW measurements: REG_ZZ_TEMPERATURE, VOLTAGE_AUX, VOLTAGE_INT, LTC_TEMP, LTC_V1,
 *     LTC_V2, LTC_060_TEMP, LTC_VCC
 *   USB: REG_ZZ_USB_STATUS, _USB_PROXY_CMD
 *   Video/overlay/sprites: REG_ZZ_MODE, ZZ_CUSTOM_VIDMODE(_DATA), SET_FEATURE,
 *     SET_SPLIT_POS, PAN, SPRITE_X/_Y/_BITMAP/_COLORS, OVERLAY_XSTART/_YSTART/
 *     _WIDTH/_HEIGHT
 *   Others: REG_ZZ_FW_VERSION, _FW_BETA, _FW_ALFA, _DEBUG, _OP_NOP, _OP_CAPTUREMODE
 *
 * M (19): stored in the HAL (rtg_hal_write_reg/read_reg).
 *   REG_ZZ_BLIT_SRC, _BLIT_DST, _COLORMODE, X1, Y1, X2, Y2, X3, Y3, _SRC_PITCH,
 *   _ROW_PITCH, _USER1, _USER2, _USER3, _USER4, _RGB, _RGB2, _ORIG_RES, _OP_DATA
 *
 * C (20): commented out in rtg.c, ignored.
 *   REG_ZZ_ARM_RUN_HI, _ARM_RUN_LO, _ARM_ARGC, _ARM_ARGV0-7, _ARM_EV_CODE,
 *   _MPEG_COUNT, _MPEG_INFO, _MPEG_FIFORX, _MPEG_FIFO_SIZE, _MPEG_FIFO_ADDR,
 *   _SCRATCH_COPY, _UNUSED_REG8C, _UNUSED_REG8E
 * ---------------------------------------------------------------------------
 */

#endif /* RTG_REG_DISPATCH_H_ */
