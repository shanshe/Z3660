/*
 * rtg_reg_dispatch.c - Portable register dispatcher for the RTG card
 *
 * Replicates the switch of write_rtg_register()/read_rtg_register() of the firmware
 * (Z3660/src/rtg/rtg.c), so that the SAME application code (which writes
 * REG_ZZ_* registers) runs on real Amiga and in emulator without changes.
 *
 * The dispatcher lives in the library and does NOT depend on the firmware. It classifies the
 * registers into 4 groups (see rtg_reg_dispatch.h):
 *
 *   P (Portable):    delegate to library handlers (handle_soft3d_op,
 *                    handle_blitter_dma_op, handle_acc_op).
 *   M (Simple memory): stored/read in the HAL (rtg_hal_write_reg/read_reg).
 *   S (HW service):  delegate to rtg_services_t (callbacks the
 *                    consumer implements: firmware or emulator; or dummies if unused).
 *   C (Commented):   ignored.
 *
 * Audio (REG_ZZ_DECODER_* / REG_ZZ_DECODE) and MPEG video (REG_ZZ_MPEG_*) are
 * PLUGGABLE BACKENDS via rtg_services_t: the portable dispatcher does NOT depend on
 * rtg_audio.c/rtg_video.c (which only compile on host). The consumer registers
 * the callbacks (host -> rtg_audio_* / rtg_video_*; firmware -> its ARM handlers).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "rtg_reg_dispatch.h"
#include "rtg_hal.h"
#include "rtg_services.h"
#include "rtg_memmap.h"
#include "rtg_log.h"          /* debug_printf + rtg_debug (runtime DRTG flag) */
#include "video_library.h"   /* ZZ_VIDEO_STATE, zzregs.h (REG_ZZ_*) */
#include "gfx.h"             /* handle_soft3d_op/handle_blitter_dma_op/handle_acc_op */
#include "wazp3d/w3d_portable.h"   /* handle_w3d_op, struct W3DData, w3ddata */

/* OP_PALETTE/OP_PALETTE_HI: palette opcodes of the video formatter (video.h of the
 * firmware defines them; here they are replicated to avoid depending on the firmware). */
#define OP_PALETTE     3
#define OP_PALETTE_HI  19

/* `data3d` is defined by soft3d56.c (libz3660_rtg.a). The dispatcher points it to the
 * RTG memory (RTG_OFF_SOFT3D_DATA3D) in rtg_reg_dispatch_init(). */
extern volatile struct Soft3DData *data3d;

/* `w3ddata` is defined by warp3d.c (libz3660_rtg.a). The dispatcher points it to the
 * RTG memory (RTG_OFF_W3D_DATA) in rtg_reg_dispatch_init(). */
extern volatile struct W3DData *w3ddata;

/* `cur_mem_offset` is used by dma_acc.c (handle_acc_op). In the firmware it is
 * defined by rtg.c; here it is declared extern (provided by the consumer or HAL). */
extern unsigned int cur_mem_offset;

/* Global video state. Defined by the consumer (firmware: main.c;
 * host: rtg_hal_host.c or the program). */
extern ZZ_VIDEO_STATE vs;

/* ---------------------------------------------------------------------------
 * Local state of the dispatcher (M registers, option A: local state, not global)
 * ------------------------------------------------------------------------- */

typedef struct {
    uint32_t blit_src;            /* REG_ZZ_BLIT_SRC */
    uint32_t blit_dst;            /* REG_ZZ_BLIT_DST */
    uint32_t colormode;           /* REG_ZZ_COLORMODE (low 4 bits) */
    uint32_t colormode_hibyte;    /* REG_ZZ_COLORMODE (high byte) */
    uint16_t src_pitch;           /* REG_ZZ_SRC_PITCH */
    uint16_t dst_pitch;           /* REG_ZZ_ROW_PITCH */
    uint16_t x1, y1, x2, y2;      /* REG_ZZ_X1/Y1/X2/Y2 */
    uint16_t x3, y3;              /* REG_ZZ_X3/Y3 */
    uint16_t user1, user2, user3, user4;  /* REG_ZZ_USER1-4 */
    uint32_t rgb;                 /* REG_ZZ_RGB (swap32) */
    uint32_t rgb2;                /* REG_ZZ_RGB2 (swap32) */
    uint32_t orig_res;            /* REG_ZZ_ORIG_RES */
    uint32_t op_data;             /* REG_ZZ_OP_DATA */
    uint16_t sprite_colors[4];    /* REG_ZZ_SPRITE_COLORS */
    uint8_t  card_feature[CARD_FEATURE_NUM]; /* REG_ZZ_SET_FEATURE */
    uint32_t decoder_params[4];   /* REG_ZZ_DECODER_PARAM/VAL (0..3) */
    int      decoder_param;       /* selected decoder parameter */
    int      decoder_bytes_decoded; /* result of the last DECODE (REG_ZZ_DECODE) */
    uint32_t audio_buffer_collision; /* return of REG_ZZ_AUDIO_SWAB (read back) */
    uint16_t overlay_x, overlay_y, overlay_w, overlay_h; /* REG_ZZ_OVERLAY_* */
    /* ZTop timings (REG_ZZ_TIMING_*): the Amiga writes them here; the firmware
     * reads them via rtg_reg_get_timing_* in boot_apply_timings. */
    uint32_t timing_index;      /* REG_ZZ_TIMING_INDEX: cd[] entry */
    uint32_t timing_m;          /* REG_ZZ_TIMING_M: global.multiplier */
    uint32_t timing_d;          /* REG_ZZ_TIMING_D: global.divider */
    uint32_t timing_phases[6];  /* REG_ZZ_TIMING_PHASE_0..5 */
    uint32_t timing_dividers[5];/* REG_ZZ_TIMING_DIV_0..4 */
    /* ZTop Info (REG_ZZ_*_INFO): values of the Info tab the Amiga writes. */
    uint32_t info_bootscreen_res;  /* REG_ZZ_BOOTSCREEN_RES */
    uint32_t info_doubled_cursor;  /* REG_ZZ_DOUBLED_CURSOR */
    uint32_t info_arm_freq;        /* REG_ZZ_ARM_FREQ */
    /* Preset name (REG_ZZ_SET_PRESET_NAME): 68k pointer to the preset name.
     * The SEL_PRESET_TXT window is read-only from the Amiga, so the
     * name travels as a pointer (same as REG_ZZ_DEBUG) and the firmware copies it
     * from the Amiga memory in read_preset_name(). */
    uint32_t preset_name_ptr;
} rtg_state_t;

