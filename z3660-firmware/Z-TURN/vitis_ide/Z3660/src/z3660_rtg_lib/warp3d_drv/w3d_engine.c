/* w3d_engine.c — see w3d_engine.h. */

#include "w3d_engine.h"

#include <string.h>

/* ------------------------------------------------------------------------- */
/* The clip, in homogeneous space.                                            */
/*                                                                            */
/* Interpolating x, y, z, w, u, v and the colour along an edge with the same  */
/* parameter is exact here, because all of them are linear before the divide. */
/* That is the whole reason the clip belongs here and not downstream: with    */
/* screen space coordinates there is no w to interpolate against.             */
/* ------------------------------------------------------------------------- */

static void w3d_lerp(w3d_engine_vertex_t *o, const w3d_engine_vertex_t *a,
                     const w3d_engine_vertex_t *b, float t)
{
    o->x = a->x + (b->x - a->x) * t;
    o->y = a->y + (b->y - a->y) * t;
    o->z = a->z + (b->z - a->z) * t;
    o->w = a->w + (b->w - a->w) * t;
    o->u = a->u + (b->u - a->u) * t;
    o->v = a->v + (b->v - a->v) * t;
    o->rgba[0] = (uint8_t)((float)a->rgba[0] + ((float)b->rgba[0] - (float)a->rgba[0]) * t);
    o->rgba[1] = (uint8_t)((float)a->rgba[1] + ((float)b->rgba[1] - (float)a->rgba[1]) * t);
    o->rgba[2] = (uint8_t)((float)a->rgba[2] + ((float)b->rgba[2] - (float)a->rgba[2]) * t);
    o->rgba[3] = (uint8_t)((float)a->rgba[3] + ((float)b->rgba[3] - (float)a->rgba[3]) * t);
}

/* Sutherland-Hodgman against w > eps. A triangle against one plane gives at most four vertices. */
static int w3d_clip_near(const w3d_engine_t *e, const w3d_engine_vertex_t in[3],
                         w3d_engine_vertex_t out[4])
{
    int n = 0;
    int i;

    for (i = 0; i < 3; ++i)
    {
        const w3d_engine_vertex_t *cur = &in[i];
        const w3d_engine_vertex_t *nxt = &in[(i + 1) % 3];
        const int cin = (cur->w > e->near_eps);
        const int nin = (nxt->w > e->near_eps);

        if (cin && (n < 4))
        {
            out[n++] = *cur;
        }
        if ((cin != nin) && (n < 4))
        {
            /* w is linear along the edge, so the crossing point is exact. */
            const float t = (cur->w - e->near_eps) / (cur->w - nxt->w);
            w3d_lerp(&out[n], cur, nxt, t);
            ++n;
        }
    }
    return n;
}

static void w3d_project(w3d_engine_t *e, const w3d_engine_vertex_t *v, w3d_engine_out_t *o,
                        int slot)
{
    const float inv = 1.0f / v->w;

    o->x[slot] = v->x * inv;
    /* The core stores the framebuffer bottom up (Rasterizer.v writes row H-1-y). */
    o->y[slot] = (e->height - 1.0f) - (v->y * inv);
    o->z[slot] = v->z * inv;
    /* The core interpolates s and multiplies by 1/interp(q) (AttributeInterpolator.v), so it wants
     * u/w and 1/w: the ratio is the perspective correct coordinate. */
    o->s[slot] = v->u * inv;
    o->t[slot] = v->v * inv;
    o->q[slot] = inv;
    o->r[slot] = (float)v->rgba[0] * (1.0f / 255.0f) * inv;
    o->g[slot] = (float)v->rgba[1] * (1.0f / 255.0f) * inv;
    o->b[slot] = (float)v->rgba[2] * (1.0f / 255.0f) * inv;
    o->a[slot] = (float)v->rgba[3] * (1.0f / 255.0f) * inv;
}

static void w3d_emit_tri(w3d_engine_t *e, const w3d_engine_out_t *tri)
{
    if (e->emit != 0)
    {
        e->emit(e->ctx, tri);
    }
    ++e->emitted;
}

static void w3d_queue(w3d_engine_t *e, const w3d_engine_out_t *tri)
{
    int32_t row;

    if (e->queued == W3D_ENGINE_MAX_TRIS)
    {
        w3d_engine_flush(e);
    }

    e->table[e->queued] = *tri;

    /* The triangle's highest row, in the core's own rows, and the sort key itself.
     *
     * Exact row, not a band of rows. Bands group the triangles that share tiles, which is worth
     * having once the core is told a depth it can compare; until then the order a frame goes out
     * in is what decides which surface is visible over another, and a 32 pixel bucket lets
     * neighbours swap places - measured on the board as CoW3D drawing a few triangles in the
     * wrong place at some angles. This is the same key the pre-engine sort used, down to the
     * comparison, because it sorted the flipped vertices it was about to send. */
    {
        float top = tri->y[0];
        if (tri->y[1] < top) { top = tri->y[1]; }
        if (tri->y[2] < top) { top = tri->y[2]; }
        row = (int32_t)top;
    }
    if (row < 0)
    {
        row = 0;
    }
    e->table[e->queued].row = row;
    ++e->queued;
}

void w3d_engine_init(w3d_engine_t *e, w3d_engine_emit_fn emit, void *ctx,
                     float width, float height)
{
    memset(e, 0, sizeof(*e));
    e->emit = emit;
    e->ctx = ctx;
    e->width = width;
    e->height = height;
    e->near_eps = 0.0f;
}

int w3d_engine_tri(w3d_engine_t *e, const w3d_engine_vertex_t *v)
{
    w3d_engine_out_t o;
    w3d_engine_vertex_t cut[4];
    int n, i, made = 0;

    if ((v[0].w > e->near_eps) && (v[1].w > e->near_eps) && (v[2].w > e->near_eps))
    {
        n = 3;
        cut[0] = v[0];
        cut[1] = v[1];
        cut[2] = v[2];
    }
    else
    {
        n = w3d_clip_near(e, v, cut);
        ++e->clipped;
    }

    if (n < 3)
    {
        return 0;
    }

    for (i = 1; (i + 1) < n; ++i)
    {
        w3d_project(e, &cut[0], &o, 0);
        w3d_project(e, &cut[i], &o, 1);
        w3d_project(e, &cut[i + 1], &o, 2);
        w3d_queue(e, &o);
        ++made;
    }
    return made;
}

void w3d_engine_flush(w3d_engine_t *e)
{
    uint32_t i, j;

    /* Insertion sort by row: the table is small and this runs a few times per frame, and the
     * triangles that share tiles end up next to each other in the stream. */
    for (i = 1u; i < e->queued; ++i)
    {
        const w3d_engine_out_t t = e->table[i];
        j = i;
        while ((j > 0u) && (e->table[j - 1u].row > t.row))
        {
            e->table[j] = e->table[j - 1u];
            --j;
        }
        e->table[j] = t;
    }

    for (i = 0u; i < e->queued; ++i)
    {
        w3d_emit_tri(e, &e->table[i]);
    }
    e->queued = 0u;
}
