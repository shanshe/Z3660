/*
 * video.h
 *
 *  Created on: 10 ago. 2022
 *      Author: shanshe
 */

#ifndef SRC_VIDEO_H_
#define SRC_VIDEO_H_

#include "xscugic.h"
#include "xil_cache.h"
#include "xil_cache_l.h"
#include "z3660_rtg_lib/zzregs.h"
#include "z3660_rtg_lib/video_library.h"

#define L1_CACHE_ENABLED
#define L2_CACHE_ENABLED
//#define NO_L1_CACHE_FLUSH
//#define NO_L2_CACHE_FLUSH

#define OP_PALETTE 3
#define OP_PALETTE_HI 19

void handle_cache_flush(uint32_t address,uint32_t size);

/* The ZZ_VIDEO_STATE struct and the video prototypes shared with the
 * RTG library are defined in rtg/video_library.h (single source). If the
 * struct is modified, only that file is modified. */

ZZ_VIDEO_STATE* video_init();

void isr_video(void *dummy);
int set_framebuffer_address(int hsize, int vsize, int hdiv, int vdiv, uint32_t bufpos);
void clip_hw_sprite(int16_t offset_x, int16_t offset_y);
void video_reset(void);
void video_mode_reset(void);

/* Fills temp_preset_video_mode with the custom video mode parameters sent
 * by the driver (ZZ_CUSTOM_VIDMODE_DATA). When VMODE_PARAM_PHZ arrives it
 * computes the pixel clock and copies the mode to preset_video_modes[custom_video_mode].
 * Replicates the beta 21 handler (rtg.c). */
void set_custom_vmode_param(uint32_t param, uint32_t data);

#endif /* SRC_VIDEO_H_ */