static rtg_state_t s_state;

/* Helper: gets the active services table. */
static const rtg_services_t *svc(void)
{
    return rtg_services_get();
}

/* Initializes the dispatcher: points data3d to the Soft3DData struct in the RTG
 * memory (RTG_OFF_SOFT3D_DATA3D) and the framebuffer of the video state to the RTG
 * memory (RTG_OFF_FRAMEBUFFER). Idempotent. The RTG memory is provided by the HAL. */
void rtg_reg_dispatch_init(void)
{
    if (!rtg_hal_mem_ptr(0)) {
        fprintf(stderr, "rtg_reg_dispatch: HAL provided no RTG memory\n");
        return;
    }
    data3d = (volatile struct Soft3DData *)rtg_hal_mem_ptr(RTG_OFF_SOFT3D_DATA3D);
    w3ddata = (volatile struct W3DData *)rtg_hal_mem_ptr(RTG_OFF_W3D_DATA);
    vs.framebuffer = (uint32_t *)rtg_hal_mem_ptr(RTG_OFF_FRAMEBUFFER);
}

/* Writes a card register. Replicates the switch of write_rtg_register()
 * of the firmware. Always stores the value in the HAL (so that the read returns
 * what was written), then dispatches according to the classification. */
void rtg_reg_write(uint32_t addr, uint32_t val)
{
    uint32_t address = addr & 0x1FFFFC;
    const rtg_services_t *s = svc();

    /* Store the value in the register memory (so that the read returns
     * what was written). We use rtg_hal_write_value_to_reg (direct write), NOT
     * rtg_hal_write_reg: in the firmware rtg_hal_write_reg delegates to
     * write_rtg_register() (the switch), which would cause infinite recursion when
     * replacing that switch with this dispatcher. rtg_hal_write_value_to_reg
     * writes to the physical register memory without going through the switch. */
    rtg_hal_write_value_to_reg(address, val);

    /* Firmware console step mode ('S'/'STEP'): same place the pre-refactor
     * write_rtg_register() had it — print the access, then block until a key
     * arrives. The consumer's callback returns 0 to cancel step mode. */
    if (rtg_debug) {
        debug_printf("WRITE RTG reg 0x%lX = %lu (0x%lX)\n",
                     (unsigned long)address, (unsigned long)val, (unsigned long)val);
        if (s->debug_step && !s->debug_step())
        {
            /* step cancelled by the consumer; nothing else to do here */
        }
    }

    switch (address) {
#if USE_BETA21_SOFT3D
        /* --- P: Soft3D rendering (soft3d56.c). The value is the opcode. --- */
        case REG_ZZ_SOFT3D_OP:
            handle_soft3d_op((uint16_t)val);
            break;
#endif
        /* --- P: W3D (Warp3D) high-level layer (warp3d.c). The value is the
         * W3D_* opcode. The result is read from REG_ZZ_W3D_STATUS. --- */
        case REG_ZZ_W3D_OP:
            /* The doorbell of the command ring carries its head in the upper half; every other
             * opcode is the value itself. Routing it here keeps the ring out of handle_w3d_op. */
            if ((uint16_t)val == W3D_OP_QUEUERUN)
                /* No head in either place: the register cannot carry a value that does not fit in
                 * its low half, and the guest's argument block belongs to the call it is about to
                 * make - the flush runs after that block has been written, so putting the head
                 * there made the next opcode read a head where its context pointer should be
                 * (w3d_ctx became 0xED800000 and the ARM took a data abort). The ring's own header
                 * is what says how far to run, and it keeps up now that its section is
                 * non-cacheable: a batch of three pointers runs all three. */
                w3d_ring_doorbell(0u);
            else
            {
                static uint32_t _dn;
                const int watch = (val >= 0x27u);

                handle_w3d_op((uint16_t)val);

                if (watch && _dn < 12u)
                {
                    ++_dn;
                    printf("[W3D] op %u handler done\n", (unsigned)val);
                }
            }
            break;

        /* --- P: DMA RTG rendering (dma_rtg.c). --- */
        case REG_ZZ_BLITTER_DMA_OP:
            handle_blitter_dma_op(&vs, (uint16_t)val);
            break;

        /* --- P: Generic acceleration ops (dma_acc.c). --- */
        case REG_ZZ_ACC_OP:
            handle_acc_op((uint16_t)val);
            break;

//#define USE_RTG_LEGACY_REGISTER
#ifdef USE_RTG_LEGACY_REGISTER
        /* --- P: Blitter rects (gfx.c handlers). The parameters come from the
         * M variables (rect_x1..y3, rgb, colormode, offsets, pitch). --- */
        case REG_ZZ_FILLRECT: {
            uint8_t mask = (uint8_t)val;
            uint8_t *fb = (uint8_t *)vs.framebuffer;
            set_fb((uint32_t *)(fb + s_state.blit_dst), s_state.dst_pitch);
            if (mask == 0xFF)
                fill_rect_solid(s_state.x1, s_state.y1, s_state.x2, s_state.y2,
                                s_state.rgb, s_state.colormode);
            else
                fill_rect(s_state.x1, s_state.y1, s_state.x2, s_state.y2,
                          s_state.rgb, s_state.colormode, mask);
            break;
        }

        case REG_ZZ_COPYRECT: {
            uint8_t mask = s_state.colormode_hibyte;
            uint8_t *fb = (uint8_t *)vs.framebuffer;
            set_fb((uint32_t *)(fb + s_state.blit_dst), s_state.dst_pitch);
            switch (val) {
                case 1: /* BlitRect */
                    if (mask == 0xFF || (mask != 0xFF && s_state.colormode != MNTVA_COLOR_8BIT))
                        copy_rect_nomask(s_state.x1, s_state.y1, s_state.x2, s_state.y2,
                                         s_state.x3, s_state.y3, s_state.colormode,
                                         (uint32_t *)(fb + s_state.blit_dst),
                                         s_state.dst_pitch, MINTERM_SRC);
                    else
                        copy_rect(s_state.x1, s_state.y1, s_state.x2, s_state.y2,
                                  s_state.x3, s_state.y3, s_state.colormode,
                                  (uint32_t *)(fb + s_state.blit_dst),
                                  s_state.dst_pitch, mask);
                    break;
                case 2: /* BlitRectNoMaskComplete */
                    copy_rect_nomask(s_state.x1, s_state.y1, s_state.x2, s_state.y2,
                                     s_state.x3, s_state.y3, s_state.colormode,
                                     (uint32_t *)(fb + s_state.blit_src),
                                     s_state.src_pitch, mask);
                    break;
            }
            break;
        }

        case REG_ZZ_FILLTEMPLATE: {
            uint8_t draw_mode = s_state.colormode_hibyte;
            uint8_t *fb = (uint8_t *)vs.framebuffer;
            uint8_t *tmpl = fb + s_state.blit_src;
            set_fb((uint32_t *)(fb + s_state.blit_dst), s_state.dst_pitch);
            uint8_t bpp = 2 * s_state.colormode;
            if (bpp == 0) bpp = 1;
            uint16_t loop_rows = 0;
            uint8_t mask = (uint8_t)val;
            if (val & 0x8000) { /* pattern mode */
                loop_rows = (uint16_t)(val & 0xff);
                mask = s_state.user1;
                s_state.src_pitch = 16;
                pattern_fill_rect(s_state.colormode, s_state.x1, s_state.y1,
                                  s_state.x2, s_state.y2, draw_mode, mask,
                                  s_state.rgb, s_state.rgb2, s_state.x3, s_state.y3,
                                  tmpl, s_state.src_pitch, loop_rows);
            } else {
                template_fill_rect(s_state.colormode, s_state.x1, s_state.y1,
                                   s_state.x2, s_state.y2, draw_mode, mask,
                                   s_state.rgb, s_state.rgb2, s_state.x3, s_state.y3,
                                   tmpl, s_state.src_pitch);
            }
            break;
        }

        case REG_ZZ_P2C: {
            uint8_t draw_mode = s_state.colormode_hibyte;
            uint8_t planes = (uint8_t)((val & 0xFF00) >> 8);
            uint8_t mask = (uint8_t)(val & 0xFF);
            uint8_t layer_mask = s_state.user2;
            uint8_t *fb = (uint8_t *)vs.framebuffer;
            uint8_t *bmp = fb + s_state.blit_src;
            set_fb((uint32_t *)(fb + s_state.blit_dst), s_state.dst_pitch);
            p2c_rect(s_state.x1, 0, s_state.x2, s_state.y2, s_state.x3, s_state.y3,
                     draw_mode, planes, mask, layer_mask, s_state.src_pitch, bmp);
            break;
        }

        case REG_ZZ_P2D: {
            uint8_t draw_mode = s_state.colormode_hibyte;
            uint8_t planes = (uint8_t)((val & 0xFF00) >> 8);
            uint8_t mask = (uint8_t)(val & 0xFF);
            uint8_t layer_mask = s_state.user2;
            uint8_t *fb = (uint8_t *)vs.framebuffer;
            uint8_t *bmp = fb + s_state.blit_src;
            set_fb((uint32_t *)(fb + s_state.blit_dst), s_state.dst_pitch);
            p2d_rect(s_state.x1, 0, s_state.x2, s_state.y2, s_state.x3, s_state.y3,
                     draw_mode, planes, mask, layer_mask, s_state.rgb,
                     s_state.src_pitch, bmp, s_state.colormode);
            break;
        }

        case REG_ZZ_DRAWLINE: {
            uint8_t draw_mode = s_state.colormode_hibyte;
            uint8_t *fb = (uint8_t *)vs.framebuffer;
            set_fb((uint32_t *)(fb + s_state.blit_dst), s_state.dst_pitch);
            draw_line_solid((int16_t)s_state.x1, (int16_t)s_state.y1,
                            (int16_t)s_state.x2, (int16_t)s_state.y2,
                            s_state.user1, s_state.rgb, s_state.colormode);
            (void)draw_mode;
            break;
        }

        case REG_ZZ_INVERTRECT:
            invert_rect(s_state.x1, s_state.y1, s_state.x2, s_state.y2,
                        (uint8_t)val, s_state.colormode);
            break;
#endif
        case REG_ZZ_OP: /* palette */
            if (val == OP_PALETTE)
                s->palette_set(s_state.op_data, OP_PALETTE);
            else if (val == OP_PALETTE_HI)
                s->palette_set(s_state.op_data, OP_PALETTE_HI);
            break;

        /* --- M: simple memory (stored in the local state and in the HAL). --- */
#ifdef USE_RTG_LEGACY_REGISTER
        case REG_ZZ_BLIT_SRC:      s_state.blit_src = val; break;
        case REG_ZZ_BLIT_DST:      s_state.blit_dst = val; break;
        case REG_ZZ_COLORMODE:
            s_state.colormode = val & 0x0f;
            s_state.colormode_hibyte = val >> 8;
            if (s_state.colormode == MNTVA_COLOR_15BIT)
                s_state.colormode = MNTVA_COLOR_16BIT565;
            break;
        case REG_ZZ_SRC_PITCH:     s_state.src_pitch = (uint16_t)val; break;
        case REG_ZZ_ROW_PITCH:     s_state.dst_pitch = (uint16_t)val; break;
        case REG_ZZ_X1:            s_state.x1 = (uint16_t)val; break;
        case REG_ZZ_Y1:            s_state.y1 = (uint16_t)val; break;
        case REG_ZZ_X2:            s_state.x2 = (uint16_t)val; break;
        case REG_ZZ_Y2:            s_state.y2 = (uint16_t)val; break;
        case REG_ZZ_X3:            s_state.x3 = (uint16_t)val; break;
        case REG_ZZ_Y3:            s_state.y3 = (uint16_t)val; break;
        case REG_ZZ_USER1:         s_state.user1 = (uint16_t)val; break;
        case REG_ZZ_USER2:         s_state.user2 = (uint16_t)val; break;
        case REG_ZZ_USER3:         s_state.user3 = (uint16_t)val; break;
        case REG_ZZ_USER4:         s_state.user4 = (uint16_t)val; break;
        case REG_ZZ_RGB:           s_state.rgb = swap32(val); break;
        case REG_ZZ_RGB2:          s_state.rgb2 = swap32(val); break;
#endif
        case REG_ZZ_ORIG_RES:
            s_state.orig_res = val;
            /* Notifies the consumer of the original framebuffer resolution
             * (bits 31..16 = width, 15..0 = height) so it can size the drawing. */
            if (s->orig_res_updated) s->orig_res_updated(val);
            break;
        case REG_ZZ_OP_DATA:       s_state.op_data = val; break;
        /* --- S: hardware services (rtg_services_t callbacks). --- */
        case REG_ZZ_MODE:
            if (s->video_mode_set) {
                int mode = (int)(val & 0xff);
                int colormode = (int)((val & 0xf00) >> 8);
                int scalemode = (int)((val & 0xf000) >> 12);
                s->video_mode_set(mode, colormode, scalemode);
            }
            break;

        case REG_ZZ_INT_STATUS:
            if (s->interrupt_config) s->interrupt_config(val);
            break;
        case REG_ZZ_CONFIG:
            /* Ack/config of interrupts (INT6 eth/audio/usb). The Amiga driver
             * (z3660ax-ahi.c / axmp3.c) acks the audio IRQ by writing
             * REG_ZZ_CONFIG = 8|32. If not processed, AMIGA_INTERRUPT_AUDIO is never
             * cleared and the Amiga ISR re-enters endlessly (total hang without guru,
             * while the ARM stays alive). The original handled it here. */
            if (s->interrupt_config) s->interrupt_config(val);
            break;

        case REG_ZZ_ETH_TX:        if (s->eth_send_frame) s->eth_send_frame(val); break;
        case REG_ZZ_ETH_RX:        if (s->eth_receive_frame) s->eth_receive_frame(); break;
        case REG_ZZ_ETH_MAC_HI:    if (s->eth_set_mac_hi) s->eth_set_mac_hi(val); break;
        case REG_ZZ_ETH_MAC_LO:    if (s->eth_set_mac_lo) s->eth_set_mac_lo(val); break;

        case REG_ZZ_AUDIO_SWAB:
            /* The original stored the return (audio_buffer_collision) and
             * returned it on the read of REG_ZZ_AUDIO_SWAB. */
            if (s->audio_swab) s_state.audio_buffer_collision = s->audio_swab(val);
            break;
        case REG_ZZ_AUDIO_SCALE:   if (s->audio_set_scale) s->audio_set_scale(val); break;
        case REG_ZZ_AUDIO_PARAM:   if (s->audio_set_param) s->audio_set_param(val); break;
        case REG_ZZ_AUDIO_VAL:     if (s->audio_set_val) s->audio_set_val(val); break;
        case REG_ZZ_AUDIO_CONFIG:  if (s->audio_config_write) s->audio_config_write(val); break;

        case REG_ZZ_DECODER_PARAM:
            s_state.decoder_param = (val < 4) ? (int)val : -1;
            break;
        case REG_ZZ_DECODER_VAL:
            if (s_state.decoder_param >= 0)
                s_state.decoder_params[s_state.decoder_param] = val;
            break;
        case REG_ZZ_DECODER_FIFOTX:
            /* The FIFO of the audio decoder is managed by the backend. */
            if (s->decoder_fifotx) s->decoder_fifotx(val);
            break;

        case REG_ZZ_DECODE: {
            /* Params: 0=input offset, 1=input size, 2=output offset,
             * 3=output size (relative to the RTG base). Replicates the semantics of
             * rtg.c MA_DECODE_* by delegating to the audio backend. */
            uint32_t in_off  = s_state.decoder_params[0];
            uint32_t in_sz   = s_state.decoder_params[1];
            uint32_t out_off = s_state.decoder_params[2];
            uint32_t out_sz  = s_state.decoder_params[3];
            if (s->audio_decode_command)
                s_state.decoder_bytes_decoded =
                    s->audio_decode_command(val, in_off, in_sz, out_off, out_sz);
            break;
        }

        case REG_ZZ_CPU_FREQ:      if (s->boot_cpu_freq_write) s->boot_cpu_freq_write(val); break;
        case REG_ZZ_JIT_ENABLE:    if (s->boot_jit_enable_write) s->boot_jit_enable_write(val); break;
        case REG_ZZ_BOOTMODE:      if (s->boot_bootmode_write) s->boot_bootmode_write(val); break;
        case REG_ZZ_SCSIBOOT_EN:   if (s->boot_scsiboot_write) s->boot_scsiboot_write(val); break;
        case REG_ZZ_AUTOC_RAM_EN:  if (s->boot_autoc_ram_write) s->boot_autoc_ram_write(val); break;
        case REG_ZZ_AUTOC_RTG_EN:  if (s->boot_autoc_rtg_write) s->boot_autoc_rtg_write(val); break;
        case REG_ZZ_CPU_RAM_EN:    if (s->boot_cpu_ram_write) s->boot_cpu_ram_write(val); break;
        case REG_ZZ_MOUNT_SD_ROOT: if (s->boot_mount_sd_root_write) s->boot_mount_sd_root_write(val); break;
        case REG_ZZ_MOUNT_SD_0x76:
            if (s->boot_mount_sd_0x76_write) s->boot_mount_sd_0x76_write(val);
            break;
        case REG_ZZ_KS_SEL_TXT:      if (s->sel_txt) s->sel_txt(0, val); break;
        case REG_ZZ_EXT_KS_SEL_TXT:  if (s->sel_txt) s->sel_txt(1, val); break;
        case REG_ZZ_SCSI_SEL_TXT:    if (s->sel_txt) s->sel_txt(2, val); break;
        case REG_ZZ_ADF_SEL_TXT:     if (s->sel_txt) s->sel_txt(3, val); break;
        case REG_ZZ_PRESET_SEL_TXT:  if (s->sel_txt) s->sel_txt(4, val); break;
        case REG_ZZ_SCSI_SEL_0:
        case REG_ZZ_SCSI_SEL_1:
        case REG_ZZ_SCSI_SEL_2:
        case REG_ZZ_SCSI_SEL_3:
        case REG_ZZ_SCSI_SEL_4:
        case REG_ZZ_SCSI_SEL_5:
        case REG_ZZ_SCSI_SEL_6:
            if (s->boot_scsi_sel_write)
                s->boot_scsi_sel_write((int)((address - REG_ZZ_SCSI_SEL_0) >> 2), val);
            break;
        case REG_ZZ_ADF_SEL_0:
        case REG_ZZ_ADF_SEL_1:
        case REG_ZZ_ADF_SEL_2:
        case REG_ZZ_ADF_SEL_3:
        case REG_ZZ_ADF_SEL_4:
        case REG_ZZ_ADF_SEL_5:
        case REG_ZZ_ADF_SEL_6:
        case REG_ZZ_ADF_SEL_7:
            if (s->boot_adf_sel_write)
                s->boot_adf_sel_write((int)((address - REG_ZZ_ADF_SEL_0) >> 2), val);
            break;
        case REG_ZZ_SET_FEATURE: {
        struct GFXData *data = (struct GFXData*)rtg_hal_mem_ptr(RTG_OFF_SCRATCH);
            if (s->feature_set) s->feature_set(__builtin_bswap16(data->user[0]), val);
            break;
        }
#ifdef USE_RTG_LEGACY_REGISTER
        case REG_ZZ_SPRITE_X:
        case REG_ZZ_SPRITE_Y:
            /* The sprite_X/Y logic uses rect_x1/rect_y1 (REG_ZZ_X1/Y1) and the
             * video_state. The dispatcher keeps the state and delegates the pos to HW. */
            vs.sprite_x_base = (int16_t)s_state.x1;
            vs.sprite_y_base = (int16_t)s_state.y1;
            if (s->sprite_update_pos) s->sprite_update_pos();
            break;
        case REG_ZZ_SPRITE_COLORS:
            vs.sprite_colors[(int)(val & 0xff)] = (s_state.user1 << 16) | s_state.user2;
            break;
#endif
        case REG_ZZ_SPRITE_BITMAP: {
            if (val == 1) { if (s->sprite_show) s->sprite_show(1); break; }
            else if (val == 2) { if (s->sprite_show) s->sprite_show(0); break; }
            uint8_t *fb = (uint8_t *)vs.framebuffer;
            uint8_t *bmp = fb + s_state.blit_src;
            vs.sprite_x_offset = s_state.x1;
            vs.sprite_y_offset = s_state.y1;
            vs.sprite_width  = s_state.x2;
            vs.sprite_height = s_state.y2;
            int double_sprite = s_state.x3;
            int hires_sprite = s_state.y3;
            if (s->sprite_clear) s->sprite_clear();
            if (s->sprite_update) s->sprite_update(bmp, double_sprite, hires_sprite);
            if (s->sprite_update_pos) s->sprite_update_pos();
            break;
        }
        case REG_ZZ_OP_NOP:
            /* No-op: debug/config register. */
            break;
        case REG_ZZ_OP_CAPTUREMODE:
            /* Video source: the driver writes 1 (native) / 0 (RTG); the host
             * responds with zz_set_monswitch(!zdata) to show the native AGA. */
            if (s->capture_mode) s->capture_mode(val);
            break;

        case REG_ZZ_MONITOR_SWITCH: if (s->boot_monitor_switch_write) s->boot_monitor_switch_write(val); break;
        case REG_ZZ_TEST_ENABLE:   if (s->boot_enable_test_write) s->boot_enable_test_write(val); break;
        case REG_ZZ_KS_SEL:        if (s->boot_kickstart_sel_write) s->boot_kickstart_sel_write(val); break;
        case REG_ZZ_EXT_KS_SEL:    if (s->boot_ext_kickstart_sel_write) s->boot_ext_kickstart_sel_write(val); break;
        case REG_ZZ_BPTON:         if (s->boot_bpton_write) s->boot_bpton_write(val); break;
        case REG_ZZ_BPTOFF:        if (s->boot_bptoff_write) s->boot_bptoff_write(val); break;
        case REG_ZZ_PRESET_SEL:    if (s->boot_preset_sel_write) s->boot_preset_sel_write(val); break;
        case REG_ZZ_APPLY_BOOTMODE: if (s->boot_apply_bootmode) s->boot_apply_bootmode(val); break;
        case REG_ZZ_APPLY_SCSI:    if (s->boot_apply_scsi) s->boot_apply_scsi(val); break;
        case REG_ZZ_APPLY_ADF:     if (s->boot_apply_adf) s->boot_apply_adf(val); break;
        case REG_ZZ_APPLY_MISC:    if (s->boot_apply_misc) s->boot_apply_misc(val); break;
        case REG_ZZ_APPLY_PRESET:  if (s->boot_apply_preset) s->boot_apply_preset(val); break;
        case REG_ZZ_APPLY_ALL:     if (s->boot_apply_all) s->boot_apply_all(val); break;
        case REG_ZZ_DELETE_PRESET: if (s->boot_delete_preset) s->boot_delete_preset(val); break;

        /* --- ZTop timings: the Amiga writes values; the firmware applies --- */
        case REG_ZZ_TIMING_INDEX:  s_state.timing_index = val;
                                   if (s->boot_timing_index_write) s->boot_timing_index_write(val);
                                   break;
        /* Preset name (Amiga -> ARM): we only store the pointer. */
        case REG_ZZ_SET_PRESET_NAME: s_state.preset_name_ptr = val; break;
        case REG_ZZ_TIMING_M:      s_state.timing_m = val; break;
        case REG_ZZ_TIMING_D:      s_state.timing_d = val; break;
        case REG_ZZ_TIMING_PHASE_0: s_state.timing_phases[0] = val; break;
        case REG_ZZ_TIMING_PHASE_1: s_state.timing_phases[1] = val; break;
        case REG_ZZ_TIMING_PHASE_2: s_state.timing_phases[2] = val; break;
        case REG_ZZ_TIMING_PHASE_3: s_state.timing_phases[3] = val; break;
        case REG_ZZ_TIMING_PHASE_4: s_state.timing_phases[4] = val; break;
        case REG_ZZ_TIMING_PHASE_5: s_state.timing_phases[5] = val; break;
        case REG_ZZ_TIMING_DIV_0:  s_state.timing_dividers[0] = val; break;
        case REG_ZZ_TIMING_DIV_1:  s_state.timing_dividers[1] = val; break;
        case REG_ZZ_TIMING_DIV_2:  s_state.timing_dividers[2] = val; break;
        case REG_ZZ_TIMING_DIV_3:  s_state.timing_dividers[3] = val; break;
        case REG_ZZ_TIMING_DIV_4:  s_state.timing_dividers[4] = val; break;
        case REG_ZZ_APPLY_TIMINGS: if (s->boot_apply_timings) s->boot_apply_timings(val); break;
        /* --- ZTop info (Info tab): the Amiga writes values; the firmware applies --- */
        case REG_ZZ_BOOTSCREEN_RES:  s_state.info_bootscreen_res = val; break;
        case REG_ZZ_DOUBLED_CURSOR:  s_state.info_doubled_cursor = val; break;
        case REG_ZZ_ARM_FREQ:        s_state.info_arm_freq = val; break;
        case REG_ZZ_APPLY_INFO: if (s->boot_apply_info) s->boot_apply_info(val); break;

        case REG_ZZ_USB_STATUS:    /* read-only in practice */ break;
        case REG_ZZ_USB_PROXY_CMD: if (s->usb_proxy_cmd) s->usb_proxy_cmd(val); break;
        case REG_ZZ_DEBUG:         if (s->debug_message) s->debug_message(val); break;

        case ZZ_CUSTOM_VIDMODE:
            s_state.orig_res = val; /* param select for ZZ_CUSTOM_VIDMODE_DATA */
            break;
        case ZZ_CUSTOM_VIDMODE_DATA:
            if (s->custom_vmode_set) s->custom_vmode_set(s_state.orig_res, val);
            break;

#ifdef USE_RTG_LEGACY_REGISTER
        case REG_ZZ_SET_SPLIT_POS:
            if (s->split_pos_updated) s->split_pos_updated(val);
            break;

        case REG_ZZ_PAN:
            /* Framebuffer panning. Touches vs (library local state)
             * and notifies the consumer. */
            vs.framebuffer_pan_offset = val;
            if (s->pan_updated) s->pan_updated();
            break;
#endif
        case REG_ZZ_OVERLAY_XSTART: s_state.overlay_x = (uint16_t)val; break;
        case REG_ZZ_OVERLAY_YSTART: s_state.overlay_y = (uint16_t)val; break;
        case REG_ZZ_OVERLAY_WIDTH:  s_state.overlay_w = (uint16_t)val; break;
        case REG_ZZ_OVERLAY_HEIGHT: s_state.overlay_h = (uint16_t)val; if (s->overlay_enable) s->overlay_enable(); break;

        case REG_ZZ_OVERLAY_ENABLE:
            if (s->overlay_enable) s->overlay_enable();
            break;

        /* --- MPEG (PLUGGABLE BACKEND via callbacks). --- */
        case REG_ZZ_MPEG_PARAM0:
        case REG_ZZ_MPEG_PARAM1:
        case REG_ZZ_MPEG_PARAM2:
        case REG_ZZ_MPEG_PARAM3:
        case REG_ZZ_MPEG_PARAM4:
            if (s->mpeg_param_write)
                s->mpeg_param_write((int)((address - REG_ZZ_MPEG_PARAM0) / 4), val);
            break;
        case REG_ZZ_MPEG_FIFOTX:
            if (s->mpeg_fifo_write_index_set) s->mpeg_fifo_write_index_set(val);
            break;
        case REG_ZZ_MPEG_CMD_OP:
            /* Replicates the original: mpeg_param_registers[4] = z3660_mpeg_process_command(zdata).
             * The Amiga writes the command and then reads MPEG_PARAM4 expecting the result
             * (bytes/frames processed). If the return is discarded, MPEG_PARAM4 is never
             * updated and the Amiga hangs waiting. */
            if (s->mpeg_process_command) {
                int ret = s->mpeg_process_command(val);
                if (s->mpeg_param_write) s->mpeg_param_write(4, (uint32_t)ret);
            }
            break;

        default:
            /* Generic register: already stored in the HAL. */
            break;
    }
}

