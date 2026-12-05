/*
 * RasterIX backend for the ARM side of Wazp3D. See soft3d_rasterix.h.
 *
 * RasterIX is Copyright (c) 2023 ToNi3141, GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#include "rtg_types.h"         /* Amiga types first: Warp3D.h needs them */
#include "Warp3D.h"           /* W3D_PRIMITIVE_*, W3D_REPLACE, blend factors */

#include "soft3d_rasterix.h"

#include <stdio.h>
#include <string.h>

#include "rtg_hal.h"

#include "rasterix/rix_cmd.h"
#include "rasterix/rix_setup.h"

/* The texture words, built where test_rix_texfmt.c can check them against the sampler's decode. */
#include "rix_texfmt.h"

#if RIX3D_ENGINE
/* The engine, and the bridge that rebuilds its clip space from what Wazp3D hands over. */
#include "w3d_engine.h"
#include "w3d_bridge.h"
#endif

#define RIX3D_PIXELS_PER_PACKET 8u /* ten triangles minus the framing room */

static int rix3d_on;
static uint32_t rix3d_condemned;
static uint32_t rix3d_fb;        /* color buffer, physical */
static uint32_t rix3d_w;
static uint32_t rix3d_h;
static rix_pkt_t rix3d_pkt;
static rix_setup_cfg_t rix3d_cfg;
static uint32_t rix3d_zbuf;      /* 16 bit depth buffer inside the pool */
static int rix3d_depth;          /* depth test enabled by the state */
/* Diagnostics. Off by default: they cost a UART line each and the paths they
 * describe are understood now. */
#ifndef RIX3D_TRACE
#define RIX3D_TRACE 0
#endif

/* Temporary: draw four quadrants of pure colour (red, green, blue, white) instead of the
 * texture. The picture then says what is wrong by itself: quadrants in the right place means
 * the mapping is fine, colours in the right quadrant means the channel order is fine. */
#ifndef RIX3D_TEX_DEBUG_PATTERN
#define RIX3D_TEX_DEBUG_PATTERN 0
#endif

/* Temporary: where texenv takes its colour from. TEXTURE is the real thing; PRIMARY
 * is the interpolated vertex colour, which tells whether the texenv configuration
 * reaches the core at all. */
#ifndef RIX3D_TEXENV_SRC0
#define RIX3D_TEXENV_SRC0 RIX_TEXSRC_TEXTURE
#endif

/* Temporary: a colour no scene would produce, so it cannot be mistaken for one. */
#ifndef RIX3D_TEXENV_DEBUG_COLOR
#define RIX3D_TEXENV_DEBUG_COLOR 0xFF00FFFFu   /* magenta, RGBA bytes */
#endif

#define RIX3D_TEX_OFF     0x00400000u  /* first 4 MiB of the pool are depth */
#define RIX3D_TEX_ENTRIES 32u
#define RIX3D_TEX_MAX     256u         /* MAX_TEXTURE_SIZE in the block design */

static struct
{
    const void *key;
    uint32_t page;      /* first 2048 byte page in the pool */
    uint32_t pages;
    uint32_t w, h;
    uint32_t cfg;
    uint32_t bits;      /* source depth, so a slot cannot be mistaken for another texture */
} rix3d_texs[RIX3D_TEX_ENTRIES];
static uint32_t rix3d_tex_next;
/* Range of the texture coordinates seen in one frame: if the model only uses the lower left
 * quarter of the texture this says so, and the factor of two stops being a guess. */
static float rix3d_uvmin[2] = { 1e9f, 1e9f };
static float rix3d_uvmax[2] = { -1e9f, -1e9f };
static uint32_t rix3d_uvn;

/* Range of the clip w seen in one window of primitives, and how many vertices arrived at or
 * behind the eye plane. This is the one input the whole near clip depends on and the one nobody
 * has measured: if every value is comfortably positive, the application is clipping before it
 * gets here and the cut can never fire - which is exactly what "clip path: 0 of 272500" says.
 * If the range looks like a reciprocal depth instead of a distance, the field means something
 * else and the pairing s = u/w, q = 1/w is not the perspective pair at all. */
static float rix3d_wmin = 1e9f;
static float rix3d_wmax = -1e9f;
static uint32_t rix3d_wn, rix3d_wbehind;

/* Range of the depth that reaches the core. It sends z and 1/w and the core divides them, so the
 * value it compares is z * w: with w around 1.5..9 that is a number the 16 bit buffer may not be
 * able to tell apart once it saturates, and if it cannot, the order a frame is submitted in
 * decides what stays visible - which is exactly what changing the band order did on the board. */
static float rix3d_zmin = 1e9f;
static float rix3d_zmax = -1e9f;
static uint32_t rix3d_zover;

static float rix3d_tex_is = 1.0f;   /* 1 / texture width  */
static float rix3d_tex_it = 1.0f;   /* 1 / texture height */
static const void *rix3d_bound;

static int rix3d_tex_slot(const void *key);

static void rix3d_triangle(const struct point3D *a, const struct point3D *b,
                           const struct point3D *c);

#if RIX3D_ENGINE
static void rix3d_eng_emit(void *ctx, const w3d_engine_out_t *tri);
#endif

static uint32_t rix3d_tex_w, rix3d_tex_h, rix3d_tex_cfg;
static uint32_t rix3d_tex_dirty;
static uint32_t rix3d_texenv_mode, rix3d_blend_mode, rix3d_fog;
/* Triangles the setup threw away because their area rounds to zero in fixed point or their box
 * lands outside the scissor. Missing pieces on screen are either this or the core. */
static uint32_t rix3d_dropped;
static uint32_t rix3d_dumps;  /* how many framebuffer dumps the trace has printed */
/* One vertex in the units the core wants, kept apart from the descriptor because the near plane
 * clip has to interpolate it first. */
typedef struct
{
    float x, y, z;      /* screen space, y already flipped */
    float w;            /* the clip w, tested against the near plane and interpolated */
    float q;            /* what the core divides the texture coordinates by */
    float s, t;
    float r, g, b, a;
} rix3d_vtx_t;

static void rix3d_send(const rix3d_vtx_t *v);
static uint32_t rix3d_tris;

#if RIX3D_ENGINE
/* The engine holds the triangles of the primitive, cuts them against the eye plane and hands
 * them back in band order. Its table is bounded like the one it replaces, and it flushes itself
 * when it fills, so a primitive of any length still goes out in pieces and in band order. */
static w3d_engine_t rix3d_eng;
#else
/* Triangles of the primitive being drawn, sorted by their top row before they go out. The core
 * rasterises in tiles, and handing it triangles in the order the application produces them means
 * the same tiles are opened and closed over and over; BigMig's engine sorts them into screen
 * bands for the same reason. */
#define RIX3D_SORT_MAX 256u
static rix3d_vtx_t rix3d_sort[RIX3D_SORT_MAX][3];
static uint32_t rix3d_sort_n;

static float rix3d_top(const rix3d_vtx_t *v)
{
    float y = v[0].y;
    if (v[1].y < y) { y = v[1].y; }
    if (v[2].y < y) { y = v[2].y; }
    return y;
}
#endif

static void rix3d_sort_flush(void)
{
#if RIX3D_ENGINE
    w3d_engine_flush(&rix3d_eng);
#else
    uint32_t i, j;

    for (i = 1u; i < rix3d_sort_n; ++i)
    {
        rix3d_vtx_t a = rix3d_sort[i][0], b = rix3d_sort[i][1], d = rix3d_sort[i][2];
        const float key = rix3d_top(rix3d_sort[i]);

        j = i;
        while ((j > 0u) && (rix3d_top(rix3d_sort[j - 1u]) > key))
        {
            rix3d_sort[j][0] = rix3d_sort[j - 1u][0];
            rix3d_sort[j][1] = rix3d_sort[j - 1u][1];
            rix3d_sort[j][2] = rix3d_sort[j - 1u][2];
            --j;
        }
        rix3d_sort[j][0] = a;
        rix3d_sort[j][1] = b;
        rix3d_sort[j][2] = d;
    }

    for (i = 0u; i < rix3d_sort_n; ++i)
    {
        rix3d_send(rix3d_sort[i]);
        ++rix3d_tris;

        /* The packet has to go out as it fills: the FIFO takes a few hundred words at a time and
         * holding them back only delays the frame. */
        if (rix3d_pkt.count >= 320u)
        {
            rix_pkt_flush(&rix3d_pkt);
        }
    }
    rix3d_sort_n = 0u;
#endif
}

static void rix3d_send(const rix3d_vtx_t *v);
static uint32_t rix3d_cull;    /* W3D_CW(0) / W3D_CCW(1): which winding survives */
static uint32_t rix3d_culled;
/* Every texture upload, recorded so the whole list can be printed in one go at the first draw.
 * Printing at upload time loses lines here: the console is shared with the 68k ACK handler and
 * the first texture of CoW3D never appeared, which is exactly the one that matters. */
#define RIX3D_HIST_MAX 12
static struct
{
    const void *key;
    uint32_t bits, w, h, cfg, pages, refused, slot;
} rix3d_hist[RIX3D_HIST_MAX];
static uint32_t rix3d_hist_n;
static uint32_t rix3d_hist_shown;
#if RIX3D_FLAT_COLOUR
/* Warp3D's flat shading: with GOURAUD disabled the primitive is drawn with the current colour,
 * not with the colour of each vertex. The software renderer does exactly that (soft3d56.c:
 * UseGouraud == FALSE copies state.CurrentRGBA into the flat colour), but both array paths in
 * warp3d.c still hand every vertex colour over, so the choice has to be made here. */
static uint32_t rix3d_flat;
static uint8_t rix3d_flat_rgba[4] = { 255u, 255u, 255u, 255u };
#endif
static uint32_t rix3d_prims;

/* ------------------------------------------------------------------------- */
/* Warp3D to RasterIX tables.                                                */
/*                                                                            */
/* The numbering does not match and the differences are not cosmetic: in W3D  */
/* GEQUAL is 3 and EQUAL is 7, while RasterIX has EQUAL 3 and GEQUAL 7, and    */
/* ALWAYS is 0 there instead of 8. Same story with the blend factors: W3D has  */
/* SRC_COLOR 3 and DST_COLOR 4, RasterIX DST_COLOR 2 and SRC_COLOR 3.         */
/* ------------------------------------------------------------------------- */

