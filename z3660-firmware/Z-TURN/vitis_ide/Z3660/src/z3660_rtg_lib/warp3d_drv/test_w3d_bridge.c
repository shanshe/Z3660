/* Host test for the hito 1 bridge: does putting the engine in the way change what reaches the
 * core? It must not. The reference numbers are computed the way soft3d_rasterix.c computes them
 * today (rix3d_build: y flipped, q = 1/w, s = u/w, colour/w, with RIX3D_Q_RECIP = 1 and
 * RIX3D_TEX_PREMUL_W = 2), and the right hand side goes through w3d_bridge.c and w3d_engine.c.
 * If the two agree, the only thing that changes on the board is the eye plane cut and the band
 * order -- which is exactly what hito 1 is allowed to change.
 *
 *   cc -Wall -Wextra -O1 -o /tmp/test_w3d_bridge test_w3d_bridge.c w3d_bridge.c w3d_engine.c -lm
 *   /tmp/test_w3d_bridge
 */

#include "w3d_bridge.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define VIEW_W 640.0f
#define VIEW_H 480.0f

static w3d_engine_out_t got[16];
static int ngot;

static void on_tri(void *ctx, const w3d_engine_out_t *tri)
{
    (void)ctx;
    if (ngot < 16)
    {
        got[ngot] = *tri;
    }
    ++ngot;
}

static int fails;

static void check(int cond, const char *what)
{
    printf("%s: %s\n", cond ? "ok  " : "FAIL", what);
    if (!cond)
    {
        ++fails;
    }
}

static void check_near(float a, float b, float tol, const char *what)
{
    const int ok = fabsf(a - b) <= tol;
    printf("%s: %s (%.9f vs %.9f)\n", ok ? "ok  " : "FAIL", what, (double)a, (double)b);
    if (!ok)
    {
        ++fails;
    }
}

/* What soft3d_rasterix.c does today, verbatim, as a function to compare against. */
typedef struct
{
    float x, y, z, q, s, t, r, g, b, a;
} today_vtx_t;

static today_vtx_t today(const w3d_screen_vertex_t *p, float height)
{
    today_vtx_t o;
    const float wmul = (p->w != 0.0f) ? (1.0f / p->w) : 1.0f;
    const float inv = (p->w != 0.0f) ? (1.0f / p->w) : 0.0f;

    o.x = p->x;
    o.y = height - 1.0f - p->y;         /* the core keeps its rows bottom up */
    o.z = p->z;
    o.q = inv;                          /* RIX3D_Q_RECIP 1 */
    o.s = p->u * wmul;                  /* RIX3D_TEX_PREMUL_W 2 */
    o.t = p->v * wmul;
    o.r = (float)p->rgba[0] * (1.0f / 255.0f) * wmul;
    o.g = (float)p->rgba[1] * (1.0f / 255.0f) * wmul;
    o.b = (float)p->rgba[2] * (1.0f / 255.0f) * wmul;
    o.a = (float)p->rgba[3] * (1.0f / 255.0f) * wmul;
    return o;
}

static w3d_screen_vertex_t sv(float x, float y, float z, float w, float u, float v,
                              int r, int g, int b, int a)
{
    w3d_screen_vertex_t o;

    o.x = x; o.y = y; o.z = z; o.w = w;
    o.u = u; o.v = v;
    o.rgba[0] = (uint8_t)r; o.rgba[1] = (uint8_t)g;
    o.rgba[2] = (uint8_t)b; o.rgba[3] = (uint8_t)a;
    return o;
}

static void compare(size_t i, const w3d_engine_out_t *t, const today_vtx_t *ref)
{
    static const char *names[10] = { "x", "y", "z", "q", "s", "t", "r", "g", "b", "a" };
    float a[10], b[10];
    int k;

    a[0] = t->x[i]; a[1] = t->y[i]; a[2] = t->z[i];
    a[3] = t->q[i]; a[4] = t->s[i]; a[5] = t->t[i];
    a[6] = t->r[i]; a[7] = t->g[i]; a[8] = t->b[i]; a[9] = t->a[i];

    b[0] = ref->x; b[1] = ref->y; b[2] = ref->z;
    b[3] = ref->q; b[4] = ref->s; b[5] = ref->t;
    b[6] = ref->r; b[7] = ref->g; b[8] = ref->b; b[9] = ref->a;

    for (k = 0; k < 10; ++k)
    {
        char what[96];
        snprintf(what, sizeof(what), "vertex %u %s matches the current path", (unsigned)i, names[k]);
        check_near(a[k], b[k], 1e-4f, what);
    }
}