/* Reads a card register. Replicates read_rtg_register(): for the
 * priority registers without special read logic it returns what is
 * stored in the HAL; the service registers delegate to callbacks. */
uint32_t rtg_reg_read(uint32_t addr)
{
    uint32_t address = addr & 0x1FFFFC;
    const rtg_services_t *s = svc();

    switch (address) {
#if USE_BETA21_SOFT3D
        case REG_ZZ_SOFT3D_OP:
            /* The handler (soft3d56.c) stores the result of SOFT3D_Start/SetBitmap/
             * DrawPrimitive as swap32(ptr) in the HAL. The original read (cfca485)
             * did data=swap32(*(RTG_BASE+REG_ZZ_SOFT3D_OP)); the swap must be undone
             * to return the correct pointer to the Amiga. */
            return swap32(rtg_hal_read_value_from_reg(REG_ZZ_SOFT3D_OP));
#endif
        case REG_ZZ_W3D_STATUS:
            /* The handler (warp3d.c) stores the result of the last W3D_* opcode
             * as swap32(val) in the HAL. Same as SOFT3D_OP, the swap must be
             * undone to return the correct value to the Amiga. */
            return swap32(rtg_hal_read_value_from_reg(REG_ZZ_W3D_STATUS));
        case REG_ZZ_INT_STATUS:
            if (s->interrupt_get) return s->interrupt_get();
            return 0;
        /* REG_ZZ_DECODE returns the bytes decoded in the last RUN
         * (0 = end of stream), same as axmp3.c / rtg.c. */
        case REG_ZZ_DECODE:
            return (uint32_t)s_state.decoder_bytes_decoded;
        case REG_ZZ_FW_VERSION:   if (s->fw_version) return s->fw_version(); return 0;
        case REG_ZZ_FW_BETA:      if (s->fw_beta) return s->fw_beta(); return 0;
        case REG_ZZ_FW_ALFA:      if (s->fw_alfa) return s->fw_alfa(); return 0;
        case REG_ZZ_ETH_TX:       if (s->eth_send_result) return s->eth_send_result(); return 0;
        case REG_ZZ_ETH_RX_ADDRESS: if (s->eth_rx_address) return s->eth_rx_address(); return 0;
        case REG_ZZ_ETH_MAC_HI:   if (s->eth_mac_hi) return s->eth_mac_hi(); return 0;
        case REG_ZZ_ETH_MAC_LO:   if (s->eth_mac_lo) return s->eth_mac_lo(); return 0;
        case REG_ZZ_AUDIO_SWAB:   return s_state.audio_buffer_collision;
        case REG_ZZ_AUDIO_VAL:    if (s->audio_val) return s->audio_val(); return 0;
        case REG_ZZ_AUDIO_CONFIG: if (s->audio_config) return s->audio_config(); return 0;
        case REG_ZZ_DECODER_FIFORX: if (s->decoder_fiforx) return s->decoder_fiforx(); return 0;
        case REG_ZZ_CPU_FREQ:     if (s->boot_cpu_freq) return s->boot_cpu_freq(); return 0;
        case REG_ZZ_EMULATION_USED: if (s->boot_emulation_used) return s->boot_emulation_used(); return 0;
        case REG_ZZ_SCSIBOOT_EN:  if (s->boot_scsiboot) return s->boot_scsiboot(); return 0;
        case REG_ZZ_AUTOC_RAM_EN: if (s->boot_autoc_ram) return s->boot_autoc_ram(); return 0;
        case REG_ZZ_AUTOC_RTG_EN: if (s->boot_autoc_rtg) return s->boot_autoc_rtg(); return 0;
        case REG_ZZ_CPU_RAM_EN:   if (s->boot_cpu_ram) return s->boot_cpu_ram(); return 0;
        case REG_ZZ_MOUNT_SD_ROOT: if (s->boot_mount_sd_root) return s->boot_mount_sd_root(); return 0;
        case REG_ZZ_MONITOR_SWITCH: if (s->boot_monitor_switch) return s->boot_monitor_switch(); return 0;
        case REG_ZZ_TEST_ENABLE:  if (s->boot_enable_test) return s->boot_enable_test(); return 0;
        case REG_ZZ_JIT_ENABLE:   if (s->boot_jit_enable) return s->boot_jit_enable(); return 0;
        case REG_ZZ_BOOTMODE:     if (s->boot_bootmode) return s->boot_bootmode(); return 0;
        case REG_ZZ_KS_SEL:       if (s->boot_kickstart_sel) return s->boot_kickstart_sel(); return 0;
        case REG_ZZ_EXT_KS_SEL:   if (s->boot_ext_kickstart_sel) return s->boot_ext_kickstart_sel(); return 0;
        case REG_ZZ_BPTON:        if (s->boot_bpton) return s->boot_bpton(); return 0;
        case REG_ZZ_BPTOFF:       if (s->boot_bptoff) return s->boot_bptoff(); return 0;
        case REG_ZZ_PRESET_SEL:   if (s->boot_preset_sel) return s->boot_preset_sel(); return 0;
        case REG_ZZ_TEMPERATURE:  if (s->hwinfo_core_temp) return s->hwinfo_core_temp(); return 0;
        case REG_ZZ_VOLTAGE_AUX:  if (s->hwinfo_aux_volt) return s->hwinfo_aux_volt(); return 0;
        case REG_ZZ_VOLTAGE_INT:  if (s->hwinfo_core_volt) return s->hwinfo_core_volt(); return 0;
        case REG_ZZ_LTC_TEMP:     if (s->hwinfo_ltc_temp) return s->hwinfo_ltc_temp(); return 0;
        case REG_ZZ_LTC_V1:       if (s->hwinfo_ltc_3v3) return s->hwinfo_ltc_3v3(); return 0;
        case REG_ZZ_LTC_V2:       if (s->hwinfo_ltc_5v) return s->hwinfo_ltc_5v(); return 0;
        case REG_ZZ_LTC_060_TEMP: if (s->hwinfo_ltc_060_temp) return s->hwinfo_ltc_060_temp(); return 0;
        case REG_ZZ_LTC_VCC:      if (s->hwinfo_ltc_vcc) return s->hwinfo_ltc_vcc(); return 0;
        case REG_ZZ_USB_STATUS:   if (s->usb_status) return s->usb_status(); return 0;
        case REG_ZZ_MPEG_STATUS:  if (s->mpeg_status) return s->mpeg_status(); return 0;
        case REG_ZZ_MPEG_FIFOTX:  if (s->mpeg_fifo_write_index) return s->mpeg_fifo_write_index(); return 0;
        case REG_ZZ_MPEG_PARAM0:
        case REG_ZZ_MPEG_PARAM1:
        case REG_ZZ_MPEG_PARAM2:
        case REG_ZZ_MPEG_PARAM3:
        case REG_ZZ_MPEG_PARAM4:
            if (s->mpeg_param)
                return s->mpeg_param((int)((address - REG_ZZ_MPEG_PARAM0) / 4));
            return 0;

        /* --- SEL_* text registers (0x500-0x7FF). ---
         * The Amiga (ZTop.c) reads each 32-bit word as big-endian and
         * decodes it with data>>24, >>16, >>8, data. The text is written byte by
         * byte (little-endian on the ARM), so swap32 is needed to deliver it
         * to the Amiga in big-endian. beta 21 (rtg.c read_rtg_register) did it
         * BEFORE the switch: data=swap32(*(RTG_BASE+address)); return. Without the
         * swap, ZTop reads hh==0 at the first byte and breaks the read loop
         * (kickstart/SCSI/preset texts empty or corrupt). */
        case REG_ZZ_SEL_KS_TXT ... (REG_ZZ_SEL_KS_TXT + 149):
        case REG_ZZ_SEL_SCSI_TXT ... (REG_ZZ_SEL_SCSI_TXT + 149):
        case REG_ZZ_SEL_PRESET_TXT ... (REG_ZZ_SEL_PRESET_TXT + 149):
        case REG_ZZ_SEL_ADF_TXT ... (REG_ZZ_SEL_ADF_TXT + 149):
            return swap32(rtg_hal_read_value_from_reg(address));

        default:
            /* Read the register memory value without going through the switch
             * (rtg_hal_read_value_from_reg), to avoid recursion: in the
             * firmware rtg_hal_read_reg delegates to read_rtg_register() (the
             * switch), which we replace with this dispatcher. */
            return rtg_hal_read_value_from_reg(address);
    }
}