/* Indexed by (w3d_z - 1). */
static const uint8_t rix3d_zfunc[8] = {
    RIX_FUNC_NEVER,    /* W3D_Z_NEVER   1 */
    RIX_FUNC_LESS,     /* W3D_Z_LESS    2 */
    RIX_FUNC_GEQUAL,   /* W3D_Z_GEQUAL  3 */
    RIX_FUNC_LEQUAL,   /* W3D_Z_LEQUAL  4 */
    RIX_FUNC_GREATER,  /* W3D_Z_GREATER 5 */
    RIX_FUNC_NOTEQUAL, /* W3D_Z_NOTEQUAL 6 */
    RIX_FUNC_EQUAL,    /* W3D_Z_EQUAL   7 */
    RIX_FUNC_ALWAYS    /* W3D_Z_ALWAYS  8 */
};

/* Indexed by the W3D blend factor (1..11). */
static const uint8_t rix3d_blend[12] = {
    RIX_BLEND_ZERO,              /* unused index 0 */
    RIX_BLEND_ZERO,              /* W3D_ZERO                1 */
    RIX_BLEND_ONE,               /* W3D_ONE                 2 */
    RIX_BLEND_SRC_COLOR,         /* W3D_SRC_COLOR           3 */
    RIX_BLEND_DST_COLOR,         /* W3D_DST_COLOR           4 */
    RIX_BLEND_ONE_MINUS_SRC_COLOR, /* W3D_ONE_MINUS_SRC_COLOR 5 */
    RIX_BLEND_ONE_MINUS_DST_COLOR, /* W3D_ONE_MINUS_DST_COLOR 6 */
    RIX_BLEND_SRC_ALPHA,         /* W3D_SRC_ALPHA           7 */
    RIX_BLEND_ONE_MINUS_SRC_ALPHA, /* W3D_ONE_MINUS_SRC_ALPHA 8 */
    RIX_BLEND_DST_ALPHA,         /* W3D_DST_ALPHA           9 */
    RIX_BLEND_ONE_MINUS_DST_ALPHA, /* W3D_ONE_MINUS_DST_ALPHA 10 */
    RIX_BLEND_SRC_ALPHA_SATURATE /* W3D_SRC_ALPHA_SATURATE  11 */
};

static uint32_t rix3d_rgba_word(const uint8_t c[4])
{
    return RIX_RGBA(c[0], c[1], c[2], c[3]);
}

void rix3d_condemn(void)
{
    rix3d_condemned = 1u;
    rix3d_on = 0u;
}

/* Where the core draws and how many pixels it covers, for callers that want to look at the result
 * without knowing how the address is mapped. */
void *rix3d_fb_ptr(void)
{
    return (rix3d_fb != 0u) ? rix_plat_cpu_ptr(rix3d_fb) : NULL;
}

unsigned rix3d_fb_size(void)
{
    return rix3d_w * rix3d_h;
}

int rix3d_enabled(void)
{
    return rix3d_on;
}

void rix3d_enable(int on)
{
#if !RIX3D_ENABLE
    (void)on;              /* no core in this bitstream: nothing to enable */
    rix3d_on = 0;
    return;
#endif

    /* The self test's verdict wins: once the core has been shown not to draw, nothing
     * turns it back on, or an app's Start would put a broken core in charge again. */
    if (rix3d_condemned)
    {
        rix3d_on = 0;
        return;
    }
    rix3d_on = on ? 1 : 0;
    if (rix3d_on)
    {
        rix3d_condemned = 0;
    }
}

int rix3d_init(void)
{
    int rc;

#if RIX3D_ENABLE
    rc = rix_init(rix_plat_fifo_base());
    if (rc != 0)
    {
        rix3d_on = 0;
        return rc;
    }
#else
    /* No core in this bitstream: skip rix_init() and nothing else. The state below is not the
     * core's - the packet, the config, the bitmap and its size - and the software renderer reads
     * it. Returning early from the whole function, as the first version of this did, left the
     * software path without a framebuffer: the draws returned success and painted nothing. */
    rc = 0;
#endif

    memset(&rix3d_cfg, 0, sizeof(rix3d_cfg));
    rix_pkt_reset(&rix3d_pkt);
    rix3d_fb = 0u;
    rix3d_w = 0u;
    rix3d_h = 0u;
#if RIX3D_ENGINE
    w3d_engine_init(&rix3d_eng, rix3d_eng_emit, 0, 0.0f, 0.0f);
    rix3d_eng.near_eps = RIX3D_ENGINE_NEAR_EPS;
#endif
    /* On when there is a core to program, off when there is not - but always initialised. */
    rix3d_on = RIX3D_ENABLE ? 1 : 0;
    return 0;
}

int rix3d_start(void)
{
    if (!rix3d_on)
    {
        return 0;
    }
    rix_pkt_reset(&rix3d_pkt);
    return 1;
}

int rix3d_end(void)
{
    if (!rix3d_on)
    {
        return 0;
    }
    rix_pkt_flush(&rix3d_pkt);
    rix_wait_idle();
    return 1;
}

int rix3d_flush(void)
{
    if (!rix3d_on)
    {
        return 0;
    }
    rix_pkt_flush(&rix3d_pkt);
    /* The software renderer draws while it walks the primitives, so a flush
     * means "the picture is finished". Keep the promise: hand the rest to the
     * core and come back when it has taken and drawn all of it. */
    rix_wait_idle();
    return 1;
}

/* What the video output is actually set up for, as opposed to what the guest's bitmap says. The
 * two disagree on this board and the difference is the whole reason nothing shows. */
void rix3d_report_screen(void);
void rix3d_sync(void);

int rix3d_set_bitmap(void *bm, uint32_t format, uint32_t large, uint32_t high)
{
    /* Where each frame is told to draw. The first frame being visible and the rest not is what a
     * changed draw region looks like, and this is the line that says whether it changed. */
    {
        static uint32_t _bm;
        if (RIX3D_TRACE && _bm < 8u)
        {
            ++_bm;
            printf("[RIX3D] bitmap set %u: fb %08X %ux%u fmt %u\n", (unsigned)_bm,
                   (unsigned)(uintptr_t)bm, (unsigned)large, (unsigned)high, (unsigned)format);
        }
    }
    /* No rix3d_on in this guard: configuring the draw region is what switches the core on, so
     * asking it to be on first is a deadlock and leaves the application with nothing drawn. */
    if (bm == 0 || large == 0u || high == 0u)
    {
        printf("[RIX3D] bitmap refused: bm=%p %ux%u\n", bm, (unsigned)large, (unsigned)high);
        return 0;
    }

    /* Only 16 bit RGB565 exists in the core, and it is what the RTG uses. The
     * caller checks the format before trusting this: a 15 bit or 32 bit window
     * must stay on the software renderer. */
    (void)format;

    /* The bitmap is in the RTG window: the CPU reaches it through the MMU remap,
     * the GPU needs the physical address behind it. */
    /* No wait here. The core takes its commands in order, so the triangles of the old bitmap are
     * already ahead of this register write and land in the old bitmap: the switch cannot cut a
     * frame in half. Waiting would be the "exact" behaviour, which BigMig reserves for programs
     * that misbehave under the lazy one. The wait belongs where the picture's memory is touched,
     * and that is the blitter: see rix3d_sync() and its caller in rtg.c. */
    rix3d_fb = rix_plat_fb_dev(bm);
    rix3d_w = large;
    rix3d_h = high;
#if RIX3D_DRAW_TO_DISPLAY
    /* Experiment, and a blunt one: the guest's bitmap is not what the video output scans. The
     * squares proved where the display reads from, so this draws the picture there instead and the
     * eye says whether that is the whole story. Coordinates are the guest's, so a windowed app lands
     * at the top left corner of the screen - that is expected and is still an answer. */
    {
        const uint32_t disp = rix_plat_display_base();
        if (disp != 0u)
        {
            /* Never leave the previous frame half drawn: moving the destination needs the queue
             * empty, or the triangles still in flight land in the old address. */
            rix3d_sync();
            printf("[RIX3D] drawing at the DISPLAY base %08X instead of the bitmap's %08X\n",
                   (unsigned)disp, (unsigned)rix3d_fb);
            rix3d_report_screen();
            rix3d_fb = disp;
        }
    }
#endif
#if RIX3D_ENGINE
    /* The engine's viewport follows the picture. Nothing is queued between draw calls (every
     * primitive flushes), so there are no triangles left over for the old bitmap. */
    w3d_engine_init(&rix3d_eng, rix3d_eng_emit, 0, (float)large, (float)high);
    rix3d_eng.near_eps = RIX3D_ENGINE_NEAR_EPS;
#endif
    printf("[RIX3D] bitmap 0x%08X %ux%u fmt 0x%X\n", (unsigned)rix3d_fb,
           (unsigned)large, (unsigned)high, (unsigned)format);

    /* The core writes these pixels by DMA and this side only looks at them. With the region left
     * cacheable, any line of the picture the ARM had touched - a sample, a clear, a stray write -
     * came back out of its L1/L2 afterwards and landed on top of what the core had drawn: a few
     * 32-byte lines on screen, which is exactly the black streaks that show up even with the image
     * still. Same treatment the ring already gets, and for the same reason. */
    if (rix3d_fb != 0u)
    {
        rix_plat_map_uncached((uintptr_t)rix3d_fb);
    }

    rix_set_reg(&rix3d_pkt, RIX_REG_RENDER_RESOLUTION, RIX_XY(large, high));
    rix_set_reg(&rix3d_pkt, RIX_REG_COLOR_BUFFER_ADDR, rix3d_fb);
    rix3d_cfg.scissor_end_x = (int32_t)large;
    rix3d_cfg.scissor_end_y = (int32_t)high;
    return 1;
}

/* Finish whatever is queued: called when something other than the 3D engine is about to read or
 * write the picture (a blit, a screen change). This is the lazy side of the two wait models. */
void rix3d_sync(void)
{
    if (!rix3d_on)
    {
        return;
    }
    rix3d_sort_flush();
    rix_pkt_flush(&rix3d_pkt);
    rix_wait_idle();
}

int rix3d_clear_image(uint16_t x, uint16_t y, uint16_t large, uint16_t high,
                      const uint8_t *rgba)
{
    (void)x;
    (void)y;

    if (!rix3d_on || rix3d_fb == 0u || large == 0u || high == 0u)
    {
        return 0;
    }

    rix_set_reg(&rix3d_pkt, RIX_REG_COLOR_CLEAR_COLOR,
                rgba ? rix3d_rgba_word(rgba) : 0u);
    rix_framebuffer(&rix3d_pkt, (uint32_t)large * high,
                    RIX_FB_COLOR | RIX_FB_MEMSET);
    return 1;
}

