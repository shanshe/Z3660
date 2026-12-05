/*
 * RasterIX backend for the ARM side of Wazp3D.
 *
 * The 68k only forwards the Warp3D calls: it drops the arguments in the shared
 * Soft3DData block and pokes REG_ZZ_SOFT3D_OP. Core 0 does the real work in
 * soft3d56.c, which today rasterizes with Wazp3D's own software renderer on the
 * ARM. This file offers the same entry points, but sends the primitives to the
 * RasterIX core in the FPGA instead.
 *
 * Vertices: handle_soft3d_op() already converted them from the Amiga's big
 * endian into a native buffer before calling SOFT3D_DrawPrimitive, so everything
 * here reads plain little endian floats:
 *   x, y   screen pixels        z  depth
 *   u, v   texture coords, NOT divided by w
 *   w      1/w                  RGBA  [R,G,B,A] bytes
 * That maps straight onto rix_tri_in_t: vertex = {x, y, z, w}, tex = {u, v, 0, w}.
 *
 * The RTG's 16 bit mode is RGB565, which is the only format RasterIX writes, so
 * the GPU can draw directly into the visible framebuffer.
 *
 * Every function returns 1 when the call was handled in hardware and 0 when the
 * caller must fall back to the software renderer.
 *
 * RasterIX is Copyright (c) 2023 ToNi3141, GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#ifndef SOFT3D_RASTERIX_H
#define SOFT3D_RASTERIX_H

/* 1 = the FPGA carries the RasterIX core and this backend feeds it; 0 = there is no core in the
 * bitstream and the software renderer keeps the work, exactly as before the core existed.
 *
 * It went to 0 when the bitstream lost the core (a rix_init() would program a core that is not
 * there and the first draw would wait on a FIFO nobody empties). The bitstream carries the core
 * again, so it is back to 1: if a bitstream without the core is ever flashed, this has to go back
 * to 0 or the first 3D call hangs.
 *
 * THIS TREE: 1. The bitstream in use is the one from amiberry_lite, which does
 * carry the core. The BSP here is still the beta 21 one and does not declare the
 * peripherals, so rix_bsp_compat.h supplies the two addresses the design uses
 * (0x7FC40000 FIFO, 0x7FCA0000 DMA). If a bitstream without the core is flashed,
 * this has to go back to 0 or the first 3D call waits on a FIFO nobody empties. */
#ifndef RIX3D_ENABLE
#define RIX3D_ENABLE 1
#endif
#undef SOFT3D_RASTERIX_H_ /* keep the real guard below */
#define SOFT3D_RASTERIX_H_

#include <stdint.h>

/* Wazp3D.h needs the Amiga types, which the port defines here. */
#include "rtg_types.h"
#include "Wazp3D.h"

/* Brings the core up. The FIFO address comes from the platform. 0 on success. */
int  rix3d_init(void);
/* Set to 1 to hear what the backend is doing: one UART line per event, and UART time
 * shows up in the frame time. */
/* Diagnostics: bounded to the first few events of each kind, so a run costs a handful of
 * UART lines and not one per primitive. On while the texture path is being chased: it is
 * the only way to see from the log whether the app uploads a texture and sends its page
 * list, or whether the core is being asked to sample nothing at all. */
/* Off by default. A traced frame prints about twenty lines, and every one of them goes out over the
 * serial port: at 115200 baud that is ~1.4 KB and ~0.12 s of pure line time per frame, which caps
 * the frame rate whatever the rest does. Turn it back to 1 to chase a specific fault; never leave it
 * on while measuring speed, and never treat a traced run as evidence about how fast the path is. */
/* Draw where the video output scans instead of where the guest's bitmap lives. The two are not the
 * same address on this board (0x2330C0 apart on the last measurement) and only the first is visible,
 * so this is the experiment that says whether pointing the core at it is the fix. */
#ifndef RIX3D_DRAW_TO_DISPLAY
#define RIX3D_DRAW_TO_DISPLAY 0
#endif

/* Experiment: honour the depth test the application asks for, or ignore it. With it ignored the
 * picture is wrong wherever two triangles overlap, but it moves - so if the frame animates with this
 * off and freezes with it on, the depth buffer is the fault (never cleared, or cleared in a range
 * that is not the one the core tests against) and not the transport, not the engine and not the
 * destination. */
