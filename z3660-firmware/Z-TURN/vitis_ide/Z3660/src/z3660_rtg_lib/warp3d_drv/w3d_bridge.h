/* w3d_bridge.h — hito 1 of the plan: Wazp3D's screen space back into the engine's clip space.
 *
 * Wazp3D hands this backend a vertex that is already projected: x, y in screen pixels, the window
 * depth in z, and the clip w in p->w, with u, v NOT divided by it. That is enough to rebuild the
 * homogeneous vertex exactly:
 *
 *     x_clip = x * w_clip     y_clip = y * w_clip     z_clip = z * w_clip     w_clip = p->w
 *
 * because x_clip / w_clip is the pixel the application drew. Nothing is approximated: the screen
 * coordinates are already divided, so multiplying them back by w reconstructs the linear quantity
 * the engine interpolates along a cut edge, and after the divide they land on the same pixels.
 *
 * w_clip is p->w itself and not its reciprocal, and that is settled by what the core is fed:
 * rix_setup.h states that vertex[3] is 1/w and tex[][3] is q, the backend sends 1/p->w as both
 * (RIX3D_Q_RECIP), and it divides the texture coordinate and the colour by p->w as well
 * (RIX3D_TEX_PREMUL_W = 2). Every one of those is 1/w_clip exactly when w_clip = p->w. Taking
 * 1/p->w instead would scale s, t and q by w squared and the picture would stop matching the
 * build tagged hardware-3d-ok, which is the one thing hito 1 must not do.
 *
 * This whole file is temporary on purpose: hito 2 hands the engine the eye space vertex from the
 * library that owns it and the bridge goes away.
 */

#ifndef W3D_BRIDGE_H_
#define W3D_BRIDGE_H_

#include "w3d_engine.h"

/* One vertex exactly as the current path has it, before the engine: already projected, with the
 * clip w still in it. */
typedef struct
{
    float x, y, z, w;       /* screen pixels (y downwards), window depth, clip w */
    float u, v;             /* normalised, NOT divided by the clip w */
    uint8_t rgba[4];
} w3d_screen_vertex_t;

/* Rebuilds the homogeneous vertex the engine wants. A vertex that is not in front of the eye
 * keeps its negative w: the engine needs it to place the cut on the eye plane, and it is never
 * projected (see w3d_engine.c). */
void w3d_bridge_vertex(w3d_engine_vertex_t *o, const w3d_screen_vertex_t *in);

#endif /* W3D_BRIDGE_H_ */