int rix3d_alloc_zbuffer(uint16_t large, uint16_t high)
{
    uint32_t bytes;

    if (!rix3d_on || large == 0u || high == 0u)
    {
        return 0;
    }

    /* The core's depth buffer is 16 bit, while Wazp3D's is float, so they cannot
     * share memory. It lives at the start of the GPU pool: the colour buffer is
     * the visible framebuffer, so the pool is free for depth and textures. */
    bytes = (uint32_t)large * (uint32_t)high * 2u;
    if (bytes > RIX_POOL_BYTES)
    {
        rix3d_zbuf = 0u;
        return 0;
    }

    rix3d_zbuf = rix_plat_pool_base();
    rix_set_reg(&rix3d_pkt, RIX_REG_DEPTH_BUFFER_ADDR, rix3d_zbuf);
    printf("[RIX3D] zbuffer %ux%u at 0x%08X\n", (unsigned)large, (unsigned)high,
           (unsigned)rix3d_zbuf);

    /* A depth buffer is full of whatever was in that memory until someone clears it, and the core
     * compares every fragment against it. The application clears its own buffer as part of the
     * frame, but only after drawing once: the board shows the first two frames painting nothing at
     * all - "fb before present: 0 of 19200" twice - and the third painting 1215 pixels. Everything
     * before that clear is rejected against depths left over from another program's lifetime.
     *
     * Far means one in the 16 bit depth scale the core compares, and it is what an empty buffer has
     * to say. */
    rix3d_clear_z(1.0f);
    return 1;
}

int rix3d_clear_z(float fz)
{
    /* Claims the clear only when there really is a hardware depth buffer, or the
     * software one would stay uncleared and every depth test would fail. */
    if (!rix3d_on || rix3d_zbuf == 0u)
    {
        return 0;
    }

    /* The depth buffer is 16 bit, so the float depth has to be scaled. Wazp3D
     * keeps z in the same range it compares against, 0..65535 in the software
     * path, and the core compares the raw 16 bit value. */
    {
        float v = fz * 65535.0f;
        uint32_t d;
        if (v < 0.0f) { v = 0.0f; }
        if (v > 65535.0f) { v = 65535.0f; }
        d = (uint32_t)v;
        rix_set_reg(&rix3d_pkt, RIX_REG_DEPTH_CLEAR_DEPTH, d);
        rix_framebuffer(&rix3d_pkt, rix3d_w * rix3d_h, RIX_FB_DEPTH | RIX_FB_MEMSET);
    }
    return 1;
}

int rix3d_set_clipping(uint16_t xmin, uint16_t xmax, uint16_t ymin, uint16_t ymax)
{
    if (!rix3d_on)
    {
        return 0;
    }

    rix_set_reg(&rix3d_pkt, RIX_REG_SCISSOR_START_XY, RIX_XY(xmin, ymin));
    rix_set_reg(&rix3d_pkt, RIX_REG_SCISSOR_END_XY, RIX_XY(xmax, ymax));
    rix3d_cfg.enable_scissor = 1;
    rix3d_cfg.scissor_start_x = xmin;
    rix3d_cfg.scissor_start_y = ymin;
    rix3d_cfg.scissor_end_x = xmax;
    rix3d_cfg.scissor_end_y = ymax;
    return 1;
}

int rix3d_set_state(const struct state3D *state)
{
    uint32_t features = 0u;
    uint32_t frag = 0u;
    uint32_t z, blend, te;

    if (!rix3d_on || state == 0)
    {
        return 0;
    }

    if (RIX3D_TRACE && !rix3d_hist_shown && rix3d_hist_n > 0u)
    {
        /* One dump of everything the uploader has been asked for, before any of it can be
         * confused with the rest of the log. bits is what decides RGBA5551 (>=32) or RGB565,
         * which is one bit per texel of colour: a 32 bit source taken as 24 comes out as bands
         * of the wrong colour. */
        uint32_t k;
        rix3d_hist_shown = 1u;
        for (k = 0u; k < rix3d_hist_n; ++k)
        {
            printf("[RIX3D] texhist %u: key=%p bits=%u %ux%u -> %s slot %d cfg 0x%03X %u pages\n",
                   (unsigned)k, rix3d_hist[k].key, (unsigned)rix3d_hist[k].bits,
                   (unsigned)rix3d_hist[k].w, (unsigned)rix3d_hist[k].h,
                   rix3d_hist[k].refused ? "REFUSED" : "ok",
                   (int)rix3d_hist[k].slot, (unsigned)rix3d_hist[k].cfg,
                   (unsigned)rix3d_hist[k].pages);
        }
    }

    /* Depth: Wazp3D packs the update flag and the compare function as
     * ZMODE(update, compare) = update * 8 + (compare - 1). */
    z = state->ZMode;
    /* The core writes nothing unless the colour mask is set. */
    frag |= RIX_COLOR_MASK_ALL;
    frag |= ((uint32_t)rix3d_zfunc[z & 7u]) << RIX_FRAG_DEPTH_FUNC_POS;
    if ((z >> 3) != 0u)
    {
        frag |= 1u << RIX_FRAG_DEPTH_MASK_POS;
    }
    rix3d_depth = (state->ZMode & 7u) == 7u ? 0 : 1; /* ALWAYS needs no test */
#if !RIX3D_KEEP_DEPTH_TEST
    /* Experiment: ignore the depth test. Wrong picture where triangles overlap, but it moves if
     * the depth buffer is what is freezing the frame. */
    rix3d_depth = 0;
    frag &= ~(1u << RIX_FRAG_DEPTH_MASK_POS);
#endif
    /* Which depth comparison the application asks for, once per change. If it asks for ALWAYS
     * there is no depth test by design and the order triangles go out in decides what is visible,
     * which is the one thing that explains a picture changing when only the order changed. */
    {
        static uint32_t last_z = 0xFFFFFFFFu, shown;
        if (state->ZMode != last_z && shown < 8u)
        {
            last_z = (uint32_t)state->ZMode;
            ++shown;
            printf("[RIX3D] zmode 0x%X compare %u update %u -> depth test %s\n",
                   (unsigned)state->ZMode, (unsigned)(state->ZMode & 7u) + 1u,
                   (unsigned)(state->ZMode >> 3), rix3d_depth ? "on" : "OFF (ALWAYS)");
        }
    }
    if (rix3d_depth)
    {
        features |= RIX_FEAT_DEPTH_TEST;
    }

    /* Blending: high nibble source factor, low nibble destination, both in W3D
     * numbering. BLENDREPLACE is 0x21, i.e. ONE / ZERO. */
    blend = state->BlendMode;
    /* 187 is not a factor pair: it is Wazp3D's own BLENDFASTALPHA marker ("187 is an unused
     * BlendMode", Wazp3D.h), which w3d_set_tex_states sets when it classifies a 32 bit texture
     * as alpha, and the software renderer answers with PixelsSrcAlpha_OneMinusSrcAlpha32fast.
     * Taking it as two factors gives SRC_ALPHA_SATURATE twice, so the whole model is painted
     * with a blend the application never asked for - CoW3D's cow came out tinted in bands that
     * follow its shape while its black logo stayed black. */
    if (blend == 187u)
    {
        blend = (uint32_t)(W3D_SRC_ALPHA * 16 + W3D_ONE_MINUS_SRC_ALPHA);
    }
    frag |= ((uint32_t)rix3d_blend[(blend >> 4) & 0xFu]) << RIX_FRAG_BLEND_S_POS;
    frag |= ((uint32_t)rix3d_blend[blend & 0xFu]) << RIX_FRAG_BLEND_D_POS;
    if (blend != 0u)
    {
        features |= RIX_FEAT_BLENDING;
    }

    /* Texture environment. DECAL and BLEND both become an interpolate; the
     * second operand differs but that is a refinement, not a blocker. */
    te = state->TexEnvMode;
    rix3d_texenv_mode = te;
    rix3d_blend_mode = blend;
    {
        uint32_t combine = RIX_TEXENV_MODULATE;
        if (te == W3D_REPLACE) { combine = RIX_TEXENV_REPLACE; }
        else if (te == W3D_DECAL) { combine = RIX_TEXENV_INTERPOLATE; }
        else if (te == W3D_MODULATE) { combine = RIX_TEXENV_MODULATE; }
        else if (te == W3D_BLEND) { combine = RIX_TEXENV_INTERPOLATE; }
#if RIX3D_TEX_PURE
        /* Last word on purpose: setting REPLACE before the chain above only meant the
         * application's own mode overwrote it again, so the switch did nothing. */
        combine = RIX_TEXENV_REPLACE;
#endif
        rix_set_reg(&rix3d_pkt, RIX_REG_TMU0_TEX_ENV,
                    (combine << RIX_TEXENV_COMBINE_RGB_POS) |
                    (combine << RIX_TEXENV_COMBINE_ALPHA_POS) |
                    (RIX3D_TEXENV_SRC0 << RIX_TEXENV_SRC_RGB0_POS) |
                    (RIX3D_TEXENV_SRC0 << RIX_TEXENV_SRC_A0_POS) |
                    (RIX_TEXSRC_PREVIOUS << RIX_TEXENV_SRC_RGB1_POS) |
                    (RIX_TEXSRC_PREVIOUS << RIX_TEXENV_SRC_A1_POS) |
                    /* the arguments, which the core needs or it saturates to white */
                    (RIX_TEXARGS_SRC_COLOR << RIX_TEXENV_OP_RGB0_POS) |
                    (RIX_TEXARGS_SRC_COLOR << RIX_TEXENV_OP_RGB1_POS) |
                    (RIX_TEXARGS_SRC_COLOR << RIX_TEXENV_OP_RGB2_POS));
        rix_set_reg(&rix3d_pkt, RIX_REG_TMU0_TEX_ENV_COLOR,
                    rix3d_rgba_word(state->EnvRGBA.b));
    }

    rix3d_cull = (uint32_t)state->CullingMode;
#if RIX3D_FLAT_COLOUR
    /* Flat shading: the whole primitive takes the current colour, exactly as the software
     * renderer does. Leaving the per vertex colours in place is what tints CoW3D's cow with
     * the position gradient the demo stores in them. */
    rix3d_flat = (state->UseGouraud == 0u) ? 1u : 0u;
    rix3d_flat_rgba[0] = state->CurrentRGBA.b[0];
    rix3d_flat_rgba[1] = state->CurrentRGBA.b[1];
    rix3d_flat_rgba[2] = state->CurrentRGBA.b[2];
    rix3d_flat_rgba[3] = state->CurrentRGBA.b[3];
#endif
    rix3d_tex_is = 1.0f;
    rix3d_tex_it = 1.0f;

    /* Bind the texture the state points at. A texture the core cannot sample (not
     * a power of two, too big, or no room in the pool) sends the whole primitive
     * back to the software renderer. */
    rix3d_cfg.tmu_enable[0] = 0;
    if (RIX3D_TEXTURES && state->UseTex)
    {
        const int slot = rix3d_tex_slot(state->ST);
        if (slot < 0)
        {
            return 0;
        }
        if (rix3d_bound != state->ST)
        {
            /* The core loads the pages into its texture memory as the list arrives and
             * parks in WAIT_FOR_IDLE; a triangle that samples them in the same packet
             * reads nothing and comes out white. So the load goes on its own and the
             * caller waits before drawing (see rix3d_draw_primitive). */
            uint32_t pages[RIX3D_TEX_MAX];
            uint32_t i;
            for (i = 0u; i < rix3d_texs[slot].pages; ++i)
            {
                pages[i] = rix_plat_pool_base() + RIX3D_TEX_OFF +
                           ((rix3d_texs[slot].page + i) * RIX_TEXTURE_PAGE_SIZE);
            }
            rix_set_reg(&rix3d_pkt, RIX_REG_TMU0_TEXTURE_CONFIG, rix3d_texs[slot].cfg);
            rix_texture_pages(&rix3d_pkt, 0u, pages, rix3d_texs[slot].pages);
            {
                /* Which texture gets bound, and which pages it is given. Two textures of the
                 * same size must land on different pages; if they do not, the second one
                 * overwrites the first and the application draws with the wrong image. */
                static uint32_t binds;
                if (RIX3D_TRACE && binds < 24u)
                {
                    ++binds;
                    printf("[RIX3D] bind %p slot %d: %ux%u cfg 0x%03X, %u pages 0x%08X..0x%08X\n",
                           state->ST, slot, (unsigned)rix3d_texs[slot].w,
                           (unsigned)rix3d_texs[slot].h, (unsigned)rix3d_texs[slot].cfg,
                           (unsigned)rix3d_texs[slot].pages, (unsigned)pages[0],
                           (unsigned)pages[rix3d_texs[slot].pages - 1u]);
                }
            }
            rix3d_bound = state->ST;
            rix3d_tex_dirty = 1u;
        }
        rix3d_tex_w = rix3d_texs[slot].w;
        rix3d_tex_h = rix3d_texs[slot].h;
        rix3d_tex_cfg = rix3d_texs[slot].cfg;
        /* Wazp3D hands over normalised coordinates already (measured uv0 = (0.1, 0.4) on a
         * 256x256 texture), so scaling them again by the size squeezed every triangle into
         * the corner of the texture and the whole model came out one flat colour. */
        rix3d_tex_is = 1.0f;
        rix3d_tex_it = 1.0f;
        features |= RIX_FEAT_TMU0;
        rix3d_cfg.tmu_enable[0] = 1;
    }

    /* Fog is not enabled yet: the core takes the factor from a 33 entry lookup table
     * that has to be streamed with OP_FOG_LUT_STREAM, and we never send it. With an
     * empty table the factor comes out as one, which turns every fragment into the fog
     * colour: that is the flat white over the whole silhouette. Send the table first,
     * then re-enable this. */
    rix3d_fog = state->UseFog ? 1u : 0u;
    if (0 && state->UseFog)
    {
        features |= RIX_FEAT_FOG;
        rix_set_reg(&rix3d_pkt, RIX_REG_FRAGMENT_FOG_COLOR,
                    rix3d_rgba_word(state->FogRGBA.b));
    }

    if (rix3d_cfg.enable_scissor)
    {
        features |= RIX_FEAT_SCISSOR;
    }

    rix_set_reg(&rix3d_pkt, RIX_REG_FEATURE_ENABLE, features);
    rix_set_reg(&rix3d_pkt, RIX_REG_FRAGMENT_PIPELINE, frag);
    return 1;
}

