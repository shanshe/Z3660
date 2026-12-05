/*
 * RasterIX triangle setup for the Z3660.
 *
 * Computes the 49 word triangle descriptor the RasterIX core expects: bounding
 * box, edge function weights (and their per pixel increments) and the initial
 * values plus gradients for color, depth and texture.
 *
 * This is a faithful port of the set up that ToNi3141's driver performs in
 * lib/gl/renderer/Rasterizer.cpp (upstream github.com/ToNi3141/RasterIX). It is
 * reproduced instead of reinvented on purpose: the hardware only adds
 * increments, so any difference in scaling or rounding shows up as garbage on
 * screen and is very hard to debug.
 *
 * RasterIX is Copyright (c) 2023 ToNi3141, GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#ifndef RIX_SETUP_H_
#define RIX_SETUP_H_

#include "rix_cmd.h"

/* ------------------------------------------------------------------------- */
/* Vertex conventions                                                        */
/*                                                                            */
/* The core does not transform vertices: it only walks a triangle with         */
/* increments. What it needs is already what the RasterIX front end feeds its  */
/* rasterizer, so the caller must do the same work the GL side does:           */
/*                                                                            */
/*   vertex[3]   = { x/w, y/w, z/w, 1/w }  after the perspective divide and    */
/*                 the viewport transform (pixels, y growing downwards).      */
/*                 NOTE [3] is 1/w, not w.                                      */
/*   color[3][4] = RGBA, 0.0 .. 1.0.                                          */
/*   tex[2][3][4]= { s, t, r, q } as they come from the API, NOT divided by   */
/*                 w: component [3] is the q that the hardware divides by.    */
/*                 Only [0], [1] and [3] are used; [2] is ignored.            */
/* ------------------------------------------------------------------------- */
typedef struct
{
    float vertex[3][4];
    float color[3][4];
    float tex[2][3][4];
} rix_tri_in_t;

typedef struct
{
    /* Keep this off. It rescales the {1/w} triple to unit length, which the
     * texture path cancels out but the depth path (z/w) does not. */
    int   enable_scaling;
    /* Clip the bounding box on the CPU. The core has a scissor register too,
     * but rejecting the whole triangle here saves the transfer. */
    int   enable_scissor;
    int32_t scissor_start_x;
    int32_t scissor_start_y;
    int32_t scissor_end_x;
    int32_t scissor_end_y;
    /* Per TMU. With TMU_COUNT = 1 only index 0 exists in hardware. */
    int   tmu_enable[2];
} rix_setup_cfg_t;

#define RIX_SETUP_CULLED 0
#define RIX_SETUP_OK     1

/* Fills *out. Returns RIX_SETUP_OK, RIX_SETUP_CULLED (degenerate or outside the
 * scissor box, nothing to send) or a negative value on bad arguments. */
int rix_tri_setup(rix_tri_t *out, const rix_tri_in_t *in, const rix_setup_cfg_t *cfg);

/* ------------------------------------------------------------------------- */
/* Sub pixel grid used by the edge functions                                  */
/*                                                                            */
/* 5 fractional bits: one pixel is 32 units, half a pixel is 16. The edge      */
/* functions are evaluated in 32 bit integers, so a triangle wider than about  */
/* 900 pixels in either direction can overflow: (4096 << 5) * (4096 << 5) does */
/* not fit in int32_t. The upstream has the same limit. If a title trips over  */
/* it, drop EDGE_FUNC_SIZE to 4 in rix_setup.c and rebuild the driver.        */
/* ------------------------------------------------------------------------- */
#define RIX_EDGE_FUNC_SIZE  5
#define RIX_EDGE_FUNC_HALF  (1 << (RIX_EDGE_FUNC_SIZE - 1))
#define RIX_EDGE_FUNC_ONE   (1 << RIX_EDGE_FUNC_SIZE)

#endif /* RIX_SETUP_H_ */
