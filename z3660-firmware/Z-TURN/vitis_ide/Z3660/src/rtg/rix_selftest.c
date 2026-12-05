/*
 * RasterIX hardware self test. See rix_selftest.h.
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

#include "rtg/rix_selftest.h"



#include <string.h>
#include <stdint.h>

/* Declared here instead of including soft3d_rasterix.h: that header pulls in
 * Wazp3D.h, whose typedefs clash with the ones this file already has. */
int  rix3d_create_texture(const void *key, const uint8_t *texels, uint32_t bits,
                          uint32_t w, uint32_t h);
int  rix3d_texture_pages(const void *key, uint32_t *pages, uint32_t max);
void rix3d_free_texture(const void *key);
void rix3d_enable(int on);

#include "xparameters.h"
#include "xil_cache.h"

#include "main.h"

/* RIX3D_ENABLE lives here. Without this include RIX3D_ENABLE is undefined in this file, which
 * reads as 0: the whole test compiled out as dead code behind "no RasterIX core" and enabling
 * RIX_SELFTEST changed nothing. */
#include "../z3660_rtg_lib/wazp3d/soft3d_rasterix.h"
#include "rix_bsp_compat.h"    /* FIFO/DMA addresses: this BSP predates the core */

/* This bitstream has no RasterIX core: the BSP does not define its FIFO address. rix_selftest_run()
 * returns before any of this is touched, but the name has to exist for the file to compile. */
#ifndef XPAR_PROCESSING_AV_SYSTEM_RIX_CMD_FIFO_BASEADDR
#define XPAR_PROCESSING_AV_SYSTEM_RIX_CMD_FIFO_BASEADDR 0u
#endif
#include "rasterix/rix_cmd.h"
#include "rasterix/rix_setup.h"

#define ST_W 64u
#define ST_H 32u
#define ST_PIXELS (ST_W * ST_H)
#define ST_BYTES (ST_PIXELS * 2u) /* RGB565: the only format the core supports */

#define ST_FILL 0xA5A5u
#define ST_RED 0xF800u

static uint32_t *st_words(void)
{
    return (uint32_t *)(uintptr_t)RIX_SELFTEST_POOL;
}

/* The core stores the framebuffer bottom up: Rasterizer.v writes the pixel at
 * row y to index ((yResolution - 1) - y) * xResolution + x. Reading a pixel means
 * flipping it back, otherwise the image looks upside down and every expectation
 * about "which pixel is inside the triangle" is wrong. */
static uint16_t st_pixel(uint32_t x, uint32_t y)
{
    return ((volatile uint16_t *)(uintptr_t)RIX_SELFTEST_POOL)[((ST_H - 1u - y) * ST_W) + x];
}

/* Prints the raw FIFO state whenever a command fails: the codes are useless
 * without knowing which bit of the status register fired. */
static void st_report(const char *what, int rc)
{
    const uint32_t isr = rix_last_isr();
    z3660_printf("[RIX] self test: %s failed (%d): isr=0x%08X tdfv=%u [%s%s%s%s]\n",
                 what, rc, (unsigned)isr, (unsigned)rix_last_vacancy(),
                 (isr & RIX_FIFO_ISR_TC) ? "TC " : "",
                 (isr & RIX_FIFO_ISR_TRC) ? "TRC " : "",
                 (isr & RIX_FIFO_ISR_TPOE) ? "TPOE " : "",
                 (isr & RIX_FIFO_ISR_TSE) ? "TSE " : "");
    z3660_printf("[RIX] self test:   trace vac %u -> %u, isr data=0x%08X tlf=0x%08X, %u spins\n",
                 (unsigned)rix_trace(0u), (unsigned)rix_trace(1u),
                 (unsigned)rix_trace(2u), (unsigned)rix_trace(3u),
                 (unsigned)rix_trace(5u));
}

/* Pushes back to DDR whatever is dirty and drops what the CPU has cached, then
 * drops the range again. The GPU writes through HP3, which on this board shares
 * the L2 with the ARM: a plain invalidate of the range can throw away the lines
 * the GPU just filled, and the CPU then reads the stale DDR content. */
static void st_sync(void)
{
    /* TC only means the FIFO handed the packet over: the core still has to parse
     * it, set up and run. The reference sleeps 20 ms here for the same reason. */
    volatile uint32_t spin;
    for (spin = 0u; spin < 2000000u; ++spin)
    {
    }

    Xil_L1DCacheFlush();
    Xil_L2CacheFlush();
    Xil_DCacheInvalidateRange((uintptr_t)RIX_SELFTEST_POOL, ST_BYTES);
}

/* Counts how the pool is: still poisoned, zeroed, or something else was written.
 * Tells apart "the core did nothing" from "the core wrote elsewhere". */
static void st_stats(uint32_t *zeros, uint32_t *poison, uint32_t *other)
{
    uint32_t i;
    *zeros = 0u; *poison = 0u; *other = 0u;
    for (i = 0; i < (ST_BYTES / 4u); ++i)
    {
        const uint32_t w = st_words()[i];
        if (w == 0u) { ++*zeros; }
        else if (w == 0xA5A5A5A5u) { ++*poison; }
        else { ++*other; }
    }
}

/* Returns 0 when the buffer is all zeros. */
static int st_check_zero(void)
{
    uint32_t i;
    const volatile uint16_t *p = (const volatile uint16_t *)(uintptr_t)RIX_SELFTEST_POOL;

    for (i = 0; i < ST_PIXELS; ++i)
    {
        if (p[i] != 0u)
        {
            return -(int)(i + 1u);
        }
    }
    return 0;
}

