/*
 * pl_mpeg_convert.h - Portable YUV→ARGB conversion for PL_MPEG
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef PL_MPEG_CONVERT_H_
#define PL_MPEG_CONVERT_H_

#include <stdint.h>
#include "mpg/pl_mpeg.h"

/* Converts a YUV (4:2:0) frame from PL_MPEG to ARGB and writes it into the
 * destination framebuffer. pitch in bytes (4 bytes/ARGB pixel). */
void plm_yuv_to_argb(plm_frame_t *frame, uint32_t *framebuffer,
                     int width, int height, int pitch,
                     int overlay_x, int overlay_y,
                     int dithering_intensity, int grayscale_mode);

#endif /* PL_MPEG_CONVERT_H_ */
