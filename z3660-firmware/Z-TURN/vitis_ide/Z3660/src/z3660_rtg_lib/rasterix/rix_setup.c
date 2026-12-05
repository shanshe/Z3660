/*
 * RasterIX triangle setup for the Z3660. See rix_setup.h.
 *
 * Port of Rasterizer::rasterize() from ToNi3141's RasterIX driver. The order of
 * the operations, the rounding and the scalings are kept identical to the
 * original even when they look odd (the +0.5f that truncates towards zero for
 * negatives, the uint16 truncation of the bounding box before it is used
 * again), because the hardware only accumulates increments: a different scale
 * or rounding is not a small error, it is a wrong image.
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

#include "rix_setup.h"

#include <math.h>
#include <string.h>

/* Same as Veci::createFromVec: float to fixed point on the sub pixel grid. */
static int32_t rix_to_fixed(float value)
{
    return (int32_t)((value * (float)RIX_EDGE_FUNC_ONE) + 0.5f);
}

/* Edge function of the point c against the edge a->b, in the sub pixel grid.
 * Same expression as Rasterizer::edgeFunctionX, including the 32 bit wrap. */
static int32_t rix_edge_x(int32_t ax, int32_t ay,
                          int32_t bx, int32_t by,
                          int32_t cx, int32_t cy)
{
    int32_t val1 = (cx - ax) * (by - ay);
    int32_t val2 = (cy - ay) * (bx - ax);
    return val1 - val2;
}

/* Vec::normalize: divide the three 1/w values by the length of the triple. */
static void rix_normalize3(float v[3])
{
    float tmp = (v[0] * v[0]) + (v[1] * v[1]) + (v[2] * v[2]);
    tmp = sqrtf(tmp);
    if (tmp < 1e-30f)
    {
        tmp = 1e-30f;
    }
    tmp = 1.0f / tmp;
    v[0] *= tmp;
    v[1] *= tmp;
    v[2] *= tmp;
}

/* out[i] = a[i] * wa + b[i] * wb + c[i] * wc */
static void rix_blend4(float out[4], const float a[4], const float b[4], const float c[4],
                        float wa, float wb, float wc)
{
    int i;
    for (i = 0; i < 4; ++i)
    {
        out[i] = (a[i] * wa) + (b[i] * wb) + (c[i] * wc);
    }
}