int main(void)
{
    w3d_engine_t e;
    w3d_engine_vertex_t v[3];
    w3d_screen_vertex_t s[3];

    /* ---- 1. a triangle fully in front goes out with exactly the numbers it goes out with
     *         today, including the colour divided by w (the interpolator treats it like s). */
    w3d_engine_init(&e, on_tri, 0, VIEW_W, VIEW_H);
    e.near_eps = 0.01f;
    ngot = 0;
    s[0] = sv(100.0f, 120.0f, 0.10f, 4.0f, 0.0f, 0.0f, 255, 0, 0, 255);
    s[1] = sv(300.0f, 140.0f, 0.20f, 3.5f, 1.0f, 0.0f, 0, 255, 0, 255);
    s[2] = sv(220.0f, 400.0f, 0.30f, 2.0f, 0.5f, 1.0f, 0, 0, 255, 128);
    {
        int k;
        for (k = 0; k < 3; ++k)
        {
            w3d_bridge_vertex(&v[k], &s[k]);
        }
    }
    check(w3d_engine_tri(&e, v) == 1, "triangle in front is one triangle");
    w3d_engine_flush(&e);
    check(ngot == 1, "one triangle emitted");
    {
        int k;
        for (k = 0; k < 3; ++k)
        {
            const today_vtx_t ref = today(&s[k], VIEW_H);
            compare((size_t)k, &got[0], &ref);
        }
    }

    /* ---- 2. a far vertex is not mistaken for one behind the eye. Its w is large, so 1/w is
     *         small; the engine tests w against the near plane, never the reciprocal. */
    w3d_engine_init(&e, on_tri, 0, VIEW_W, VIEW_H);
    e.near_eps = 0.01f;
    ngot = 0;
    s[0] = sv(10.0f, 10.0f, 0.9f, 500.0f, 0.0f, 0.0f, 255, 255, 255, 255);
    s[1] = sv(600.0f, 10.0f, 0.9f, 400.0f, 1.0f, 0.0f, 255, 255, 255, 255);
    s[2] = sv(300.0f, 470.0f, 0.9f, 300.0f, 0.5f, 1.0f, 255, 255, 255, 255);
    {
        int k;
        for (k = 0; k < 3; ++k)
        {
            w3d_bridge_vertex(&v[k], &s[k]);
        }
    }
    check(w3d_engine_tri(&e, v) == 1, "a distant triangle stays whole");
    w3d_engine_flush(&e);
    check((ngot == 1) && (e.clipped == 0), "and is not counted as clipped");

    /* ---- 3. a triangle crossing the eye plane is cut in two instead of being handed over
     *         mirrored, and no output vertex carries w at or below the plane. */
    w3d_engine_init(&e, on_tri, 0, VIEW_W, VIEW_H);
    e.near_eps = 0.01f;
    ngot = 0;
    s[0] = sv(100.0f, 100.0f, 0.2f, 3.0f, 0.0f, 0.0f, 255, 255, 255, 255);
    s[1] = sv(200.0f, 100.0f, 0.2f, -2.0f, 1.0f, 0.0f, 255, 255, 255, 255);  /* behind */
    s[2] = sv(150.0f, 300.0f, 0.2f, 2.5f, 0.5f, 1.0f, 255, 255, 255, 255);
    {
        int k;
        for (k = 0; k < 3; ++k)
        {
            w3d_bridge_vertex(&v[k], &s[k]);
        }
    }
    check(w3d_engine_tri(&e, v) == 2, "crossing triangle becomes two");
    w3d_engine_flush(&e);
    check(ngot == 2, "both emitted");
    check(e.clipped == 1, "counted as clipped");
    {
        int t, k, bad = 0;
        for (t = 0; t < ngot && t < 16; ++t)
        {
            for (k = 0; k < 3; ++k)
            {
                if (!(got[t].q[k] > 0.0f) || !isfinite(got[t].q[k]) ||
                    !isfinite(got[t].x[k]) || !isfinite(got[t].y[k]))
                {
                    bad = 1;
                }
            }
        }
        check(!bad, "every output vertex is finite and in front of the eye");
    }
    {
        /* The cut vertex sits on the plane, so its projected q is 1/eps exactly: that is what
         * proves the cut is where it says it is and not somewhere convenient. */
        int t, k, on_plane = 0;
        for (t = 0; t < ngot && t < 16; ++t)
        {
            for (k = 0; k < 3; ++k)
            {
                if (fabsf(got[t].q[k] - (1.0f / 0.01f)) < 0.5f)
                {
                    ++on_plane;
                }
            }
        }
        check(on_plane >= 2, "the cut vertices sit on the eye plane");
    }

    /* ---- 4. the rows: the top row decides, in bands of W3D_ENGINE_BAND_H, and they go out in
     *         ascending order whatever order the application produced them in. */
    w3d_engine_init(&e, on_tri, 0, VIEW_W, VIEW_H);
    e.near_eps = 0.01f;
    ngot = 0;
    {
        static const float ys[3] = { 440.0f, 10.0f, 200.0f };   /* screen down, so 440 is lowest */
        int i;
        for (i = 0; i < 3; ++i)
        {
            w3d_screen_vertex_t q[3];
            w3d_engine_vertex_t w[3];
            int k;

            q[0] = sv(100.0f, ys[i], 0.2f, 4.0f, 0.0f, 0.0f, 255, 255, 255, 255);
            q[1] = sv(200.0f, ys[i], 0.2f, 4.0f, 1.0f, 0.0f, 255, 255, 255, 255);
            q[2] = sv(150.0f, ys[i] - 20.0f, 0.2f, 4.0f, 0.5f, 1.0f, 255, 255, 255, 255);
            for (k = 0; k < 3; ++k)
            {
                w3d_bridge_vertex(&w[k], &q[k]);
            }
            w3d_engine_tri(&e, w);
        }
    }
    w3d_engine_flush(&e);
    check(ngot == 3, "three emitted");
    check((got[0].row <= got[1].row) && (got[1].row <= got[2].row),
          "emitted in ascending row order");

    printf("\n%s (%d failures)\n", fails ? "FAILED" : "PASS", fails);
    return fails ? 1 : 0;
}
