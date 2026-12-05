/* Host-side check of the RasterIX command encoder.
 *
 * Build and run on the host:
 *   cc -std=gnu99 -I. test_rix.c rix_cmd.c -o test_rix && ./test_rix
 *
 * Emulates the axi_fifo_mm_s registers, runs the same command sequence the
 * XACP XX19d-RIX firmware uses as its hardware-validated smoke test, and
 * compares word by word against the packet that firmware sends.
 */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <math.h>

#include "rix_cmd.h"
#include "rix_setup.h"

static int fails;

/* Double precision reference of the barycentric coverage at a pixel corner. */
static double ref_edge(double ax, double ay, double bx, double by, double cx, double cy)
{
    return ((cx - ax) * (by - ay)) - ((cy - ay) * (bx - ax));
}

static void ref_coverage(const rix_tri_in_t *t, double px, double py, double cov[3])
{
    const double ax = t->vertex[0][0], ay = t->vertex[0][1];
    const double bx = t->vertex[1][0], by = t->vertex[1][1];
    const double cx = t->vertex[2][0], cy = t->vertex[2][1];
    double area = ref_edge(ax, ay, bx, by, cx, cy);
    double s = (area <= 0.0) ? -1.0 : 1.0;
    area *= s;
    cov[0] = s * ref_edge(bx, by, cx, cy, px, py) / area;
    cov[1] = s * ref_edge(cx, cy, ax, ay, px, py) / area;
    cov[2] = s * ref_edge(ax, ay, bx, by, px, py) / area;
}

static void expect_near(const char *what, double got, double want, double tol)
{
    if (fabs(got - want) > tol)
    {
        printf("FAIL %s: got %.6f want %.6f (tol %g)\n", what, got, want, tol);
        ++fails;
    }
}

#define DEPTH 512u

static uint32_t fifo[DEPTH];
static uint32_t fifo_used;
static uint32_t fifo_isr;
static uint32_t cap[4096];
static uint32_t cap_n;

uint32_t rix_plat_read32(uint32_t addr)
{
    uint32_t off = addr & 0xFFFu;
    switch (off)
    {
    case RIX_FIFO_ISR:  return fifo_isr;
    case RIX_FIFO_TDFV: return DEPTH - fifo_used;
    default:            return 0u;
    }
}

void rix_plat_flush_dcache(uintptr_t addr, uint32_t bytes) { (void)addr; (void)bytes; }

uint64_t rix_plat_cycles(void) { static uint64_t t; return ++t; }
void rix_plat_map_fifo(uintptr_t base) { (void)base; }
void rix_plat_map_uncached(uintptr_t addr) { (void)addr; }
uint32_t rix_plat_dma_base(void) { return 0u; }

void rix_plat_write32(uint32_t addr, uint32_t value)
{
    uint32_t off = addr & 0xFFFu;
    switch (off)
    {
    case RIX_FIFO_ISR:
        fifo_isr &= ~value;
        return;
    case RIX_FIFO_TDFR:
        fifo_used = 0u;
        fifo_isr |= RIX_FIFO_ISR_TRC;
        return;
    case RIX_FIFO_TDFD:
        if (cap_n < sizeof(cap) / sizeof(cap[0])) { cap[cap_n++] = value; }
        if (fifo_used < DEPTH) { fifo[fifo_used++] = value; }
        return;
    case RIX_FIFO_TLF:
        fifo_used = 0u;
        fifo_isr |= RIX_FIFO_ISR_TC;
        return;
    default:
        return;
    }
}

static void expect(const char *what, uint32_t got, uint32_t want)
{
    if (got != want)
    {
        printf("FAIL %s: got 0x%08X want 0x%08X\n", what, got, want);
        ++fails;
    }
}