#ifndef RIX3D_KEEP_DEPTH_TEST
#define RIX3D_KEEP_DEPTH_TEST 1
#endif

#ifndef RIX3D_TRACE
#define RIX3D_TRACE 0
#endif

/* Textures. Off while the core's texture mapping unit is being chased: the unit is in the
 * fragment pipeline but comes back all ones whatever the tex env asks for, so every textured
 * primitive would be a white silhouette. With this at zero the backend never enables the TMU
 * and the core shades with the interpolated vertex colour, which is what worked before the
 * texture work started. */
#ifndef RIX3D_TEXTURES
#define RIX3D_TEXTURES 1
#endif

/* Settled by reading TextureSampler: the mask is (1 << width) - 1, so the field is plain log2
 * and the header comment about "power of two minus one" is stale, like the one about the
 * texture stream counting bytes. */
#ifndef RIX3D_TEXCFG_MINUS_ONE
#define RIX3D_TEXCFG_MINUS_ONE 0
#endif

/* Byte order of the uploaded texels. The simulation says the core reads the page little endian,
 * but on the board the picture has only ever looked like a texture with the swap on, so it stays
 * on until one of the two measurements is settled. */
#ifndef RIX3D_TEX_SWAP
#define RIX3D_TEX_SWAP 0
#endif

/* Bilinear filtering. Without it a 256x256 texture over a knight a few hundred pixels tall
 * aliases into a speckle of single texels, which is what the demo looks like. */
/* The core divides by the fourth vertex component to correct perspective; the reference driver
 * hands it 1/w. Wazp3D's point3D carries the clip w (about 3.9 in the demo), so it has to be
 * inverted here. At 0 the raw w goes out, which is what every build up to now did. */
#ifndef RIX3D_Q_RECIP
#define RIX3D_Q_RECIP 1
#endif

/* Fragment = the texel, with nothing multiplied in. The demo asks for MODULATE, which should be
 * texel times the vertex colour, and its vertex colour is a dark brown; the picture is saturated
 * instead, so either what reaches the fragment is not the texel or the vertex colour is not what
 * we send. This isolates the texel. Set to 0 to honour the application's mode again. */
#ifndef RIX3D_TEX_PURE
#define RIX3D_TEX_PURE 0
#endif

/* Perspective correct texturing is u = interp(u/w) / interp(1/w): the coordinate goes out as
 * u/w and q as 1/w. Every other pairing was tried and each has its own signature, which is what
 * the pictures show: u with q = w draws one texel per block, u with q = 1/w is the psychedelic
 * noise, and u*w with q = w is noise again. 1 multiplies by w, 2 divides by w, 0 leaves it. */
#ifndef RIX3D_TEX_PREMUL_W
#define RIX3D_TEX_PREMUL_W 2
#endif

/* Multiplies the normalised u/v before handing them to the core. The four quadrant pattern
 * covered almost the whole knight with one quadrant, so the coordinates the core receives are
 * compressed: this sweeps the factor until the four quarters spread over the model. */
#ifndef RIX3D_TEX_UV_MUL
#define RIX3D_TEX_UV_MUL 1.0f
#endif

/* Draws four quadrants of pure colour instead of the texture: red, green, blue, white. */
#ifndef RIX3D_TEX_DEBUG_PATTERN
#define RIX3D_TEX_DEBUG_PATTERN 0
#endif

#ifndef RIX3D_TEX_FILTER
#define RIX3D_TEX_FILTER 0
#endif

/* Flat shading. Warp3D says that with GOURAUD disabled a primitive is drawn with the current
 * colour and not with the colour of each vertex, and the software renderer implements exactly
 * that (soft3d56.c: UseGouraud == FALSE copies state.CurrentRGBA into the flat colour). Both
 * array paths in warp3d.c still hand the per vertex colours over, so the difference only shows
 * on this backend: CoW3D stores the position of every point in its vertex colours ("just set
 * various colors a stupid way", CoW3D6.c:637), so without this the cow's amber texture is
 * modulated by that gradient - bands of the wrong colours under a black logo that reads fine.
 * 0 restores the old behaviour of always using the vertex colours. */
#ifndef RIX3D_FLAT_COLOUR
#define RIX3D_FLAT_COLOUR 1
#endif