/* Returns the last REG_ZZ_ORIG_RES received (original framebuffer resolution:
 * bits 31..16 = width, 15..0 = height). */
uint32_t rtg_reg_get_orig_res(void)
{
    return s_state.orig_res;
}

/* --- Timing getters (REG_ZZ_TIMING_*): the Amiga writes, the firmware reads
 * these in boot_apply_timings to fill cd[] and apply. --- */
uint32_t rtg_reg_get_timing_index(void)      { return s_state.timing_index; }

/* Pointer (68k) to the preset name sent by the Amiga (0 = not sent). */
uint32_t rtg_reg_get_preset_name_ptr(void)   { return s_state.preset_name_ptr; }
uint32_t rtg_reg_get_timing_m(void)          { return s_state.timing_m; }
uint32_t rtg_reg_get_timing_d(void)          { return s_state.timing_d; }
uint32_t rtg_reg_get_timing_phase(int idx)   { return (idx >= 0 && idx < 6) ? s_state.timing_phases[idx] : 0; }
uint32_t rtg_reg_get_timing_divider(int idx) { return (idx >= 0 && idx < 5) ? s_state.timing_dividers[idx] : 0; }

/* --- Info getters (REG_ZZ_*_INFO): the Amiga writes, the firmware reads in
 * boot_apply_info to apply screen_res / doubled_cursor / arm_freq. --- */