/* Fills the setup input from a Wazp3D vertex. w already is 1/w and u,v are not
 * divided, which is exactly what the core wants. */
static uint32_t rix3d_log2(uint32_t v)
{
    uint32_t r = 0u;
    while (v > 1u) { v >>= 1; ++r; }
    return r;
}

static int rix3d_tex_slot(const void *key)
{
    uint32_t i;
    for (i = 0u; i < RIX3D_TEX_ENTRIES; ++i)
    {
        if (rix3d_texs[i].key == key)
        {
            return (int)i;
        }
    }
    return -1;
}

/* Converts one texture to RGB565 (or RGBA5551 when it carries alpha) and drops it into the
 * pool. Returns the slot or
 * -1 when the core cannot sample it (size, shape or no room). */
static int rix3d_tex_upload(const void *key, const uint8_t *texels, uint32_t bits,
                            uint32_t w, uint32_t h)
{
    uint32_t useAlpha;
    int slot;
    uint32_t bytes, pixels, pages, i, x, y;
    uint16_t *dst;
    const uint8_t *src;
    /* Recorded before any early return: a refusal is as informative as an upload. */
    int hist = -1;

    if (rix3d_hist_n < RIX3D_HIST_MAX)
    {
        hist = (int)rix3d_hist_n++;
        rix3d_hist[hist].key = key;
        rix3d_hist[hist].bits = bits;
        rix3d_hist[hist].w = w;
        rix3d_hist[hist].h = h;
        rix3d_hist[hist].cfg = 0u;
        rix3d_hist[hist].pages = 0u;
        rix3d_hist[hist].refused = 1u;
        rix3d_hist[hist].slot = 0xFFFFFFFFu;
    }

    if (!rix3d_on || key == 0 || texels == 0 || w == 0u || h == 0u)
    {
        return -1;
    }
    /* The core needs a power of two per axis, and its texture buffer is 256. */
    if ((w & (w - 1u)) != 0u || (h & (h - 1u)) != 0u || w > RIX3D_TEX_MAX || h > RIX3D_TEX_MAX)
    {
        return -1;
    }

    /* Bytes per source pixel, straight from the format Wazp3D reports: 8 bit luminance, 16 bit
     * RGB565, 24 bit RGB and 32 bit RGBA all reach here. */
    bytes = (bits >= 32u) ? 4u : ((bits >= 24u) ? 3u : ((bits >= 16u) ? 2u : 1u));
    pixels = w * h;
    pages = ((pixels * 2u) + (RIX_TEXTURE_PAGE_SIZE - 1u)) / RIX_TEXTURE_PAGE_SIZE;
    if (pages > 0x7FFFu || (rix3d_tex_next + pages) * RIX_TEXTURE_PAGE_SIZE > (RIX_POOL_BYTES - RIX3D_TEX_OFF))
    {
        return -1;
    }

    slot = rix3d_tex_slot(key);
    if (slot < 0)
    {
        for (i = 0u; i < RIX3D_TEX_ENTRIES; ++i)
        {
            if (rix3d_texs[i].key == 0)
            {
                slot = (int)i;
                rix3d_texs[i].key = key;
                rix3d_texs[i].page = rix3d_tex_next;
                rix3d_texs[i].pages = pages;
                rix3d_tex_next += pages;
                break;
            }
        }
        if (slot < 0)
        {
            return -1;
        }
    }

    rix3d_texs[slot].w = w;
    rix3d_texs[slot].h = h;
    rix3d_texs[slot].bits = bits;
    {
#if RIX3D_TEXCFG_MINUS_ONE
        const uint32_t wl = (rix3d_log2(w) > 0u) ? (rix3d_log2(w) - 1u) : 0u;
        const uint32_t hl = (rix3d_log2(h) > 0u) ? (rix3d_log2(h) - 1u) : 0u;
#else
        const uint32_t wl = rix3d_log2(w);
        const uint32_t hl = rix3d_log2(h);
#endif
        rix3d_texs[slot].cfg = (wl << RIX_TEXCFG_WIDTH_POS) |
                               (hl << RIX_TEXCFG_HEIGHT_POS) |
#if RIX3D_TEX_FILTER
                               (1u << RIX_TEXCFG_MAG_FILTER_POS) |
                               (1u << RIX_TEXCFG_MIN_FILTER_POS) |
#endif
                               (((bits >= 32u) ? RIX_TEXFMT_RGBA5551 : RIX_TEXFMT_RGB565)
                                << RIX_TEXCFG_FORMAT_POS);
    }

    dst = (uint16_t *)rix_plat_cpu_ptr(rix_plat_pool_base() + RIX3D_TEX_OFF +
                                  (rix3d_texs[slot].page * RIX_TEXTURE_PAGE_SIZE));
    src = texels;
    useAlpha = (bits >= 32u) ? 1u : 0u;
#if RIX3D_TEX_DEBUG_PATTERN
#if RIX3D_TEX_DEBUG_PATTERN == 2
    /* The texel carries its own coordinates: red holds x, green holds y - in the format the
     * texture is actually going up in, so the picture says which texel reached the sampler
     * instead of only whether it looks plausible. Opaque, so nothing can be discarded. */
    for (y = 0u; y < h; ++y)
    {
        for (x = 0u; x < w; ++x)
        {
            uint32_t v;

            if (useAlpha)
            {
                v = (((x >> 3) << 11) | ((y >> 2) << 6) | 1u);
            }
            else
            {
                v = (((x & 0xF8u) << 8) | ((y & 0xFCu) << 3));
#if RIX3D_TEX_SWAP
                v = ((v >> 8) & 0xFFu) | ((v & 0xFFu) << 8);
#endif
            }
            *dst++ = (uint16_t)v;
        }
    }
    src = texels;
#else
    /* Four quadrants of pure colour, so the picture itself says what is wrong:
     * the quadrants in the right place means the mapping is fine, and the colours in the
     * right quadrant means the channel order is fine. */
    for (y = 0u; y < h; ++y)
    {
        for (x = 0u; x < w; ++x)
        {
            uint32_t v;
            if (y < (h / 2u))
            {
                v = (x < (w / 2u)) ? 0xF800u : 0x07E0u;   /* red, green */
            }
            else
            {
                v = (x < (w / 2u)) ? 0x001Fu : 0xFFFFu;   /* blue, white */
            }
#if RIX3D_TEX_SWAP
            v = ((v >> 8) & 0xFFu) | ((v & 0xFFu) << 8);
#endif
            *dst++ = (uint16_t)v;
        }
    }
    src = texels;
#endif
#else
    for (y = 0u; y < h; ++y)
    {
        for (x = 0u; x < w; ++x)
        {
            uint32_t v565;
            /* A texture with alpha goes up as RGBA5551, the only alpha format the core has that
             * keeps five bits of colour: without it every translucent surface is drawn opaque,
             * because RGB565 has no alpha to give. */
            if (bits <= 8u)
            {
                /* Luminance or a palette index: the only honest reading without the palette. */
                const uint32_t l = src[0];
                v565 = rix_swap16((uint16_t)(((l >> 3) << 11) | ((l >> 2) << 5) | (l >> 3)));
            }
            else if (bits < 24u)
            {
                /* Already RGB565 in the application's buffer. The application is a 68k one, so
                 * the word is big endian in guest memory; the fabric takes little endian 16 bit
                 * texels (the same order BigMig writes with a3d_wle16). Exactly one conversion,
                 * done here by reading the guest's two bytes the way the guest wrote them. */
                v565 = rix_swap16((uint16_t)(((uint32_t)src[0] << 8) | (uint32_t)src[1]));
            }
            else if (useAlpha)
            {
#if RIX3D_5551_SWEEP
                /* Four quadrants of pure red, one candidate packing each, applied to 32 bit
                 * textures only so the 565 path keeps drawing its real colour in the same frame.
                 * The quadrant that comes out red names the layout; the others land on some other
                 * colour, which is the point. The storage byte order is the one 565 has proven. */
                {
                    const unsigned q = ((x >= (w / 2u)) ? 1u : 0u) | ((y >= (h / 2u)) ? 2u : 0u);
                    const uint32_t a1 = 1u, r5 = 31u;

                    switch (q)
                    {
                    case 0u:  v565 = (a1 << 0)  | (r5 << 1)  | (0u << 6)  | (0u << 11); break;
                    case 1u:  v565 = (a1 << 15) | (r5 << 10) | (0u << 5)  | (0u << 0);  break;
                    case 2u:  v565 = (a1 << 0)  | (r5 << 11) | (0u << 6)  | (0u << 1);  break;
                    default:  v565 = (a1 << 15) | (r5 << 0)  | (0u << 5)  | (0u << 10); break;
                    }
                    v565 = ((v565 >> 8) & 0xFFu) | ((v565 & 0xFFu) << 8);
                    *dst++ = (uint16_t)v565;
                    src += bytes;
                    continue;
                }
#endif
                /* RGBA5551 exactly as the sampler decodes it (TextureBuffer.v): alpha at bit 0,
                 * red at 1..5, green at 6..10, blue at 11..15 - the colour shifted up one place
                 * compared with 565, which starts at bit 0.
                 *
                 * This is where two sessions went: the word used to be packed in the 565 shape and
                 * the alpha forced into bit zero afterwards, and in that shape bit zero is the
                 * least significant bit of red. So the alpha overwrote a colour bit and there was
                 * no alpha anywhere the sampler looks, which is why the colour came out in bands
                 * and the mask never cut. Nothing to force now: it is placed, not patched. */
                v565 = rix_rgba5551_word(src[0], src[1], src[2], src[3]);
            }
            else
            {
                /* One builder for the 565 word, the same one the host test checks
                 * (wazp3d/rix_texfmt.h): red in the high bits and the two bytes exchanged, which
                 * is the order the board draws correctly and the same one the RGBA5551 branch
                 * above gets from rix_rgba5551_word(). This branch used to build the word without
                 * the exchange while 5551 did it, so a 24 bit texture and a 32 bit one landed in
                 * DDR with opposite byte orders - and the 3D image came out with its colours
                 * swapped while the 2D screen, written by the 68k, was fine. */
                v565 = rix_rgb565_word((uint8_t)src[0], (uint8_t)src[1], (uint8_t)src[2]);
            }
            /* Every branch above now leaves the word with its two bytes already exchanged - the
             * 5551 and 565 builders in rix_texfmt.h do it, and the 8 and 16 bit branches call
             * rix_swap16 themselves. Do not swap again here. */
            *dst++ = (uint16_t)v565;
            src += bytes;
        }
    }
#endif

    /* The GPU reads this through HP3: push it out of the caches first. */
    rtg_hal_flush_cache((uintptr_t)dst - (pixels * 2u), pixels * 2u);

    {
        static uint32_t logged;
        if (RIX3D_TRACE && logged < 24u)
        {
            const uint8_t *in = texels;
            const uint16_t *out = (const uint16_t *)((const uint8_t *)dst - pixels * 2u);
            ++logged;
            printf("[RIX3D] tex bytes: %02X %02X %02X %02X %02X %02X %02X %02X  (stride %u, %s)\n",
                   in[0], in[1], in[2], in[3], in[4], in[5], in[6], in[7],
                   (unsigned)bytes, (bits >= 32u) ? "RGBA" : "RGB");
            printf("[RIX3D] tex %ux%u bits=%u as %s key=%p slot %d -> %u pages, cfg 0x%03X, pool pages %u..%u\n",
                   (unsigned)w, (unsigned)h, (unsigned)bits,
                   useAlpha ? "5551" : "565 ", key, slot, (unsigned)pages,
                   (unsigned)rix3d_texs[slot].cfg, (unsigned)rix3d_texs[slot].page,
                   (unsigned)(rix3d_texs[slot].page + pages - 1u));
            printf("[RIX3D] tex in  %02X%02X%02X %02X%02X%02X %02X%02X%02X out %04X %04X %04X page0=0x%08X\n",
                   in[0], in[1], in[2], in[3], in[4], in[5], in[6], in[7], in[8],
                   out[0], out[1], out[2],
                   (unsigned)(rix_plat_pool_base() + RIX3D_TEX_OFF +
                              (rix3d_texs[slot].page * RIX_TEXTURE_PAGE_SIZE)));

            /* The source and the pool at three texels spread over the texture. The first few
             * texels printing right proves nothing about the other 65533, and the whole picture
             * depends on the pool holding the drawing. */
            {
                uint32_t sp;
                for (sp = 0u; sp < 3u; ++sp)
                {
                    const uint32_t tx = 64u + (sp * 64u);
                    const uint32_t ty = 64u + (sp * 64u);
                    const uint32_t idx = (ty * w) + tx;
                    const uint8_t *s8 = texels + (idx * bytes);
                    const uint16_t *o16 = (const uint16_t *)((const uint8_t *)dst - pixels * 2u);

                    printf("[RIX3D] tex at (%3u,%3u): src %02X%02X%02X%02X pool 0x%04X\n",
                           (unsigned)tx, (unsigned)ty, s8[0], s8[1], s8[2],
                           (bytes > 3u) ? s8[3] : 0u, (unsigned)o16[idx]);
                }
            }
        }
    }
    rix3d_bound = 0;
    if (hist >= 0)
    {
        rix3d_hist[hist].cfg = rix3d_texs[slot].cfg;
        rix3d_hist[hist].pages = rix3d_texs[slot].pages;
        rix3d_hist[hist].refused = 0u;
        rix3d_hist[hist].slot = (uint32_t)slot;
    }
    return slot;
}