int rix_tri_setup(rix_tri_t *out, const rix_tri_in_t *in, const rix_setup_cfg_t *cfg)
{
    int32_t vx[3], vy[3];
    int32_t area, sign;
    int32_t bb_sx, bb_sy, bb_ex, bb_ey;
    float area_inv;
    float wnorm[3], wincxnorm[3], wincynorm[3];
    float w[3];
    int tmu;

    if (out == 0 || in == 0 || cfg == 0)
    {
        return -1;
    }

    memset(out, 0, sizeof(*out));

    /* Fixed point vertex positions and the area of the triangle. */
    vx[0] = rix_to_fixed(in->vertex[0][0]);
    vy[0] = rix_to_fixed(in->vertex[0][1]);
    vx[1] = rix_to_fixed(in->vertex[1][0]);
    vy[1] = rix_to_fixed(in->vertex[1][1]);
    vx[2] = rix_to_fixed(in->vertex[2][0]);
    vy[2] = rix_to_fixed(in->vertex[2][1]);

    area = rix_edge_x(vx[0], vy[0], vx[1], vy[1], vx[2], vy[2]);
    sign = (area <= 0) ? -1 : 1;
    area *= sign;
    if (area <= 0)
    {
        return RIX_SETUP_CULLED;
    }
    area_inv = 1.0f / (float)area;

    /* Bounding box in pixels, with a half pixel bias at the start and one and a
     * half at the end, exactly as the original does. */
    {
        int32_t minx = vx[0], maxx = vx[0], miny = vy[0], maxy = vy[0];
        int i;
        for (i = 1; i < 3; ++i)
        {
            if (vx[i] < minx) { minx = vx[i]; }
            if (vx[i] > maxx) { maxx = vx[i]; }
            if (vy[i] < miny) { miny = vy[i]; }
            if (vy[i] > maxy) { maxy = vy[i]; }
        }
        bb_sx = minx + RIX_EDGE_FUNC_HALF;
        bb_sy = miny + RIX_EDGE_FUNC_HALF;
        bb_ex = maxx + RIX_EDGE_FUNC_ONE + RIX_EDGE_FUNC_HALF;
        bb_ey = maxy + RIX_EDGE_FUNC_ONE + RIX_EDGE_FUNC_HALF;
    }

    /* The bounding box is stored truncated to 16 bits and read back from there
     * afterwards, which is what the original ends up doing. */
    out->bb_start = ((uint32_t)(uint16_t)(bb_sx >> RIX_EDGE_FUNC_SIZE)) |
                    ((uint32_t)(uint16_t)(bb_sy >> RIX_EDGE_FUNC_SIZE) << 16);
    out->bb_end = ((uint32_t)(uint16_t)(bb_ex >> RIX_EDGE_FUNC_SIZE)) |
                  ((uint32_t)(uint16_t)(bb_ey >> RIX_EDGE_FUNC_SIZE) << 16);

    if (cfg->enable_scissor)
    {
        int32_t sx = (int32_t)(out->bb_start & 0xFFFFu) << RIX_EDGE_FUNC_SIZE;
        int32_t sy = (int32_t)((out->bb_start >> 16) & 0xFFFFu) << RIX_EDGE_FUNC_SIZE;
        int32_t ex = (int32_t)(out->bb_end & 0xFFFFu) << RIX_EDGE_FUNC_SIZE;
        int32_t ey = (int32_t)((out->bb_end >> 16) & 0xFFFFu) << RIX_EDGE_FUNC_SIZE;

        if (sx < (cfg->scissor_start_x << RIX_EDGE_FUNC_SIZE))
        {
            sx = cfg->scissor_start_x << RIX_EDGE_FUNC_SIZE;
        }
        if (sy < (cfg->scissor_start_y << RIX_EDGE_FUNC_SIZE))
        {
            sy = cfg->scissor_start_y << RIX_EDGE_FUNC_SIZE;
        }
        if (ex > (cfg->scissor_end_x << RIX_EDGE_FUNC_SIZE))
        {
            ex = cfg->scissor_end_x << RIX_EDGE_FUNC_SIZE;
        }
        if (ey > (cfg->scissor_end_y << RIX_EDGE_FUNC_SIZE))
        {
            ey = cfg->scissor_end_y << RIX_EDGE_FUNC_SIZE;
        }
        if (sx >= ex || sy >= ey)
        {
            return RIX_SETUP_CULLED;
        }
        out->bb_start = ((uint32_t)(uint16_t)(sx >> RIX_EDGE_FUNC_SIZE)) |
                        ((uint32_t)(uint16_t)(sy >> RIX_EDGE_FUNC_SIZE) << 16);
        out->bb_end = ((uint32_t)(uint16_t)(ex >> RIX_EDGE_FUNC_SIZE)) |
                      ((uint32_t)(uint16_t)(ey >> RIX_EDGE_FUNC_SIZE) << 16);
    }

    /* Edge functions at the start of the bounding box and their increments. */
    {
        int32_t px = (int32_t)(out->bb_start & 0xFFFFu) << RIX_EDGE_FUNC_SIZE;
        int32_t py = (int32_t)((out->bb_start >> 16) & 0xFFFFu) << RIX_EDGE_FUNC_SIZE;

        out->w_init[0] = (uint32_t)(rix_edge_x(vx[1], vy[1], vx[2], vy[2], px, py) * sign);
        out->w_init[1] = (uint32_t)(rix_edge_x(vx[2], vy[2], vx[0], vy[0], px, py) * sign);
        out->w_init[2] = (uint32_t)(rix_edge_x(vx[0], vy[0], vx[1], vy[1], px, py) * sign);

        out->w_x_inc[0] = (uint32_t)((vy[2] - vy[1]) * RIX_EDGE_FUNC_ONE * sign);
        out->w_x_inc[1] = (uint32_t)((vy[0] - vy[2]) * RIX_EDGE_FUNC_ONE * sign);
        out->w_x_inc[2] = (uint32_t)((vy[1] - vy[0]) * RIX_EDGE_FUNC_ONE * sign);

        out->w_y_inc[0] = (uint32_t)((vx[1] - vx[2]) * RIX_EDGE_FUNC_ONE * sign);
        out->w_y_inc[1] = (uint32_t)((vx[2] - vx[0]) * RIX_EDGE_FUNC_ONE * sign);
        out->w_y_inc[2] = (uint32_t)((vx[0] - vx[1]) * RIX_EDGE_FUNC_ONE * sign);
    }

    /* Normalized weights: the coverage of each vertex at a point. */
    {
        int i;
        for (i = 0; i < 3; ++i)
        {
            wnorm[i] = (float)(int32_t)out->w_init[i] * area_inv;
            wincxnorm[i] = (float)(int32_t)out->w_x_inc[i] * area_inv;
            wincynorm[i] = (float)(int32_t)out->w_y_inc[i] * area_inv;
        }
    }

    /* The perspective factor of each vertex is 1/w, already in vertex[3]. */
    w[0] = in->vertex[0][3];
    w[1] = in->vertex[1][3];
    w[2] = in->vertex[2][3];
    if (cfg->enable_scaling)
    {
        rix_normalize3(w);
    }

    /* Texture: perspective corrected s/t/q, per TMU. */
    for (tmu = 0; tmu < 2; ++tmu)
    {
        float tex[3][3];
        int i;

        if (!cfg->tmu_enable[tmu])
        {
            continue;
        }

        for (i = 0; i < 3; ++i)
        {
            tex[i][0] = in->tex[tmu][i][0];
            tex[i][1] = in->tex[tmu][i][1];
            tex[i][2] = in->tex[tmu][i][3]; /* q */
        }

        if (cfg->enable_scaling)
        {
            /* Keeps the integer part of s and t inside range for very large
             * texture coordinates. See the original for why the offsets are
             * applied this way, integer truncation included. */
            float mins = tex[0][0], mint = tex[0][1];
            float maxs = tex[0][0], maxt = tex[0][1];
            for (i = 1; i < 3; ++i)
            {
                if (tex[i][0] < mins) { mins = tex[i][0]; }
                if (tex[i][1] < mint) { mint = tex[i][1]; }
                if (tex[i][0] > maxs) { maxs = tex[i][0]; }
                if (tex[i][1] > maxt) { maxt = tex[i][1]; }
            }
            if (mins < -4.0f)
            {
                const float off = (float)(int32_t)mins;
                for (i = 0; i < 3; ++i) { tex[i][0] -= off; }
            }
            if (mint < -4.0f)
            {
                const float off = (float)(int32_t)mint;
                for (i = 0; i < 3; ++i) { tex[i][1] -= off; }
            }
            if (maxs > 4.0f)
            {
                const float off = (float)(int32_t)maxs;
                for (i = 0; i < 3; ++i) { tex[i][0] -= off; }
            }
            if (maxt > 4.0f)
            {
                const float off = (float)(int32_t)maxt;
                for (i = 0; i < 3; ++i) { tex[i][1] -= off; }
            }
        }

        for (i = 0; i < 3; ++i)
        {
            tex[i][0] *= w[i];
            tex[i][1] *= w[i];
            tex[i][2] *= w[i];
        }

        if (tmu == 0)
        {
            int c;
            for (c = 0; c < 3; ++c)
            {
                out->tex0_stq[c] = (tex[0][c] * wnorm[0]) + (tex[1][c] * wnorm[1]) + (tex[2][c] * wnorm[2]);
                out->tex0_stq_x_inc[c] = (tex[0][c] * wincxnorm[0]) + (tex[1][c] * wincxnorm[1]) + (tex[2][c] * wincxnorm[2]);
                out->tex0_stq_y_inc[c] = (tex[0][c] * wincynorm[0]) + (tex[1][c] * wincynorm[1]) + (tex[2][c] * wincynorm[2]);
            }
        }
        else
        {
            int c;
            for (c = 0; c < 3; ++c)
            {
                out->tex1_stq[c] = (tex[0][c] * wnorm[0]) + (tex[1][c] * wnorm[1]) + (tex[2][c] * wnorm[2]);
                out->tex1_stq_x_inc[c] = (tex[0][c] * wincxnorm[0]) + (tex[1][c] * wincxnorm[1]) + (tex[2][c] * wincxnorm[2]);
                out->tex1_stq_y_inc[c] = (tex[0][c] * wincynorm[0]) + (tex[1][c] * wincynorm[1]) + (tex[2][c] * wincynorm[2]);
            }
        }
    }

    /* Depth: z and w interpolated independently, the core divides them. */
    {
        float zw[3][2];
        int i;
        for (i = 0; i < 3; ++i)
        {
            zw[i][0] = in->vertex[i][2];
            zw[i][1] = in->vertex[i][3];
        }
        /* Two components: the helper above walks four floats, so do it by hand. */
        out->depth_zw[0] = (zw[0][0] * wnorm[0]) + (zw[1][0] * wnorm[1]) + (zw[2][0] * wnorm[2]);
        out->depth_zw[1] = (zw[0][1] * wnorm[0]) + (zw[1][1] * wnorm[1]) + (zw[2][1] * wnorm[2]);
        out->depth_zw_x_inc[0] = (zw[0][0] * wincxnorm[0]) + (zw[1][0] * wincxnorm[1]) + (zw[2][0] * wincxnorm[2]);
        out->depth_zw_x_inc[1] = (zw[0][1] * wincxnorm[0]) + (zw[1][1] * wincxnorm[1]) + (zw[2][1] * wincxnorm[2]);
        out->depth_zw_y_inc[0] = (zw[0][0] * wincynorm[0]) + (zw[1][0] * wincynorm[1]) + (zw[2][0] * wincynorm[2]);
        out->depth_zw_y_inc[1] = (zw[0][1] * wincynorm[0]) + (zw[1][1] * wincynorm[1]) + (zw[2][1] * wincynorm[2]);
    }

    /* Color: RGBA interpolated with the same weights. */
    rix_blend4(out->color, in->color[0], in->color[1], in->color[2],
               wnorm[0], wnorm[1], wnorm[2]);
    rix_blend4(out->color_x_inc, in->color[0], in->color[1], in->color[2],
               wincxnorm[0], wincxnorm[1], wincxnorm[2]);
    rix_blend4(out->color_y_inc, in->color[0], in->color[1], in->color[2],
               wincynorm[0], wincynorm[1], wincynorm[2]);

    return RIX_SETUP_OK;
}