int main(void)
{
    rix_pkt_t pkt;
    rix_tri_t tri;
    uint32_t pages[2] = { 0x1E000000u, 0x1E000800u };
    int rc;

    /* Reference packet from XACP XX19d-RIX main.c (xacpgpu_test2_idle_poll). */
    static const uint32_t ref[] = {
        0x9000002Cu, 0x00000000u,
        0x10000000u, 0x00000000u, /* feature enable = 0 */
        0x10000003u, 0x00078000u, /* RGBA write mask on */
        0x10000001u, 0x00000000u, /* clear color = black */
        0x10000009u, 0x00200040u, /* render resolution 64 x 32 */
        0x10000010u, 0x06600000u, /* color buffer address */
        0x20080012u               /* 2048 px, color select + memset */
    };

    rc = rix_init(0x7FC40000u);
    if (rc != 0) { printf("FAIL init rc=%d\n", rc); ++fails; }

    rix_pkt_reset(&pkt);
    rix_set_reg(&pkt, RIX_REG_FEATURE_ENABLE, 0u);
    rix_set_reg(&pkt, RIX_REG_FRAGMENT_PIPELINE, RIX_COLOR_MASK_ALL);
    rix_set_reg(&pkt, RIX_REG_COLOR_CLEAR_COLOR, RIX_RGBA(0, 0, 0, 0));
    rix_set_reg(&pkt, RIX_REG_RENDER_RESOLUTION, RIX_XY(64, 32));
    rix_set_reg(&pkt, RIX_REG_COLOR_BUFFER_ADDR, 0x06600000u);
    rix_framebuffer(&pkt, 64u * 32u, RIX_FB_COLOR | RIX_FB_MEMSET);
    rix_pkt_flush(&pkt);

    if (cap_n != sizeof(ref) / sizeof(ref[0]))
    {
        printf("FAIL word count: got %u want %u\n", cap_n,
               (unsigned)(sizeof(ref) / sizeof(ref[0])));
        ++fails;
    }
    else
    {
        uint32_t i;
        for (i = 0u; i < cap_n; ++i)
        {
            expect("packet word", cap[i], ref[i]);
        }
    }

    /* Triangle stream: exactly 49 words, byte sized immediate. */
    memset(&tri, 0, sizeof(tri));
    tri.bb_start = RIX_XY(10, 20);
    tri.bb_end = RIX_XY(30, 40);
    cap_n = 0u;
    rix_pkt_reset(&pkt);
    rix_triangle(&pkt, &tri);
    rix_pkt_flush(&pkt);
    expect("tri header", cap[0], 0x90000000u | ((1u + 49u) * 4u));
    expect("tri opcode", cap[2], (RIX_OP_TRIANGLE_STREAM << 28) | (49u * 4u));
    expect("tri reserved", cap[3], 0u);
    expect("tri bb_start", cap[4], RIX_XY(10, 20));
    if (cap_n != 3u + 49u) { printf("FAIL tri words %u\n", cap_n); ++fails; }

    /* Texture stream: the immediate counts words, not bytes. */
    cap_n = 0u;
    rix_pkt_reset(&pkt);
    rix_texture_pages(&pkt, 0u, pages, 2u);
    rix_pkt_flush(&pkt);
    expect("tex opcode", cap[2], (RIX_OP_TEXTURE_STREAM << 28) | 2u);
    expect("tex page 0", cap[3], 0x1E000000u);
    expect("tex page 1", cap[4], 0x1E000800u);

    /* Fog LUT: byte sized immediate, 33 words. */
    {
        uint32_t lut[RIX_FOG_LUT_WORDS];
        memset(lut, 0, sizeof(lut));
        cap_n = 0u;
        rix_pkt_reset(&pkt);
        rix_fog_lut(&pkt, lut);
        rix_pkt_flush(&pkt);
        expect("fog opcode", cap[2], (RIX_OP_FOG_LUT_STREAM << 28) | (33u * 4u));
    }

    /* A command that does not fit must go to the next packet, never split. */
    cap_n = 0u;
    rix_pkt_reset(&pkt);
    {
        uint32_t i;
        for (i = 0u; i < 11u; ++i) { rix_triangle(&pkt, &tri); }
        rix_pkt_flush(&pkt);
    }
    /* 10 triangles fit in 500 words, the 11th opens a second packet. */
    if (cap_n != (2u + 500u) + (2u + 50u))
    {
        printf("FAIL split: %u words\n", cap_n);
        ++fails;
    }

    /* ---------------------------------------------------------------- */
    /* Triangle setup                                                     */
    /* ---------------------------------------------------------------- */
    {
        rix_tri_in_t tin;
        rix_setup_cfg_t cfg;
        rix_tri_t tri2;
        double cov[3];
        int i, c;

        memset(&tin, 0, sizeof(tin));
        memset(&cfg, 0, sizeof(cfg));
        /* Three 1/w = 1 vertices, an asymmetric triangle. */
        tin.vertex[0][0] = 10.5f; tin.vertex[0][1] = 10.5f;
        tin.vertex[1][0] = 90.5f; tin.vertex[1][1] = 20.5f;
        tin.vertex[2][0] = 30.5f; tin.vertex[2][1] = 80.5f;
        for (i = 0; i < 3; ++i) { tin.vertex[i][3] = 1.0f; }
        tin.vertex[1][2] = 0.5f;
        tin.vertex[2][2] = 0.9f;
        /* Pure red, green and blue, opaque. */
        tin.color[0][0] = 1.0f; tin.color[0][3] = 1.0f;
        tin.color[1][1] = 1.0f; tin.color[1][3] = 1.0f;
        tin.color[2][2] = 1.0f; tin.color[2][3] = 1.0f;
        /* Texture: (0,0), (1,0), (0,1), q = 1. */
        tin.tex[0][1][0] = 1.0f;
        tin.tex[0][2][1] = 1.0f;
        for (i = 0; i < 3; ++i) { tin.tex[0][i][3] = 1.0f; }
        cfg.tmu_enable[0] = 1;

        if (rix_tri_setup(&tri2, &tin, &cfg) != RIX_SETUP_OK)
        {
            printf("FAIL setup returned culled\n");
            ++fails;
        }
        else
        {
            const int32_t bx = (int32_t)(tri2.bb_start & 0xFFFFu);
            const int32_t by = (int32_t)((tri2.bb_start >> 16) & 0xFFFFu);
            const int32_t ex = (int32_t)(tri2.bb_end & 0xFFFFu);
            const int32_t ey = (int32_t)((tri2.bb_end >> 16) & 0xFFFFu);

            if (!(bx < ex && by < ey)) { printf("FAIL bbox empty\n"); ++fails; }
            if (bx < 10 || by < 10 || ex > 92 || ey > 82)
            {
                printf("FAIL bbox out of range: %d,%d %d,%d\n", (int)bx, (int)by, (int)ex, (int)ey);
                ++fails;
            }

            ref_coverage(&tin, (double)bx, (double)by, cov);

            /* The three weights are a partition of unity. */
            expect_near("cov sum", cov[0] + cov[1] + cov[2], 1.0, 1e-9);

            /* Color at the box start matches the barycentric reference, and its
             * per pixel increment does not change the (constant) sum. */
            expect_near("color R", tri2.color[0], cov[0], 3e-3);
            expect_near("color G", tri2.color[1], cov[1], 3e-3);
            expect_near("color B", tri2.color[2], cov[2], 3e-3);
            expect_near("color A", tri2.color[3], 1.0, 1e-6);
            expect_near("color x inc sum",
                        tri2.color_x_inc[0] + tri2.color_x_inc[1] + tri2.color_x_inc[2], 0.0, 1e-6);
            expect_near("color y inc sum",
                        tri2.color_y_inc[0] + tri2.color_y_inc[1] + tri2.color_y_inc[2], 0.0, 1e-6);

            /* Depth: 1/w is one at every vertex, so it interpolates to one, and
             * z stays inside the range of the vertices. */
            expect_near("depth 1/w", tri2.depth_zw[1], 1.0, 1e-6);
            if (tri2.depth_zw[0] < 0.0f || tri2.depth_zw[0] > 0.9f)
            {
                printf("FAIL depth z out of range: %.6f\n", tri2.depth_zw[0]);
                ++fails;
            }

            /* Texture: q interpolates to one, s follows the coverage of v1 and
             * t the coverage of v2. */
            expect_near("tex q", tri2.tex0_stq[2], 1.0, 1e-6);
            expect_near("tex s", tri2.tex0_stq[0], cov[1], 3e-3);
            expect_near("tex t", tri2.tex0_stq[1], cov[2], 3e-3);

            /* Walking one pixel to the right must equal the increment. */
            ref_coverage(&tin, (double)bx + 1.0, (double)by, cov);
            expect_near("color x inc", tri2.color[0] + tri2.color_x_inc[0], cov[0], 5e-3);

            /* A degenerate triangle is culled. */
            tin.vertex[1][0] = tin.vertex[0][0];
            tin.vertex[1][1] = tin.vertex[0][1];
            tin.vertex[2][0] = tin.vertex[0][0];
            tin.vertex[2][1] = tin.vertex[0][1];
            if (rix_tri_setup(&tri2, &tin, &cfg) != RIX_SETUP_CULLED)
            {
                printf("FAIL degenerate triangle not culled\n");
                ++fails;
            }
        }

        /* TMU disabled: the descriptor keeps the texture words at zero. */
        cfg.tmu_enable[0] = 0;
        memset(&tin, 0, sizeof(tin));
        tin.vertex[1][0] = 40.0f;
        tin.vertex[2][1] = 40.0f;
        for (i = 0; i < 3; ++i) { tin.vertex[i][3] = 1.0f; }
        if (rix_tri_setup(&tri2, &tin, &cfg) == RIX_SETUP_OK)
        {
            for (c = 0; c < 3; ++c)
            {
                expect("tex0 word zero", (uint32_t)tri2.tex0_stq[c], 0u);
            }
        }
        else
        {
            printf("FAIL setup culled a valid triangle\n");
            ++fails;
        }
    }

    printf(fails ? "FAILED (%d)\n" : "OK (%d failures)\n", fails);
    return fails != 0;
}