/* Near plane and band order. On: the geometry is rebuilt in homogeneous space from what Wazp3D
 * hands over (warp3d_drv/w3d_bridge.c), the engine in warp3d_drv/w3d_engine.c cuts it against
 * the eye plane and orders it into bands, and everything else - state, textures, the descriptor -
 * is exactly what the build tagged hardware-3d-ok sends. Off: the old path, sorted by top row
 * with a triangle that crosses the eye plane left to the setup (which drops it whole: that is
 * where the holes come from). The switch exists so the two can be compared on the board without
 * anything else moving. */
#ifndef RIX3D_ENGINE
#define RIX3D_ENGINE 1
#endif

/* Where the engine cuts, in clip w. Small but not zero: the cut vertex is interpolated to
 * exactly this w, and a zero would then be divided by. w is about 4 in the demo, so 0.01 is a
 * quarter of a percent of the depth - invisible - and it keeps 1/w at 100, where the fixed point
 * of the core's interpolator is comfortable. */
#ifndef RIX3D_ENGINE_NEAR_EPS
#define RIX3D_ENGINE_NEAR_EPS 0.01f
#endif

/* Depth pairing. The core divides vertex[2] by vertex[3], and this backend sends q = 1/w in
 * vertex[3], so vertex[2] has to carry z/w or the division returns a constant (measured on the
 * board: the application sends z = 1/w, so z/(1/w) is 1 everywhere and the depth test disappears).
 * 1 = multiply by q, which is the real depth; 0 = what every build up to now did. */
#ifndef RIX3D_DEPTH_Q
#define RIX3D_DEPTH_Q 1
#endif

/* Diagnostic for the RGBA5551 word. A texture with alpha is uploaded as four quadrants of pure
 * red, one per candidate packing (alpha at bit 0 with red high, alpha at bit 15 with red low, and
 * the two mirrored). Exactly one quadrant can be red, and that one names the layout - one flash
 * instead of one guess per flash. 32 bit textures only, so the 565 path keeps drawing normally.
 *
 * A switch here and not on the make line on purpose: this tree is built with a plain `make`, so a
 * default in this header is the only kind of switch that cannot be forgotten. */
#ifndef RIX3D_5551_SWEEP
#define RIX3D_5551_SWEEP       0
#endif

int  rix3d_enabled(void);
void rix3d_enable(int on);
/* The self test failed: leave the 3D to the software renderer for good. */
void rix3d_condemn(void);

int rix3d_start(void);
int rix3d_end(void);

/* Window the GPU draws into. bm is the Amiga address of the bitmap, which for
 * the RTG window is also its physical address. Only RGB565 is supported. */
int rix3d_set_bitmap(void *bm, uint32_t format, uint32_t large, uint32_t high);
int rix3d_clear_image(uint16_t x, uint16_t y, uint16_t large, uint16_t high,
                      const uint8_t *rgba);
int rix3d_alloc_zbuffer(uint16_t large, uint16_t high);
int rix3d_clear_z(float fz);
int rix3d_set_clipping(uint16_t xmin, uint16_t xmax, uint16_t ymin, uint16_t ymax);

/* Copies the Warp3D drawing state into the core's registers. 0 when the state
 * needs a feature the core does not have, in which case the caller falls back. */
int rix3d_set_state(const struct state3D *state);

/* p is the native struct point3D array, count vertices, primitive a W3D one. */
int rix3d_draw_primitive(const struct point3D *p, uint32_t count, uint32_t primitive);

/* Textures. key is the texture handle Wazp3D gives us (struct SOFT3D_texture *),
 * texels is its converted data: 3 bytes per texel (RGB) or 4 if bits >= 32.
 * Returns 1 when the texture lives in the GPU pool and can be sampled. */
int rix3d_create_texture(const void *key, const uint8_t *texels, uint32_t bits,
                         uint32_t w, uint32_t h);
int rix3d_update_texture(const void *key, const uint8_t *texels, uint32_t bits,
                         uint32_t w, uint32_t h);
/* Uploads only if that key is not in the pool yet. Lets the caller not care
 * whether the texture was created through the op or arrives by any other road. */
int rix3d_ensure_texture(const void *key, const uint8_t *texels, uint32_t bits,
                         uint32_t w, uint32_t h);
void rix3d_free_texture(const void *key);
/* Pool page addresses of an uploaded texture, for the self test. */
int rix3d_texture_pages(const void *key, uint32_t *pages, uint32_t max);

int rix3d_flush(void);

#endif /* SOFT3D_RASTERIX_H_ */
