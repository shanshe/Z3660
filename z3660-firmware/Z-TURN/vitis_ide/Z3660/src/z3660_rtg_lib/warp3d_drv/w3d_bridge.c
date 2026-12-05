/* w3d_bridge.c — see w3d_bridge.h. */

#include "w3d_bridge.h"

void w3d_bridge_vertex(w3d_engine_vertex_t *o, const w3d_screen_vertex_t *in)
{
    /* p->w is the clip w, so the homogeneous vertex is the screen coordinate scaled up by it. */
    o->x = in->x * in->w;
    o->y = in->y * in->w;
    o->z = in->z * in->w;
    o->w = in->w;

    /* Undivided on purpose: the engine divides them, and that is where perspective comes from. */
    o->u = in->u;
    o->v = in->v;

    o->rgba[0] = in->rgba[0];
    o->rgba[1] = in->rgba[1];
    o->rgba[2] = in->rgba[2];
    o->rgba[3] = in->rgba[3];
}