int rix3d_create_texture(const void *key, const uint8_t *texels, uint32_t bits,
                         uint32_t w, uint32_t h)
{
    return (rix3d_tex_upload(key, texels, bits, w, h) >= 0) ? 1 : 0;
}

int rix3d_update_texture(const void *key, const uint8_t *texels, uint32_t bits,
                         uint32_t w, uint32_t h)
{
    return (rix3d_tex_upload(key, texels, bits, w, h) >= 0) ? 1 : 0;
}

int rix3d_ensure_texture(const void *key, const uint8_t *texels, uint32_t bits,
                         uint32_t w, uint32_t h)
{
    const int slot = rix3d_tex_slot(key);

    /* Only a texture that really holds pages counts as loaded. A slot created before Wazp3D
     * had the texels has none, and returning early on it left the texture empty for good: the
     * core then samples whatever page was left in its memory, which is the previous texture. */
    /* A slot only counts as loaded for the texture it was loaded with. Matching on the pointer
     * alone is not enough: Wazp3D's heap hands the same address out again as soon as a texture is
     * freed, and a stale slot then makes the new texture draw with the dead one's pages. */
    if (slot >= 0 && rix3d_texs[slot].pages != 0u &&
        rix3d_texs[slot].w == w && rix3d_texs[slot].h == h && rix3d_texs[slot].bits == bits)
    {
        return 1;
    }
    return (rix3d_tex_upload(key, texels, bits, w, h) >= 0) ? 1 : 0;
}

int rix3d_texture_pages(const void *key, uint32_t *pages, uint32_t max)
{
    const int slot = rix3d_tex_slot(key);
    uint32_t i;

    if (slot < 0 || pages == 0 || max < rix3d_texs[slot].pages)
    {
        return 0;
    }
    for (i = 0u; i < rix3d_texs[slot].pages; ++i)
    {
        pages[i] = rix_plat_pool_base() + RIX3D_TEX_OFF +
                   ((rix3d_texs[slot].page + i) * RIX_TEXTURE_PAGE_SIZE);
    }
    return (int)rix3d_texs[slot].pages;
}

void rix3d_free_texture(const void *key)
{
    const int slot = rix3d_tex_slot(key);
    if (slot >= 0)
    {
        rix3d_texs[slot].key = 0;
        rix3d_texs[slot].pages = 0u;
        if (rix3d_bound == key)
        {
            rix3d_bound = 0;
        }
    }
}


/* The range of texture coordinates seen in one frame: if the model only uses the lower left
 * quarter of the texture this says so, and the factor of two stops being a guess. */
static void rix3d_uv_track(const struct point3D *p)
{
    if (p->u.f < rix3d_uvmin[0]) { rix3d_uvmin[0] = p->u.f; }
    if (p->u.f > rix3d_uvmax[0]) { rix3d_uvmax[0] = p->u.f; }
    if (p->v.f < rix3d_uvmin[1]) { rix3d_uvmin[1] = p->v.f; }
    if (p->v.f > rix3d_uvmax[1]) { rix3d_uvmax[1] = p->v.f; }
    if (rix3d_uvn < 0xFFFFFFFFu) { rix3d_uvn++; }
}

#if RIX3D_ENGINE
/* One Wazp3D vertex as the engine takes it. The attributes are the ones this backend already
 * sends: normalised u/v, and the primitive's flat colour when the state asks for flat shading.
 * w3d_bridge.c puts the whole thing in homogeneous space, which is the only new step. */