uint32_t rtg_reg_get_info_bootscreen_res(void) { return s_state.info_bootscreen_res; }
uint32_t rtg_reg_get_info_doubled_cursor(void) { return s_state.info_doubled_cursor; }
uint32_t rtg_reg_get_info_arm_freq(void)       { return s_state.info_arm_freq; }

/* Pump of asynchronous operations (MPEG/audio/future SCSI). For now no-op:
 * the MPEG backend (rtg_video_* on host, ARM handler in firmware) already
 * processes in its REG_ZZ_MPEG_CMD_OP callback. */
void rtg_reg_poll(void)
{
    /* stub */
}

/* Pointer to the simulated RTG memory (offset relative to the base). */
void *rtg_reg_mem_ptr(uintptr_t offset)
{
    return rtg_hal_mem_ptr(offset);
}

/* Translates a 32-bit Amiga pointer to a host pointer (RTG or CPURAM). */
void *rtg_reg_amiga_ptr(uint32_t amiga_addr)
{
    return rtg_hal_amiga_ptr(amiga_addr);
}

/* Inverse translation: host pointer -> 32-bit Amiga address. */
uint32_t rtg_reg_amiga_ptr_inv(const void *ptr)
{
    return rtg_hal_amiga_ptr_inv(ptr);
}
