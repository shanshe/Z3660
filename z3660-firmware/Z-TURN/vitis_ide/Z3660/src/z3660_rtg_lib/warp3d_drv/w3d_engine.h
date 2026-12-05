/* w3d_engine.h — the 3D engine that sits between Warp3D and RasterIX.
 *
 * The point of this module is to own the geometry: it takes vertices in clip space, where w is the
 * distance in front of the eye and means one thing only, then
 *
 *   1. cuts the triangle against the near plane, interpolating in homogeneous space so the cut is
 *      exact (this is what leaves holes when it is skipped),
 *   2. projects,
 *   3. sorts the results into screen bands and hands them over in band order, because the core
 *      rasterises in tiles and the order an application produces triangles in reopens the same
 *      tiles over and over,
 *   4. gives the texture coordinates in the form the core wants: s = u/w, t = v/w, q = 1/w.
 *
 * Nothing here touches the FIFO, the core or the board: the caller receives one callback per
 * triangle ready to become a descriptor, so the whole thing can be tested on a workstation.
 */

#ifndef W3D_ENGINE_H_
#define W3D_ENGINE_H_

#include <stdint.h>

/* Triangles held before they are sorted and emitted. Bounded on purpose: the ARM has no room for
 * a whole frame of geometry. */
#define W3D_ENGINE_MAX_TRIS    256

/* One vertex as it arrives: clip space plus the attributes, and no ambiguity about w. */
typedef struct
{
    float x, y, z, w;       /* w > 0 in front of the eye, w <= 0 behind it */
    float u, v;             /* 0..1, NOT divided by w */
    uint8_t rgba[4];
} w3d_engine_vertex_t;

/* One triangle as it leaves: screen space, ready for the core's descriptor. */
typedef struct
{
    float x[3], y[3], z[3]; /* screen pixels; y already flipped for the core's bottom-up rows */
    float s[3], t[3], q[3]; /* s = u/w, t = v/w, q = 1/w */
    float r[3], g[3], b[3], a[3];
    int32_t row;            /* screen row of the highest vertex, in core rows */
} w3d_engine_out_t;

typedef void (*w3d_engine_emit_fn)(void *ctx, const w3d_engine_out_t *tri);

typedef struct
{
    w3d_engine_emit_fn emit;
    void *ctx;
    float width, height;    /* viewport, to project and to flip y */
    float near_eps;         /* anything with w at or below this is behind the eye */
    uint32_t queued;        /* how many triangles wait in the table */
    uint32_t emitted;
    uint32_t clipped;       /* input triangles that had to be cut */
    w3d_engine_out_t table[W3D_ENGINE_MAX_TRIS];
} w3d_engine_t;

void w3d_engine_init(w3d_engine_t *e, w3d_engine_emit_fn emit, void *ctx,
                     float width, float height);

/* Hands over one triangle. Returns the number of triangles it became after the clip (0, 1 or 2).
 * The output may be held back until flush() so it can be sorted: call flush() when the primitive
 * is complete, or it happens on its own when the table fills. */
int w3d_engine_tri(w3d_engine_t *e, const w3d_engine_vertex_t *v);

/* Sorts what is queued by band and emits it. */
void w3d_engine_flush(w3d_engine_t *e);

#endif /* W3D_ENGINE_H_ */