static void rix3d_engine_vertex(w3d_engine_vertex_t *o, const struct point3D *p)
{
    w3d_screen_vertex_t s;

    s.x = p->x.f;
    s.y = p->y.f;
    s.z = p->z.f;
    s.w = p->w.f;
    if (p->w.f < rix3d_wmin) { rix3d_wmin = p->w.f; }
    if (p->w.f > rix3d_wmax) { rix3d_wmax = p->w.f; }
    if (p->w.f <= RIX3D_ENGINE_NEAR_EPS) { ++rix3d_wbehind; }
    ++rix3d_wn;
    if (p->z.f < rix3d_zmin) { rix3d_zmin = p->z.f; }
    if (p->z.f > rix3d_zmax) { rix3d_zmax = p->z.f; }
    {
        const float depth = p->z.f * p->w.f;
        if (depth > 1.0f) { ++rix3d_zover; }
    }
    /* Wazp3D divides u/v by the texture size before handing them over
     * (warp3d.c: uresize = 1.0f / large), so they arrive normalised. */
    s.u = p->u.f * rix3d_tex_is * RIX3D_TEX_UV_MUL;
    s.v = p->v.f * rix3d_tex_it * RIX3D_TEX_UV_MUL;
#if RIX3D_FLAT_COLOUR
    /* Flat shading: one colour for the whole primitive (see rix3d_set_state). */
    if (rix3d_flat)
    {
        s.rgba[0] = rix3d_flat_rgba[0];
        s.rgba[1] = rix3d_flat_rgba[1];
        s.rgba[2] = rix3d_flat_rgba[2];
        s.rgba[3] = rix3d_flat_rgba[3];
    }
    else
#endif
    {
        s.rgba[0] = p->RGBA.b[0];
        s.rgba[1] = p->RGBA.b[1];
        s.rgba[2] = p->RGBA.b[2];
        s.rgba[3] = p->RGBA.b[3];
    }

    rix3d_uv_track(p);
    w3d_bridge_vertex(o, &s);
}
#else
static void rix3d_build(rix3d_vtx_t *o, const struct point3D *p)
{
    float wmul = 1.0f;

    o->x = p->x.f;
    /* Wazp3D draws top down; the core stores the framebuffer bottom up
     * (Rasterizer.v writes row H-1-y), so the y is flipped here. */
    o->y = (rix3d_h > 0u) ? ((float)(rix3d_h - 1u) - p->y.f) : p->y.f;
    o->z = p->z.f;
    o->w = p->w.f;
#if RIX3D_Q_RECIP
    o->q = (p->w.f != 0.0f) ? (1.0f / p->w.f) : 0.0f;
#else
    o->q = p->w.f;
#endif
    /* Wazp3D divides u/v by the texture size before handing them over
     * (warp3d.c: uresize = 1.0f / large), so they arrive normalised. */
#if RIX3D_TEX_PREMUL_W == 1
    wmul = p->w.f;
#elif RIX3D_TEX_PREMUL_W == 2
    wmul = (p->w.f != 0.0f) ? (1.0f / p->w.f) : 1.0f;
#endif
    o->s = p->u.f * rix3d_tex_is * RIX3D_TEX_UV_MUL * wmul;
    o->t = p->v.f * rix3d_tex_it * RIX3D_TEX_UV_MUL * wmul;
    /* The core divides every interpolated attribute by q, the colour included
     * (AttributeInterpolator.v: step_7_color_r = interp(color_r) * recip(interp(q))), so the
     * colour goes out scaled by the same factor as s and t or the fragment ends up tinted by the
     * depth: that is the banded colour over CoW3D's untextured geometry. */
#if RIX3D_FLAT_COLOUR
    /* Flat shading: one colour for the whole primitive (see rix3d_set_state). */
    if (rix3d_flat)
    {
        o->r = (float)rix3d_flat_rgba[0] * (1.0f / 255.0f) * wmul;
        o->g = (float)rix3d_flat_rgba[1] * (1.0f / 255.0f) * wmul;
        o->b = (float)rix3d_flat_rgba[2] * (1.0f / 255.0f) * wmul;
        o->a = (float)rix3d_flat_rgba[3] * (1.0f / 255.0f) * wmul;
    }
    else
#endif
    {
        o->r = (float)p->RGBA.b[0] * (1.0f / 255.0f) * wmul;
        o->g = (float)p->RGBA.b[1] * (1.0f / 255.0f) * wmul;
        o->b = (float)p->RGBA.b[2] * (1.0f / 255.0f) * wmul;
        o->a = (float)p->RGBA.b[3] * (1.0f / 255.0f) * wmul;
    }

    rix3d_uv_track(p);
}
#endif

/* Three of them into a descriptor, and off to the core. */
static void rix3d_send(const rix3d_vtx_t *v)
{
    rix_tri_in_t in;
    rix_tri_t desc;
    int k;

    memset(&in, 0, sizeof(in));
    for (k = 0; k < 3; ++k)
    {
        in.vertex[k][0] = v[k].x;
        in.vertex[k][1] = v[k].y;
        /* The core interpolates vertex[2] and vertex[3] and divides one by the other, and the
         * contract in rix_setup.h is vertex[3] = 1/w, vertex[2] = z/w, so what it compares is the
         * eye depth z.
         *
         * Measured on the board: the application sends z = 1/w (its z range 0.118..0.681 is
         * exactly 1/w for the w range 1.467..8.434). Sending that as vertex[2] alongside q = 1/w
         * as vertex[3] makes the core compute (1/w)/(1/w) = 1 at every vertex and every pixel, so
         * the depth buffer compares a constant with itself: there is no depth test at all and the
         * order triangles are submitted in decides what stays visible. Multiplying by q puts the
         * real quantity in vertex[2] - z/w = (1/w)*(1/w)/(1/w) = 1/w - which is a depth in 0..1
         * and the one the 16 bit buffer can hold. */
#if RIX3D_DEPTH_Q
        in.vertex[k][2] = v[k].z * v[k].q;
#else
        in.vertex[k][2] = v[k].z;
#endif
        in.vertex[k][3] = v[k].q;
        in.color[k][0] = v[k].r;
        in.color[k][1] = v[k].g;
        in.color[k][2] = v[k].b;
        in.color[k][3] = v[k].a;
        in.tex[0][k][0] = v[k].s;
        in.tex[0][k][1] = v[k].t;
        in.tex[0][k][2] = 0.0f;
        in.tex[0][k][3] = v[k].q;
    }

    if (rix_tri_setup(&desc, &in, &rix3d_cfg) == RIX_SETUP_OK)
    {
        rix_triangle(&rix3d_pkt, &desc);
    }
    else
    {
        ++rix3d_dropped;
    }
}

#if RIX3D_ENGINE
/* One triangle back from the engine: screen space, attributes already divided the way the core
 * wants them, and only in front of the eye. It becomes the same descriptor as before. */
static void rix3d_eng_emit(void *ctx, const w3d_engine_out_t *t)
{
    rix3d_vtx_t v[3];
    int k;

    (void)ctx;

    {
        /* The geometry as the core will receive it, and its area. A frame that lands as one pixel
         * per triangle means every triangle arrives with no area, and this is the last place that
         * can be measured: these three vertices are what goes into the descriptor. If the areas
         * here are healthy, the collapse is after this point and no longer in the geometry. */
        static uint32_t _em;
        if (RIX3D_TRACE && _em < 8u)
        {
            const float ax = t->x[1] - t->x[0], ay = t->y[1] - t->y[0];
            const float bx = t->x[2] - t->x[0], by = t->y[2] - t->y[0];
            float area = (ax * by) - (ay * bx);

            if (area < 0.0f)
            {
                area = -area;
            }
            area *= 0.5f;
            ++_em;
            printf("[RIX3D] emit %u: (%.1f,%.1f) (%.1f,%.1f) (%.1f,%.1f) area %.2f\n",
                   (unsigned)_em, (double)t->x[0], (double)t->y[0],
                   (double)t->x[1], (double)t->y[1],
                   (double)t->x[2], (double)t->y[2], (double)area);
        }
    }

    for (k = 0; k < 3; ++k)
    {
        v[k].x = t->x[k];
        v[k].y = t->y[k];
        v[k].z = t->z[k];
        v[k].w = t->q[k];
        v[k].q = t->q[k];
        v[k].s = t->s[k];
        v[k].t = t->t[k];
        v[k].r = t->r[k];
        v[k].g = t->g[k];
        v[k].b = t->b[k];
        v[k].a = t->a[k];
    }

    /* The winding is only worth reading on this side of the eye plane: a triangle that crosses it
     * arrives with its projection mirrored, so its screen area has the opposite sign and the test
     * would throw away exactly the triangles the clip just saved. The engine hands y over already
     * pointing down for the core, and that reverses the area again, so counter clockwise is the
     * positive one here - the same decision the old path made on unflipped coordinates. */
    if (rix3d_cull <= 1u)
    {
        const float area = (v[1].x - v[0].x) * (v[2].y - v[0].y) -
                           (v[2].x - v[0].x) * (v[1].y - v[0].y);
        const int ccw = (area > 0.0f) ? 1 : 0;
        if (((rix3d_cull == 1u) && !ccw) || ((rix3d_cull == 0u) && ccw))
        {
            ++rix3d_culled;
            return;
        }
    }

    rix3d_send(v);
    ++rix3d_tris;

    /* The packet has to go out as it fills: the FIFO takes a few hundred words at a time and
     * holding them back only delays the frame. */
    if (rix3d_pkt.count >= 320u)
    {
        rix_pkt_flush(&rix3d_pkt);
    }
}
#endif

static void rix3d_emit(const struct point3D *a, const struct point3D *b,
                       const struct point3D *c)
{
#if RIX3D_ENGINE
    /* No culling here: it happens in the emit callback, once the triangle is in front of the eye
     * plane and its winding means something (see rix3d_eng_emit). */
    rix3d_triangle(a, b, c);
#else
    if (rix3d_cull <= 1u)
    {
        const float area = (b->x.f - a->x.f) * (c->y.f - a->y.f) -
                           (c->x.f - a->x.f) * (b->y.f - a->y.f);
        const int ccw = (area < 0.0f) ? 1 : 0;
        if (((rix3d_cull == 1u) && !ccw) || ((rix3d_cull == 0u) && ccw))
        {
            ++rix3d_culled;
            return;
        }
    }
    rix3d_triangle(a, b, c);
#endif
}

/* A triangle that crosses the plane of the eye cannot be sent as it is: its projection is
 * mirrored, so the setup either throws it away whole or draws it inverted - that is what leaves
 * the holes when the model turns. With the engine in the way it is cut against the eye plane in
 * homogeneous space and comes out as one or two triangles that are entirely in front. */
