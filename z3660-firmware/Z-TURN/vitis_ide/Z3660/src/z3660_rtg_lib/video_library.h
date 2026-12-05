/*
 * video_library.h
 *
 * Header of the reusable RTG library (libz3660_rtg).
 *
 * Contains the ZZ_VIDEO_STATE struct and the prototypes of the video functions
 * the library needs, so that the graphics core does NOT depend on
 * video.h (which belongs to the Z3660 firmware).
 *
 * SYNC: the ZZ_VIDEO_STATE struct is defined HERE (single source) and
 * video.h (firmware) includes it. If a field is added/removed, only
 * this file is modified; video.h must not redefine it. Keep both sides consistent.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef VIDEO_LIBRARY_H_
#define VIDEO_LIBRARY_H_

#include <stdint.h>
#include "zzregs.h"

typedef struct {
   uint32_t* framebuffer;

   uint32_t framebuffer_size;

   uint16_t video_mode;
   uint16_t colormode;
   uint16_t scalemode;

   uint32_t vmode_hsize;
   uint32_t vmode_vsize;
   uint32_t vmode_hdiv;
   uint32_t vmode_vdiv;

   uint16_t videocap_video_mode;

   uint16_t interlace_old;
   uint16_t videocap_ntsc_old;
   uint16_t videocap_enabled_old;
   uint16_t split_request_pos;
   uint16_t split_pos;
   uint32_t bgbuf_offset;

   uint32_t framebuffer_pan_offset;
   uint32_t framebuffer_pan_width;
   uint8_t scandoubler_mode_adjust;

   uint16_t sprite_showing;
   int16_t sprite_x;
   int16_t sprite_x_adj;
   int16_t sprite_x_base;
   int16_t sprite_y;
   int16_t sprite_y_adj;
   int16_t sprite_y_base;
   int16_t sprite_x_offset;
   int16_t sprite_y_offset;
   uint8_t sprite_width;
   uint8_t sprite_height;
   uint32_t sprite_colors[4];

   uint8_t card_feature_enabled[CARD_FEATURE_NUM];
} ZZ_VIDEO_STATE;

/* Global video state. Defined in the firmware (video.c); the host project
 * using the library must provide it. */
extern ZZ_VIDEO_STATE vs;

/* Video functions the library uses (implemented in the firmware or by the
 * host project). */
void video_formatter_write(uint32_t data, uint16_t op);
uint32_t video_formatter_read(uint16_t op);
void video_formatter_valign(void);
void hw_sprite_show(int show);
void update_hw_sprite(uint8_t *data, int double_sprite, int hires_sprite);
void update_hw_sprite_clut(uint8_t *data_, uint8_t *colors, uint16_t w, uint16_t h, uint8_t keycolor, int double_sprite, int hires_sprite);
void update_hw_sprite_pos();
void clear_hw_sprite(void);
void video_mode_init(int mode, int scalemode, int colormode);
void disable_overlay(void);
void enable_overlay(void);

#endif /* VIDEO_LIBRARY_H_ */
