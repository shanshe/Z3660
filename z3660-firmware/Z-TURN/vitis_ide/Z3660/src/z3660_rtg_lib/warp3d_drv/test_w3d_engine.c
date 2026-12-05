/* Host test for the engine: no board, no core. Checks the two things that were wrong before the
 * engine existed — the cut against the near plane and the order the triangles go out in.
 *
 *   cc -o /tmp/test_w3d_engine test_w3d_engine.c w3d_engine.c -lm && /tmp/test_w3d_engine
 */

#include "w3d_engine.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static w3d_engine_out_t got[64];
static int ngot;

static void on_tri(void *ctx, const w3d_engine_out_t *tri)
{
    (void)ctx;
    if (ngot < 64)
    {
        got[ngot] = *tri;
    }
    ++ngot;
}

static int fails;

static void check(int cond, const char *what)
{
    if (!cond)
    {
        printf("FAIL: %s\n", what);
        ++fails;
    }
    else
    {
        printf("ok:   %s\n", what);
    }
}

static void check_near(float a, float b, float tol, const char *what)
{
    const int ok = fabsf(a - b) <= tol;
    if (!ok)
    {
        printf("FAIL: %s (%.6f vs %.6f)\n", what, (double)a, (double)b);
        ++fails;
    }
    else
    {
        printf("ok:   %s\n", what);
    }
}

static w3d_engine_vertex_t vtx(float x, float y, float z, float w, float u, float v)
{
    w3d_engine_vertex_t o;
    memset(&o, 0, sizeof(o));
    o.x = x; o.y = y; o.z = z; o.w = w;
    o.u = u; o.v = v;
    o.rgba[0] = o.rgba[1] = o.rgba[2] = o.rgba[3] = 255;
    return o;
}

int main(void)
{
    w3d_engine_t e;

    /* ---- 1. a triangle fully in front goes out whole ---- */
    w3d_engine_init(&e, on_tri, 0, 640.0f, 480.0f);
    e.near_eps = 0.01f;
    ngot = 0;
    {
        const w3d_engine_vertex_t v[3] = {
            vtx(-1.0f, 1.0f, 1.0f, 2.0f, 0.0f, 0.0f),
            vtx(1.0f, 1.0f, 1.0f, 2.0f, 1.0f, 0.0f),
            vtx(0.0f, -1.0f, 1.0f, 2.0f, 0.5f, 1.0f),
        };
        check(w3d_engine_tri(&e, v) == 1, "triangle in front is one triangle");
        w3d_engine_flush(&e);
        check(ngot == 1, "one triangle emitted");
        check_near(got[0].s[1], 0.5f, 1e-6f, "s = u/w at the second vertex");
        check_near(got[0].q[1], 0.5f, 1e-6f, "q = 1/w at the second vertex");
        check_near(got[0].x[0], -0.5f, 1e-6f, "x projected as x/w");
    }

    /* ---- 2. a triangle that crosses the near plane is cut, not thrown away ---- */
    w3d_engine_init(&e, on_tri, 0, 640.0f, 480.0f);
    e.near_eps = 0.01f;
    ngot = 0;
    {
        const w3d_engine_vertex_t v[3] = {
            vtx(0.0f, 0.0f, 1.0f, 2.0f, 0.0f, 0.0f),
            vtx(4.0f, 0.0f, 1.0f, -1.0f, 1.0f, 0.0f),   /* behind the eye */
            vtx(0.0f, 4.0f, 1.0f, 2.0f, 0.0f, 1.0f),
        };
        const int n = w3d_engine_tri(&e, v);
        w3d_engine_flush(&e);
        check(n == 2, "crossing triangle becomes two");
        check(ngot == 2, "both emitted");
        check(e.clipped == 1, "counted as clipped");
        check(got[0].q[0] > 0.0f && got[0].q[1] > 0.0f && got[0].q[2] > 0.0f,
              "every output vertex is in front of the eye");
        /* The cut vertex must carry the coordinate that belongs to it: s/q has to be the u that was
         * interpolated, which is what keeps the texture attached to the geometry at the cut. */
        {
            int i, bad = 0;
            for (i = 0; i < 3; ++i)
            {
                const float u = got[0].s[i] / got[0].q[i];
                if (!(u >= -0.01f && u <= 1.01f))
                {
                    bad = 1;
                }
            }
            check(!bad, "s/q stays inside the face's u range at the cut");
        }
        /* One vertex of each output triangle is a cut vertex, and it sits exactly on the near
         * plane: q = 1/w = 1/eps. That is what proves the cut plane is where it should be. */
        {
            int i, on_plane = 0;
            for (i = 0; i < 3; ++i)
            {
                if (fabsf(got[0].q[i] - (1.0f / 0.01f)) < 0.01f)
                {
                    ++on_plane;
                }
            }
            check(on_plane >= 1, "the cut vertices sit on the near plane");
        }
    }

    /* ---- 3. triangles go out in row order ---- */
    w3d_engine_init(&e, on_tri, 0, 640.0f, 480.0f);
    e.near_eps = 0.01f;
    ngot = 0;
    {
        /* Three triangles, handed over from the bottom of the screen to the top: the engine has to
         * turn them round so the ones that share tiles are neighbours. The row is the triangle's
         * highest row in the core's bottom up rows - the same key the pre-engine sort used, since
         * that one sorted the vertices after `rix3d_build` had already flipped y. */
        const float ys[3] = { 0.8f, 0.0f, 0.4f };
        int i;
        for (i = 0; i < 3; ++i)
        {
            const w3d_engine_vertex_t v[3] = {
                vtx(-0.5f, ys[i], 1.0f, 2.0f, 0.0f, 0.0f),
                vtx(0.5f, ys[i], 1.0f, 2.0f, 1.0f, 0.0f),
                vtx(0.0f, ys[i] - 0.1f, 1.0f, 2.0f, 0.5f, 1.0f),
            };
            w3d_engine_tri(&e, v);
        }
        w3d_engine_flush(&e);
        check(ngot == 3, "three emitted");
        check((got[0].row <= got[1].row) && (got[1].row <= got[2].row),
              "emitted in ascending row order");
    }

    printf("\n%s (%d failures)\n", fails ? "FAILED" : "PASS", fails);
    return fails ? 1 : 0;
}