static void rix3d_triangle(const struct point3D *a, const struct point3D *b,
                           const struct point3D *c)
{
    /* A triangle with a vertex far outside the window draws as a sliver across the picture, and it
     * cannot come from the engine: it reconstructs the homogeneous vertex from what it is given, so
     * the projected position is the one the application computed. If one appears, the interesting
     * question is which vertex and what w it carries, so say it out loud the first few times. */
    if (RIX3D_TRACE && rix3d_w > 0u && rix3d_h > 0u)
    {
        const float lim_x = 2.0f * (float)rix3d_w;
        const float lim_y = 2.0f * (float)rix3d_h;
        const int wild = (a->x.f < -lim_x) || (a->x.f > lim_x) ||
                         (b->x.f < -lim_x) || (b->x.f > lim_x) ||
                         (c->x.f < -lim_x) || (c->x.f > lim_x) ||
                         (a->y.f < -lim_y) || (a->y.f > lim_y) ||
                         (b->y.f < -lim_y) || (b->y.f > lim_y) ||
                         (c->y.f < -lim_y) || (c->y.f > lim_y);
        static uint32_t wild_shown;
        if (wild && wild_shown < 8u)
        {
            ++wild_shown;
            printf("[RIX3D] wild tri: (%.0f,%.0f,w%.3f) (%.0f,%.0f,w%.3f) (%.0f,%.0f,w%.3f)\n",
                   (double)a->x.f, (double)a->y.f, (double)a->w.f,
                   (double)b->x.f, (double)b->y.f, (double)b->w.f,
                   (double)c->x.f, (double)c->y.f, (double)c->w.f);
        }
    }

#if RIX3D_ENGINE
    w3d_engine_vertex_t v[3];

    rix3d_engine_vertex(&v[0], a);
    rix3d_engine_vertex(&v[1], b);
    rix3d_engine_vertex(&v[2], c);
    w3d_engine_tri(&rix3d_eng, v);
#else
    rix3d_build(&rix3d_sort[rix3d_sort_n][0], a);
    rix3d_build(&rix3d_sort[rix3d_sort_n][1], b);
    rix3d_build(&rix3d_sort[rix3d_sort_n][2], c);
    ++rix3d_sort_n;

    if (rix3d_sort_n == RIX3D_SORT_MAX)
    {
        rix3d_sort_flush();
    }
#endif
}

/* The core only rasterises triangles, and there is no software renderer behind this path any
 * more, so lines and points become triangles here: a quad along the segment for a line, a square
 * for a point. Anything else would mean the primitive silently disappears. */
static void rix3d_quad(const struct point3D *a, const struct point3D *b,
                       const struct point3D *c, const struct point3D *d)
{
    rix3d_emit(a, b, c);
    rix3d_emit(a, c, d);
}

static void rix3d_line(const struct point3D *a, const struct point3D *b, float half)
{
    float dx = b->x.f - a->x.f;
    float dy = b->y.f - a->y.f;
    float len = (dx * dx) + (dy * dy);
    float nx, ny;
    struct point3D p0, p1, p2, p3;

    if (len < 1e-6f)
    {
        return;
    }
    /* One square root here, on lines only: the engine will fold this into the vertex transform. */
    len = __builtin_sqrtf(len);
    nx = (-dy / len) * half;
    ny = (dx / len) * half;

    p0 = *a; p1 = *a; p2 = *b; p3 = *b;
    p0.x.f = a->x.f + nx; p0.y.f = a->y.f + ny;
    p1.x.f = a->x.f - nx; p1.y.f = a->y.f - ny;
    p2.x.f = b->x.f - nx; p2.y.f = b->y.f - ny;
    p3.x.f = b->x.f + nx; p3.y.f = b->y.f + ny;
    rix3d_quad(&p0, &p1, &p2, &p3);
}

static void rix3d_point(const struct point3D *a, float half)
{
    struct point3D p0 = *a, p1 = *a, p2 = *a, p3 = *a;

    p0.x.f = a->x.f - half; p0.y.f = a->y.f - half;
    p1.x.f = a->x.f + half; p1.y.f = a->y.f - half;
    p2.x.f = a->x.f + half; p2.y.f = a->y.f + half;
    p3.x.f = a->x.f - half; p3.y.f = a->y.f + half;
    rix3d_quad(&p0, &p1, &p2, &p3);
}

