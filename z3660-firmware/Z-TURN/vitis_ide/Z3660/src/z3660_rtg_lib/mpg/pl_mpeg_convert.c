/*
 * pl_mpeg_convert.c - Portable YUV→ARGB conversion for PL_MPEG
 *
 * Extracted from pl_mpeg_handler.c (firmware). This function is portable: it
 * does not depend on Xilinx hardware. The destination framebuffer, the pitch and
 * the overlay/dithering/grayscale parameters are passed as arguments.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stdint.h>
#ifdef __arm__
#include <arm_neon.h>
#endif
#include "mpg/pl_mpeg.h"
#include "mpg/pl_mpeg_convert.h"

/* Converts a YUV (4:2:0) frame from PL_MPEG to ARGB and writes it into the
 * destination framebuffer. The pitch is in bytes (4 bytes per ARGB pixel).
 * overlay_x/overlay_y shift the video inside the framebuffer.
 * dithering_intensity (0-10) enables anti-aliasing; grayscale_mode forces
 * grayscale. */
void plm_yuv_to_argb(plm_frame_t *frame, uint32_t *framebuffer,
                     int width, int height, int pitch,
                     int overlay_x, int overlay_y,
                     int dithering_intensity, int grayscale_mode)
{
    if (!frame || !framebuffer || pitch <= 0) return;

    int pitch_4 = pitch / 4;

#ifndef __arm__
    for (int y = 0; y < height; y++) {
        for (int x = 0; x < width; x++) {
            int y_idx = y * width + x;

            int uv_width = width / 2;
            int uv_x = x / 2;
            int uv_y = y / 2;
            int uv_idx = uv_y * uv_width + uv_x;

            uint8_t y_val = frame->y.data[y_idx];
            uint8_t u_val = frame->cb.data[uv_idx];
            uint8_t v_val = frame->cr.data[uv_idx];

            if (dithering_intensity > 0) {
                int sum_y = y_val;
                int count = 1;

                int x_plus_ok  = (x + 1) < width;
                int x_minus_ok = (x - 1) >= 0;
                int y_plus_ok  = (y + 1) < height;
                int y_minus_ok = (y - 1) >= 0;

                if (x_plus_ok && y_plus_ok) {
                    sum_y += frame->y.data[(y + 1) * width + (x + 1)];
                    count++;
                }
                if (x_minus_ok && y_plus_ok) {
                    sum_y += frame->y.data[(y + 1) * width + (x - 1)];
                    count++;
                }
                if (x_plus_ok && y_minus_ok) {
                    sum_y += frame->y.data[(y - 1) * width + (x + 1)];
                    count++;
                }
                if (x_minus_ok && y_minus_ok) {
                    sum_y += frame->y.data[(y - 1) * width + (x - 1)];
                    count++;
                }

                if (count > 1) {
                    int avg_y = sum_y / count;
                    y_val = (y_val * (10 - dithering_intensity) + avg_y * dithering_intensity) / 10;
                }
            }

            float y_f = (y_val - 16) * 1.164f;
            float u_f = u_val - 128;
            float v_f = v_val - 128;

            int r, g, b;
            if (grayscale_mode) {
                r = g = b = (int)y_f;
            } else {
                r = (int)(y_f + 1.596f * v_f);
                g = (int)(y_f - 0.391f * u_f - 0.813f * v_f);
                b = (int)(y_f + 2.018f * u_f);
            }

            r = (r < 0) ? 0 : (r > 255) ? 255 : r;
            g = (g < 0) ? 0 : (g > 255) ? 255 : g;
            b = (b < 0) ? 0 : (b > 255) ? 255 : b;

            uint32_t argb = 0xFF000000 | (r << 16) | (g << 8) | b;

            if (overlay_x >= 0 || (overlay_x < 0 && x + overlay_x >= 0)) {
                framebuffer[(y + overlay_y) * pitch_4 + x] = argb;
            }
        }
    }
#else
    {
        (void)dithering_intensity;  // Currently unused in NEON version
        uint8_t *y_plane = frame->y.data;
        uint8_t *u_plane = frame->cb.data;
        uint8_t *v_plane = frame->cr.data;
        int uv_width = width / 2;

        const int16x8_t v_y_offset  = vdupq_n_s16(16);
        const int16x8_t v_uv_offset = vdupq_n_s16(128);
        const float32x4_t v_y_scale = vdupq_n_f32(1.164f);
        const float32x4_t v_rv      = vdupq_n_f32(1.596f);
        const float32x4_t v_gu      = vdupq_n_f32(-0.391f);
        const float32x4_t v_gv      = vdupq_n_f32(-0.813f);
        const float32x4_t v_bu      = vdupq_n_f32(2.018f);
        const int32x4_t v_zero      = vdupq_n_s32(0);
        const int32x4_t v_255       = vdupq_n_s32(255);

        for (int y = 0; y < height; y++) {
            int uv_y = y / 2;
            uint8_t *y_row = y_plane + y * width;
            uint8_t *u_row = u_plane + uv_y * uv_width;
            uint8_t *v_row = v_plane + uv_y * uv_width;
            uint32_t *fb_row = framebuffer + (y + overlay_y) * pitch_4;
            int x = 0;

            for (; x <= width - 8; x += 8) {
                int uv_x = x / 2;

                uint8x8_t y_u8 = vld1_u8(y_row + x);
                uint8x8_t u_u8 = vld1_u8(u_row + uv_x);
                uint8x8_t v_u8 = vld1_u8(v_row + uv_x);

                uint8x8x2_t u_zipped = vzip_u8(u_u8, u_u8);
                uint8x8x2_t v_zipped = vzip_u8(v_u8, v_u8);
                u_u8 = u_zipped.val[0];
                v_u8 = v_zipped.val[0];

                int16x8_t y_s16 = vreinterpretq_s16_u16(vmovl_u8(y_u8));
                y_s16 = vsubq_s16(y_s16, v_y_offset);

                int16x8_t u_s16 = vreinterpretq_s16_u16(vmovl_u8(u_u8));
                int16x8_t v_s16 = vreinterpretq_s16_u16(vmovl_u8(v_u8));
                u_s16 = vsubq_s16(u_s16, v_uv_offset);
                v_s16 = vsubq_s16(v_s16, v_uv_offset);

                int32x4_t y_lo = vmovl_s16(vget_low_s16(y_s16));
                int32x4_t y_hi = vmovl_s16(vget_high_s16(y_s16));
                int32x4_t u_lo = vmovl_s16(vget_low_s16(u_s16));
                int32x4_t u_hi = vmovl_s16(vget_high_s16(u_s16));
                int32x4_t v_lo = vmovl_s16(vget_low_s16(v_s16));
                int32x4_t v_hi = vmovl_s16(vget_high_s16(v_s16));

                float32x4_t yf_lo = vcvtq_f32_s32(y_lo);
                float32x4_t yf_hi = vcvtq_f32_s32(y_hi);
                float32x4_t uf_lo = vcvtq_f32_s32(u_lo);
                float32x4_t uf_hi = vcvtq_f32_s32(u_hi);
                float32x4_t vf_lo = vcvtq_f32_s32(v_lo);
                float32x4_t vf_hi = vcvtq_f32_s32(v_hi);

                yf_lo = vmulq_f32(yf_lo, v_y_scale);
                yf_hi = vmulq_f32(yf_hi, v_y_scale);

                float32x4_t r_lo, r_hi, g_lo, g_hi, b_lo, b_hi;

                if (grayscale_mode) {
                    r_lo = yf_lo; r_hi = yf_hi;
                    g_lo = yf_lo; g_hi = yf_hi;
                    b_lo = yf_lo; b_hi = yf_hi;
                } else {
                    r_lo = vmlaq_f32(yf_lo, vf_lo, v_rv);
                    r_hi = vmlaq_f32(yf_hi, vf_hi, v_rv);

                    g_lo = vmlaq_f32(yf_lo, uf_lo, v_gu);
                    g_lo = vmlaq_f32(g_lo, vf_lo, v_gv);
                    g_hi = vmlaq_f32(yf_hi, uf_hi, v_gu);
                    g_hi = vmlaq_f32(g_hi, vf_hi, v_gv);

                    b_lo = vmlaq_f32(yf_lo, uf_lo, v_bu);
                    b_hi = vmlaq_f32(yf_hi, uf_hi, v_bu);
                }

                int32x4_t r_i_lo = vcvtq_s32_f32(r_lo);
                int32x4_t r_i_hi = vcvtq_s32_f32(r_hi);
                int32x4_t g_i_lo = vcvtq_s32_f32(g_lo);
                int32x4_t g_i_hi = vcvtq_s32_f32(g_hi);
                int32x4_t b_i_lo = vcvtq_s32_f32(b_lo);
                int32x4_t b_i_hi = vcvtq_s32_f32(b_hi);

                r_i_lo = vmaxq_s32(vminq_s32(r_i_lo, v_255), v_zero);
                r_i_hi = vmaxq_s32(vminq_s32(r_i_hi, v_255), v_zero);
                g_i_lo = vmaxq_s32(vminq_s32(g_i_lo, v_255), v_zero);
                g_i_hi = vmaxq_s32(vminq_s32(g_i_hi, v_255), v_zero);
                b_i_lo = vmaxq_s32(vminq_s32(b_i_lo, v_255), v_zero);
                b_i_hi = vmaxq_s32(vminq_s32(b_i_hi, v_255), v_zero);

                uint16x4_t r_u16_lo = vqmovun_s32(r_i_lo);
                uint16x4_t r_u16_hi = vqmovun_s32(r_i_hi);
                uint16x4_t g_u16_lo = vqmovun_s32(g_i_lo);
                uint16x4_t g_u16_hi = vqmovun_s32(g_i_hi);
                uint16x4_t b_u16_lo = vqmovun_s32(b_i_lo);
                uint16x4_t b_u16_hi = vqmovun_s32(b_i_hi);

                uint8x8_t r_u8 = vmovn_u16(vcombine_u16(r_u16_lo, r_u16_hi));
                uint8x8_t g_u8 = vmovn_u16(vcombine_u16(g_u16_lo, g_u16_hi));
                uint8x8_t b_u8 = vmovn_u16(vcombine_u16(b_u16_lo, b_u16_hi));

                uint8x8x4_t argb;
                argb.val[0] = b_u8;
                argb.val[1] = g_u8;
                argb.val[2] = r_u8;
                argb.val[3] = vdup_n_u8(0xFF);

                vst4_u8((uint8_t*)(fb_row + x), argb);
            }

            for (; x < width; x++) {
                int uv_x = x / 2;
                uint8_t y_val = y_row[x];
                uint8_t u_val = u_row[uv_x];
                uint8_t v_val = v_row[uv_x];

                float y_f = (y_val - 16) * 1.164f;
                float u_f = u_val - 128;
                float v_f = v_val - 128;

                int r = (int)(y_f + 1.596f * v_f);
                int g = (int)(y_f - 0.391f * u_f - 0.813f * v_f);
                int b = (int)(y_f + 2.018f * u_f);

                r = (r < 0) ? 0 : (r > 255) ? 255 : r;
                g = (g < 0) ? 0 : (g > 255) ? 255 : g;
                b = (b < 0) ? 0 : (b > 255) ? 255 : b;

                uint32_t argb = 0xFF000000 | (r << 16) | (g << 8) | b;
                if (overlay_x >= 0 || (overlay_x < 0 && x + overlay_x >= 0)) {
                    fb_row[x] = argb;
                }
            }
        }
    }
#endif
}