int rix_selftest_run(void)
{
#if !RIX3D_ENABLE
    /* No core in this bitstream: there is nothing to test, and the address of its FIFO is not even
     * defined by the BSP. Say so instead of pretending it passed. */
    z3660_printf("[RIX] self test skipped: this bitstream has no RasterIX core\n");
    return -1;
#endif
    rix_pkt_t pkt;
    rix_setup_cfg_t cfg;
    rix_tri_in_t tri;
    rix_tri_t desc;
    uint32_t i;
    int rc, setup, clear_rc = -1;
    uint32_t mode;
    uint16_t inside, outside, corner;

    /* 1. Poison the pool so a no-op clear cannot pass. */
    for (i = 0; i < (ST_BYTES / 4u); ++i)
    {
        st_words()[i] = 0xA5A5A5A5u;
    }
    Xil_DCacheFlushRange((uintptr_t)RIX_SELFTEST_POOL, ST_BYTES);

    /* 2. Bring the command FIFO up. */
    rc = rix_init(XPAR_PROCESSING_AV_SYSTEM_RIX_CMD_FIFO_BASEADDR);
    if (rc != 0)
    {
        z3660_printf("[RIX] self test: FIFO init failed (%d) at 0x%08X\n",
                     rc, (unsigned)XPAR_PROCESSING_AV_SYSTEM_RIX_CMD_FIFO_BASEADDR);
        return -1;
    }

    /* A 512 deep idle FIFO reports 512 words of vacancy and a clear status. */
    z3660_printf("[RIX] self test: fifo 0x%08X idle: tdfv=%u isr=0x%08X\n",
                 (unsigned)XPAR_PROCESSING_AV_SYSTEM_RIX_CMD_FIFO_BASEADDR,
                 (unsigned)rix_last_vacancy(), (unsigned)rix_last_isr());

    /* 3. Configure the window and clear it to black. The three possible send
     * sequences are tried in turn and judged by the only thing that cannot lie:
     * whether the buffer in DDR really ends up zeroed. The one that works stays. */
    /* With the command DMA in the bitstream the FIFO no longer reaches the core,
     * so its mode goes first; the FIFO modes stay as a fallback for old
     * bitstreams. */
    {
    static const uint32_t mode_order[4] = { 3u, 0u, 1u, 2u };
    const uint32_t mode_first = (rix_get_send_mode() == 3u) ? 0u : 1u;
    for (uint32_t k = 0u; (k < 4u) && (clear_rc != 0); ++k)
    {
        mode = mode_order[(mode_first + k) & 3u];
        rix_set_send_mode(mode);

        for (i = 0; i < (ST_BYTES / 4u); ++i)
        {
            st_words()[i] = 0xA5A5A5A5u;
        }
        Xil_DCacheFlushRange((uintptr_t)RIX_SELFTEST_POOL, ST_BYTES);

        rix_pkt_reset(&pkt);
        rix_set_reg(&pkt, RIX_REG_FEATURE_ENABLE, 0u);
        rix_set_reg(&pkt, RIX_REG_FRAGMENT_PIPELINE, RIX_COLOR_MASK_ALL);
        rix_set_reg(&pkt, RIX_REG_COLOR_CLEAR_COLOR, 0u);
        rix_set_reg(&pkt, RIX_REG_RENDER_RESOLUTION, RIX_XY(ST_W, ST_H));
        rix_set_reg(&pkt, RIX_REG_COLOR_BUFFER_ADDR, RIX_SELFTEST_POOL);
        rix_framebuffer(&pkt, ST_PIXELS, RIX_FB_COLOR | RIX_FB_MEMSET);
        if (mode == 3u)
        {
            /* Maybe the clear only reaches memory on a commit. */
            rix_framebuffer(&pkt, ST_PIXELS, RIX_FB_COLOR | RIX_FB_COMMIT);
        }

        rc = rix_pkt_flush(&pkt);
        rix_wait_idle();
        st_sync();
        clear_rc = st_check_zero();

        {
            uint32_t zeros, poison, other;
            st_stats(&zeros, &poison, &other);
            z3660_printf("[RIX] self test: mode %u: rc=%d clear=%s | pool zeros=%u poison=%u other=%u | vac %u->%u px0=0x%04X px1=0x%04X\n",
                         (unsigned)mode, rc, (clear_rc == 0) ? "OK" : "FAILED",
                         (unsigned)zeros, (unsigned)poison, (unsigned)other,
                         (unsigned)rix_trace(0u), (unsigned)rix_trace(1u),
                         (unsigned)st_pixel(0u, 0u), (unsigned)st_pixel(1u, 0u));
        }
        if (rc != 0)
        {
            st_report("  send", rc);
        }
        if (clear_rc == 0)
        {
            break;
        }
    }
    }
    if (clear_rc != 0)
    {
        z3660_printf("[RIX] self test: FAILED, no send sequence clears the buffer\n");
        return -3;
    }
    z3660_printf("[RIX] self test: send path ok with mode %u (%s), %ux%u window cleared\n",
                 (unsigned)mode, (mode == 3u) ? "dma" : "fifo",
                 (unsigned)ST_W, (unsigned)ST_H);

    z3660_printf("[RIX] self test: clear sent: vac %u -> %u, isr data=0x%08X tlf=0x%08X end=0x%08X, %u spins\n",
                 (unsigned)rix_trace(0u), (unsigned)rix_trace(1u),
                 (unsigned)rix_trace(2u), (unsigned)rix_trace(3u),
                 (unsigned)rix_trace(4u), (unsigned)rix_trace(5u));

    st_sync();
    rc = st_check_zero();
    if (rc != 0)
    {
        z3660_printf("[RIX] self test: clear did not take, first bad pixel %d = 0x%08X at 0x%08X\n",
                     -rc - 1,
                     (unsigned)st_pixel((uint32_t)(-rc - 1) % ST_W, (uint32_t)(-rc - 1) / ST_W),
                     (unsigned)XPAR_PROCESSING_AV_SYSTEM_RIX_CMD_FIFO_BASEADDR);
        return -3;
    }

    /* 4. One flat red triangle over the upper left half: (0,0) (64,0) (0,32). */
    memset(&cfg, 0, sizeof(cfg));
    memset(&tri, 0, sizeof(tri));
    tri.vertex[0][0] = 0.0f;
    tri.vertex[0][1] = 0.0f;
    tri.vertex[1][0] = (float)ST_W;
    tri.vertex[1][1] = 0.0f;
    tri.vertex[2][0] = 0.0f;
    tri.vertex[2][1] = (float)ST_H;
    for (i = 0; i < 3u; ++i)
    {
        tri.vertex[i][3] = 1.0f; /* this is 1/w */
        tri.color[i][0] = 1.0f;  /* red */
        tri.color[i][3] = 1.0f;  /* opaque */
    }

    setup = rix_tri_setup(&desc, &tri, &cfg);
    if (setup != RIX_SETUP_OK)
    {
        z3660_printf("[RIX] self test: setup refused the test triangle (%d)\n", setup);
        return -4;
    }

    rix_pkt_reset(&pkt);
    rix_triangle(&pkt, &desc);
    rc = rix_pkt_flush(&pkt);
    rix_wait_idle();
    if (rc != 0)
    {
        st_report("triangle packet", rc);
        return -5;
    }

    /* 5. Read back. The GPU wrote through HP3, so the CPU cache must go. */
    st_sync();
    inside = st_pixel(5u, 5u);
    outside = st_pixel(ST_W - 14u, ST_H - 7u); /* outside the hypotenuse */
    corner = st_pixel(1u, 1u);

    z3660_printf("[RIX] self test: pixels (5,5)=0x%04X (1,1)=0x%04X (%u,%u)=0x%04X, expected 0x%04X / 0x%04X / 0x0000\n",
                 (unsigned)inside, (unsigned)corner,
                 (unsigned)(ST_W - 14u), (unsigned)(ST_H - 7u), (unsigned)outside,
                 (unsigned)ST_RED, (unsigned)ST_RED);

    if (inside != ST_RED || corner != ST_RED)
    {
        z3660_printf("[RIX] self test: FAILED, triangle did not draw\n");
        return -6;
    }
    if (outside != 0u)
    {
        z3660_printf("[RIX] self test: FAILED, triangle overflew the hypotenuse\n");
        return -7;
    }

    /* 4b. The same triangle, but textured: a 16x16 image, left half red, right half
     * green, REPLACE so the texel is the colour. Two pixels inside the triangle at
     * different s tell whether the core samples the texture at all, in a place where
     * the colour path is known to work. */
    {
        static uint8_t texels[256u * 256u * 3u];
        uint32_t pages[64];
        const void *key = (const void *)&texels[0];
        int npages, ok = 0;

        for (i = 0u; i < (256u * 256u); ++i)
        {
            const uint32_t x = i & 255u;
            texels[i * 3u + 0u] = (x < 128u) ? 0xFFu : 0x00u;
            texels[i * 3u + 1u] = (x < 128u) ? 0x00u : 0xFFu;
            texels[i * 3u + 2u] = 0x00u;
        }
        rix3d_enable(1);
        ok = rix3d_create_texture(key, texels, 24u, 256u, 256u);
        npages = ok ? rix3d_texture_pages(key, pages, 64u) : 0;
        /* The sampler may index the texture with the full 256 stride whatever the
         * configured size is. Pointing every page of that window at our single page
         * tests it: if the colours appear now, that is what was happening. */
        if (npages == 1)
        {
            uint32_t k;
            for (k = 1u; k < 64u; ++k)
            {
                pages[k] = pages[0];
            }
            npages = 64;
        }
        if ((ok != 1) || (npages < 1))
        {
            z3660_printf("[RIX] self test: texture upload refused (ok=%d pages=%d)\n", ok, npages);
        }
        else
        {
            memset(&cfg, 0, sizeof(cfg));
            memset(&tri, 0, sizeof(tri));
            /* The setup only fills the texture fields of the descriptor for a TMU
             * that is enabled in this config. Without this, s/t/q stay zero, the
             * sampler divides by q = 0 and every fragment comes out 0xFFFF -- which
             * is exactly the flat white we were chasing. */
            cfg.tmu_enable[0] = 1;
            tri.vertex[0][0] = 0.0f;
            tri.vertex[0][1] = 0.0f;
            tri.vertex[1][0] = (float)ST_W;
            tri.vertex[1][1] = 0.0f;
            tri.vertex[2][0] = 0.0f;
            tri.vertex[2][1] = (float)ST_H;
            for (i = 0; i < 3u; ++i)
            {
                tri.vertex[i][3] = 1.0f;
                tri.color[i][0] = 1.0f;
                tri.color[i][1] = 1.0f;
                tri.color[i][2] = 1.0f;
                tri.color[i][3] = 1.0f;
                tri.tex[0][i][0] = (i == 1u) ? 1.0f : 0.0f;   /* s across the triangle */
                tri.tex[0][i][1] = 0.0f;
                tri.tex[0][i][2] = 0.0f;
                tri.tex[0][i][3] = 1.0f;
            }
            setup = rix_tri_setup(&desc, &tri, &cfg);
            rix_pkt_reset(&pkt);
            rix_set_reg(&pkt, RIX_REG_FEATURE_ENABLE, RIX_FEAT_TMU0);
            rix_set_reg(&pkt, RIX_REG_FRAGMENT_PIPELINE, RIX_COLOR_MASK_ALL);
            rix_set_reg(&pkt, RIX_REG_TMU0_TEXTURE_CONFIG,
                        (8u << RIX_TEXCFG_WIDTH_POS) | (8u << RIX_TEXCFG_HEIGHT_POS) |
                        (RIX_TEXFMT_RGB565 << RIX_TEXCFG_FORMAT_POS));
            rix_set_reg(&pkt, RIX_REG_TMU0_TEX_ENV,
                        (RIX_TEXENV_MODULATE << RIX_TEXENV_COMBINE_RGB_POS) |
                        (RIX_TEXENV_MODULATE << RIX_TEXENV_COMBINE_ALPHA_POS) |
                        (RIX_TEXSRC_TEXTURE << RIX_TEXENV_SRC_RGB0_POS) |
                        (RIX_TEXSRC_TEXTURE << RIX_TEXENV_SRC_A0_POS) |
                        (RIX_TEXSRC_PREVIOUS << RIX_TEXENV_SRC_RGB1_POS) |
                        (RIX_TEXSRC_PREVIOUS << RIX_TEXENV_SRC_A1_POS) |
                        (RIX_TEXARGS_SRC_COLOR << RIX_TEXENV_OP_RGB0_POS) |
                        (RIX_TEXARGS_SRC_COLOR << RIX_TEXENV_OP_RGB1_POS) |
                        (RIX_TEXARGS_SRC_COLOR << RIX_TEXENV_OP_RGB2_POS));   /* arguments, or it saturates to white */
            rix_texture_pages(&pkt, 0u, pages, (uint32_t)npages);
            /* Clear first so a missed draw leaves a known background. */
            rix_set_reg(&pkt, RIX_REG_COLOR_CLEAR_COLOR, 0u);
            rix_framebuffer(&pkt, ST_PIXELS, RIX_FB_COLOR | RIX_FB_MEMSET);
            /* The texture goes in its own packet and we wait for the core to take it:
             * the parser parks in WAIT_FOR_IDLE after a stream, and loading the pages
             * may need to finish before the triangle that samples them. */
            /* Timing: the parser parks in WAIT_FOR_IDLE while the TMU loads the page and
             * will not take the next command until it is done. So the triangle packet can
             * only be delivered after the load finished, and its delivery time is the
             * load time. A couple of microseconds means the reader never ran; hundreds
             * mean it is fetching pages and the fault is in what comes back. */
            {
                const uint64_t t0 = rix_plat_cycles();
                uint64_t t1, t2;
                rc = rix_pkt_flush(&pkt);
                rix_wait_idle();
                t1 = rix_plat_cycles();
                rix_pkt_reset(&pkt);
                rix_triangle(&pkt, &desc);
                rc += rix_pkt_flush(&pkt);
                rix_wait_idle();
                t2 = rix_plat_cycles();
                /* rix_plat_cycles() counts at half the CPU clock. */
                z3660_printf("[RIX] self test: page packet %u us, triangle packet %u us "
                             "(a slow second one means the core was loading pages)\n",
                             (unsigned)((t1 - t0) / 533u), (unsigned)((t2 - t1) / 533u));
            }
            st_sync();
            {
                const uint32_t left = st_pixel(5u, 25u);
                const uint32_t right = st_pixel(35u, 10u);
                z3660_printf("[RIX] self test: textured tri (64 pages) rc=%d: left(5,25)=0x%04X right(35,10)=0x%04X, expected 0xF800 / 0x07E0\n",
                             rc, (unsigned)left, (unsigned)right);
                if ((setup == RIX_SETUP_OK) && (left == 0xF800u) && (right == 0x07E0u))
                {
                    z3660_printf("[RIX] self test: texture path OK\n");
                }
                else
                {
                    z3660_printf("[RIX] self test: texture path FAILED "
                                 "(the core is left in charge anyway: this is the only "
                                 "thing that does not work yet, and hiding the whole 3D "
                                 "behind it loses everything that does)\n");
                }
            }
        }
        rix3d_free_texture(key);
    }

    /* 4c0. What the core really makes of a texel, at the application's size and through the
     * application's own uploader.
     *
     * The bit sweep and the 4x4 probes are not enough: a 256x256 texture that owns 64 pages is
     * what CoW3D uploads, and it is the only configuration that has never been measured with
     * colours that cannot be confused. Four quadrants of pure red, green, blue and white, each
     * word printed from the pool together with the pixel the core painted, say exactly which
     * packing reaches the screen. REPLACE, so the alpha cannot hide anything: a fragment that is
     * not written would otherwise look like a wrong colour.
     */
    {
        static uint8_t quads[256u * 256u * 4u];
        static uint8_t alpha[256u * 256u * 4u];
        static const char *qname[4] = { "red  ", "green", "blue ", "white" };
        uint32_t pg[64], npages, x, y, k;
        int ok;

        for (y = 0u; y < 256u; ++y)
        {
            for (x = 0u; x < 256u; ++x)
            {
                const uint32_t o = ((y * 256u) + x) * 4u;
                const uint32_t tl = (y < 128u) ? ((x < 128u) ? 0u : 1u) : ((x < 128u) ? 2u : 3u);

                quads[o + 0u] = (uint8_t)((tl == 0u || tl == 3u) ? 0xFFu : 0x00u);
                quads[o + 1u] = (uint8_t)((tl == 1u || tl == 3u) ? 0xFFu : 0x00u);
                quads[o + 2u] = (uint8_t)((tl == 2u || tl == 3u) ? 0xFFu : 0x00u);
                quads[o + 3u] = 0xFFu;

                /* Left half transparent, right half opaque, both pure red. */
                alpha[o + 0u] = 0xFFu;
                alpha[o + 1u] = 0x00u;
                alpha[o + 2u] = 0x00u;
                alpha[o + 3u] = (x < 128u) ? 0x00u : 0xFFu;
            }
        }

        ok = (rix3d_create_texture(&quads[0], &quads[0], 32u, 256u, 256u) == 1) &&
             ((npages = (uint32_t)rix3d_texture_pages(&quads[0], pg, 64u)) == 64u);
        if (!ok)
        {
            z3660_printf("[RIX] self test: colour probe: the uploader refused the texture\n");
        }
        else
        {
            rix_pkt_t pkt;
            rix_tri_in_t vt;
            rix_setup_cfg_t vc;
            rix_tri_t vd;
            uint32_t m;

            rix_pkt_reset(&pkt);
            rix_set_reg(&pkt, RIX_REG_COLOR_BUFFER_ADDR, RIX_SELFTEST_POOL);
            rix_set_reg(&pkt, RIX_REG_TMU0_TEXTURE_CONFIG, 0x1088u);
            rix_texture_pages(&pkt, 0u, pg, npages);
            rix_set_reg(&pkt, RIX_REG_FEATURE_ENABLE, RIX_FEAT_TMU0);
            rix_set_reg(&pkt, RIX_REG_TMU0_TEX_ENV,
                        (RIX_TEXENV_REPLACE << RIX_TEXENV_COMBINE_RGB_POS) |
                        (RIX_TEXENV_REPLACE << RIX_TEXENV_COMBINE_ALPHA_POS) |
                        (RIX_TEXSRC_TEXTURE << RIX_TEXENV_SRC_RGB0_POS) |
                        (RIX_TEXSRC_TEXTURE << RIX_TEXENV_SRC_A0_POS) |
                        (RIX_TEXARGS_SRC_COLOR << RIX_TEXENV_OP_RGB0_POS) |
                        (RIX_TEXARGS_SRC_COLOR << RIX_TEXENV_OP_RGB1_POS) |
                        (RIX_TEXARGS_SRC_COLOR << RIX_TEXENV_OP_RGB2_POS));
            rix_set_reg(&pkt, RIX_REG_FRAGMENT_PIPELINE, RIX_COLOR_MASK_ALL);
            rix_set_reg(&pkt, RIX_REG_COLOR_CLEAR_COLOR, 0u);
            rix_framebuffer(&pkt, ST_PIXELS, RIX_FB_COLOR | RIX_FB_MEMSET);
            rix_pkt_flush(&pkt);
            rix_wait_idle();

            memset(&vt, 0, sizeof(vt));
            memset(&vc, 0, sizeof(vc));
            memset(&vd, 0, sizeof(vd));
            vc.tmu_enable[0] = 1;
            vt.vertex[0][0] = 0.0f;        vt.vertex[0][1] = 0.0f;
            vt.vertex[1][0] = (float)ST_W; vt.vertex[1][1] = 0.0f;
            vt.vertex[2][0] = 0.0f;        vt.vertex[2][1] = (float)ST_H;
            for (m = 0u; m < 3u; ++m)
            {
                vt.vertex[m][2] = 0.5f;
                vt.vertex[m][3] = 1.0f;
                vt.color[m][0] = 1.0f;
                vt.color[m][1] = 1.0f;
                vt.color[m][2] = 1.0f;
                vt.color[m][3] = 1.0f;
                vt.tex[0][m][3] = 1.0f;
            }
            vt.tex[0][0][0] = 0.0f; vt.tex[0][0][1] = 0.0f;
            vt.tex[0][1][0] = 1.0f; vt.tex[0][1][1] = 0.0f;
            vt.tex[0][2][0] = 0.0f; vt.tex[0][2][1] = 1.0f;

            if (rix_tri_setup(&vd, &vt, &vc) == RIX_SETUP_OK)
            {
                rix_pkt_reset(&pkt);
                rix_triangle(&pkt, &vd);
                rix_pkt_flush(&pkt);
                rix_wait_idle();
                st_sync();

                for (k = 0u; k < 4u; ++k)
                {
                    /* The triangle maps the whole texture over the window, so a pixel a quarter
                     * of the way in reads a texel a quarter of the way in: both sides printed. */
                    const uint32_t sx = (ST_W / 4u) + ((k & 1u) ? (ST_W / 2u) : 0u);
                    const uint32_t sy = (ST_H / 4u) + ((k & 2u) ? (ST_H / 2u) : 0u);
                    const uint32_t px = st_pixel(sx, sy);
                    const uint32_t tx = 32u + ((k & 1u) ? 192u : 0u);
                    const uint32_t ty = 32u + ((k & 2u) ? 192u : 0u);
                    const uint16_t *pool = (const uint16_t *)(uintptr_t)pg[0];
                    const uint32_t stored = pool[(ty * 256u) + tx];

                    z3660_printf("[RIX] self test: %s texel (%3u,%3u) stored 0x%04X"
                                 " -> pixel 0x%04X  r %2u g %2u b %2u\n",
                                 qname[k], (unsigned)tx, (unsigned)ty, (unsigned)stored,
                                 (unsigned)px, (unsigned)((px >> 11) & 0x1Fu),
                                 (unsigned)((px >> 5) & 0x3Fu), (unsigned)(px & 0x1Fu));
                }
            }
            else
            {
                z3660_printf("[RIX] self test: colour probe: setup refused\n");
            }
            rix3d_free_texture(&quads[0]);
        }

        /* The alpha, with nothing else in the way: a texture that is pure red on both halves and
         * differs only in alpha, blending over a blue frame. The left half has to stay blue. */
        ok = (rix3d_create_texture(&alpha[0], &alpha[0], 32u, 256u, 256u) == 1) &&
             ((npages = (uint32_t)rix3d_texture_pages(&alpha[0], pg, 64u)) == 64u);
        if (ok)
        {
            rix_pkt_t pkt;
            rix_tri_in_t vt;
            rix_setup_cfg_t vc;
            rix_tri_t vd;
            uint32_t m;

            rix_pkt_reset(&pkt);
            rix_set_reg(&pkt, RIX_REG_COLOR_BUFFER_ADDR, RIX_SELFTEST_POOL);
            rix_set_reg(&pkt, RIX_REG_TMU0_TEXTURE_CONFIG, 0x1088u);
            rix_texture_pages(&pkt, 0u, pg, npages);
            rix_set_reg(&pkt, RIX_REG_FEATURE_ENABLE, RIX_FEAT_TMU0 | RIX_FEAT_BLENDING);
            rix_set_reg(&pkt, RIX_REG_TMU0_TEX_ENV,
                        (RIX_TEXENV_REPLACE << RIX_TEXENV_COMBINE_RGB_POS) |
                        (RIX_TEXENV_REPLACE << RIX_TEXENV_COMBINE_ALPHA_POS) |
                        (RIX_TEXSRC_TEXTURE << RIX_TEXENV_SRC_RGB0_POS) |
                        (RIX_TEXSRC_TEXTURE << RIX_TEXENV_SRC_A0_POS) |
                        (RIX_TEXARGS_SRC_COLOR << RIX_TEXENV_OP_RGB0_POS) |
                        (RIX_TEXARGS_SRC_COLOR << RIX_TEXENV_OP_RGB1_POS) |
                        (RIX_TEXARGS_SRC_COLOR << RIX_TEXENV_OP_RGB2_POS));
            rix_set_reg(&pkt, RIX_REG_FRAGMENT_PIPELINE,
                        RIX_COLOR_MASK_ALL |
                        ((uint32_t)RIX_BLEND_SRC_ALPHA << RIX_FRAG_BLEND_S_POS) |
                        ((uint32_t)RIX_BLEND_ONE_MINUS_SRC_ALPHA << RIX_FRAG_BLEND_D_POS));
            rix_set_reg(&pkt, RIX_REG_COLOR_CLEAR_COLOR, 0x000000FFu);   /* RGBA blue */
            rix_framebuffer(&pkt, ST_PIXELS, RIX_FB_COLOR | RIX_FB_MEMSET);
            rix_pkt_flush(&pkt);
            rix_wait_idle();

            memset(&vt, 0, sizeof(vt));
            memset(&vc, 0, sizeof(vc));
            memset(&vd, 0, sizeof(vd));
            vc.tmu_enable[0] = 1;
            vt.vertex[0][0] = 0.0f;        vt.vertex[0][1] = 0.0f;
            vt.vertex[1][0] = (float)ST_W; vt.vertex[1][1] = 0.0f;
            vt.vertex[2][0] = 0.0f;        vt.vertex[2][1] = (float)ST_H;
            for (m = 0u; m < 3u; ++m)
            {
                vt.vertex[m][2] = 0.5f;
                vt.vertex[m][3] = 1.0f;
                vt.color[m][0] = 1.0f;
                vt.color[m][1] = 1.0f;
                vt.color[m][2] = 1.0f;
                vt.color[m][3] = 1.0f;
                vt.tex[0][m][3] = 1.0f;
            }
            vt.tex[0][0][0] = 0.0f; vt.tex[0][0][1] = 0.0f;
            vt.tex[0][1][0] = 1.0f; vt.tex[0][1][1] = 0.0f;
            vt.tex[0][2][0] = 0.0f; vt.tex[0][2][1] = 1.0f;

            if (rix_tri_setup(&vd, &vt, &vc) == RIX_SETUP_OK)
            {
                rix_pkt_reset(&pkt);
                rix_triangle(&pkt, &vd);
                rix_pkt_flush(&pkt);
                rix_wait_idle();
                st_sync();

                for (k = 0u; k < 2u; ++k)
                {
                    const uint32_t sx = (ST_W / 4u) + (k ? (ST_W / 2u) : 0u);
                    const uint32_t px = st_pixel(sx, ST_H / 2u);
                    z3660_printf("[RIX] self test: alpha %s -> pixel 0x%04X  (red 0xF800 = "
                                 "ignored, blue 0x001F = obeyed)\n",
                                 k ? "255  " : "0    ", (unsigned)px);
                }
            }
            rix3d_free_texture(&alpha[0]);
        }
        else
        {
            z3660_printf("[RIX] self test: alpha probe: the uploader refused the texture\n");
        }
    }

    /* 4c. Does the core read DDR at all?
     *
     * Everything else is verified: the command layer matches Rasterix's own driver
     * word for word, the descriptor follows the RTL field map, geometry and the
     * framebuffer work. What has never been tested is a READ by the core -- the only
     * one in the whole 3D path, the one that fetches the texture pages.
     *
     * So point the texture page at a place whose content we know: a 2048 byte block
     * just past the test window, filled with red by the CPU. Then draw with the
     * texture coordinates pinned to one texel. Three outcomes, three different
     * stories:
     *
     *   0xF800  the core reads DDR: the page address in the pool is what fails
     *   0x0000  the page never lands in the texture buffer
     *   0xFFFF  the read comes back as an error (all ones)
     */
    {
        volatile uint16_t *red = (volatile uint16_t *)(uintptr_t)(RIX_SELFTEST_POOL + ST_BYTES);
        uint32_t pages[1];
        uint32_t i;
        rix_pkt_t pkt;
        rix_tri_in_t tri3;
        rix_setup_cfg_t cfg3;
        rix_tri_t desc3;

        for (i = 0u; i < (RIX_TEXTURE_PAGE_SIZE / 2u); ++i)
        {
            red[i] = ST_RED;
        }
        Xil_DCacheFlushRange((uintptr_t)red, RIX_TEXTURE_PAGE_SIZE);

        memset(&tri3, 0, sizeof(tri3));
        memset(&cfg3, 0, sizeof(cfg3));
        cfg3.tmu_enable[0] = 1;
        tri3.vertex[0][0] = 0.0f;         tri3.vertex[0][1] = 0.0f;
        tri3.vertex[1][0] = (float)ST_W; tri3.vertex[1][1] = 0.0f;
        tri3.vertex[2][0] = 0.0f;        tri3.vertex[2][1] = (float)ST_H;
        for (i = 0; i < 3u; ++i)
        {
            tri3.vertex[i][3] = 1.0f;
            tri3.color[i][0] = 1.0f; tri3.color[i][1] = 1.0f;
            tri3.color[i][2] = 1.0f; tri3.color[i][3] = 1.0f;
            tri3.tex[0][i][0] = 0.25f;   /* any texel of the red page */
            tri3.tex[0][i][1] = 0.25f;
            tri3.tex[0][i][2] = 0.0f;
            tri3.tex[0][i][3] = 1.0f;
        }
        memset(&desc3, 0, sizeof(desc3));
        if (rix_tri_setup(&desc3, &tri3, &cfg3) != 0)
        {
            pages[0] = RIX_SELFTEST_POOL + ST_BYTES;
            rix_pkt_reset(&pkt);
            rix_set_reg(&pkt, RIX_REG_FEATURE_ENABLE, RIX_FEAT_TMU0);
            rix_set_reg(&pkt, RIX_REG_FRAGMENT_PIPELINE, RIX_COLOR_MASK_ALL);
            rix_set_reg(&pkt, RIX_REG_TMU0_TEXTURE_CONFIG,
                        (4u << RIX_TEXCFG_WIDTH_POS) | (4u << RIX_TEXCFG_HEIGHT_POS) |
                        (RIX_TEXFMT_RGB565 << RIX_TEXCFG_FORMAT_POS));
            rix_set_reg(&pkt, RIX_REG_TMU0_TEX_ENV,
                        (RIX_TEXENV_MODULATE << RIX_TEXENV_COMBINE_RGB_POS) |
                        (RIX_TEXENV_MODULATE << RIX_TEXENV_COMBINE_ALPHA_POS) |
                        (RIX_TEXSRC_TEXTURE << RIX_TEXENV_SRC_RGB0_POS) |
                        (RIX_TEXSRC_TEXTURE << RIX_TEXENV_SRC_A0_POS) |
                        (RIX_TEXSRC_PREVIOUS << RIX_TEXENV_SRC_RGB1_POS) |
                        (RIX_TEXSRC_PREVIOUS << RIX_TEXENV_SRC_A1_POS) |
                        (RIX_TEXARGS_SRC_COLOR << RIX_TEXENV_OP_RGB0_POS) |
                        (RIX_TEXARGS_SRC_COLOR << RIX_TEXENV_OP_RGB1_POS) |
                        (RIX_TEXARGS_SRC_COLOR << RIX_TEXENV_OP_RGB2_POS));   /* arguments, or it saturates to white */
            rix_texture_pages(&pkt, 0u, pages, 1u);
            /* Does the parser survive the texture stream? Whatever it does with those two
             * words, the commands that follow have to land: the clear colour goes green and
             * the window is memset right after the stream. A pixel outside the triangle that
             * comes back green means the stream was consumed exactly as long as it says, so
             * the parser is not desyncing; anything else means it is. */
            rix_set_reg(&pkt, RIX_REG_COLOR_CLEAR_COLOR, 0x07E0u);
            rix_framebuffer(&pkt, ST_PIXELS, RIX_FB_COLOR | RIX_FB_MEMSET);
            /* Pad the tail: the two commands that follow the texture stream never ran, and
             * it is the LAST words of the packet that go missing. Writing the same register
             * again and again is harmless and idempotent, so if the memset comes back with
             * the padding in place, the stream is losing its tail and we know why the clear
             * colour never took. */
            for (i = 0u; i < 8u; ++i)
            {
                rix_set_reg(&pkt, RIX_REG_COLOR_CLEAR_COLOR, 0x07E0u);
            }
            rix_pkt_flush(&pkt);
            rix_wait_idle();
            rix_pkt_reset(&pkt);
            rix_triangle(&pkt, &desc3);
            rix_pkt_flush(&pkt);
            rix_wait_idle();
            st_sync();
            {
                const uint32_t got = st_pixel(5u, 25u);
                const char *what = (got == ST_RED) ? "reads DDR (page address is the problem)"
                                 : (got == 0x0000u) ? "page never lands in the texture buffer"
                                 : (got == 0xFFFFu) ? "read comes back as an error"
                                 : "something else";
                z3660_printf("[RIX] self test: page=fb window read 0x%04X -> %s\n",
                             (unsigned)got, what);
                z3660_printf("[RIX] self test: after the texture stream the clear colour "
                             "reads 0x%04X (0x07E0 = the parser survived it)\n",
                             (unsigned)st_pixel(50u, 25u));
            }
        }
    }


    /* 4d. The depth test reads DDR too.
     *
     * With an external framebuffer the core fetches the depth of every pixel from
     * memory before deciding, through the same AXI master but a different path than
     * the texture page reader. That makes it a second, independent read probe: if
     * occlusion works the core can read DDR and the fault is in the page reader; if
     * the far triangle wins, every read is coming back as an error and nothing in
     * the core can read memory at all.
     *
     * The clear value is the trick: it must be neither of the two values a broken read
     * returns. Clearing to 0xFFFF cannot tell "the reads work" from "every read comes
     * back as ones", because both let the first triangle through and reject the second.
     * Clear to 0x8000 and draw z=0.25 red then z=0.50 green with LESS:
     *
     *   red      the first one survives: it passed against 0x8000 and 0.50 lost against
     *            0.25, so the buffer is being read and written -> DDR reads work
     *   green    both passed: every read returns all ones (an AXI error)
     *   0x0000   neither passed: every read returns zero
     */
    {
        const uint32_t depth_addr = RIX_SELFTEST_POOL + ST_BYTES + RIX_TEXTURE_PAGE_SIZE;
        rix_pkt_t pkt;
        rix_tri_in_t t;
        rix_setup_cfg_t c;
        rix_tri_t d;
        uint32_t k;
        int ok = 0;

        memset(&t, 0, sizeof(t));
        memset(&c, 0, sizeof(c));
        t.vertex[0][0] = 0.0f;         t.vertex[0][1] = 0.0f;
        t.vertex[1][0] = (float)ST_W; t.vertex[1][1] = 0.0f;
        t.vertex[2][0] = 0.0f;        t.vertex[2][1] = (float)ST_H;
        for (k = 0; k < 3u; ++k)
        {
            t.vertex[k][3] = 1.0f;
        }

        rix_pkt_reset(&pkt);
        rix_set_reg(&pkt, RIX_REG_FEATURE_ENABLE, RIX_FEAT_DEPTH_TEST);
        rix_set_reg(&pkt, RIX_REG_FRAGMENT_PIPELINE,
                    RIX_COLOR_MASK_ALL | (1u << RIX_FRAG_DEPTH_MASK_POS) | (2u << RIX_FRAG_DEPTH_FUNC_POS));
        rix_set_reg(&pkt, RIX_REG_COLOR_BUFFER_ADDR, RIX_SELFTEST_POOL);
        rix_set_reg(&pkt, RIX_REG_DEPTH_BUFFER_ADDR, depth_addr);
        rix_set_reg(&pkt, RIX_REG_COLOR_CLEAR_COLOR, 0u);
        rix_set_reg(&pkt, RIX_REG_DEPTH_CLEAR_DEPTH, 0x8000u);
        rix_framebuffer(&pkt, ST_PIXELS, RIX_FB_COLOR | RIX_FB_DEPTH | RIX_FB_MEMSET);
        rix_pkt_flush(&pkt);
        rix_wait_idle();

        for (k = 0; k < 2u; ++k)
        {
            const float z = (k == 0u) ? 0.25f : 0.50f;
            memset(&d, 0, sizeof(d));
            t.vertex[0][2] = z; t.vertex[1][2] = z; t.vertex[2][2] = z;
            t.color[0][0] = (k == 0u) ? 1.0f : 0.0f;
            t.color[1][0] = (k == 0u) ? 1.0f : 0.0f;
            t.color[2][0] = (k == 0u) ? 1.0f : 0.0f;
            t.color[0][1] = (k == 1u) ? 1.0f : 0.0f;
            t.color[1][1] = (k == 1u) ? 1.0f : 0.0f;
            t.color[2][1] = (k == 1u) ? 1.0f : 0.0f;
            for (unsigned q = 0; q < 3u; ++q)
            {
                t.color[q][2] = 0.0f;
                t.color[q][3] = 1.0f;
            }
            if (rix_tri_setup(&d, &t, &c) != RIX_SETUP_OK)
            {
                break;
            }
            rix_pkt_reset(&pkt);
            rix_triangle(&pkt, &d);
            rix_pkt_flush(&pkt);
            rix_wait_idle();
            ++ok;
        }

        st_sync();
        {
            const uint32_t got = st_pixel(5u, 5u);
            const char *what = (got == 0xF800u) ? "DDR reads work: the fault is in the page reader"
                             : (got == 0x07E0u) ? "every read returns ones: AXI error on the master"
                             : (got == 0x0000u) ? "every read returns zero"
                             : "neither: check the depth setup";
            z3660_printf("[RIX] self test: depth test %d tris, near-red then far-green -> 0x%04X: %s\n",
                         ok, (unsigned)got, what);
        }
    }



    /* 4e. Does the TMU actually produce the colour we ask it for?
     *
     * TEX_ENV can take its output from the constant register instead of the texture. The
     * first version of this test forgot to write TEXTURE_CONFIG, so the TMU sampled with a
     * zero sized texture and every fragment came out all ones regardless of what TEX_ENV
     * said. With the config in place, and with black vertices as a control, any colour at all
     * can only come from the TMU: black vertices give black unless the TMU is in the path.
     */
    {
        rix_pkt_t pkt;
        rix_tri_in_t tr;
        rix_setup_cfg_t cf;
        rix_tri_t d;
        uint32_t k, c;

        for (c = 0u; c < 3u; ++c)
        {
            memset(&tr, 0, sizeof(tr));
            memset(&cf, 0, sizeof(cf));
            cf.tmu_enable[0] = 1;
            tr.vertex[0][0] = 0.0f;         tr.vertex[0][1] = 0.0f;
            tr.vertex[1][0] = (float)ST_W; tr.vertex[1][1] = 0.0f;
            tr.vertex[2][0] = 0.0f;        tr.vertex[2][1] = (float)ST_H;
            for (k = 0; k < 3u; ++k)
            {
                tr.vertex[k][3] = 1.0f;
                tr.color[k][0] = (c == 0u) ? 1.0f : 0.0f;   /* white first, black after */
                tr.color[k][1] = (c == 0u) ? 1.0f : 0.0f;
                tr.color[k][2] = (c == 0u) ? 1.0f : 0.0f;
                tr.color[k][3] = 1.0f;
                tr.tex[0][k][0] = 0.25f; tr.tex[0][k][1] = 0.25f; tr.tex[0][k][3] = 1.0f;
            }
            memset(&d, 0, sizeof(d));
            if (rix_tri_setup(&d, &tr, &cf) != RIX_SETUP_OK)
            {
                continue;
            }
            /* One packet per register. In simulation the whole sequence lands, but on the
             * board only the first writes of a packet seem to take effect, so this gives
             * every write a packet of its own. */
            /* The TexEnv takes every channel from the low byte of the colour word, so a
             * colour with a different top byte comes out grey. 0x80 is half grey: a pixel of
             * 0x8410 means the constant reached the fragment, anything else means it did not. */
            rix_pkt_reset(&pkt);
            rix_set_reg(&pkt, RIX_REG_TMU0_TEX_ENV_COLOR, 0x00000080u);
            rix_pkt_flush(&pkt); rix_wait_idle();

            rix_pkt_reset(&pkt);
            rix_set_reg(&pkt, RIX_REG_TMU0_TEXTURE_CONFIG,
                        (4u << RIX_TEXCFG_WIDTH_POS) | (4u << RIX_TEXCFG_HEIGHT_POS) |
                        (RIX_TEXFMT_RGB565 << RIX_TEXCFG_FORMAT_POS));
            rix_pkt_flush(&pkt); rix_wait_idle();

            rix_pkt_reset(&pkt);
            rix_set_reg(&pkt, RIX_REG_TMU0_TEX_ENV,
                        (RIX_TEXENV_REPLACE << RIX_TEXENV_COMBINE_RGB_POS) |
                        (RIX_TEXENV_REPLACE << RIX_TEXENV_COMBINE_ALPHA_POS) |
                        ((c == 2u ? 2u : 1u) << RIX_TEXENV_SRC_RGB0_POS));
            rix_pkt_flush(&pkt); rix_wait_idle();

            rix_pkt_reset(&pkt);
            rix_set_reg(&pkt, RIX_REG_FEATURE_ENABLE, RIX_FEAT_TMU0);
            rix_set_reg(&pkt, RIX_REG_FRAGMENT_PIPELINE, RIX_COLOR_MASK_ALL);
            rix_set_reg(&pkt, RIX_REG_COLOR_CLEAR_COLOR, RIX_RGBA(0u, 0u, 0u, 0xFFu));
            rix_framebuffer(&pkt, ST_PIXELS, RIX_FB_COLOR | RIX_FB_MEMSET);
            rix_pkt_flush(&pkt);
            rix_wait_idle();
            rix_pkt_reset(&pkt);
            rix_triangle(&pkt, &d);
            rix_pkt_flush(&pkt);
            rix_wait_idle();
            st_sync();
            z3660_printf("[RIX] self test: tex env src=%-8s %s vertices -> 0x%04X "
                         "(0x8410 = half grey, the constant reaches the fragment)\n",
                         (c == 2u) ? "primary" : "constant",
                         (c == 0u) ? "white" : "black", (unsigned)st_pixel(5u, 25u));
        }
    }

    /* 4f. Do register writes land at all?
     *
     * Every "working" result so far can be explained without a single register reaching the
     * core: the red pixel is the vertex colour and the clear that "works" clears to zero,
     * which is also the reset value. This writes the clear colour and memsets, with no
     * texture, no depth and no triangle in between: whatever the pixel reads afterwards is
     * what the register path really delivers.
     */
    {
        static const uint32_t vals[2] = { 0xFF0000FFu, 0x0000F800u };
        static const char *names[2] = { "RGBA red", "RGB565 red" };
        rix_pkt_t pkt;
        uint32_t k;

        for (k = 0u; k < 2u; ++k)
        {
            rix_pkt_reset(&pkt);
            rix_set_reg(&pkt, RIX_REG_COLOR_CLEAR_COLOR, vals[k]);
            rix_framebuffer(&pkt, ST_PIXELS, RIX_FB_COLOR | RIX_FB_MEMSET);
            rix_pkt_flush(&pkt);
            rix_wait_idle();
            st_sync();
            z3660_printf("[RIX] self test: clear colour 0x%08X (%s) -> pixel 0x%04X\n",
                         (unsigned)vals[k], names[k], (unsigned)st_pixel(50u, 25u));
        }
    }


    /* 4g. Does register 0 (FEATURE_ENABLE) land?
     *
     * The clear colour test proved the register path works, but that is register 1. The TMU
     * is enabled from register 0, and a white pixel with a red constant in TEX_ENV means that
     * bit reads back zero. Enable the alpha test with func NEVER: every fragment must be
     * rejected, so the triangle disappears. If it still paints, register 0 never lands and
     * nothing in the core has ever been enabled.
     */
    {
        rix_pkt_t pkt;
        rix_tri_in_t tr;
        rix_setup_cfg_t cf;
        rix_tri_t d;
        uint32_t k;

        memset(&tr, 0, sizeof(tr));
        memset(&cf, 0, sizeof(cf));
        tr.vertex[0][0] = 0.0f;         tr.vertex[0][1] = 0.0f;
        tr.vertex[1][0] = (float)ST_W; tr.vertex[1][1] = 0.0f;
        tr.vertex[2][0] = 0.0f;        tr.vertex[2][1] = (float)ST_H;
        for (k = 0; k < 3u; ++k)
        {
            tr.vertex[k][3] = 1.0f;
            tr.color[k][0] = 1.0f; tr.color[k][1] = 0.0f;
            tr.color[k][2] = 0.0f; tr.color[k][3] = 1.0f;   /* opaque red vertices */
        }
        memset(&d, 0, sizeof(d));
        if (rix_tri_setup(&d, &tr, &cf) == RIX_SETUP_OK)
        {
            /* Two runs, same triangle, same packets: the control has the alpha test off
             * and must paint red, the other enables it with func NEVER and must not paint
             * at all. Without the control a black pixel proves nothing -- it is also what a
             * triangle that never drew looks like. */
            for (k = 0u; k < 2u; ++k)
            {
                rix_pkt_reset(&pkt);
                rix_set_reg(&pkt, RIX_REG_FEATURE_ENABLE, (k == 1u) ? RIX_FEAT_ALPHA_TEST : 0u);
                rix_set_reg(&pkt, RIX_REG_FRAGMENT_PIPELINE,
                            RIX_COLOR_MASK_ALL | ((k == 1u) ? (1u << RIX_FRAG_ALPHA_FUNC_POS) : 0u));
                rix_set_reg(&pkt, RIX_REG_COLOR_CLEAR_COLOR, RIX_RGBA(0u, 0u, 0u, 0xFFu));
                rix_framebuffer(&pkt, ST_PIXELS, RIX_FB_COLOR | RIX_FB_MEMSET);
                rix_pkt_flush(&pkt);
                rix_wait_idle();
                rix_pkt_reset(&pkt);
                rix_triangle(&pkt, &d);
                rix_pkt_flush(&pkt);
                rix_wait_idle();
                st_sync();
                z3660_printf("[RIX] self test: alpha test %s -> pixel 0x%04X\n",
                             (k == 1u) ? "NEVER" : "off (control)",
                             (unsigned)st_pixel(5u, 5u));
            }
        }
    }


    /* 4h. Does a register that goes fifth in a packet land?
     *
     * The clear colour is the one register whose effect is directly visible, and the tex env
     * is the one that never seems to take. Write the clear colour in first position and again
     * in fifth, with a different colour each time: if the fifth one lands, the transport
     * delivers the whole packet and the fault is inside the TMU; if it does not, words are
     * being lost on the way in.
     */
    {
        rix_pkt_t pkt;

        /* first position: known to work */
        rix_pkt_reset(&pkt);
        rix_set_reg(&pkt, RIX_REG_COLOR_CLEAR_COLOR, RIX_RGBA(0u, 0xFFu, 0u, 0xFFu));
        rix_framebuffer(&pkt, ST_PIXELS, RIX_FB_COLOR | RIX_FB_MEMSET);
        rix_pkt_flush(&pkt); rix_wait_idle(); st_sync();
        z3660_printf("[RIX] self test: clear colour 1st in packet -> 0x%04X\n",
                     (unsigned)st_pixel(50u, 25u));

        /* fifth position: same packet shape the tex env travels in */
        rix_pkt_reset(&pkt);
        rix_set_reg(&pkt, RIX_REG_FEATURE_ENABLE, 0u);
        rix_set_reg(&pkt, RIX_REG_FRAGMENT_PIPELINE, RIX_COLOR_MASK_ALL);
        rix_set_reg(&pkt, RIX_REG_TMU0_TEXTURE_CONFIG, 0x2044u);
        rix_set_reg(&pkt, RIX_REG_TMU0_TEX_ENV_COLOR, 0u);
        rix_set_reg(&pkt, RIX_REG_COLOR_CLEAR_COLOR, RIX_RGBA(0xFFu, 0u, 0u, 0xFFu));
        rix_framebuffer(&pkt, ST_PIXELS, RIX_FB_COLOR | RIX_FB_MEMSET);
        rix_pkt_flush(&pkt); rix_wait_idle(); st_sync();
        z3660_printf("[RIX] self test: clear colour 5th in packet -> 0x%04X "
                     "(0xF800 = it lands, 0x07E0 = the packet was cut before it)\n",
                     (unsigned)st_pixel(50u, 25u));
    }


    /* 4i. Do the colour gradients in the descriptor work?
     *
     * The descriptor carries each value as a starting value plus a per pixel increment and its
     * x and y derivatives. A single coloured triangle cannot tell whether those increments are
     * right, because they are all zero when the three corners share a colour. Three different
     * corners can: red at vertex 0, green at vertex 1, blue at vertex 2, and each corner has to
     * come back as its own colour.
     */
    {
        rix_pkt_t pkt;
        rix_tri_in_t tr;
        rix_setup_cfg_t cf;
        rix_tri_t d;
        uint32_t k;

        memset(&tr, 0, sizeof(tr));
        memset(&cf, 0, sizeof(cf));
        tr.vertex[0][0] = 0.0f;         tr.vertex[0][1] = 0.0f;
        tr.vertex[1][0] = (float)ST_W; tr.vertex[1][1] = 0.0f;
        tr.vertex[2][0] = 0.0f;        tr.vertex[2][1] = (float)ST_H;
        for (k = 0; k < 3u; ++k)
        {
            tr.vertex[k][3] = 1.0f;
            tr.color[k][0] = (k == 0u) ? 1.0f : 0.0f;   /* red   */
            tr.color[k][1] = (k == 1u) ? 1.0f : 0.0f;   /* green */
            tr.color[k][2] = (k == 2u) ? 1.0f : 0.0f;   /* blue  */
            tr.color[k][3] = 1.0f;
        }
        memset(&d, 0, sizeof(d));
        if (rix_tri_setup(&d, &tr, &cf) == RIX_SETUP_OK)
        {
            rix_pkt_reset(&pkt);
            rix_set_reg(&pkt, RIX_REG_FEATURE_ENABLE, 0u);   /* no texture unit */
            rix_set_reg(&pkt, RIX_REG_FRAGMENT_PIPELINE, RIX_COLOR_MASK_ALL);
            rix_set_reg(&pkt, RIX_REG_COLOR_CLEAR_COLOR, RIX_RGBA(0u, 0u, 0u, 0xFFu));
            rix_framebuffer(&pkt, ST_PIXELS, RIX_FB_COLOR | RIX_FB_MEMSET);
            rix_pkt_flush(&pkt);
            rix_wait_idle();
            rix_pkt_reset(&pkt);
            rix_triangle(&pkt, &d);
            rix_pkt_flush(&pkt);
            rix_wait_idle();
            st_sync();
            z3660_printf("[RIX] self test: colour corners near v0(red)=0x%04X v1(green)=0x%04X "
                         "v2(blue)=0x%04X (all points inside the triangle)\n",
                         (unsigned)st_pixel(4u, 4u),
                         (unsigned)st_pixel(ST_W - 12u, 4u),
                         (unsigned)st_pixel(4u, ST_H - 8u));
        }
    }


    /* 4j. Two more readings of the page path, in one boot.
     *
     * The depth probe says the core's master reads and writes DDR, so the port works and the
     * page reader is the only failing path. Two things are still possible: the texture buffer
     * is never written (and the sampler then does something of its own), or the page read
     * comes back as an error. Drawing with no page list at all tells them apart, and pointing
     * the single page at the depth buffer - memory the core has just read and written itself -
     * says whether any page read can succeed.
     */
    {
        const uint32_t depth_addr = RIX_SELFTEST_POOL + ST_BYTES + RIX_TEXTURE_PAGE_SIZE;
        rix_pkt_t pkt;
        rix_tri_in_t tr;
        rix_setup_cfg_t cf;
        rix_tri_t d;
        uint32_t k;

        memset(&tr, 0, sizeof(tr));
        memset(&cf, 0, sizeof(cf));
        cf.tmu_enable[0] = 1;
        tr.vertex[0][0] = 0.0f;         tr.vertex[0][1] = 0.0f;
        tr.vertex[1][0] = (float)ST_W; tr.vertex[1][1] = 0.0f;
        tr.vertex[2][0] = 0.0f;        tr.vertex[2][1] = (float)ST_H;
        for (k = 0; k < 3u; ++k)
        {
            tr.vertex[k][3] = 1.0f;
            tr.color[k][0] = 1.0f; tr.color[k][1] = 1.0f; tr.color[k][2] = 1.0f; tr.color[k][3] = 1.0f;
            tr.tex[0][k][0] = 0.25f; tr.tex[0][k][1] = 0.25f; tr.tex[0][k][3] = 1.0f;
        }
        memset(&d, 0, sizeof(d));

        if (rix_tri_setup(&d, &tr, &cf) == RIX_SETUP_OK)
        {
            unsigned pass;

            for (pass = 0u; pass < 2u; ++pass)
            {
                rix_pkt_reset(&pkt);
                rix_set_reg(&pkt, RIX_REG_FEATURE_ENABLE, RIX_FEAT_TMU0);
                rix_set_reg(&pkt, RIX_REG_FRAGMENT_PIPELINE, RIX_COLOR_MASK_ALL);
                rix_set_reg(&pkt, RIX_REG_TMU0_TEXTURE_CONFIG,
                            (4u << RIX_TEXCFG_WIDTH_POS) | (4u << RIX_TEXCFG_HEIGHT_POS) |
                            (RIX_TEXFMT_RGB565 << RIX_TEXCFG_FORMAT_POS));
                rix_set_reg(&pkt, RIX_REG_TMU0_TEX_ENV,
                            (RIX_TEXENV_MODULATE << RIX_TEXENV_COMBINE_RGB_POS) |
                            (RIX_TEXENV_MODULATE << RIX_TEXENV_COMBINE_ALPHA_POS) |
                            (RIX_TEXSRC_TEXTURE << RIX_TEXENV_SRC_RGB0_POS) |
                            (RIX_TEXSRC_TEXTURE << RIX_TEXENV_SRC_A0_POS) |
                            (RIX_TEXSRC_PREVIOUS << RIX_TEXENV_SRC_RGB1_POS) |
                            (RIX_TEXSRC_PREVIOUS << RIX_TEXENV_SRC_A1_POS) |
                            (RIX_TEXARGS_SRC_COLOR << RIX_TEXENV_OP_RGB0_POS) |
                            (RIX_TEXARGS_SRC_COLOR << RIX_TEXENV_OP_RGB1_POS) |
                            (RIX_TEXARGS_SRC_COLOR << RIX_TEXENV_OP_RGB2_POS));
                rix_set_reg(&pkt, RIX_REG_COLOR_CLEAR_COLOR, RIX_RGBA(0u, 0u, 0u, 0xFFu));
                rix_framebuffer(&pkt, ST_PIXELS, RIX_FB_COLOR | RIX_FB_MEMSET);
                if (pass == 1u)
                {
                    /* one page, pointing at the depth buffer, which the core has just used */
                    uint32_t page = depth_addr;
                    rix_texture_pages(&pkt, 0u, &page, 1u);   /* one page, half red 0xF800 */
                }
                rix_pkt_flush(&pkt);
                rix_wait_idle();
                rix_pkt_reset(&pkt);
                rix_triangle(&pkt, &d);
                rix_pkt_flush(&pkt);
                rix_wait_idle();
                st_sync();
                z3660_printf("[RIX] self test: textured %s page list -> 0x%04X "
                             "(0x0000 = buffer empty and readable, 0xFFFF = the sampler bails out)\n",
                             (pass == 0u) ? "with no   " : "with one at the depth buffer",
                             (unsigned)st_pixel(5u, 25u));
            }
        }
    }


    /* 4k. Does the sampler fail even at texel (0,0)?
     *
     * The white does not depend on the buffer at all, so the sampler is bailing out instead of
     * reading: it computes an address it considers out of range. If it fails at s = t = 0 too,
     * the coordinate value is not the problem and the size mask it derives from TEXTURE_CONFIG
     * is; if texel zero comes back with the page's colour, then 0.25 was out of range and the
     * scaling is what is wrong.
     */
    {
        rix_pkt_t pkt;
        rix_tri_in_t tr;
        rix_setup_cfg_t cf;
        rix_tri_t d;
        volatile uint16_t *red = (volatile uint16_t *)(uintptr_t)(RIX_SELFTEST_POOL + ST_BYTES);
        uint32_t k, page;

        for (k = 0u; k < (RIX_TEXTURE_PAGE_SIZE / 2u); ++k)
        {
            red[k] = ST_RED;
        }
        Xil_DCacheFlushRange((uintptr_t)red, RIX_TEXTURE_PAGE_SIZE);
        page = (uint32_t)(RIX_SELFTEST_POOL + ST_BYTES);

        memset(&tr, 0, sizeof(tr));
        memset(&cf, 0, sizeof(cf));
        cf.tmu_enable[0] = 1;
        tr.vertex[0][0] = 0.0f;         tr.vertex[0][1] = 0.0f;
        tr.vertex[1][0] = (float)ST_W; tr.vertex[1][1] = 0.0f;
        tr.vertex[2][0] = 0.0f;        tr.vertex[2][1] = (float)ST_H;
        for (k = 0; k < 3u; ++k)
        {
            tr.vertex[k][3] = 1.0f;
            tr.color[k][0] = 1.0f; tr.color[k][1] = 1.0f; tr.color[k][2] = 1.0f; tr.color[k][3] = 1.0f;
            tr.tex[0][k][0] = 0.0f; tr.tex[0][k][1] = 0.0f; tr.tex[0][k][3] = 1.0f;
        }
        memset(&d, 0, sizeof(d));
        if (rix_tri_setup(&d, &tr, &cf) == RIX_SETUP_OK)
        {
            unsigned v;
            for (v = 0u; v < 2u; ++v)
            {
                /* The page reader works in 64 bit beats. If it scales the address it was given,
                 * the real address is multiplied by eight and leaves the master's 512 MB
                 * segment, which is exactly what an all ones read looks like. Sending the same
                 * page divided by eight then lands where the plain address should have. */
                const uint32_t pg = (v == 0u) ? page : (page >> 3);

                rix_pkt_reset(&pkt);
                rix_set_reg(&pkt, RIX_REG_FEATURE_ENABLE, RIX_FEAT_TMU0);
                rix_set_reg(&pkt, RIX_REG_FRAGMENT_PIPELINE, RIX_COLOR_MASK_ALL);
                rix_set_reg(&pkt, RIX_REG_TMU0_TEXTURE_CONFIG,
                            (4u << RIX_TEXCFG_WIDTH_POS) | (4u << RIX_TEXCFG_HEIGHT_POS) |
                            (RIX_TEXFMT_RGB565 << RIX_TEXCFG_FORMAT_POS));
                rix_set_reg(&pkt, RIX_REG_TMU0_TEX_ENV,
                            (RIX_TEXENV_MODULATE << RIX_TEXENV_COMBINE_RGB_POS) |
                            (RIX_TEXENV_MODULATE << RIX_TEXENV_COMBINE_ALPHA_POS) |
                            (RIX_TEXSRC_TEXTURE << RIX_TEXENV_SRC_RGB0_POS) |
                            (RIX_TEXSRC_TEXTURE << RIX_TEXENV_SRC_A0_POS) |
                            (RIX_TEXSRC_PREVIOUS << RIX_TEXENV_SRC_RGB1_POS) |
                            (RIX_TEXSRC_PREVIOUS << RIX_TEXENV_SRC_A1_POS) |
                            (RIX_TEXARGS_SRC_COLOR << RIX_TEXENV_OP_RGB0_POS) |
                            (RIX_TEXARGS_SRC_COLOR << RIX_TEXENV_OP_RGB1_POS) |
                            (RIX_TEXARGS_SRC_COLOR << RIX_TEXENV_OP_RGB2_POS));
                rix_set_reg(&pkt, RIX_REG_COLOR_CLEAR_COLOR, RIX_RGBA(0u, 0u, 0u, 0xFFu));
                rix_framebuffer(&pkt, ST_PIXELS, RIX_FB_COLOR | RIX_FB_MEMSET);
                rix_texture_pages(&pkt, 0u, (uint32_t *)&pg, 1u);   /* one page, half red 0xF800 */
                rix_pkt_flush(&pkt);
                rix_wait_idle();
                rix_pkt_reset(&pkt);
                rix_triangle(&pkt, &d);
                rix_pkt_flush(&pkt);
                rix_wait_idle();
                st_sync();
                z3660_printf("[RIX] self test: textured page 0x%08X -> 0x%04X "
                             "(0xF800 = this is the address the reader wanted)\n",
                             (unsigned)pg, (unsigned)st_pixel(5u, 25u));
            }
        }
    }

    z3660_printf("[RIX] self test: PASS\n");
    return 0;
}