int rix3d_draw_primitive(const struct point3D *p, uint32_t count, uint32_t primitive)
{
    uint32_t i;

    if (!rix3d_on || p == 0 || count == 0u || rix3d_fb == 0u)
    {
        return 0;
    }
    if (rix3d_depth && rix3d_zbuf == 0u)
    {
        /* No depth buffer allocated: draw without the test rather than drop the primitive. */
        rix3d_depth = 0;
    }

    /* Entry and exit, because on the board one log stopped with the second draw announced and
     * nothing behind it - neither the periodic lines nor a single ACK from the 68k, which is
     * waiting for a status that never comes. Two lines say whether this call returns at all. */
    {
        static int _io;
        if (RIX3D_TRACE && _io < 16)
        {
            ++_io;
            /* The state the core will draw this primitive with, printed per call and not once:
             * the fault being chased is a first frame that is right and a second one that is not,
             * and the only thing that changes between them is the state the application sets in
             * between. The blend mode was the one nobody traced. */
            printf("[RIX3D] engine in %d n=%u prim=%u pkt=%u blend=%u texenv=%u depth=%u\n",
                   _io, (unsigned)count, (unsigned)primitive, (unsigned)rix3d_pkt.count,
                   (unsigned)rix3d_blend_mode, (unsigned)rix3d_texenv_mode,
                   (unsigned)rix3d_depth);
        }
    }

    if (rix3d_tex_dirty)
    {
        /* Hand over the texture and come back once the core has it loaded. */
        rix_pkt_flush(&rix3d_pkt);
        rix_wait_idle();
        rix3d_tex_dirty = 0u;
    }

    {
        /* One look at what actually reaches the core. If the picture is wrong, this
         * says whether the vertices, the colours or the texture coordinates are. */
        static int shown;
        if (RIX3D_TRACE && !shown && count >= 3u)
        {
            shown = 1;
            printf("[RIX3D] tri0: v0=(%.1f,%.1f,%.2f,%.3f) v1=(%.1f,%.1f) v2=(%.1f,%.1f)\n",
                   (double)p[0].x.f, (double)p[0].y.f, (double)p[0].z.f, (double)p[0].w.f,
                   (double)p[1].x.f, (double)p[1].y.f, (double)p[2].x.f, (double)p[2].y.f);
            printf("[RIX3D] tri0: c0=(%.2f,%.2f,%.2f,%.2f) uv0=(%.4f,%.4f) w=%.6f tex=%ux%u cfg=0x%03X\n",
                   (double)p[0].RGBA.b[0] / 255.0, (double)p[0].RGBA.b[1] / 255.0,
                   (double)p[0].RGBA.b[2] / 255.0, (double)p[0].RGBA.b[3] / 255.0,
                   (double)p[0].u.f, (double)p[0].v.f, (double)p[0].w.f,
                   (unsigned)rix3d_tex_w, (unsigned)rix3d_tex_h, (unsigned)rix3d_tex_cfg);
            printf("[RIX3D] tri0: what the core gets s=%.4f t=%.4f q=%.6f  (ratio s/q=%.4f)\n",
                   (double)(p[0].u.f * rix3d_tex_is * RIX3D_TEX_UV_MUL *
                            ((RIX3D_TEX_PREMUL_W == 1) ? p[0].w.f :
                             ((RIX3D_TEX_PREMUL_W == 2) ? (1.0f / p[0].w.f) : 1.0f))),
                   (double)(p[0].v.f * rix3d_tex_it * RIX3D_TEX_UV_MUL *
                            ((RIX3D_TEX_PREMUL_W == 1) ? p[0].w.f :
                             ((RIX3D_TEX_PREMUL_W == 2) ? (1.0f / p[0].w.f) : 1.0f))),
#if RIX3D_Q_RECIP
                   (double)(1.0f / p[0].w.f),
#else
                   (double)p[0].w.f,
#endif
                   (double)p[0].u.f);
            printf("[RIX3D] tri0: flat rgba %u %u %u %u  (the colour every vertex is sent)\n",
                   (unsigned)rix3d_flat_rgba[0], (unsigned)rix3d_flat_rgba[1],
                   (unsigned)rix3d_flat_rgba[2], (unsigned)rix3d_flat_rgba[3]);
            printf("[RIX3D] tri0: fb=0x%08X zbuf=0x%08X %ux%u texenv=%u blend=%u flat=%u\n",
                   (unsigned)rix3d_fb, (unsigned)rix3d_zbuf,
                   (unsigned)rix3d_w, (unsigned)rix3d_h,
                   (unsigned)rix3d_texenv_mode, (unsigned)rix3d_blend_mode,
                   (unsigned)rix3d_flat);
            printf("[RIX3D] tri0: fog=%u fogrgba=%02X%02X%02X%02X\n",
                   (unsigned)rix3d_fog, p[0].RGBA.b[0], 0, 0, 0);
        }
    }

    /* Only filled primitives go to the core. Points and lines have no
     * equivalent, so the caller keeps them on the software renderer. */
    switch (primitive)
    {
    case W3D_PRIMITIVE_TRIANGLES:
        for (i = 0u; (i + 2u) < count; i += 3u)
        {
            rix3d_emit(&p[i], &p[i + 1u], &p[i + 2u]);
        }
        break;

    case W3D_PRIMITIVE_LINES:
        for (i = 0u; (i + 1u) < count; i += 2u)
        {
            rix3d_line(&p[i], &p[i + 1u], 0.5f);
        }
        break;

    case W3D_PRIMITIVE_LINESTRIP:
        for (i = 0u; (i + 1u) < count; ++i)
        {
            rix3d_line(&p[i], &p[i + 1u], 0.5f);
        }
        break;

    case W3D_PRIMITIVE_POINTS:
        for (i = 0u; i < count; ++i)
        {
            rix3d_point(&p[i], 0.5f);
        }
        break;

    case W3D_PRIMITIVE_TRIFAN:
        for (i = 0u; (i + 2u) < count; ++i)
        {
            rix3d_emit(&p[0], &p[i + 1u], &p[i + 2u]);
        }
        break;

    case W3D_PRIMITIVE_TRISTRIP:
        for (i = 0u; (i + 2u) < count; ++i)
        {
            if ((i & 1u) == 0u)
            {
                rix3d_emit(&p[i], &p[i + 1u], &p[i + 2u]);
            }
            else
            {
                rix3d_triangle(&p[i + 1u], &p[i], &p[i + 2u]);
            }
        }
        break;

    case W3D_PRIMITIVE_POLYGON:
        for (i = 1u; (i + 1u) < count; ++i)
        {
            rix3d_emit(&p[0], &p[i], &p[i + 1u]);
        }
        break;

    default:
        return 0;
    }


    ++rix3d_prims;
    rix3d_tris += (primitive == W3D_PRIMITIVE_TRIANGLES) ? (count / 3u) : (count - 2u);
    if (rix3d_prims == 1u || (rix3d_prims % 500u) == 0u)
    {
        /* XTime ticks at CPU/2: 533.3 MHz with the ARM at 1066. */
        if (rix3d_uvn > 0u)
        {
            printf("[RIX3D] uv range u %d..%d v %d..%d of %u (x1000)\n",
                   (int)(rix3d_uvmin[0] * 1000.0f), (int)(rix3d_uvmax[0] * 1000.0f),
                   (int)(rix3d_uvmin[1] * 1000.0f), (int)(rix3d_uvmax[1] * 1000.0f), rix3d_uvn);
            rix3d_uvmin[0] = rix3d_uvmin[1] = 1e9f;
            rix3d_uvmax[0] = rix3d_uvmax[1] = -1e9f;
            rix3d_uvn = 0u;
        }
        printf("[RIX3D] dropped=%u (area zero or outside the scissor)\n",
               (unsigned)rix3d_dropped);
        rix3d_dropped = 0u;
#if RIX3D_ENGINE
        /* How many triangles went through the eye plane clip. A model that never crosses it
         * reports zero and the picture must be the same as before the engine; a model that does,
         * and still shows holes, says the cut is not the whole story. */
        printf("[RIX3D] clip path: %u of %u triangles, sorted by row\n",
               (unsigned)rix3d_eng.clipped, (unsigned)rix3d_eng.emitted);
        if (rix3d_wn > 0u)
        {
            printf("[RIX3D] clip w %d..%d (x1000) of %u vertices, %u at or behind the plane\n",
                   (int)(rix3d_wmin * 1000.0f), (int)(rix3d_wmax * 1000.0f),
                   (unsigned)rix3d_wn, (unsigned)rix3d_wbehind);
            printf("[RIX3D] depth z %d..%d (x1000), z*w above 1 in %u of %u vertices\n",
                   (int)(rix3d_zmin * 1000.0f), (int)(rix3d_zmax * 1000.0f),
                   (unsigned)rix3d_zover, (unsigned)rix3d_wn);
            rix3d_wmin = 1e9f;
            rix3d_wmax = -1e9f;
            rix3d_wn = 0u;
            rix3d_wbehind = 0u;
            rix3d_zmin = 1e9f;
            rix3d_zmax = -1e9f;
            rix3d_zover = 0u;
        }
        rix3d_eng.clipped = 0u;
        rix3d_eng.emitted = 0u;
#endif
        /* What the core really wrote into the application's framebuffer: the picture on the
         * screen can then be compared with the pixels the GPU produced, which tells apart a
         * colour the core made from a buffer the application never showed. */
        if (RIX3D_TRACE && rix3d_dumps < 1u && rix3d_fb != 0u && rix3d_w > 0u && rix3d_h > 0u)
        {
            /* Does the core write where this reads? Two reads of the same pixel around a clear
             * the core is told to do in a colour nothing else uses: if the value does not change,
             * the address handed to the core and the address read here are not the same memory,
             * and every conclusion drawn from this read so far is worthless. */
            const volatile uint16_t *fb = (const volatile uint16_t *)rix_plat_cpu_ptr(rix3d_fb);
            const uint32_t at = ((rix3d_h / 2u) * rix3d_w) + (rix3d_w / 2u);
            uint32_t before, after;

            ++rix3d_dumps;
            rtg_hal_invalidate_cache(rix3d_fb, rix3d_w * rix3d_h * 2u);
            before = fb[at];
            rix_pkt_reset(&rix3d_pkt);
            rix_set_reg(&rix3d_pkt, RIX_REG_COLOR_BUFFER_ADDR, rix3d_fb);
            rix_set_reg(&rix3d_pkt, RIX_REG_COLOR_CLEAR_COLOR, 0xFF00FF00u);   /* magenta, a=255 */
            rix_framebuffer(&rix3d_pkt, rix3d_w * rix3d_h, RIX_FB_COLOR | RIX_FB_MEMSET);
            rix_pkt_flush(&rix3d_pkt);
            rix_wait_idle();
            rtg_hal_invalidate_cache(rix3d_fb, rix3d_w * rix3d_h * 2u);
            after = fb[at];
            printf("[RIX3D] fb probe at 0x%08X (%u,%u): before 0x%04X after magenta clear 0x%04X"
                         "  (%s)\n", (unsigned)rix3d_fb, (unsigned)(rix3d_w / 2u),
                         (unsigned)(rix3d_h / 2u), (unsigned)before, (unsigned)after,
                         (before != after) ? "the core writes where this reads"
                                           : "NO CHANGE: different memory, or the core cannot write it");
            printf("[RIX3D] fb probe neighbours: %04X %04X %04X %04X\n",
                         (unsigned)fb[at - 1u], (unsigned)fb[at + 1u],
                         (unsigned)fb[0], (unsigned)fb[(rix3d_w * rix3d_h) - 1u]);
        }
        {
            /* The transport, counted where it happens: transfers started, words handed to the
             * engine, transfers that never finished, and how long the waits cost. One line every
             * five hundred primitives, so it cannot distort what it measures. */
            extern void rix_dma_get_stats(uint32_t *, uint32_t *, uint32_t *, uint32_t *, uint32_t *);
            uint32_t kicks = 0u, words = 0u, lost = 0u, wait_us = 0u, max_us = 0u;

            rix_dma_get_stats(&kicks, &words, &lost, &wait_us, &max_us);
            printf("[RIX3D] prims=%u tris=%u culled=%u | dma %u kicks %u words lost %u, wait %u us max %u us\n",
                   (unsigned)rix3d_prims, (unsigned)rix3d_tris, (unsigned)rix3d_culled,
                   (unsigned)kicks, (unsigned)words, (unsigned)lost,
                   (unsigned)wait_us, (unsigned)max_us);
        }
    }
    /* Everything the primitive asked for goes out now, in band order, and what is left in the
     * packet leaves with it: flushing before the sort meant the triangles queued here were still
     * waiting when the call returned, and the last primitive of a frame never went out at all. */
    rix3d_sort_flush();
    if (rix3d_pkt.count != 0u)
    {
        rix_pkt_flush(&rix3d_pkt);
    }

    {
        /* Did any of it reach the framebuffer? The counter above has said "tx=0 words" while
         * reporting a thousand triangles, which either means nothing was sent or means the counter
         * is not counting what I think it counts - and the two answers point at completely
         * different parts of this file. So look at the pixels: wait for the transfer, drop the
         * cache line on this side, and count what is not the background.
         *
         * The top-left pixel is the background by construction here (the application clears the
         * whole buffer), so it is the reference. Sampling every 16th pixel keeps this cheap. */
        static int _fb_shown;
        if (RIX3D_TRACE && _fb_shown < 4 && rix3d_fb != 0u && rix3d_w > 0u && rix3d_h > 0u)
        {
            const volatile uint16_t *fbv =
                (const volatile uint16_t *)rix_plat_cpu_ptr(rix3d_fb);
            const uint32_t total = rix3d_w * rix3d_h;

            ++_fb_shown;
            rix_wait_idle();
            rtg_hal_invalidate_cache(rix3d_fb, total * 2u);

            if (fbv != NULL)
            {
                const uint16_t bg = fbv[0];
                uint32_t i, differ = 0u, sampled = 0u;

                for (i = 0u; i < total; i += 16u)
                {
                    ++sampled;
                    if (fbv[i] != bg)
                    {
                        ++differ;
                    }
                }
                printf("[RIX3D] fb after draw %d: %u of %u sampled pixels differ from 0x%04X\n",
                       _fb_shown, (unsigned)differ, (unsigned)sampled, (unsigned)bg);

                /* A marker the eye can settle: this is the ARM writing the framebuffer itself, with
                 * no core, no engine and no command in between. If the square shows up, the memory
                 * this side writes is the memory the display scans - and then the core's triangles
                 * are not being rasterised. If it does not show up, nothing this side writes is
                 * visible and the address, the pitch or the format is the problem.
                 *
                 * Magenta, 32x32, at (8,8): impossible to miss and nowhere a 3D scene would hide. */
                if (RIX3D_TRACE)
                {
                    /* Painted on every draw, at the address the video output scans from, so it
                     * cannot be wiped by the next frame's clear. A square that shows here and not at
                     * the draw address settles where the core has to point. */
                    const uint32_t disp = rix_plat_display_base();
                    uint32_t y;

                    if ((disp & 0x1FFFu) == 0u)
                    {
                        for (y = 8u; y < 40u; ++y)
                        {
                            uint32_t x;
                            for (x = 8u; x < 40u; ++x)
                            {
                                ((volatile uint16_t *)(uintptr_t)disp)[(y * rix3d_w) + x] = 0xF81Fu;
                            }
                        }
                        /* Only the 32x32 block just written, not the whole framebuffer: flushing
                         * the full range pushes whatever stale lines the ARM still holds in L1/L2
                         * back over the pixels the core drew, and that reads on screen as bands of
                         * an older frame over the drawing. */
                        rtg_hal_flush_cache((uintptr_t)disp + (uintptr_t)(8u * rix3d_w + 8u) * 2u,
                                            32u * 32u * 2u);
                        if (_fb_shown == 1)
                        {
                            printf("[RIX3D] marker at the display base %08X: 32x32 magenta at (8,8)\n",
                                   (unsigned)disp);
                        }
                    }
                    else if (_fb_shown == 1)
                    {
                        printf("[RIX3D] marker skipped: display base %08X is not 8K aligned\n",
                               (unsigned)disp);
                    }
                }
            }
        }
    }
    {
        static int _io2;
        if (RIX3D_TRACE && _io2 < 16)
        {
            ++_io2;
            printf("[RIX3D] engine out %d n=%u tris=%u\n", _io2, (unsigned)count,
                   (unsigned)rix3d_tris);
        }
    }

    return 1;
}
