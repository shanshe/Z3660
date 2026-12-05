/*
 * warp3d.c - Capa W3D_* portable (API pública Warp3D) para la librería RTG
 *
 * Esqueleto (Fase 1) de la capa de alto nivel W3D_* portada del driver Amiga
 * (Z3660_Wazp3D/Wazp3D56.c) a la librería portable libz3660_rtg.a. La capa
 * W3D_* llama a SOFT3D_* DIRECTAMENTE (mismo proceso que el rasterizador),
 * NO por REG_ZZ_SOFT3D_OP.
 *
 * El driver Amiga escribe los opcodes W3D_* en REG_ZZ_W3D_OP y lee el resultado
 * de REG_ZZ_W3D_STATUS. Los argumentos variados de cada función W3D_* se pasan
 * por el struct W3DData en RTG_OFF_W3D_DATA.
 *
 * NOTA: Esta es la Fase 1 (esqueleto). Los cuerpos de los opcodes son stubs
 * vacíos; la lógica real de las funciones W3D_* se portará en la Fase 2.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * GNU General Public License v3.0 or later
 *
 * El código deriva de Wazp3D (Alain Thellier) y del driver MNT ZZ9000.
 */
/* Traces of this file follow the rasteriser switch, which lives in its header. */
#ifndef RIX3D_TRACE
#define RIX3D_TRACE 1
#endif
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stddef.h>

#include "rtg_types.h"
#include "rtg_hal.h"
#include "rtg_memmap.h"
#include "rasterix/rix_cmd.h"   /* rix_plat_map_uncached: the ring section must not be cached */
#include "w3d_portable.h"
#include "w3d_queue.h"        /* the command ring: w3dq_consumer_t, W3DQ_* */
#include "cybergraphics.h"   /* PIXFMT_ARGB32 */
#include "soft3d_protos.h"   /* SOFT3D_* */
#include "heap.h"
#include "gfx.h"             /* swap32/swap16 */
#include "zzregs.h"          /* REG_ZZ_W3D_STATUS */
#include "../video_library.h"  /* extern ZZ_VIDEO_STATE vs (scanout) */

/* soft3d_rasterix.c: is the RasterIX core drawing instead of the software renderer? */
extern int rix3d_enabled(void);

/* soft3d56.c defines the global `Wazp3D` (struct WAZP3D_parameters *) and the
 * heap initialization flag. The W3D_* layer uses them when starting SOFT3D. */
extern struct WAZP3D_parameters *Wazp3D;
extern int heap_initialized;
extern void heap_init(void);

static inline float w3d_u32_bits_to_float(uint32_t bits)
{
    float value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static inline double w3d_u64_bits_to_double(uint64_t bits)
{
    double value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

/* Pointer to the W3DData struct in RTG memory (RTG_OFF_W3D_DATA). Pointed by
 * the dispatcher in rtg_reg_dispatch_init(). */
volatile struct W3DData *w3ddata = NULL;

/* The command ring the library fills instead of poking one opcode per call (w3d_queue.h). The
 * arguments of each command are a copy of struct W3DData, so running one means putting them
 * somewhere every opcode body can read them. That "somewhere" is a private block, NOT the live
 * w3ddata: a synchronous call flushes the ring first, and if the drain wrote over the live block
 * it would destroy the arguments the caller has just filled in. */
static w3dq_consumer_t w3dq_arm;
static int w3dq_arm_ready;
static struct W3DData w3dq_arm_args;

/* The 68k writes W3DQ_ARG_WORDS words per command. If that were not the argument block, the
 * queue would carry a truncated struct and every opcode would read whatever was behind it. */
typedef char w3dq_arg_is_the_argument_block[
    (sizeof(struct W3DData) == (W3DQ_ARG_WORDS * 4u)) ? 1 : -1];

static void w3dq_arm_dispatch(void *ctx, uint32_t op, const void *args)
{
    volatile struct W3DData *live = w3ddata;

    (void)ctx;

    /* Which opcode is running, for the first handful. If the board stops inside the ring, this
     * is the line that says where: the last one printed is the one that did not finish. Bounded
     * so a working driver does not pay for it. */
    {
        static uint32_t shown;
        if (shown < 16u) { ++shown; printf("[W3DQ] op %u\n", (unsigned)(op & W3DQ_OP_MASK)); }
    }

    /* Two opcodes are never queued: creating and destroying the context. They are the only ones
     * that can destroy what every other call needs, and the ring carried one by accident - a
     * command whose opcode arrived as zero - and wiped the context. The symptom was a window that
     * stays blank with no error anywhere, because from then on every call works on nothing.
     *
     * Refusing them costs two comparisons and turns that class of accident into a no-op. The line
     * says which opcode and what the arguments looked like, because "a zeroed command" and "a
     * command with an opcode we do not understand" are different faults. */
    if (((op & W3DQ_OP_MASK) == W3D_OP_CREATECONTEXT) ||
        ((op & W3DQ_OP_MASK) == W3D_OP_DESTROYCONTEXT))
    {
        static uint32_t refused;
        if (refused < 4u)
        {
            const uint32_t *a = (const uint32_t *)args;
            ++refused;
            printf("[W3DQ] refused op %u from the ring, args %08X %08X %08X %08X\n",
                   (unsigned)(op & W3DQ_OP_MASK),
                   a ? (unsigned)a[0] : 0u, a ? (unsigned)a[1] : 0u,
                   a ? (unsigned)a[2] : 0u, a ? (unsigned)a[3] : 0u);
        }
        return;
    }

    if (args != NULL)
    {
        memcpy(&w3dq_arm_args, args, sizeof(w3dq_arm_args));
        w3ddata = &w3dq_arm_args;
    }
    handle_w3d_op((uint16_t)(op & W3DQ_OP_MASK));
    w3ddata = live;
}

/* The 68k cleaned what it wrote; this side may still hold older lines of the ring. */
static void w3dq_arm_invalidate(void *ctx, uint32_t addr, uint32_t len)
{
    (void)ctx;
    rtg_hal_invalidate_cache((uintptr_t)addr, len);
}

/* Multitexture blending stage (copy of struct WAZP3D_blendstage). */
struct w3d_blendstage {
    UBYTE ColorInputA, AlphaInputA;
    UBYTE ColorInputB, AlphaInputB;
    UBYTE ColorInputC, AlphaInputC;
    UBYTE TexEnvMode, padding;
    UBYTE ColorCombineMode, AlphaCombineMode;
    UBYTE FactorRGBA[4];
    UBYTE ScaleRGBA[4];
};

/* ---------------------------------------------------------------------------
 * Contexto portable de la capa W3D_* (copia de struct WAZP3D_context del Amiga
 * pero SIN los campos AmigaOS: window/rastport/font/HOOKEDFUNCTION). La capa
 * W3D_* mantiene aquí su estado de dibujado.
 * ------------------------------------------------------------------------- */
struct w3d_ctx {
    struct state3D state;                 /* drawing state */
    struct point3D P[MAXPRIM];            /* point buffer */
    struct point3D PolyP[MAXPOLY];        /* polygon buffer */
    ULONG Pnb;                            /* points in P */
    WORD PolyPnb;                         /* points in PolyP */
    struct w3d_bitmap bm;                 /* portable destination bitmap */

    /* --- fields of the original WAZP3D_context (without the AmigaOS ones) --- */
    void *SC;                             /* pointer to the SOFT3D context */
    void *firstWT;                        /* texture list */
    void *WT;                             /* bound texture */
    void *texture;                        /* current texture (for SetTexStates) */
    float uresize, vresize;               /* u/v scale of the bound texture */
    ULONG PrimitivesDrawn;                /* primitives drawn since the last update */
    UWORD large, high, bits;              /* bitmap dimensions */
    WORD Xmin, Ymin, Xmax, Ymax;          /* screen scissor */
    ULONG SrcFunc, DstFunc;               /* blend funcs */
    ULONG LogicOp;                        /* logic op */
    ULONG PenMask;                        /* pen mask */
    float FogWmin, FogWmax, FogDensityW;  /* fog params */
    ULONG StencilFunc, StencilRef, StencilMask;
    ULONG StencilSfail, StencilZfail, StencilZpass, StencilWriteMask;
    ULONG ZCompareMode;                   /* z compare mode */
    union { ULONG L[1]; uint8_t b[4]; } EnvRGBA;   /* global env color */
    union { ULONG L[1]; uint8_t b[4]; } MaskRGBA;  /* color mask */
    void *ILpointer;                      /* interleaved-array settings */
    ULONG ILvertexFormat;
    ULONG ILflags;
    int   ILstride;
    ULONG AlphaMode, AlphaRef;            /* alpha mode */
    UBYTE hints[32];                      /* hints */
    ULONG StippleLine, StippleLineFactor, StipplePolygon;  /* stipple (W3D_SetParameter) */
    BOOL CallFlushFrame;                  /* DoUpdate inside the bitmap */
    BOOL CallSetDrawRegion;
    BOOL CallClearZBuffer;
    BOOL CallSetBlending;
    /* Dump* (debug) */
    struct face3D *DumpF;
    struct point3D *DumpP;
    ULONG DumpFnum, DumpPnum, DumpFnb, DumpPnb;
    UWORD Tnb, DumpStage;

    /* --- fields of the original W3D_Context (state and configuration) --- */
    ULONG w3d_state;                 /* hardware state flags (W3D_* bits) */
    ULONG EnableMask, DisableMask;   /* enable/disable state masks */
    ULONG FrontFaceOrder;            /* W3D_CW / W3D_CCW */
    int drivertype;                  /* W3D_DRIVER_* */
    W3D_Scissor scissor;             /* scissor region */
    W3D_Fog fog;                     /* fog parameters */
    ULONG envsupmask;                /* supported envmodes mask */
    ULONG globaltexenvmode;          /* global env mode */
    W3D_Float globaltexenvcolor[4];  /* global env color */
    ULONG CurrentChip, DriverVersion;
    void *VertexPointer; int VPStride; ULONG VPMode, VPFlags;
    void *TexCoordPointer[W3D_MAX_TMU];
    int TPStride[W3D_MAX_TMU]; int TPVOffs[W3D_MAX_TMU];
    int TPWOffs[W3D_MAX_TMU]; ULONG TPFlags[W3D_MAX_TMU];
    W3D_Texture *CurrentTex[W3D_MAX_TMU];
    void *ColorPointer; int CPStride; ULONG CPMode, CPFlags;
    void *specialbuffer;
    ULONG ModeID;
    int yoffset;
    ULONG bmformat;                  /* bitmap format (PIXFMT_*) */
    UBYTE *bmdata;                   /* bitmap memory */
    UBYTE *render_bmdata;            /* bmdata where the last render was drawn
                                      * (to present to the correct buffer if
                                      * MiniGL changes the draw region between
                                      * the draw and the flush) */
    BOOL HWlocked;
    BOOL zbufferalloc, stbufferalloc, zbufferlost;
    void *zbuffer;                   /* pointer to the z-buffer (SOFT3D) */
    void *stencilbuffer;             /* pointer to the stencil buffer (8-bit) */
    BOOL w3dbitmap;
    void *drawregion;                /* destination bitmap (opaque) */
    ULONG format;                    /* bitmap format (W3D_FMT_*) */
    int bprow, width, height, depth;
    BOOL chunky, destalpha;
    int maxtexwidth, maxtexheight, maxtexwidthp, maxtexheightp;
    ULONG supportedfmt;
    void *drawmem;                   /* drawing operations base */
    /* --- multitexture (blend stages) --- */
    struct w3d_blendstage Stage[MAXSTAGE];
    BOOL blendstagesready;
    /* --- draw region backup (W3D_SetDrawRegionTexture) --- */
    void *orig_drawregion;
    void *orig_zbuffer;
    void *orig_stencilbuffer;
    int orig_width, orig_height, orig_yoffset, orig_bprow;
    W3D_Scissor orig_scissor;
};

/* Global context of the W3D_* layer (for now a single context). */
static struct w3d_ctx *w3d_ctx;

/* ---------------------------------------------------------------------------
 * Tabla de callbacks de servicios dependientes de AmigaOS. Inicializada con
 * dummies que devuelven valores por defecto.
 * ------------------------------------------------------------------------- */
static ULONG w3d_dummy_best_mode_id(ULONG width, ULONG height, ULONG depth)
{
    (void)width; (void)height; (void)depth;
    return 0;
}

static void *w3d_dummy_get_bitmap_data(void *bm, int *width, int *height,
                                       int *bprow, int *depth)
{
    (void)bm; (void)width; (void)height; (void)bprow; (void)depth;
    return NULL;
}

/* Converts the ARGB color (0xAARRGGBB, as sent by W3D_ClearDrawRegion /
 * W3D_SetCurrentPen) to the framebuffer pixel in its real format (PIXFMT_*).
 * Returns 0 if the format is not recognized. */
static uint32_t w3d_argb_to_pixel_pc(uint32_t argb)
{
    uint8_t r = (argb >> 16) & 0xff;
    uint8_t g = (argb >>  8) & 0xff;
    uint8_t b = (argb >>  0) & 0xff;
    switch (w3d_ctx->bmformat) {
    case PIXFMT_RGB15PC:  return ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3);
    case PIXFMT_BGR15PC:  return ((b >> 3) << 10) | ((g >> 3) << 5) | (r >> 3);
    case PIXFMT_RGB16PC:  return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
    case PIXFMT_BGR16PC:  return ((b >> 3) << 11) | ((g >> 2) << 5) | (r >> 3);
    default:              return 0;
    }
}

static uint32_t w3d_argb_to_pixel(uint32_t argb)
{
    uint8_t a = (argb >> 24) & 0xff;
    uint8_t r = (argb >> 16) & 0xff;
    uint8_t g = (argb >>  8) & 0xff;
    uint8_t b = (argb >>  0) & 0xff;

    switch (w3d_ctx->bmformat) {
    case PIXFMT_ARGB32:   return (a << 24) | (r << 16) | (g << 8) | b;
    case PIXFMT_BGRA32:   return (a << 24) | (b << 16) | (g << 8) | r;
    case PIXFMT_RGBA32:   return (r << 24) | (g << 16) | (b << 8) | a;
    case PIXFMT_RGB24:    return (r << 16) | (g << 8) | b;
    case PIXFMT_BGR24:    return (b << 16) | (g << 8) | r;
    case PIXFMT_RGB15:    return ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3);
    case PIXFMT_BGR15:    return ((b >> 3) << 10) | ((g >> 3) << 5) | (r >> 3);
    case PIXFMT_RGB16:    return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
    case PIXFMT_BGR16:    return ((b >> 3) << 11) | ((g >> 2) << 5) | (r >> 3);
    case PIXFMT_RGB15PC:
    case PIXFMT_BGR15PC:
    case PIXFMT_RGB16PC:
    case PIXFMT_BGR16PC:  /* little-endian 16bpp: stored with swap */
        return swap16(w3d_argb_to_pixel_pc(argb));
    case PIXFMT_LUT8:     return r;   /* 8-bit palette: best approximation to the R channel */
    default:
        /* Unknown: try 32-bit ARGB by default. */
        return (a << 24) | (r << 16) | (g << 8) | b;
    }
}

static void w3d_dummy_fill_rect(void *bm, int x, int y, int w, int h, ULONG color)
{
    uint32_t pixel;
    uint8_t *row;
    int i, j;

    (void)bm;

    if (w3d_ctx->bmdata == NULL || w3d_ctx->bprow <= 0 || w <= 0 || h <= 0)
        return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x >= w3d_ctx->width || y >= w3d_ctx->height) return;
    if (x + w > w3d_ctx->width)  w = w3d_ctx->width  - x;
    if (y + h > w3d_ctx->height) h = w3d_ctx->height - y;
    if (w <= 0 || h <= 0) return;

    pixel = w3d_argb_to_pixel(color);
    row = w3d_ctx->bmdata + (uint32_t)y * (uint32_t)w3d_ctx->bprow;

    switch (w3d_ctx->bmformat) {
    case PIXFMT_ARGB32: case PIXFMT_BGRA32: case PIXFMT_RGBA32:
        for (j = 0; j < h; j++, row += w3d_ctx->bprow)
            for (i = 0; i < w; i++)
                ((uint32_t *)row)[x + i] = pixel;
        break;
    case PIXFMT_RGB24: case PIXFMT_BGR24:
        for (j = 0; j < h; j++, row += w3d_ctx->bprow) {
            uint8_t *p = row + (size_t)x * 3;
            for (i = 0; i < w; i++, p += 3) {
                p[0] = (pixel >> 16) & 0xff;
                p[1] = (pixel >>  8) & 0xff;
                p[2] = (pixel >>  0) & 0xff;
            }
        }
        break;
    case PIXFMT_RGB15: case PIXFMT_BGR15:
    case PIXFMT_RGB16: case PIXFMT_BGR16:
        for (j = 0; j < h; j++, row += w3d_ctx->bprow)
            for (i = 0; i < w; i++)
                ((uint16_t *)row)[i] = (uint16_t)pixel;
        break;
    case PIXFMT_RGB15PC: case PIXFMT_BGR15PC:
    case PIXFMT_RGB16PC: case PIXFMT_BGR16PC:
        for (j = 0; j < h; j++, row += w3d_ctx->bprow)
            for (i = 0; i < w; i++)
                ((uint16_t *)row)[i] = (uint16_t)w3d_argb_to_pixel_pc(color);
        break;
    case PIXFMT_LUT8:
        for (j = 0; j < h; j++, row += w3d_ctx->bprow)
            for (i = 0; i < w; i++)
                row[i] = (uint8_t)pixel;
        break;
    default:
        /* 32bpp por defecto. */
        for (j = 0; j < h; j++, row += w3d_ctx->bprow)
            for (i = 0; i < w; i++)
                ((uint32_t *)row)[i] = pixel;
        break;
    }
}

static struct w3d_services w3d_services = {
    .best_mode_id     = w3d_dummy_best_mode_id,
    .get_bitmap_data  = w3d_dummy_get_bitmap_data,
    .fill_rect        = w3d_dummy_fill_rect,
};

/* Registra la tabla de servicios dependientes de AmigaOS. */
void w3d_services_set(const struct w3d_services *svc)
{
    if (svc) {
        if (svc->best_mode_id)    w3d_services.best_mode_id    = svc->best_mode_id;
        if (svc->get_bitmap_data) w3d_services.get_bitmap_data = svc->get_bitmap_data;
        if (svc->fill_rect)       w3d_services.fill_rect        = svc->fill_rect;
    }
}

/* ---------------------------------------------------------------------------
 * Parámetros de Wazp3D (struct WAZP3D_parameters) que SOFT3D_Start necesita.
 * En el Amiga lo mantiene la librería Warp3D; aquí lo mantenemos estático.
 * ------------------------------------------------------------------------- */
static struct WAZP3D_parameters w3d_params;

/* ---------------------------------------------------------------------------
 * Helpers internos (portados de Wazp3D56.c)
 * ------------------------------------------------------------------------- */

/* Forward declaration (used by w3d_create_context before its definition). */
static void w3d_set_front_face(ULONG direction);

/* SetState: enables/disables a state bit if the mask allows it. */
static BOOL w3d_set_state(ULONG state, BOOL set)
{
    ULONG newstate;

    if (set)
        if (w3d_ctx->EnableMask & state) {
            newstate = w3d_ctx->w3d_state | state;
            if (w3d_ctx->w3d_state != newstate)
                w3d_ctx->state.Changed = TRUE;
            w3d_ctx->w3d_state = newstate;
            return TRUE;
        }

    if (!set)
        if (w3d_ctx->DisableMask & state) {
            newstate = w3d_ctx->w3d_state & ~state;
            if (w3d_ctx->w3d_state != newstate)
                w3d_ctx->state.Changed = TRUE;
            w3d_ctx->w3d_state = newstate;
            return TRUE;
        }
    return FALSE;
}

/* Maps the destination bitmap format (W3D_FMT_*, format field of the
 * W3D_Bitmap or derived from the depth) to the PIXFMT_* that SOFT3D
 * understands (soft3d56.c:SOFT3D_SetBitmap). This decides how many bits per
 * pixel SOFT3D writes into the framebuffer. depth is the depth in bits per
 * pixel (bprow/width*8). */
static ULONG w3d_fmt_to_pixfmt(ULONG fmt, int depth)
{
    /* IMPORTANT: the physical Z3660 framebuffer stores 32bpp in memory
     * as [B,G,R,A] (BGRA), same as WriteImageBuffer does in the
     * ImageBuffer32 path. That is why the logical ARGB formats (the ones the
     * 68k/host sends) must map to PIXFMT_BGRA32, which uses PixelsOutBGRA and
     * writes [B,G,R,A]. Mapping them to PIXFMT_ARGB32 (PixelsOutARGB) writes
     * [A,R,G,B] and the reds/blues come out swapped in the direct path. */
    switch (fmt) {
    case W3D_FMT_A8R8G8B8:
    case W3D_FMT_R8G8B8A8:
        return PIXFMT_BGRA32;
    case W3D_FMT_A8B8G8R8:
    case W3D_FMT_B8G8R8A8:
        return PIXFMT_ARGB32;
    case W3D_FMT_R8G8B8:
        return PIXFMT_RGB24;
    case W3D_FMT_B8G8R8:
        return PIXFMT_BGR24;
    case W3D_FMT_R5G5B5:
        return PIXFMT_RGB15;
    case W3D_FMT_B5G5R5:
        return PIXFMT_BGR15;
    case W3D_FMT_R5G5B5PC:
        return PIXFMT_RGB15PC;
    case W3D_FMT_B5G5R5PC:
        return PIXFMT_BGR15PC;
    case W3D_FMT_R5G6B5:
        return PIXFMT_RGB16;
    case W3D_FMT_B5G6R5:
        return PIXFMT_BGR16;
    case W3D_FMT_R5G6B5PC:
        return PIXFMT_RGB16PC;
    case W3D_FMT_B5G6R5PC:
        return PIXFMT_BGR16PC;
    case W3D_FMT_CLUT:
        return PIXFMT_LUT8;
    default:
        break;
    }

    /* Fallback: if the 68k/host did not send a recognized W3D_FMT_*, derive
     * from the real bits per pixel of the framebuffer (never assume 32bpp). */
    if (depth == 16)  return PIXFMT_RGB16;
    if (depth == 15)  return PIXFMT_RGB15;
    if (depth == 24)  return PIXFMT_RGB24;
    if (depth == 8)   return PIXFMT_LUT8;
    if (depth == 32)  return PIXFMT_BGRA32;
    return PIXFMT_BGRA32;
}

/* SetDrawRegion: configures the destination bitmap and starts SOFT3D if needed.
 * Ported from SetDrawRegion() of Wazp3D56.c (without AmigaOS). */
static void w3d_set_draw_region(void *bm, int yoffset)
{
    int w = 0, h = 0, bprow = 0, depth = 0;
    void *bmdata;
    BOOL SameSize;

    if (bm == NULL) return;

    if (w3d_ctx->w3dbitmap) {
        /* W3D_Bitmap: the data is directly in the struct. */
        W3D_Bitmap *w3dbm = (W3D_Bitmap *)bm;
        w = w3dbm->width;
        h = w3dbm->height;
        bprow = w3dbm->bprow;
        depth = (w3dbm->bprow / w3dbm->width) * 8;
        /* On host the 68k shim writes dest as the Amiga address of the
         * framebuffer; translate it to a host pointer (same as texsource in
         * w3d_alloc_tex_obj). On the ARM32 firmware rtg_hal_amiga_ptr is
         * identity, so it is a no-op. Without this, Image8/ImageBuffer points
         * to an Amiga address as a host pointer -> segfault when writing
         * pixels in SOFT3D_Flush. */
        bmdata = w3dbm->dest ? rtg_hal_amiga_ptr((uint32_t)(uintptr_t)w3dbm->dest) : NULL;
        w3d_ctx->format = w3dbm->format;
    } else {
        /* Get the bitmap data via the AmigaOS-dependent service. */
        bmdata = w3d_services.get_bitmap_data(bm, &w, &h, &bprow, &depth);
        if (bmdata == NULL) return;
        if (depth == 24)     w3d_ctx->format = W3D_FMT_R8G8B8;
        else if (depth == 32) w3d_ctx->format = W3D_FMT_A8R8G8B8;
        else                  w3d_ctx->format = 0;
    }

    w3d_ctx->width  = w;
    w3d_ctx->height = h;
    w3d_ctx->depth  = depth;
    w3d_ctx->bprow  = bprow;
    w3d_ctx->bmdata = bmdata;
    w3d_ctx->drawregion = bm;
    if (w3d_ctx->bits == 0) w3d_ctx->bits = (bprow / w) * 8;

    /* Map the W3D_FMT_* format (what the 68k/host sends) to the PIXFMT_* that
     * SOFT3D understands. Previously it was fixed to PIXFMT_ARGB32, which
     * forced 32bpp even on 16-bit framebuffers (paint size as 32bit and
     * corrupted colors). */
    w3d_ctx->bmformat = w3d_fmt_to_pixfmt(w3d_ctx->format, depth);

    /* yoffset (double height not supported in portable: ignored). */
    w3d_ctx->yoffset = yoffset;

    SameSize = (w3d_ctx->large == w3d_ctx->width) && (w3d_ctx->high == w3d_ctx->height);
    w3d_ctx->large = w3d_ctx->width;
    w3d_ctx->high  = w3d_ctx->height;

    /* default scissor = whole screen. */
    w3d_ctx->scissor.left   = 0;
    w3d_ctx->scissor.top    = 0;
    w3d_ctx->scissor.width  = w3d_ctx->width;
    w3d_ctx->scissor.height = w3d_ctx->height;
    w3d_ctx->Xmin = w3d_ctx->scissor.left;
    w3d_ctx->Ymin = w3d_ctx->scissor.top;
    w3d_ctx->Xmax = w3d_ctx->Xmin + w3d_ctx->scissor.width  - 1;
    w3d_ctx->Ymax = w3d_ctx->Ymin + w3d_ctx->scissor.height - 1;
    if (w3d_ctx->Xmin < 0) w3d_ctx->Xmin = 0;
    if (w3d_ctx->Ymin < 0) w3d_ctx->Ymin = 0;
    if (w3d_ctx->large < w3d_ctx->Xmax) w3d_ctx->Xmax = w3d_ctx->large;
    if (w3d_ctx->high  < w3d_ctx->Ymax) w3d_ctx->Ymax = w3d_ctx->high;

    /* If SOFT3D is not started, start it. */
    if (w3d_ctx->SC == NULL)
        w3d_ctx->SC = SOFT3D_Start(&w3d_params);

    /* If the bitmap size changed, reallocate the ImageBuffer.
     * Only use ImageBuffer32 (soft to image) if Renderer.ON==0. With
     * Renderer.ON==1 (soft to bitmap) we leave ImageBuffer32==NULL so SOFT3D
     * paints directly to the bitmap via FunctionBitmapIn/Out. */
    if (!SameSize && w3d_params.Renderer.ON == 0)
        SOFT3D_AllocImageBuffer(w3d_ctx->SC, w3d_ctx->large, w3d_ctx->high);

    /* If the bitmap size changed and there is an assigned zbuffer, mark it as
     * "lost" so ZbufferCheck reallocates it with the new size (same as
     * Wazp3D56.c:4776-4780). Without this, the z-test uses an old-size zbuffer
     * and discards/mispaints the geometry. */
    if (!SameSize && w3d_ctx->zbufferalloc)
        w3d_ctx->zbufferlost = TRUE;

    /* SOFT3D: cambiar bitmap y scissor. */
    SOFT3D_SetBitmap(w3d_ctx->SC, bm, w3d_ctx->bmdata, w3d_ctx->bmformat,
                     0, w3d_ctx->yoffset, w3d_ctx->large, w3d_ctx->high);
    SOFT3D_SetClipping(w3d_ctx->SC, w3d_ctx->Xmin, w3d_ctx->Xmax,
                       w3d_ctx->Ymin, w3d_ctx->Ymax);
}

/* ---------------------------------------------------------------------------
 * Funciones W3D_* de contexto y estado (portadas de Wazp3D56.c)
 * ------------------------------------------------------------------------- */

/* W3D_CreateContext: initializes the global context and starts SOFT3D.
 * bm is the destination bitmap (or NULL). Returns a pointer to the context. */
static void *w3d_create_context(void *bm, ULONG flags)
{
    ULONG AllStates = ~0;
    ULONG UnsupportedStates = W3D_ANTI_POINT | W3D_ANTI_LINE | W3D_ANTI_POLYGON |
                             W3D_DITHERING | W3D_LOGICOP | W3D_STENCILBUFFER |
                             W3D_ALPHATEST | W3D_SPECULAR | W3D_TEXMAPPING3D |
                             W3D_CHROMATEST;
    ULONG envsupmask = W3D_REPLACE | W3D_DECAL | W3D_MODULATE | W3D_BLEND;
    ULONG EnableMask, DisableMask;
    ULONG WhiteRGBA[1] = {0xFFFFFFFF};
    ULONG BlackRGBA[1] = {0xFF000000};   /* black in soft3d 0xAABBGGRR format */
    int n;

    (void)flags;   /* for now creation flags are not used */

    /* Initialize the SOFT3D heap if not done. */
    if (heap_initialized == 0) {
        heap_initialized = 1;
        heap_init();
    }

    w3d_ctx = heap_alloc(sizeof(struct w3d_ctx));
    if (w3d_ctx == NULL)
        return NULL;

    /* Configure the Wazp3D parameters (soft to bitmap). */
    memset(&w3d_params, 0, sizeof(w3d_params));
    w3d_params.PrefsIsOpened = 0;
    w3d_params.Renderer.ON = 1;          /* soft to bitmap */
    w3d_params.UseStateTracker.ON = 0;
    /* Same as the 68k driver (Wazp3D56.c:1236, TexMode.ON=0 for Z3660).
     * With TexMode.ON==1, w3d_set_tex_states does NOT force TexEnvMode=W3D_REPLACE
     * (warp3d.c:1853 `if (TexMode.ON != 1)`), the MODULATE that Quake sets via
     * W3D_SetTexEnv is kept, and the polygon comes out with alpha blend against
     * ImageBuffer32==NULL -> blank screen. With TexMode.ON=0 REPLACE is forced
     * and the polygon is written directly (as in the Beta21 path). */
    w3d_params.TexMode.ON = 0;
    w3d_params.PerspMode.ON = 2;
    w3d_params.UseDLL = 0;
    /* TexFmtLie/HackTexs: permiten que W3D_AllocTexObj convierta formatos
     * (sin ellos, matchfmt=FALSE y la textura se rechaza con
     * W3D_UNSUPPORTEDTEXFMT). HackTexs=1 reutiliza datos RGBA. */
    w3d_params.TexFmtLie.ON = 1;
    w3d_params.HackTexs.ON = 3;
    /* Defaults de ReadPrefs (Wazp3D56.c:1216-1221). Sin UseClearImage.ON,
     * SOFT3D_DoUpdate no limpia el ImageBuffer32 con el color de fondo y el
     * fondo muestra basura del frame anterior. Sin UseClearDrawRegion.ON,
     * W3D_ClearDrawRegion no rellena el draw region. */
    w3d_params.UseColorHack.ON = TRUE;
    w3d_params.UseClearDrawRegion.ON = TRUE;
    w3d_params.UseClearImage.ON = TRUE;
    w3d_params.UseMinUpdate.ON = TRUE;
    w3d_params.UseRatioAlpha.ON = TRUE;
    w3d_params.UseAlphaMinMax.ON = TRUE;
    /* QuakeMatrixPatch: replica Beta21 (Wazp3D56.c:618-639). Con ON, cuando el
     * blend es REPLACE y la textura es 32-bit, se fuerza WT->BlendMode
     * (BLENDALPHA/BLENDNOALPHA) para que el alpha de la textura se aplique. En
     * Beta21 el usuario lo tiene a 1 por prefs; aquí se fuerza a 1 para que la
     * vía W3D se comporte igual. */
    w3d_params.QuakeMatrixPatch.ON = 1;
    Wazp3D = &w3d_params;

    /* Limpiar el contexto global. */
    memset(w3d_ctx, 0, sizeof(*w3d_ctx));

    /* flag bit 0: el bitmap destino es un W3D_Bitmap (no un BitMap Amiga via
     * get_bitmap_data). El shim del driver lo construye en RTG. */
    w3d_ctx->w3dbitmap = (flags & 1) ? TRUE : FALSE;

    DisableMask = AllStates;
    EnableMask  = AllStates & (~UnsupportedStates);

    w3d_ctx->DumpStage = 0;
    w3d_ctx->ModeID = 0;
    w3d_ctx->drivertype = W3D_DRIVER_CPU;
    w3d_ctx->w3d_state = 0;
    w3d_ctx->drawregion = NULL;
    w3d_ctx->format = 0;
    w3d_ctx->yoffset = 0;
    w3d_ctx->bprow = 0;
    w3d_ctx->width = 0;
    w3d_ctx->height = 0;
    w3d_ctx->depth = 0;
    w3d_ctx->chunky = FALSE;
    w3d_ctx->destalpha = FALSE;
    w3d_ctx->zbufferalloc = FALSE;
    w3d_ctx->stbufferalloc = FALSE;
    w3d_ctx->HWlocked = FALSE;
    /* NO pisar w3d_ctx->w3dbitmap aqui: se seteo arriba (flags & 1). */
    w3d_ctx->zbufferlost = FALSE;

    w3d_ctx->maxtexwidth  = MAXTEXTURE;
    w3d_ctx->maxtexheight = MAXTEXTURE;
    w3d_ctx->maxtexwidthp = MAXTEXTURE;
    w3d_ctx->maxtexheightp = MAXTEXTURE;

    w3d_ctx->scissor.left   = 0;
    w3d_ctx->scissor.top    = 0;
    w3d_ctx->scissor.width  = 0;
    w3d_ctx->scissor.height = 0;

    w3d_ctx->fog.fog_color.r = 1.0;
    w3d_ctx->fog.fog_color.g = 1.0;
    w3d_ctx->fog.fog_color.b = 1.0;
    w3d_ctx->fog.fog_start   = MINZ;
    w3d_ctx->fog.fog_end     = MAXZ;
    w3d_ctx->fog.fog_density = 0.1;

    w3d_ctx->envsupmask = envsupmask;
    w3d_ctx->globaltexenvmode = W3D_MODULATE;
    w3d_ctx->globaltexenvcolor[0] = 1.0;
    w3d_ctx->globaltexenvcolor[1] = 1.0;
    w3d_ctx->globaltexenvcolor[2] = 1.0;
    w3d_ctx->globaltexenvcolor[3] = 1.0;
    w3d_ctx->EnvRGBA.b[0] = 255;
    w3d_ctx->EnvRGBA.b[1] = 255;
    w3d_ctx->EnvRGBA.b[2] = 255;
    w3d_ctx->EnvRGBA.b[3] = 255;

    w3d_ctx->DisableMask = DisableMask;
    w3d_ctx->EnableMask  = EnableMask;
    w3d_ctx->CurrentChip = W3D_CHIP_UNKNOWN;
    w3d_ctx->DriverVersion = 1;

    w3d_ctx->VertexPointer = NULL;
    w3d_ctx->VPStride = 0;
    w3d_ctx->VPMode = 0;
    w3d_ctx->VPFlags = 0;
    for (n = 0; n < W3D_MAX_TMU; n++) {
        w3d_ctx->CurrentTex[n] = NULL;
        w3d_ctx->TexCoordPointer[n] = NULL;
        w3d_ctx->TPStride[n] = 0;
        w3d_ctx->TPVOffs[n] = 0;
        w3d_ctx->TPWOffs[n] = 0;
        w3d_ctx->TPFlags[n] = 0;
    }
    w3d_ctx->ColorPointer = NULL;
    w3d_ctx->CPStride = 0;
    w3d_ctx->CPMode = 0;
    w3d_ctx->CPFlags = 0;
    w3d_ctx->specialbuffer = NULL;

    /* Estados por defecto. */
    w3d_set_state(W3D_AUTOTEXMANAGEMENT, TRUE);
    w3d_set_state(W3D_SYNCHRON,     FALSE);
    w3d_set_state(W3D_INDIRECT,     FALSE);
    w3d_set_state(W3D_TEXMAPPING,   TRUE);
    w3d_set_state(W3D_PERSPECTIVE,  TRUE);
    w3d_set_state(W3D_FAST,         FALSE);
    w3d_set_state(W3D_GOURAUD,      TRUE);
    w3d_set_state(W3D_ZBUFFER,      FALSE);
    w3d_set_state(W3D_ZBUFFERUPDATE, FALSE);
    w3d_set_state(W3D_BLENDING,     FALSE);
    w3d_set_state(W3D_FOGGING,      FALSE);
    w3d_set_state(W3D_ANTI_POINT,   FALSE);
    w3d_set_state(W3D_ANTI_LINE,    FALSE);
    w3d_set_state(W3D_ANTI_POLYGON, FALSE);
    w3d_set_state(W3D_ANTI_FULLSCREEN, FALSE);
    w3d_set_state(W3D_DITHERING,    FALSE);
    w3d_set_state(W3D_LOGICOP,      FALSE);
    w3d_set_state(W3D_STENCILBUFFER, FALSE);
    w3d_set_state(W3D_DOUBLEHEIGHT, FALSE);
    w3d_set_state(W3D_ALPHATEST,    FALSE);
    w3d_set_state(W3D_SPECULAR,     FALSE);
    w3d_set_state(W3D_TEXMAPPING3D, FALSE);
    w3d_set_state(W3D_CHROMATEST,   FALSE);
    w3d_set_state(W3D_GLOBALTEXENV, FALSE);

    w3d_ctx->firstWT = NULL;
    w3d_ctx->CallFlushFrame = w3d_ctx->CallSetDrawRegion = w3d_ctx->CallClearZBuffer = FALSE;
    w3d_ctx->CallSetBlending = FALSE;
    w3d_ctx->ZCompareMode = W3D_Z_ALWAYS;
    w3d_ctx->SrcFunc = W3D_SRC_ALPHA;
    w3d_ctx->DstFunc = W3D_ONE_MINUS_SRC_ALPHA;
    w3d_ctx->WT = NULL;
    w3d_ctx->Tnb = 0;
    w3d_ctx->Pnb = 0;

    /* Estado de dibujo por defecto. */
    w3d_ctx->state.ZMode     = ZMODE(0, W3D_Z_ALWAYS);
    w3d_ctx->state.BlendMode = BLENDREPLACE;
    w3d_ctx->state.UseGouraud = FALSE;
    w3d_ctx->state.TexEnvMode = 0;
    w3d_ctx->state.PerspMode = 0;
    w3d_ctx->state.CullingMode = W3D_CCW;

    COPYRGBA(w3d_ctx->state.FogRGBA.L,     WhiteRGBA);
    COPYRGBA(w3d_ctx->state.CurrentRGBA.L, WhiteRGBA);
    COPYRGBA(w3d_ctx->state.EnvRGBA.L,     WhiteRGBA);
    COPYRGBA(w3d_ctx->state.BackRGBA.L,    BlackRGBA);

    w3d_ctx->state.PointSize = 1;
    w3d_ctx->state.LineSize  = 1;
    w3d_ctx->state.UseFog = FALSE;
    w3d_ctx->state.FogMode = 0;
    w3d_ctx->state.FogZmin = MINZ;
    w3d_ctx->state.FogZmax = MAXZ;
    w3d_ctx->state.FogDensity = 0.0;
    w3d_ctx->state.UseTex = FALSE;
    w3d_ctx->state.ST = NULL;
    w3d_ctx->state.Changed = TRUE;

    w3d_ctx->FrontFaceOrder = W3D_CCW;
    w3d_set_front_face(w3d_ctx->FrontFaceOrder);

    /* Configurar el bitmap destino (arranca SOFT3D). */
    if (bm != NULL)
        w3d_set_draw_region(bm, 0);

    if (w3d_ctx->SC == NULL)
        return NULL;

    return w3d_ctx;
}

/* Forward declarations: used by w3d_destroy_context, defined below. */
static void w3d_destroy_context(void);
static ULONG w3d_free_all_tex_obj(void);
static ULONG w3d_free_z_buffer(void);

/* W3D_DestroyContext: closes SOFT3D and frees EVERYTHING the context allocated
 * in the heap (textures, z-buffer, stencil and the context itself). Without
 * this, the textures/z-buffer stay in alloced_chunks and accumulate between
 * app runs (the 68k resets without resetting the ARM) -> fragmentation up to
 * CHUNK_LIST_CAP -> assert in chunk_list_insert. */
static void w3d_destroy_context(void)
{
    if (w3d_ctx == NULL)
        return;

    /* Free all the context textures (its firstWT list). */
    if (w3d_ctx->firstWT != NULL)
        w3d_free_all_tex_obj();

    /* Free the z-buffer and stencil if assigned. */
    if (w3d_ctx->zbufferalloc)
        w3d_free_z_buffer();
    if (w3d_ctx->stencilbuffer != NULL) {
        heap_free(w3d_ctx->stencilbuffer);
        w3d_ctx->stencilbuffer = NULL;
        w3d_ctx->stbufferalloc = FALSE;
    }

    if (w3d_ctx->SC != NULL) {
        SOFT3D_End(w3d_ctx->SC);
        w3d_ctx->SC = NULL;
    }
    heap_free(w3d_ctx);
    w3d_ctx = NULL;
}

/* W3D_SetState: activa/desactiva un estado. */
static ULONG w3d_set_state_w3d(ULONG state, ULONG action)
{
    if (w3d_set_state(state, (action == W3D_ENABLE)) == FALSE)
        return W3D_UNSUPPORTEDSTATE;

    if (state == W3D_ZBUFFERUPDATE)
        if (action == W3D_ENABLE)
            w3d_set_state(W3D_ZBUFFER, W3D_ENABLE);

    if (state == W3D_BLENDING)
        w3d_ctx->CallSetBlending = TRUE;

    if (state == W3D_CULLFACE)
        w3d_set_front_face(w3d_ctx->FrontFaceOrder);

    if (state == W3D_SCISSOR) {
        if (action == W3D_ENABLE) {
            w3d_ctx->Xmin = w3d_ctx->scissor.left;
            w3d_ctx->Ymin = w3d_ctx->scissor.top;
            w3d_ctx->Xmax = w3d_ctx->Xmin + w3d_ctx->scissor.width  - 1;
            w3d_ctx->Ymax = w3d_ctx->Ymin + w3d_ctx->scissor.height - 1;
        } else {
            w3d_ctx->Xmin = 0;
            w3d_ctx->Ymin = 0;
            w3d_ctx->Xmax = w3d_ctx->large;
            w3d_ctx->Ymax = w3d_ctx->high;
        }
        SOFT3D_SetClipping(w3d_ctx->SC, w3d_ctx->Xmin, w3d_ctx->Xmax,
                           w3d_ctx->Ymin, w3d_ctx->Ymax);
    }

    return W3D_SUCCESS;
}

/* W3D_GetState: devuelve W3D_ENABLED/W3D_DISABLED para un estado. */
static ULONG w3d_get_state(ULONG state)
{
    return (w3d_ctx->w3d_state & state) ? W3D_ENABLED : W3D_DISABLED;
}

/* W3D_SetFrontFace: configura el orden de los frentes. */
static void w3d_set_front_face(ULONG direction)
{
    /* No context: nothing to set. A queued command can arrive while the context is still being
     * built, and dereferencing it there is a data abort that takes the whole firmware with it -
     * the board showed exactly that, the log stopping one line after the opcode. */
    if (w3d_ctx == NULL)
        return;
    w3d_ctx->state.CullingMode = w3d_ctx->FrontFaceOrder = direction;

    if (!(w3d_ctx->w3d_state & W3D_CULLFACE))
        w3d_ctx->state.CullingMode = W3D_NOW;
    w3d_ctx->state.Changed = TRUE;
}

/* W3D_Hint: guarda un hint de calidad. */
static ULONG w3d_hint(ULONG mode, ULONG quality)
{
    if (mode < 32)
        w3d_ctx->hints[mode] = (UBYTE)quality;
    return W3D_SUCCESS;
}

/* W3D_CheckDriver: devuelve el tipo de driver. */
static ULONG w3d_check_driver(void)
{
    /* El API Warp3D permite llamar W3D_CheckDriver antes de crear contexto
     * (query de capacidades en el init de la app). En ese punto w3d_ctx no
     * está garantizado (NULL o basura si algo lo corrompió); devolver el
     * driver por defecto en vez de dereferenciar un puntero inválido. */
    if (w3d_ctx == NULL)
        return W3D_DRIVER_CPU;
    return w3d_ctx->drivertype;
}

/* W3D_LockHardware: bloquea el hardware. */
static ULONG w3d_lock_hardware(void)
{
    w3d_ctx->HWlocked = TRUE;
    return W3D_SUCCESS;
}

/* How much of the frame is not background, sampled every 16th pixel. The core draws straight into
 * the RTG bitmap; if this number is healthy right before the present and zero right after, then
 * something in the present is erasing the frame - and that is the whole question. The top-left
 * pixel is the reference, which is background because the application clears the buffer. */
static void rix3d_report_fb(const char *when)
{
    extern void *rix3d_fb_ptr(void);
    extern unsigned rix3d_fb_size(void);
    extern void rtg_hal_invalidate_cache(uintptr_t addr, uint32_t len);

    void *fb = rix3d_fb_ptr();
    const unsigned total = rix3d_fb_size();
    uint32_t i, differ = 0u, sampled = 0u;
    const uint16_t *p;

    if (fb == NULL || total == 0u)
    {
        return;
    }

    rtg_hal_invalidate_cache((uintptr_t)fb, total * 2u);
    p = (const uint16_t *)fb;

    for (i = 0u; i < total; i += 16u)
    {
        ++sampled;
        if (p[i] != p[0])
        {
            ++differ;
        }
    }

    printf("[W3D] fb %s: %u of %u differ from 0x%04X\n",
           when, (unsigned)differ, (unsigned)sampled, (unsigned)p[0]);
}

/* Forward declaration (w3d_flush_frame se define mas abajo). */
static void w3d_flush_frame(void);

/* Forward declarations (w3d_zbuffer_check se define mas abajo, pero se llama
 * desde w3d_draw_primitive / w3d_clear_z_buffer / w3d_write_z_span). */
static void w3d_zbuffer_check(void);
static ULONG w3d_alloc_z_buffer(void);
static ULONG w3d_free_z_buffer(void);

/* W3D_UnLockHardware: desbloquea el hardware. Presenta el frame pendiente
 * (DoUpdate) si la app no usa las funciones de update (W3D_FlushFrame /
 * W3D_SetDrawRegion / W3D_ClearZBuffer), igual que el original Wazp3D56.c. */
static void w3d_unlock_hardware(void)
{
    w3d_ctx->HWlocked = FALSE;
    if (!w3d_ctx->CallFlushFrame)
    if (!w3d_ctx->CallSetDrawRegion)
    if (!w3d_ctx->CallClearZBuffer)
        w3d_flush_frame();
}

/* W3D_WaitIdle: waits until the HW is idle (no-op in soft3d). */
static void w3d_wait_idle(void)
{
}

/* W3D_CheckIdle: returns W3D_SUCCESS if the HW is idle. */
static ULONG w3d_check_idle(void)
{
    return W3D_SUCCESS;
}

/* ---------------------------------------------------------------------------
 * Driver CPU portable (W3D_GetDrivers). Un único driver software.
 * ------------------------------------------------------------------------- */
static char w3d_driver_name[] = "Wazp3D (soft3d)";

static W3D_Driver w3d_driver = {
    .ChipID   = W3D_CHIP_UNKNOWN,
    .formats  = ALLCOLORFORMATS,
    .name     = w3d_driver_name,
    .swdriver = W3D_TRUE,
};

static W3D_Driver *w3d_driver_list[2] = { &w3d_driver, NULL };

/* ---------------------------------------------------------------------------
 * Funciones W3D_* de query y formatos (portadas de Wazp3D56.c)
 * ------------------------------------------------------------------------- */

/* W3D_QueryDriver: devuelve el nivel de soporte del driver para un query. */
static ULONG w3d_query_driver(W3D_Driver *driver, ULONG query, ULONG destfmt)
{
    ULONG result;
    ULONG support = W3D_NOT_SUPPORTED;

    (void)destfmt;

    /* patch: StormMesa puede enviar driver=NULL. */
    if (driver != NULL)
        if (driver != &w3d_driver)
            return support;

    switch (query) {
    /* Completado contra el QueryDriver original del 68k (Wazp3D56.c:2747):
     * las apps (BlitzQuake, Wazp3D-Prefs, ...) consultan estas capacidades
     * y abortan antes de abrir la ventana RTG si no se reportan como
     * soportadas. W3D_FULLY_SUPPORTED == 3. */
    case W3D_Q_DRAW_POINT:
    case W3D_Q_DRAW_LINE:
    case W3D_Q_DRAW_TRIANGLE:
    case W3D_Q_DRAW_POINT_X:
    case W3D_Q_DRAW_POINT_FX:
    case W3D_Q_DRAW_POINT_TEX:
    case W3D_Q_DRAW_LINE_FX:
    case W3D_Q_DRAW_LINE_TEX:
    case W3D_Q_TEXMAPPING:
    case W3D_Q_LINEAR_REPEAT:
    case W3D_Q_PERSP_REPEAT:
    case W3D_Q_ZBUFFER:
    case W3D_Q_ZBUFFERUPDATE:
    case W3D_Q_ZCOMPAREMODES:
    case W3D_Q_BLENDING:
    case W3D_Q_SRCFACTORS:
    case W3D_Q_DESTFACTORS:
    case W3D_Q_ONE_ONE:
    case W3D_Q_GOURAUDSHADING:
    case W3D_Q_FLATSHADING:
    case W3D_Q_PERSPECTIVE:
    case W3D_Q_SCISSOR:
    case W3D_Q_CULLFACE:
    case W3D_Q_FOGGING:
    case W3D_Q_LINEAR:
    case W3D_Q_EXPONENTIAL:
    case W3D_Q_S_EXPONENTIAL:
    case W3D_Q_INTERPOLATED:
    case W3D_Q_RECTTEXTURES:
    case W3D_Q_ENV_REPLACE:
    case W3D_Q_ENV_DECAL:
    case W3D_Q_ENV_MODULATE:
    case W3D_Q_ENV_BLEND:
        support = W3D_FULLY_SUPPORTED;
        break;
    /* antialiasing fullscreen: partially supported (soft3d) */
    case W3D_Q_ANTIALIASING:
    case W3D_Q_ANTI_FULLSCREEN:
        support = W3D_PARTIALLY_SUPPORTED;
        break;
    /* maximum texture sizes: MAXTEXTURE (2048) */
    case W3D_Q_MAXTEXWIDTH:
    case W3D_Q_MAXTEXHEIGHT:
    case W3D_Q_MAXTEXWIDTH_P:
    case W3D_Q_MAXTEXHEIGHT_P:
        support = MAXTEXTURE;
        break;
    default:
        support = W3D_NOT_SUPPORTED;
        break;
    }
    result = support;
#ifdef W3D_DEBUG_DATA
    {
        static unsigned long _qn = 0;
        if (_qn < 40) {
            printf("[Q] query=%lu -> %lu (destfmt=%lu)\n",
                   (unsigned long)query, (unsigned long)result, (unsigned long)destfmt);
            _qn++;
        }
    }
#endif
    return result;
}

/* W3D_GetTexFmtInfo: returns the support level of a texture format. */
static ULONG w3d_get_texfmt_info(W3D_Driver *driver, ULONG texfmt, ULONG destfmt)
{
    ULONG support = W3D_TEXFMT_SUPPORTED;
    ULONG fast = W3D_TEXFMT_SUPPORTED | W3D_TEXFMT_FAST | W3D_TEXFMT_ARGBFAST;

    (void)destfmt;

    /* patch: StormMesa puede enviar driver=NULL. */
    if (driver != NULL)
        if (driver != &w3d_driver)
            return W3D_TEXFMT_UNSUPPORTED;

    if (texfmt == W3D_R8G8B8 || texfmt == W3D_A8R8G8B8 || texfmt == W3D_R8G8B8A8)
        support = fast;

#ifdef W3D_DEBUG_DATA
    {
        static unsigned long _tfn = 0;
        if (_tfn < 20) {
            printf("[TF] texfmt=%lu -> %lu (destfmt=%lu)\n",
                   (unsigned long)texfmt, (unsigned long)support, (unsigned long)destfmt);
            _tfn++;
        }
    }
#endif
    return support;
}

/* W3D_Query: queries the driver support (there is only one driver). */
static ULONG w3d_query(ULONG query, ULONG destfmt)
{
    return w3d_query_driver(&w3d_driver, query, destfmt);
}

/* W3D_GetDriverState: returns the driver state. */
static ULONG w3d_get_driver_state(void)
{
    return w3d_ctx->w3d_state;
}

/* W3D_GetDestFmt: returns the bitmask of texture/destination formats that the
 * driver supports. The 68k (W3D_GetDestFmt in Wazp3D56.c:2910) returns
 * Wazp3D->driver.formats; returning the current bitmap format (w3d_ctx->format,
 * often 0) makes apps like BlitzQuake/Wazp3D-Prefs abort. */
static ULONG w3d_get_dest_fmt(void)
{
    return w3d_driver.formats;
}

/* W3D_GetDrivers: returns the drivers array (NULL-terminated). */
static W3D_Driver **w3d_get_drivers(void)
{
    return w3d_driver_list;
}

/* ---------------------------------------------------------------------------
 * Texturas (portadas de Wazp3D56.c, sin AmigaOS)
 * ------------------------------------------------------------------------- */

/* Tags (not defined in the portable code; defined locally). */
#ifndef TAG_DONE
#define TAG_DONE 0
#endif
#ifndef TAG_MORE
#define TAG_MORE 1
#endif
#ifndef TAG_USER
#define TAG_USER (1UL << 31)
#endif
struct TagItem {
    ULONG ti_Tag;
    ULONG ti_Data;   /* 32 bits: 68k layout, 8 bytes per tag on ALL
                      * architectures (ARM32 and ARM64). The 68k shim writes
                      * 8-byte tags in RTG scratch; if ARM64 used uintptr_t
                      * (16 bytes) it would read ti_Data from the padding word
                      * -> garbage tags. */
};

/* Portable texture (copy of the Amiga struct WAZP3D_texture, without AmigaOS). */
struct w3d_texture {
    UBYTE *pt;
    UWORD large, high, bits, format;
    UBYTE name[40];
    UBYTE BlendMode;
    UWORD Tnum;
    union { ULONG L[1]; uint8_t b[4]; } EnvRGBA;
    UBYTE BorderRGBA[4];
    UBYTE ChromaTestMinRGBA[4];
    UBYTE ChromaTestMaxRGBA[4];
    ULONG ChromaTestMode;
    ULONG MinFilter, MagFilter, TexEnv;
    BOOL  MinFiltering, MagFiltering, MinMipmapping;
    BOOL  Smode, Tmode;
    void *nextWT;        /* next texture in the list */
    void *ST;            /* pointer to the SOFT3D_texture */
    UBYTE *own_tex;      /* own copy of the texsource (per-texture): the shim
                          * shares ONE buffer for all the context textures and
                          * they overwrite each other; each texture needs its
                          * own persistent storage (like the stable 68k
                          * texsource in SOFT3D 1). */
    ULONG orig_fmt;      /* original format (texfmtsrc) before the ARGB->RGBA
                          * conversion of the alloc; the update needs to know
                          * if the incoming teximage is A8R8G8B8 to convert it. */
    W3D_Texture texture; /* embedded Warp3D struct */
};

/* CPURAM_ptr -> WT mapping table. The public W3D_Texture struct lives in
 * CPURAM (stable, BE, owned by the 68k), as in SOFT3D 1. The ARM cannot write
 * texture->driver in that shared struct (it would corrupt what miniGL reads
 * and it is in BE), so it keeps here the CPURAM_ptr -> internal WT relation
 * for later calls (Bind/Update/Draw/Free). */
#define W3D_MAX_TEX_LOOKUP 512
static struct w3d_texture *w3d_tex_lookup[W3D_MAX_TEX_LOOKUP];
static uint32_t w3d_tex_lookup_cpu[W3D_MAX_TEX_LOOKUP];
static int w3d_tex_lookup_count = 0;

/* Finds the internal WT associated with a CPURAM pointer (or NULL). */
static struct w3d_texture *w3d_tex_find(uint32_t cpu_ptr)
{
    int i;
    for (i = 0; i < w3d_tex_lookup_count; i++)
        if (w3d_tex_lookup_cpu[i] == cpu_ptr)
            return w3d_tex_lookup[i];
    return NULL;
}

/* Registers the CPURAM_ptr -> WT mapping. */
static void w3d_tex_register(uint32_t cpu_ptr, struct w3d_texture *WT)
{
    if (w3d_tex_lookup_count < W3D_MAX_TEX_LOOKUP) {
        w3d_tex_lookup_cpu[w3d_tex_lookup_count] = cpu_ptr;
        w3d_tex_lookup[w3d_tex_lookup_count] = WT;
        w3d_tex_lookup_count++;
    }
}

/* Removes the CPURAM_ptr -> WT mapping (swap with the last). */
static void w3d_tex_unregister(uint32_t cpu_ptr)
{
    int i;
    for (i = 0; i < w3d_tex_lookup_count; i++)
        if (w3d_tex_lookup_cpu[i] == cpu_ptr) {
            w3d_tex_lookup_cpu[i] = w3d_tex_lookup_cpu[w3d_tex_lookup_count - 1];
            w3d_tex_lookup[i] = w3d_tex_lookup[w3d_tex_lookup_count - 1];
            w3d_tex_lookup_count--;
            return;
        }
}

/* Converts a CPURAM pointer (the one miniGL keeps) to the internal ARM
 * W3D_Texture* (the one embedded in WT). Returns NULL if not registered. */
static W3D_Texture *w3d_tex_from_cpu(uint32_t cpu_ptr)
{
    struct w3d_texture *WT = w3d_tex_find(cpu_ptr);
    if (WT == NULL) {
        static unsigned long _miss = 0;
        if (_miss < 8 || (_miss & 0x3FF) == 0)
            printf("[W3D] tex_from_cpu MISS cpu_ptr=%08lx count=%lu\n",
                   (unsigned long)cpu_ptr, (unsigned long)w3d_tex_lookup_count);
        _miss++;
    }
    return WT ? &WT->texture : NULL;
}

/* Reads a ULONG field of the W3D_Texture struct in CPURAM (BE) and returns it
 * in LE (native ARM). The shared struct is in BE so the 68k reads it directly;
 * the ARM translates when using it, as SOFT3D 1 does. */
static ULONG w3d_tex_cpu_get32(const W3D_Texture *cpu, size_t off)
{
    uint32_t v;
    memcpy(&v, (const uint8_t *)cpu + off, sizeof(v));
    return swap32(v);
}

/* Reads a pointer (void*) field of the W3D_Texture struct in CPURAM (BE) and
 * returns it as an Amiga address (LE). */
static uint32_t w3d_tex_cpu_getptr(const W3D_Texture *cpu, size_t off)
{
    uint32_t v;
    memcpy(&v, (const uint8_t *)cpu + off, sizeof(v));
    return swap32(v);
}

/* Reads a W3D_Bool (short, 16-bit) field of the CPURAM struct. No swap needed
 * (values 0/1), but it is read by offset for robustness. */
static int w3d_tex_cpu_getbool(const W3D_Texture *cpu, size_t off)
{
    uint16_t v;
    memcpy(&v, (const uint8_t *)cpu + off, sizeof(v));
    return (v != 0);
}

/* Bytes per pixel of a texture format (BytesPerPix1). */
static ULONG w3d_bytes_per_pix(ULONG format)
{
    ULONG bpp = 0;
    if (format == W3D_CHUNKY || format == W3D_A8 || format == W3D_L8 ||
        format == W3D_I8) bpp = 8 / 8;
    if (format == W3D_A4R4G4B4 || format == W3D_A1R5G5B5 ||
        format == W3D_R5G6B5 || format == W3D_L8A8) bpp = 16 / 8;
    if (format == W3D_R8G8B8) bpp = 24 / 8;
    if (format == W3D_A8R8G8B8 || format == W3D_R8G8B8A8) bpp = 32 / 8;
    return bpp;
}

/* Bytes per pixel after conversion to RGB24/RGB32 (BytesPerPix2). */
static ULONG w3d_bytes_per_pix2(ULONG format)
{
    ULONG bpp2 = 32 / 8;
    if (format == W3D_R8G8B8 || format == W3D_R5G6B5 || format == W3D_L8)
        bpp2 = 24 / 8;
    if (Wazp3D->HackTexs.ON == 1)   /* only reuse RGBA data */
        bpp2 = 32 / 8;
    return bpp2;
}

/* 3x3 pixel neighborhood for smoothing (SmoothPixel). */
struct w3d_pixels9 {
    UBYTE *P00;
    UBYTE *P01;
    UBYTE *P02;
    UBYTE *P10;
    UBYTE *P11;
    UBYTE *P12;
    UBYTE *P20;
    UBYTE *P21;
    UBYTE *P22;
    UBYTE *NewP;
};

/* Smooths a pixel by averaging its 3x3 neighborhood (SmoothPixel). */
static void w3d_smooth_pixel(struct w3d_pixels9 *R)
{
    UWORD x;
    ULONG four = 4;

    x = R->P11[0]; x = x + x; x = x + x; x = x + x;    /* x8 */
    x = x + R->P00[0] + R->P01[0] + R->P02[0] + R->P10[0] + R->P12[0] +
        R->P20[0] + R->P21[0] + R->P22[0];
    R->NewP[0] = x >> four;            /* /16 */

    x = R->P11[1]; x = x + x; x = x + x; x = x + x;
    x = x + R->P00[1] + R->P01[1] + R->P02[1] + R->P10[1] + R->P12[1] +
        R->P20[1] + R->P21[1] + R->P22[1];
    R->NewP[1] = x >> four;

    x = R->P11[2]; x = x + x; x = x + x; x = x + x;
    x = x + R->P00[2] + R->P01[2] + R->P02[2] + R->P10[2] + R->P12[2] +
        R->P20[2] + R->P21[2] + R->P22[2];
    R->NewP[2] = x >> four;
}

/* Suaviza una imagen completa (SmoothBitmap). */
static void w3d_smooth_bitmap(void *image, UWORD large, UWORD high, UBYTE bits)
{
    UBYTE AliasedLines[4 * MAXSCREEN * 2];   /* for smoothing texs */
    UWORD x, y;
    UBYTE *Pdone;
    UBYTE *P = (UBYTE *)image;
    UBYTE *linedone;
    UBYTE *line;
    UBYTE *temp;
    ULONG px = bits / 8;
    ULONG py = large * px;
    struct w3d_pixels9 R;

    if (large > MAXSCREEN) return;

    printf("[w3d] smooth_bitmap large=%u high=%u bits=%u\n",
           (unsigned)large, (unsigned)high, (unsigned)bits);

    linedone = AliasedLines;
    line     = AliasedLines + py;

    for (y = 0; y < high; y++)
    {
        linedone = AliasedLines;
        line     = AliasedLines + py;
        if (y & 1) { temp = line; line = linedone; linedone = temp; }

        for (x = 0; x < large; x++)
        {
            R.NewP = line;

            R.P10 = P - px;
            R.P11 = P;
            R.P12 = P + px;
            R.P00 = R.P10 - py;
            R.P01 = R.P11 - py;
            R.P02 = R.P12 - py;
            R.P20 = R.P10 + py;
            R.P21 = R.P11 + py;
            R.P22 = R.P12 + py;

            if (x == 0)     { R.P00 += px; R.P10 += px; R.P20 += px; }
            if (x == large) { R.P02 -= px; R.P12 -= px; R.P22 -= px; }
            if (y == 0)     { R.P00 += py; R.P01 += py; R.P02 += py; }
            if (y == high)  { R.P20 -= py; R.P21 -= py; R.P22 -= py; }

            w3d_smooth_pixel(&R);

            line += px;
            P    += px;
        }

        /* copy previous line from previous buffer */
        Pdone = P - py - py;
        if (y != 0)
        for (x = 0; x < large; x++)
        {
            Pdone[0] = linedone[0];
            Pdone[1] = linedone[1];
            Pdone[2] = linedone[2];
            Pdone    += px;
            linedone += px;
        }
    }

    /* copy last line from last buffer */
    Pdone    = P - py;
    linedone = line - py;
    for (x = 0; x < large; x++)
    {
        Pdone[0] = linedone[0];
        Pdone[1] = linedone[1];
        Pdone[2] = linedone[2];
        Pdone    += px;
        linedone += px;
    }
}

/* Convierte un bitmap de un formato a RGB24/RGB32 (ConvertBitmap). */
static void w3d_convert_bitmap(ULONG format, UBYTE *pt1, UBYTE *pt2,
                               UWORD high, UWORD large, ULONG offset1,
                               ULONG offset2, UBYTE *palette)
{
    UBYTE *color8 = pt1;
    UWORD RGBA16;
    UBYTE *RGBA = pt2;
    UWORD a, r, g, b, x, y;

    if (pt1 == NULL || pt2 == NULL) return;

    if (format == W3D_CHUNKY)
        for (y = 0; y < high; y++) {
            for (x = 0; x < large; x++) {
                RGBA[0] = palette[(*color8 * 4) + 0];
                RGBA[1] = palette[(*color8 * 4) + 1];
                RGBA[2] = palette[(*color8 * 4) + 2];
                RGBA[3] = palette[(*color8 * 4) + 3];
                RGBA += 4; color8++;
            }
            color8 += offset1; RGBA += offset2;
        }

    if (format == W3D_A1R5G5B5)
        for (y = 0; y < high; y++) {
            for (x = 0; x < large; x++) {
                RGBA16 = color8[0] * 256 + color8[1];
                a = (RGBA16 >> 15) * 255;
                r = (RGBA16 >> 10) << (8 - 5);
                g = (RGBA16 >>  5) << (8 - 5);
                b = (RGBA16 >>  0) << (8 - 5);
                RGBA[0] = r; RGBA[1] = g; RGBA[2] = b; RGBA[3] = a;
                RGBA += 4; color8 += 2;
            }
            RGBA16 += offset1; RGBA += offset2;
        }

    if (Wazp3D->HackTexs.ON != 1)
    if (format == W3D_R5G6B5)
        for (y = 0; y < high; y++) {
            for (x = 0; x < large; x++) {
                RGBA16 = color8[0] * 256 + color8[1];
                r = (RGBA16 >> 11) << (8 - 5);
                g = (RGBA16 >>  5) << (8 - 6);
                b = (RGBA16 >>  0) << (8 - 5);
                RGBA[0] = r; RGBA[1] = g; RGBA[2] = b;
                RGBA += 3; color8 += 2;
            }
            RGBA16 += offset1; RGBA += offset2;
        }

    if (Wazp3D->HackTexs.ON == 1)
    if (format == W3D_R5G6B5)
        for (y = 0; y < high; y++) {
            for (x = 0; x < large; x++) {
                RGBA16 = color8[0] * 256 + color8[1];
                r = (RGBA16 >> 11) << (8 - 5);
                g = (RGBA16 >>  5) << (8 - 6);
                b = (RGBA16 >>  0) << (8 - 5);
                RGBA[0] = r; RGBA[1] = g; RGBA[2] = b; RGBA[3] = 255;
                RGBA += 4; color8 += 2;
            }
            RGBA16 += offset1; RGBA += offset2;
        }

    if (format == W3D_A4R4G4B4)
        for (y = 0; y < high; y++) {
            for (x = 0; x < large; x++) {
                RGBA16 = color8[0] * 256 + color8[1];
                a = (RGBA16 >> 12) << (8 - 4);
                r = (RGBA16 >>  8) << (8 - 4);
                g = (RGBA16 >>  4) << (8 - 4);
                b = (RGBA16 >>  0) << (8 - 4);
                RGBA[0] = r; RGBA[1] = g; RGBA[2] = b; RGBA[3] = a;
                RGBA += 4; color8 += 2;
            }
            RGBA16 += offset1; RGBA += offset2;
        }

    if (Wazp3D->HackTexs.ON != 1)
    if (format == W3D_R8G8B8)
        for (y = 0; y < high; y++) {
            for (x = 0; x < large; x++) {
                RGBA[0] = color8[0]; RGBA[1] = color8[1]; RGBA[2] = color8[2];
                RGBA += 3; color8 += 3;
            }
            color8 += offset1; RGBA += offset2;
        }

    if (Wazp3D->HackTexs.ON == 1)
    if (format == W3D_R8G8B8)
        for (y = 0; y < high; y++) {
            for (x = 0; x < large; x++) {
                RGBA[0] = color8[0]; RGBA[1] = color8[1]; RGBA[2] = color8[2];
                RGBA[3] = 255;
                RGBA += 4; color8 += 3;
            }
            color8 += offset1; RGBA += offset2;
        }

    if (format == W3D_A8R8G8B8)
        for (y = 0; y < high; y++) {
            for (x = 0; x < large; x++) {
                RGBA[0] = color8[1]; RGBA[1] = color8[2]; RGBA[2] = color8[3];
                RGBA[3] = color8[0];
                RGBA += 4; color8 += 4;
            }
            color8 += offset1; RGBA += offset2;
        }

    if (format == W3D_R8G8B8A8)
        for (y = 0; y < high; y++) {
            for (x = 0; x < large; x++) {
                RGBA[0] = color8[0]; RGBA[1] = color8[1]; RGBA[2] = color8[2];
                RGBA[3] = color8[3];
                RGBA += 4; color8 += 4;
            }
            color8 += offset1; RGBA += offset2;
        }

    if (format == W3D_A8)
        for (y = 0; y < high; y++) {
            for (x = 0; x < large; x++) {
                RGBA[0] = RGBA[1] = RGBA[2] = 0;
                RGBA[3] = color8[0];
                RGBA += 4; color8 += 1;
            }
            color8 += offset1; RGBA += offset2;
        }

    if (Wazp3D->HackTexs.ON != 1)
    if (format == W3D_L8)
        for (y = 0; y < high; y++) {
            for (x = 0; x < large; x++) {
                RGBA[0] = RGBA[1] = RGBA[2] = color8[0];
                RGBA += 3; color8 += 1;
            }
            color8 += offset1; RGBA += offset2;
        }

    if (Wazp3D->HackTexs.ON == 1)
    if (format == W3D_L8)
        for (y = 0; y < high; y++) {
            for (x = 0; x < large; x++) {
                RGBA[0] = RGBA[1] = RGBA[2] = color8[0];
                RGBA[3] = 255;
                RGBA += 4; color8 += 1;
            }
            color8 += offset1; RGBA += offset2;
        }

    if (format == W3D_L8A8)
        for (y = 0; y < high; y++) {
            for (x = 0; x < large; x++) {
                RGBA[0] = RGBA[1] = RGBA[2] = color8[0];
                RGBA[3] = color8[1];
                RGBA += 4; color8 += 2;
            }
            color8 += offset1; RGBA += offset2;
        }

    if (format == W3D_I8)
        for (y = 0; y < high; y++) {
            for (x = 0; x < large; x++) {
                RGBA[0] = RGBA[1] = RGBA[2] = RGBA[3] = color8[0];
                RGBA += 4; color8 += 1;
            }
            color8 += offset1; RGBA += offset2;
        }
}

/* Convierte ARGB a RGBA in-place (ARGBtoRGBA). */
static void w3d_argb_to_rgba(UBYTE *RGBA, ULONG size)
{
    UBYTE a, r, g, b;
    ULONG n;
    for (n = 0; n < size; n++) {
        a = RGBA[0]; r = RGBA[1]; g = RGBA[2]; b = RGBA[3];
        RGBA[0] = r; RGBA[1] = g; RGBA[2] = b; RGBA[3] = a;
        RGBA += 4;
    }
}

/* Crea los datos de textura convertidos (MakeNewTexdata). Devuelve bits o 0. */
static ULONG w3d_make_new_texdata(W3D_Texture *texture)
{
    UWORD high, large, bpp2;
    ULONG format = texture->texfmtsrc;

    high  = texture->texheight;
    large = texture->texwidth;
    bpp2  = w3d_bytes_per_pix2(format);

    texture->texdata = heap_alloc((size_t)high * large * bpp2);
    if (texture->texdata == NULL)
        return 0;

    w3d_convert_bitmap(format, (UBYTE *)texture->texsource,
                       (UBYTE *)texture->texdata, high, large, 0, 0,
                       (UBYTE *)texture->palette);
    return bpp2 * 8;
}

/* Analiza el uso de alpha de una textura (TextureAlphaUsage). */
static void w3d_texture_alpha_usage(struct w3d_texture *WT)
{
    ULONG size, n, AllAnb, RatioA;
    ULONG Anb[256];
    UBYTE *RGBA;
    UBYTE A;
    #define RATIOALPHA 20

    WT->BlendMode = BLENDREPLACE;
    if (WT->bits == 32) {
        WT->BlendMode = BLENDALPHA;
        if (Wazp3D->UseRatioAlpha.ON) {
            for (n = 0; n < 256; n++) Anb[n] = 0;
            AllAnb = 0;
            size = WT->large * WT->high;
            RGBA = WT->pt;
            for (n = 0; n < size; n++) {
                A = RGBA[3];
                Anb[A]++;
                if (MINALPHA < A)
                if (A < MAXALPHA)
                    AllAnb++;
                RGBA += 4;
            }
            if (!Wazp3D->UseAlphaMinMax.ON)
                AllAnb = size - Anb[0] - Anb[255];
            if (AllAnb != 0) RatioA = (100 * AllAnb) / size; else RatioA = 0;
            if (RatioA < RATIOALPHA)
                WT->BlendMode = BLENDFASTALPHA;
            if (Anb[255] == size) WT->BlendMode = BLENDNOALPHA;
        }
    }
    #undef RATIOALPHA
}

/* W3D_AllocTexObj: crea una textura desde los tags (w/h/fmt/img/palette) que
 * pasa el shim, y registra el mapeo cpu_ptr -> WT. El struct W3D_Texture
 * público vive en CPURAM (estable, propiedad del 68k) para que miniGL lo lea;
 * el ARM NO lo lee (el layout difiere entre 68k y ARM), sino que recibe los
 * campos sueltos por tags con swap32 (como SOFT3D 1). Devuelve el WT interno. */
static W3D_Texture *w3d_alloc_tex_obj(ULONG *error, struct TagItem *taglist, uint32_t cpu_ptr)
{
    W3D_Texture *texture = NULL;
    struct w3d_texture *WT;
    ULONG tag, data;
    ULONG n;
    APTR *MipPt = NULL;
    LONG size;
    UWORD bits = 0;
    ULONG mask = 1;
    ULONG noerror;

    if (error == NULL) error = &noerror;

//    printf("[w3d] alloc_tex_obj cpu_ptr=0x%08X taglist=%p\n",
//           (unsigned)cpu_ptr, (void*)taglist);

    WT = heap_alloc(sizeof(struct w3d_texture));
    if (WT == NULL) { *error = W3D_NOMEMORY; return NULL; }
    memset(WT, 0, sizeof(*WT));
    texture = &WT->texture;
    texture->driver = WT;

    while (taglist && taglist->ti_Tag != TAG_DONE) {
        if (taglist->ti_Tag == TAG_MORE) {
            taglist = (struct TagItem *)taglist->ti_Data;
            continue;
        }
        tag = taglist->ti_Tag; data = taglist->ti_Data; taglist++;
        if (tag == W3D_ATO_IMAGE) {
            texture->texsource = (void *)data;
        }
        if (tag == W3D_ATO_WIDTH)     texture->texwidth  = (int)data;
        if (tag == W3D_ATO_HEIGHT)    texture->texheight = (int)data;
        if (tag == W3D_ATO_FORMAT)    texture->texfmtsrc = (int)data;
        if (tag == W3D_ATO_MIPMAP) {
            texture->mipmap = TRUE;
            texture->mipmapmask = data;
        }
        if (tag == W3D_ATO_MIPMAPPTRS) {
            MipPt = (void *)data;
        }
        if (tag == W3D_ATO_PALETTE) {
            texture->palette = (void *)data;
        }
    }

    /* El driver Amiga (y el shim host) pasan la imagen de textura como una
     * dirección Amiga (memoria RTG/CPURAM). Traducirla a puntero host antes de
     * usarla en SOFT3D_CreateTexture. */
//    printf("[w3d] alloc_tex_obj texsource=0x%08X w=%d h=%d fmt=%d orig_fmt=%d\n",
//           (unsigned)(uintptr_t)texture->texsource,
//           (int)texture->texwidth, (int)texture->texheight,
//           (int)texture->texfmtsrc, (int)WT->orig_fmt);
    if (texture->texsource != NULL)
        texture->texsource = rtg_hal_amiga_ptr((uint32_t)(uintptr_t)texture->texsource);

    WT->large = texture->texwidth;
    WT->high  = texture->texheight;
    WT->orig_fmt = (ULONG)texture->texfmtsrc;

    /* DEBUG: si una textura excede MAXTEXTURE (2048), Cow3D (o la demo que
     * falla) la perderá / rasterizará mal. Avisar aquí. */
    if (texture->texwidth > MAXTEXTURE || texture->texheight > MAXTEXTURE)
        printf("[w3d] LIMIT textura: %ux%u excede MAXTEXTURE=%d\n",
               (unsigned)texture->texwidth, (unsigned)texture->texheight, MAXTEXTURE);

    if (Wazp3D->HardwareLie.ON)
        texture->resident = TRUE;
    else
        texture->resident = FALSE;

    texture->bytesperpix = w3d_bytes_per_pix(texture->texfmtsrc);
    texture->texdata = NULL;

    if (Wazp3D->TexFmtLie.ON)
    if (texture->texfmtsrc == W3D_A8R8G8B8)
    if (Wazp3D->HackTexs.ON == 3) {
        w3d_argb_to_rgba((UBYTE *)texture->texsource,
                         texture->texheight * texture->texwidth);
        texture->texfmtsrc = W3D_R8G8B8A8;
    }

    texture->matchfmt = FALSE;
    if (texture->texfmtsrc == W3D_R8G8B8) { bits = 24; texture->matchfmt = TRUE; }

    if (Wazp3D->HackTexs.ON >= 2)
    if (texture->texfmtsrc == W3D_R8G8B8A8) { bits = 32; texture->matchfmt = TRUE; }

    if (Wazp3D->HackTexs.ON == 0)
        texture->matchfmt = FALSE;

    if (Wazp3D->TexFmtLie.ON)
    if (!texture->matchfmt)
        bits = w3d_make_new_texdata(texture);

    if (bits == 0) { heap_free(WT); *error = W3D_NOMEMORY; return NULL; }

    if (!Wazp3D->TexFmtLie.ON)
    if (!texture->matchfmt) { heap_free(WT); *error = W3D_UNSUPPORTEDTEXFMT; return NULL; }

    texture->dirty = FALSE;

    if (MipPt != NULL)
    for (n = 0; n < 16; n++) {
        if (texture->mipmapmask & mask)
            texture->mipmaps[n] = NULL;
        else
            texture->mipmaps[n] = (void *)(uintptr_t)swap32((uint32_t)(uintptr_t)MipPt[n]);
        mask = mask * 2;
    }

    texture->texdest = NULL;
    texture->bytesperrow = texture->texwidth * texture->bytesperpix;
    texture->texdestsize = texture->bytesperrow * texture->texheight;
    if (texture->mipmap)
        texture->texdestsize = texture->texdestsize + texture->texdestsize / 3;

    size = 65536;
    for (n = 0; n < 16; n++) {
        if (size >= texture->texwidth)  texture->texwidthexp  = n;
        if (size >= texture->texheight) texture->texheightexp = n;
        size = size / 2;
    }

    /* Insertar en la lista de texturas. */
    WT->nextWT = w3d_ctx->firstWT;
    w3d_ctx->firstWT = WT;

    /* Registra el mapeo cpu_ptr -> WT para las llamadas posteriores. */
    if (cpu_ptr != 0)
        w3d_tex_register(cpu_ptr, WT);

    if (texture->matchfmt)
        WT->pt = (UBYTE *)texture->texsource;
    else
        WT->pt = (UBYTE *)texture->texdata;

    WT->large = texture->texwidth;
    WT->high  = texture->texheight;
    WT->bits  = bits;
    if (bits == 24) WT->format = W3D_R8G8B8;
    if (bits == 32) WT->format = W3D_R8G8B8A8;

    WT->TexEnv = W3D_MODULATE;

    w3d_ctx->Tnb++;
    WT->Tnum = w3d_ctx->Tnb;

    if (Wazp3D->SmoothTextures.ON)
        w3d_smooth_bitmap(WT->pt, WT->large, WT->high, WT->bits);

    w3d_texture_alpha_usage(WT);
    {
        UBYTE TexFlags = (UBYTE)(Wazp3D->UseFiltering.ON * 2 +
                                 Wazp3D->DoMipMaps.ON * 1);
        WT->ST = SOFT3D_CreateTexture(w3d_ctx->SC, WT->pt, WT->large, WT->high,
                                      WT->format, TexFlags);
    }
    if (WT->ST == NULL) { *error = W3D_NOMEMORY; return NULL; }

    *error = W3D_SUCCESS;
//    printf("[w3d] ALLOCTEXOBJ OK tex=%p large=%u high=%u fmt=%u ST=%p\n",
//           (void*)texture, (unsigned)WT->large, (unsigned)WT->high,
//           (unsigned)WT->format, (void*)WT->ST);
    return texture;
}

/* W3D_ReleaseTexture: libera los datos de textura convertidos y la copia propia. */
static void w3d_release_texture(W3D_Texture *texture)
{
    if (texture == NULL) return;
    if (texture->texdata != NULL)
        heap_free(texture->texdata);
    texture->texdata = NULL;
    {
        struct w3d_texture *WT = (struct w3d_texture *)texture->driver;
        if (WT != NULL && WT->own_tex != NULL) {
            heap_free(WT->own_tex);
            WT->own_tex = NULL;
        }
    }
}

/* W3D_FreeTexObj: libera una textura y la quita de la lista. */
static void w3d_free_tex_obj(W3D_Texture *texture)
{
    struct w3d_texture *WT;
    struct w3d_texture *thisWT;
    WORD n;
    static unsigned long _ftn = 0;   /* contador de FreeTexObj */
    _ftn++;

    if (texture == NULL) return;
    WT = (struct w3d_texture *)texture->driver;
#ifdef W3D_DEBUG_DATA
    if (_ftn < 8 || (alloced_chunks.count > 950 && (_ftn & 0x3FF) == 0))
        printf("[FT] FreeTexObj n=%lu tex=%p large=%u high=%u\n",
               _ftn, (void*)texture, (WT?WT->large:0), (WT?WT->high:0));
#endif

    /* Flush pendiente (por si quedan primitivas usando esta textura). */
    if (w3d_ctx->Pnb != 0)
    {
        printf("!!! SHIM FLUSH: Pnb=%" PRId32 ", prim=%" PRId32 " !!!\n", w3d_ctx->Pnb, w3d_ctx->state.primitive);
        printf("!!! SHIM DIRECT: Pnb=%" PRId32 ", prim=%" PRId32 " !!!\n", w3d_ctx->Pnb, w3d_ctx->state.primitive);
        SOFT3D_DrawPrimitive(w3d_ctx->SC, w3d_ctx->P, w3d_ctx->Pnb,
                                 w3d_ctx->state.primitive);
    }
    SOFT3D_Flush(w3d_ctx->SC);

    for (n = 0; n < W3D_MAX_TMU; n++)
        if (w3d_ctx->CurrentTex[n] == texture)
            w3d_ctx->CurrentTex[n] = NULL;

    /* Quitar de la lista. */
    thisWT = (struct w3d_texture *)w3d_ctx->firstWT;
    if (thisWT == WT) {
        w3d_ctx->firstWT = WT->nextWT;
    } else {
        while (thisWT != NULL) {
            if (thisWT->nextWT == WT) {
                thisWT->nextWT = WT->nextWT;
                break;
            }
            thisWT = (struct w3d_texture *)thisWT->nextWT;
        }
    }

    w3d_release_texture(texture);
    SOFT3D_FreeTexture(w3d_ctx->SC, WT->ST);
    heap_free(WT);
}

/* W3D_FlushTextures: libera los datos de todas las texturas. */
static void w3d_flush_textures(void)
{
    struct w3d_texture *WT;
    WT = (struct w3d_texture *)w3d_ctx->firstWT;
    while (WT != NULL) {
        w3d_release_texture(&WT->texture);
        WT = (struct w3d_texture *)WT->nextWT;
    }
}

/* W3D_FreeAllTexObj: libera todas las texturas y limpia la lista. */
static ULONG w3d_free_all_tex_obj(void)
{
    struct w3d_texture *WT;
    struct w3d_texture *nextWT;

    if (w3d_ctx->firstWT == NULL)
        return W3D_SUCCESS;

    WT = (struct w3d_texture *)w3d_ctx->firstWT;
    while (WT != NULL) {
        nextWT = (struct w3d_texture *)WT->nextWT;
        w3d_free_tex_obj(&WT->texture);
        WT = nextWT;
    }
    w3d_ctx->firstWT = NULL;
    return W3D_SUCCESS;
}

/* ---------------------------------------------------------------------------
 * Texturas parte 2 (portadas de Wazp3D56.c, sin AmigaOS)
 * ------------------------------------------------------------------------- */

/* W3D_SetFilter: configura el filtrado de una textura. */
static ULONG w3d_set_filter(W3D_Texture *texture, ULONG MinFilter, ULONG MagFilter)
{
    struct w3d_texture *WT = (struct w3d_texture *)texture->driver;

    if (MinFilter == W3D_NEAREST)            { WT->MinFiltering = FALSE; WT->MinMipmapping = FALSE; }
    if (MinFilter == W3D_LINEAR)             { WT->MinFiltering = TRUE;  WT->MinMipmapping = FALSE; }
    if (MinFilter == W3D_NEAREST_MIP_NEAREST){ WT->MinFiltering = FALSE; WT->MinMipmapping = TRUE; }
    if (MinFilter == W3D_LINEAR_MIP_NEAREST) { WT->MinFiltering = TRUE;  WT->MinMipmapping = TRUE; }
    if (MinFilter == W3D_NEAREST_MIP_LINEAR) { WT->MinFiltering = FALSE; WT->MinMipmapping = TRUE; }
    if (MinFilter == W3D_LINEAR_MIP_LINEAR)  { WT->MinFiltering = TRUE;  WT->MinMipmapping = TRUE; }
    if (MagFilter == W3D_NEAREST)            { WT->MagFiltering = FALSE; }
    if (MagFilter == W3D_LINEAR)             { WT->MagFiltering = TRUE; }
    WT->MinFilter = MinFilter;
    WT->MagFilter = MagFilter;
    return W3D_SUCCESS;
}

/* W3D_SetTexEnv: configura el modo de entorno de una textura. */
static ULONG w3d_set_tex_env(W3D_Texture *texture, ULONG envparam, W3D_Color *envcolor)
{
    struct w3d_texture *WT;
    BOOL globaltexenv;

    globaltexenv = (w3d_ctx->w3d_state & W3D_GLOBALTEXENV) ? TRUE : FALSE;
    if (texture == NULL)
        globaltexenv = TRUE;

    if (globaltexenv) {
        w3d_ctx->globaltexenvmode = envparam;
        if (envcolor != NULL) {
            w3d_ctx->globaltexenvcolor[0] = envcolor->r;
            w3d_ctx->globaltexenvcolor[1] = envcolor->g;
            w3d_ctx->globaltexenvcolor[2] = envcolor->b;
            w3d_ctx->globaltexenvcolor[3] = envcolor->a;
            w3d_ctx->EnvRGBA.b[0] = (UBYTE)(envcolor->r * 255.0f);
            w3d_ctx->EnvRGBA.b[1] = (UBYTE)(envcolor->g * 255.0f);
            w3d_ctx->EnvRGBA.b[2] = (UBYTE)(envcolor->b * 255.0f);
            w3d_ctx->EnvRGBA.b[3] = (UBYTE)(envcolor->a * 255.0f);
        }
    } else {
        WT = (struct w3d_texture *)texture->driver;
        WT->TexEnv = envparam;
        if (envcolor != NULL) {
            WT->EnvRGBA.b[0] = (UBYTE)(envcolor->r * 255.0f);
            WT->EnvRGBA.b[1] = (UBYTE)(envcolor->g * 255.0f);
            WT->EnvRGBA.b[2] = (UBYTE)(envcolor->b * 255.0f);
            WT->EnvRGBA.b[3] = (UBYTE)(envcolor->a * 255.0f);
        }
        /* SetTexEnv asocia la textura actual (MiniGL lo usa en vez de
         * BindTexture). Guardarla en CurrentTex[0] para que DrawTriangle con
         * tex=NULL (batch) la use. */
        if (w3d_ctx->CurrentTex[0] != texture) {
            w3d_ctx->CurrentTex[0] = texture;
            w3d_ctx->state.Changed = TRUE;
        }
    }

    w3d_ctx->texture = NULL;   /* forces SetTexStates to re-read the parameters */
    w3d_ctx->state.Changed = TRUE;
    return W3D_SUCCESS;
}

/* W3D_SetWrapMode: configura el modo de wrap de una textura. */
static ULONG w3d_set_wrap_mode(W3D_Texture *texture, ULONG s_mode, ULONG t_mode,
                               W3D_Color *bordercolor)
{
    struct w3d_texture *WT;
    if (texture == NULL) { printf("[W3D] SetWrapMode: texture=NULL!\n"); return W3D_SUCCESS; }
    WT = (struct w3d_texture *)texture->driver;
    WT->Smode = s_mode;
    WT->Tmode = t_mode;
    if (bordercolor != NULL) {
        WT->BorderRGBA[0] = (UBYTE)(bordercolor->r * 255.0f);
        WT->BorderRGBA[1] = (UBYTE)(bordercolor->g * 255.0f);
        WT->BorderRGBA[2] = (UBYTE)(bordercolor->b * 255.0f);
        WT->BorderRGBA[3] = (UBYTE)(bordercolor->a * 255.0f);
    }
    return W3D_SUCCESS;
}

/* W3D_UpdateTexSubImage: updates a sub-rectangle of the texture. */
static ULONG w3d_update_tex_sub_image(W3D_Texture *texture, void *teximage,
                                      ULONG level, ULONG *palette,
                                      W3D_Scissor *scissor, ULONG srcbpr)
{
    struct w3d_texture *WT = (struct w3d_texture *)texture->driver;
    ULONG offset1, offset2;
    UBYTE *RGB1, *RGB2;
    UWORD x, y, high, large, Tlarge, bpp1, bpp2;
    ULONG format, sizelarge;

    if (level != 0)
        return W3D_SUCCESS;   /* 0 es la textura; !=0 son mipmaps */

    /* Si el shim manda una paleta nueva (la app puede cambiar la paleta de la
     * textura con un update posterior al alloc), guardarla en texture->palette
     * para que la re-conversión CHUNKY de abajo use la paleta actual, no la
     * original del alloc. Sin esto, si la app cambia el alpha/colores de la
     * paleta al re-subir la imagen chunky, el ARM re-convierte con la paleta
     * vieja -> el color transparente (colorkey) sale opaco/sólido. */
    if (palette != NULL)
        texture->palette = (void *)palette;

    x     = scissor->left;
    y     = scissor->top;
    high  = scissor->height;
    large = scissor->width;
    Tlarge = texture->texwidth;
    format = texture->texfmtsrc;

    bpp1 = texture->bytesperpix;
    offset1 = srcbpr - large * bpp1;
    RGB1 = (UBYTE *)teximage;

    /* Replica Beta21 (Wazp3D56.c:3389): si la textura original es A8R8G8B8
     * (ARGB, alpha en el byte 0) y el teximage que llega es un buffer distinto
     * del texsource (que el alloc ya convirtió a RGBA), convertir el teximage
     * a RGBA ANTES de copiarlo, para que el alpha quede en el byte 3 y
     * TextureAlphaUsage lo lea bien. Si teximage==texsource, el alloc ya lo
     * convirtió y no hay que tocar nada. */
    if (WT->orig_fmt == W3D_A8R8G8B8 && teximage != texture->texsource)
        w3d_argb_to_rgba(RGB1, (ULONG)((size_t)high * large));

    bpp2 = texture->bytesperpix;
    offset2 = texture->bytesperrow - large * bpp2;
    RGB2 = (UBYTE *)texture->texsource;
    RGB2 = (UBYTE *)&RGB2[(y * Tlarge + x) * bpp2];

    if (offset1 == 0 && offset2 == 0) {
        memcpy(RGB2, RGB1, (size_t)high * large * bpp1);
    } else {
        sizelarge = large * bpp1;
        for (y = 0; y < high; y++) {
            for (x = 0; x < sizelarge; x++)
                *RGB2++ = *RGB1++;
            RGB1 += offset1;
            RGB2 += offset2;
        }
    }

    if (texture->texdata == NULL) {
        SOFT3D_UpdateTexture(w3d_ctx->SC, WT->ST, texture->texsource);
        return W3D_SUCCESS;
    }

    /* Re-convertir la parte actualizada. */
    bpp1 = texture->bytesperpix;
    RGB1 = (UBYTE *)texture->texsource;
    RGB1 = (UBYTE *)&RGB1[(y * Tlarge + x) * bpp1];
    offset1 = (Tlarge - large) * bpp1;

    bpp2 = w3d_bytes_per_pix2(format);
    RGB2 = (UBYTE *)texture->texdata;
    RGB2 = (UBYTE *)&RGB2[(y * Tlarge + x) * bpp2];
    offset2 = (Tlarge - large) * bpp2;

    w3d_convert_bitmap(format, RGB1, RGB2, high, large, offset1, offset2,
                       (UBYTE *)texture->palette);
    w3d_texture_alpha_usage(WT);
    SOFT3D_UpdateTexture(w3d_ctx->SC, WT->ST, texture->texdata);
    return W3D_SUCCESS;
}

/* W3D_UpdateTexImage: actualiza la imagen completa de la textura. */
static ULONG w3d_update_tex_image(W3D_Texture *texture, void *teximage,
                                  int level, ULONG *palette)
{
    W3D_Scissor scissor;
    ULONG srcbpr;

    if (level != 0)
        return W3D_SUCCESS;

    scissor.left   = 0;
    scissor.top    = 0;
    scissor.width  = texture->texwidth;
    scissor.height = texture->texheight;
    srcbpr = texture->bytesperrow;
    return w3d_update_tex_sub_image(texture, teximage, level, palette,
                                    &scissor, srcbpr);
}

/* W3D_UploadTexture: sube la textura a la tarjeta (no-op en soft3d). */
static ULONG w3d_upload_texture(W3D_Texture *texture)
{
    (void)texture;
    return W3D_SUCCESS;
}

/* W3D_SetChromaTestBounds: configura el chroma test de una textura. */
static ULONG w3d_set_chroma_test_bounds(W3D_Texture *texture, ULONG rgba_lower,
                                        ULONG rgba_upper, ULONG mode)
{
    struct w3d_texture *WT = (struct w3d_texture *)texture->driver;
    ULONG *color32;

    color32 = (ULONG *)WT->ChromaTestMinRGBA; *color32 = rgba_lower;
    color32 = (ULONG *)WT->ChromaTestMaxRGBA; *color32 = rgba_upper;
    WT->ChromaTestMode = mode;
    w3d_ctx->state.Changed = TRUE;
    return W3D_SUCCESS;
}

/* SetTexStates simplificado: configura state.ST/UseTex/TexEnvMode/BlendMode. */
static void w3d_set_tex_states(W3D_Texture *texture, ULONG primitive)
{
    struct w3d_texture *WT = NULL;

    if (!(w3d_ctx->w3d_state & W3D_TEXMAPPING))
        texture = NULL;

    /* El puntero que llega puede ser:
     *  (a) el W3D_Texture* interno ya embebido en el WT (heap del ARM/host),
     *      con driver no-NULL -> usarlo directamente, SIN relookup.
     *  (b) el CPURAM (0x.../structs estables) que miniGL guarda / el shim pasa
     *      en tags, con driver=NULL -> resolver al WT interno. El puntero llega
     *      ya traducido por rtg_hal_amiga_ptr (host: 64 bits; firmware: 32 bits
     *      identidad), así que se recupera el cpu_ptr con rtg_hal_amiga_ptr_inv
     *      en vez de truncar el puntero (que nunca coincide con el cpu_ptr
     *      registrado -> MISS -> Gouraud).
     *
     * IMPORTANT (64-bit host): do NOT trust texture->driver to distinguish
     * (a)/(b). The 68k W3D_Texture struct lives in CPURAM in 32-bit layout;
     * ARM64 reads it with 64-bit layout, where the driver offset falls on
     * another byte -> driver==garbage (not NULL) even though the shim set it
     * to NULL -> (a) is taken with WT=garbage -> crash. ALWAYS resolve by the
     * cpu_ptr->WT table. */
    if (texture != NULL) {
        uint32_t cpu_ptr = rtg_hal_amiga_ptr_inv(texture);
        struct w3d_texture *w = cpu_ptr ? w3d_tex_find(cpu_ptr) : NULL;
        /* If not in the table, check if it is already an embedded internal WT
         * (the ARM returned it and miniGL cached it directly, not a CPURAM). */
        if (w == NULL) {
            for (int i = 0; i < w3d_tex_lookup_count; i++) {
                if (w3d_tex_lookup[i] && (void *)&w3d_tex_lookup[i]->texture == (void *)texture) {
                    w = w3d_tex_lookup[i];
                    break;
                }
            }
        }
        texture = (w != NULL) ? &w->texture : NULL;
    }

    if (w3d_ctx->texture != texture) {
        if (texture == NULL) {
            w3d_ctx->state.UseTex = FALSE;
            w3d_ctx->WT = NULL;
            w3d_ctx->state.ST = NULL;
            w3d_ctx->state.TexEnvMode = 0;
            w3d_ctx->uresize = 1.0;
            w3d_ctx->vresize = 1.0;
        } else {
            WT = (struct w3d_texture *)texture->driver;
            w3d_ctx->state.UseTex = (w3d_ctx->w3d_state & W3D_TEXMAPPING) ? TRUE : FALSE;
            w3d_ctx->WT = WT;
            w3d_ctx->state.ST = WT->ST;
            w3d_ctx->state.TexEnvMode = WT->TexEnv;
            w3d_ctx->state.EnvRGBA.L[0] = WT->EnvRGBA.L[0];
            w3d_ctx->uresize = 1.0f / (float)WT->large;
            w3d_ctx->vresize = 1.0f / (float)WT->high;
            if (w3d_ctx->w3d_state & W3D_GLOBALTEXENV) {
                w3d_ctx->state.TexEnvMode = w3d_ctx->globaltexenvmode;
                w3d_ctx->state.EnvRGBA.L[0] = w3d_ctx->EnvRGBA.L[0];
            }
        }
        w3d_ctx->texture = texture;
        w3d_ctx->state.Changed = TRUE;
    }
    w3d_ctx->state.primitive = primitive;

    /* DEBUG puntual: ver el BlendMode y el alpha del primer texel de la
     * textura 32-bit (arma vs sprites). Si alpha=0, la conversion deja el
     * canal alpha a 0 -> el arma desaparece con BLENDALPHA. */
#if 0
    {
        static unsigned long _bsn = 0;
        struct w3d_texture *WTdbg = (struct w3d_texture *)w3d_ctx->WT;
        if (_bsn < 200 && WTdbg != NULL && WTdbg->pt != NULL) {
            printf("[BS] fmt=%lu bits=%lu BlendMode=%lu TexEnv=%lu pt0=%u pt1=%u pt2=%u pt3=%u\n",
                   (unsigned long)WTdbg->format,
                   (unsigned long)WTdbg->bits,
                   (unsigned long)w3d_ctx->state.BlendMode,
                   (unsigned long)w3d_ctx->state.TexEnvMode,
                   (unsigned)WTdbg->pt[0],
                   (unsigned)WTdbg->pt[1],
                   (unsigned)WTdbg->pt[2],
                   (unsigned)WTdbg->pt[3]);
            _bsn++;
        }
    }
#endif
    /* Estado de dibujo. */
    w3d_ctx->state.ZMode = ZMODE(0, W3D_Z_ALWAYS);
    if (w3d_ctx->zbufferalloc)
    if (w3d_ctx->w3d_state & W3D_ZBUFFER)
        w3d_ctx->state.ZMode = ZMODE(((w3d_ctx->w3d_state & W3D_ZBUFFERUPDATE) ? 1 : 0),
                                    w3d_ctx->ZCompareMode);

    w3d_ctx->state.UseTex     = ((w3d_ctx->w3d_state & W3D_TEXMAPPING) && texture != NULL);
    w3d_ctx->state.UseGouraud = (w3d_ctx->w3d_state & W3D_GOURAUD) ? TRUE : FALSE;
    w3d_ctx->state.UseFog     = ((w3d_ctx->w3d_state & W3D_FOGGING) && w3d_ctx->state.FogMode != 0) ? TRUE : FALSE;
    if (!w3d_ctx->state.UseTex)
        w3d_ctx->state.TexEnvMode = 0;

    w3d_ctx->state.PerspMode = Wazp3D->PerspMode.ON;
    if (!(w3d_ctx->w3d_state & W3D_PERSPECTIVE))
        w3d_ctx->state.PerspMode = 0;

    w3d_ctx->state.BlendMode = BLENDREPLACE;
    if (Wazp3D->TexMode.ON != 4)
    if (w3d_ctx->w3d_state & W3D_BLENDING)
        w3d_ctx->state.BlendMode = (w3d_ctx->SrcFunc * 16 + w3d_ctx->DstFunc);

    if (w3d_ctx->state.UseTex) {
        if (Wazp3D->QuakeMatrixPatch.ON) {
            if (w3d_ctx->state.BlendMode == BLENDREPLACE) {
                /* Usar w3d_ctx->WT (persistente), no la variable local WT:
                 * esta solo se asigna cuando cambia la textura, y con la misma
                 * textura en primitivas consecutivas quedaba NULL -> deref
                 * nulo al activar QuakeMatrixPatch (cuelgue en host). */
                struct w3d_texture *CWT = w3d_ctx->WT;
                if (CWT && CWT->ChromaTestMode > W3D_CHROMATEST_NONE)
                    w3d_ctx->state.BlendMode = BLENDCHROMA;
                /* Si la textura activa es 32-bit y fue clasificada como alpha
                 * (BLENDALPHA o BLENDFASTALPHA), hay que elevar el draw de
                 * REPLACE al BlendMode clasificado SIEMPRE, aunque TexEnvMode
                 * no sea REPLACE: es el único modo de descartar los texels
                 * transparentes (colorkey de Quake, alpha=0). Sin esto, los
                 * sprites (incluidas las explosiones, que suelen clasificarse
                 * como BLENDFASTALPHA por su baja proporción de píxeles
                 * semitransparentes), HUD y texto se dibujan con REPLACE y el
                 * texel rosa (A=0) sale opaco. Los muros (bits=24, sin alpha)
                 * siguen en REPLACE. */
                else if (CWT && CWT->bits == 32 &&
                         (CWT->BlendMode == BLENDALPHA ||
                          CWT->BlendMode == BLENDFASTALPHA))
                    w3d_ctx->state.BlendMode = CWT->BlendMode;
            }
        }
    }

    if (w3d_ctx->state.UseTex) {
        if (Wazp3D->TexMode.ON == 0)
            w3d_ctx->state.UseGouraud = FALSE;
        if (Wazp3D->TexMode.ON != 1)
            w3d_ctx->state.TexEnvMode = W3D_REPLACE;
        if (Wazp3D->TexMode.ON == 2) {
            w3d_ctx->state.TexEnvMode = 0;
            w3d_ctx->state.BlendMode = BLENDREPLACE;
            w3d_ctx->state.UseFog = FALSE;
            w3d_ctx->state.UseGouraud = TRUE;
        }
        if (Wazp3D->TexMode.ON == 3) {
            w3d_ctx->state.TexEnvMode = 0;
            w3d_ctx->state.BlendMode = BLENDREPLACE;
            w3d_ctx->state.UseFog = FALSE;
            w3d_ctx->state.UseGouraud = FALSE;
        }
    }

    SOFT3D_SetDrawState(w3d_ctx->SC, &w3d_ctx->state);
    w3d_ctx->state.Changed = FALSE;
}

/* ---------------------------------------------------------------------------
 * Dibujo de primitivas (portadas de Wazp3D56.c, sin AmigaOS)
 * ------------------------------------------------------------------------- */

/* ColorToRGBA: convierte 4 floats [0..1] a RGBA bytes. */
static void w3d_color_to_rgba(UBYTE *RGBA, float r, float g, float b, float a)
{
    RGBA[0] = (UBYTE)(r * 256.0f);
    if (1.0f <= r) RGBA[0] = 255;
    if (r <= 0.0f) RGBA[0] = 0;
    RGBA[1] = (UBYTE)(g * 256.0f);
    if (1.0f <= g) RGBA[1] = 255;
    if (g <= 0.0f) RGBA[1] = 0;
    RGBA[2] = (UBYTE)(b * 256.0f);
    if (1.0f <= b) RGBA[2] = 255;
    if (b <= 0.0f) RGBA[2] = 0;
    RGBA[3] = (UBYTE)(a * 256.0f);
    if (1.0f <= a) RGBA[3] = 255;
    if (a <= 0.0f) RGBA[3] = 0;
}

/* GetVertex: converts a W3D_Vertex to point3D in the P[Pnb] buffer. */
static void w3d_get_vertex(W3D_Vertex *V)
{
    struct point3D *P;

    if (!(w3d_ctx->Pnb < MAXPRIM)) {
        /* DEBUG: a vertex is discarded for exhausting the MAXPRIM buffer. If Cow3D
         * shows missing polygons and this appears, the problem is the primitive
         * buffer too small (or a fan/strip that does not flush). */
        printf("[w3d] LIMIT MAXPRIM: descartando vertice (Pnb=%u MAXPRIM=%d)\n",
               (unsigned)w3d_ctx->Pnb, MAXPRIM);
        return;
    }

    P = &(w3d_ctx->P[w3d_ctx->Pnb]);
    w3d_ctx->Pnb++;
    P->x.f = V->x;
    P->y.f = V->y;
    P->z.f = (float)V->z;
    P->w.f = V->w;
    P->u.f = V->u * w3d_ctx->uresize;
    P->v.f = V->v * w3d_ctx->vresize;

    /* DEBUG: dump the first vertices of the batch path (DrawTriangle/Line/Point). */
    if(0)
    {
        static unsigned int _gvv = 0;
        if (_gvv < 40) {
            printf("[GV] %d x=%f y=%f z=%f u=%f v=%f (uresize=%f vresize=%f)\n", _gvv,
                   V->x, V->y, (float)V->z, V->u, V->v,
                   w3d_ctx->uresize, w3d_ctx->vresize);
            _gvv++;
        }
    }

    if (w3d_ctx->state.UseGouraud)
        w3d_color_to_rgba(P->RGBA.b, V->color.r, V->color.g, V->color.b, V->color.a);
    else
        COPYRGBA(P->RGBA.L, w3d_ctx->state.CurrentRGBA.L);
}

/* DrawPrimitive: sends the P buffer to SOFT3D and empties it. */
static void w3d_draw_primitive(void)
{
    if (w3d_ctx->Pnb == 0)
        return;

    w3d_zbuffer_check();

    w3d_ctx->PrimitivesDrawn++;
    /* Capture the bmdata where this render is drawn. If MiniGL changes the
     * draw region (SetDrawRegion) between the draw and the flush, w3d_ctx->bmdata
     * will point to another buffer; present to the render_bmdata (the drawn one). */
    w3d_ctx->render_bmdata = w3d_ctx->bmdata;
    SOFT3D_DrawPrimitive(w3d_ctx->SC, w3d_ctx->P, w3d_ctx->Pnb,
                         w3d_ctx->state.primitive);

    if (!(w3d_ctx->w3d_state & W3D_INDIRECT))
        SOFT3D_Flush(w3d_ctx->SC);

    w3d_ctx->Pnb = 0;
}

/* W3D_DrawLine: draws a line (2 vertices). */
static ULONG w3d_draw_line(W3D_Line *line)
{
    if (w3d_ctx->state.LineSize != line->linewidth) {
        w3d_ctx->state.Changed = TRUE;
        w3d_ctx->state.LineSize = line->linewidth;
        if (w3d_ctx->state.LineSize < 1)
            w3d_ctx->state.LineSize = 1;
    }

    if (MAXPRIM < (w3d_ctx->Pnb + 2))
        w3d_draw_primitive();

    /* El guard NO traducir 0 es CRÍTICO: rtg_hal_amiga_ptr(0) en host lo
     * interpreta como dirección RTG base -> puntero no nulo -> textura basura.
     * Pero el resto del estado de dibujo (primitive, UseGouraud, ZMode, etc.)
     * DEBE recalcularse igual aunque no haya textura, si no los draw sin
     * textura (puntos/líneas de Cow3D) heredan el tipo de primitiva y el
     * Gouraud de un draw anterior. Pasar NULL: w3d_set_tex_states lo maneja
     * (UseTex=FALSE, no traduce, sí actualiza state). */
    w3d_set_tex_states(line->tex != 0
        ? rtg_hal_amiga_ptr((uint32_t)(uintptr_t)line->tex)
        : NULL, W3D_PRIMITIVE_LINES);

    w3d_get_vertex(&line->v1);
    w3d_get_vertex(&line->v2);

    if (!(w3d_ctx->w3d_state & W3D_INDIRECT))
        w3d_draw_primitive();
    return W3D_SUCCESS;
}

/* W3D_DrawPoint: draws a point (1 vertex). */
static ULONG w3d_draw_point(W3D_Point *point)
{
    if (w3d_ctx->state.PointSize != point->pointsize) {
        w3d_ctx->state.Changed = TRUE;
        w3d_ctx->state.PointSize = point->pointsize;
        if (w3d_ctx->state.PointSize < 1)
            w3d_ctx->state.PointSize = 1;
    }

    if (MAXPRIM < (w3d_ctx->Pnb + 1))
        w3d_draw_primitive();

    /* Do NOT force TEXMAPPING: if forced, the point uses the texture (black at
     * that UV) instead of the vertex color. The color is already set by w3d_get_vertex. */
    /* Pasar NULL (no 0) si no hay textura para que w3d_set_tex_states
     * recalcule primitive/UseGouraud sin traducir 0. Ver w3d_draw_line. */
    w3d_set_tex_states(point->tex != 0
        ? rtg_hal_amiga_ptr((uint32_t)(uintptr_t)point->tex)
        : NULL, W3D_PRIMITIVE_POINTS);

    w3d_get_vertex(&point->v1);

    if (!(w3d_ctx->w3d_state & W3D_INDIRECT))
        w3d_draw_primitive();
    return W3D_SUCCESS;
}

/* W3D_DrawTriangle: draws a triangle (3 vertices). */
static ULONG w3d_draw_triangle(W3D_Triangle *triangle)
{
    if (MAXPRIM < (w3d_ctx->Pnb + 3))
        w3d_draw_primitive();
    if(triangle->tex!=0)
        w3d_set_tex_states(rtg_hal_amiga_ptr((uint32_t)(uintptr_t)triangle->tex), W3D_PRIMITIVE_TRIANGLES);
    else
        /* Sin textura: recalcular primitive/UseGouraud con NULL (no traducir 0). */
        w3d_set_tex_states(NULL, W3D_PRIMITIVE_TRIANGLES);

    w3d_get_vertex(&triangle->v1);
    w3d_get_vertex(&triangle->v2);
    w3d_get_vertex(&triangle->v3);

    if (!(w3d_ctx->w3d_state & W3D_INDIRECT))
        w3d_draw_primitive();
    return W3D_SUCCESS;
}

/* W3D_DrawTriFan: draws a triangle fan. */
static ULONG w3d_draw_tri_fan(W3D_Triangles *triangles)
{
    W3D_Vertex *v;
    LONG n, Pnb;

    v = triangles->v;
    Pnb = triangles->vertexcount;

    /* for software convert 4-5-6-7 trifans to polygons = faster */
    if (3 < Pnb)
        if (Pnb <= Wazp3D->MaxPolyHack) {
            w3d_set_tex_states(triangles->tex != 0
                ? rtg_hal_amiga_ptr((uint32_t)(uintptr_t)triangles->tex)
                : NULL, W3D_PRIMITIVE_POLYGON);
            for (n = 0; n < triangles->vertexcount; n++)
                w3d_get_vertex(&v[n]);
            w3d_draw_primitive();
            return W3D_SUCCESS;
        }

    /* v54: ahora desplegar todo como TRIANGLES/POINTS/LINES y bufferizarlos */
    if (MAXPRIM < (w3d_ctx->Pnb + (Pnb - 2) * 3)) {
        w3d_draw_primitive();
        if (MAXPRIM < (w3d_ctx->Pnb + (Pnb - 2) * 3))
            /* DEBUG: the individual primitive is larger than MAXPRIM
             * (after flushing). Cow3D will lose these triangles. */
            printf("[w3d] LIMIT MAXPRIM en fan/strip: Pnb=%u nverts=%ld excedido\n",
                   (unsigned)w3d_ctx->Pnb, (long)Pnb);
    }
    w3d_set_tex_states(triangles->tex != 0
        ? rtg_hal_amiga_ptr((uint32_t)(uintptr_t)triangles->tex)
        : NULL, W3D_PRIMITIVE_TRIANGLES);

    for (n = 2; n < Pnb; n++) {
        w3d_get_vertex(&v[0]);
        w3d_get_vertex(&v[n - 1]);
        w3d_get_vertex(&v[n]);
    }

    if (!(w3d_ctx->w3d_state & W3D_INDIRECT))
        w3d_draw_primitive();
    return W3D_SUCCESS;
}

/* W3D_DrawTriStrip: draws a triangle strip. */
static ULONG w3d_draw_tri_strip(W3D_Triangles *triangles)
{
    W3D_Vertex *v;
    LONG n, Pnb;

    v = triangles->v;
    Pnb = triangles->vertexcount;

    /* for software convert 4-5-6-7 tristrips to polygons = faster */
    if (3 < Pnb)
        if (Pnb <= Wazp3D->MaxPolyHack) {
            w3d_set_tex_states(triangles->tex != 0
                ? rtg_hal_amiga_ptr((uint32_t)(uintptr_t)triangles->tex)
                : NULL, W3D_PRIMITIVE_TRISTRIP);
            for (n = 0; n < Pnb; n++)
                w3d_get_vertex(&v[n]);
            w3d_draw_primitive();
            return W3D_SUCCESS;
        }

    /* v54: ahora desplegar todo como TRIANGLES/POINTS/LINES y bufferizarlos */
    if (MAXPRIM < (w3d_ctx->Pnb + (Pnb - 2) * 3)) {
        w3d_draw_primitive();
        if (MAXPRIM < (w3d_ctx->Pnb + (Pnb - 2) * 3))
            printf("[w3d] LIMIT MAXPRIM en tristrip: Pnb=%u nverts=%ld excedido\n",
                   (unsigned)w3d_ctx->Pnb, (long)Pnb);
    }
    w3d_set_tex_states(triangles->tex != 0
        ? rtg_hal_amiga_ptr((uint32_t)(uintptr_t)triangles->tex)
        : NULL, W3D_PRIMITIVE_TRIANGLES);

    for (n = 2; n < Pnb; n++)
        if (n & 1) {      /* reverse vertex order */
            w3d_get_vertex(&v[n - 1]);
            w3d_get_vertex(&v[n - 2]);
            w3d_get_vertex(&v[n - 0]);
        } else {
            w3d_get_vertex(&v[n - 2]);
            w3d_get_vertex(&v[n - 1]);
            w3d_get_vertex(&v[n - 0]);
        }

    if (!(w3d_ctx->w3d_state & W3D_INDIRECT))
        w3d_draw_primitive();
    return W3D_SUCCESS;
}

/* W3D_Flush: sends the buffered primitives and flushes SOFT3D. */
static ULONG w3d_flush(void)
{
    /* DrawElements only draws on the spot when the state is not INDIRECT; otherwise the vertices
     * stay buffered and this call is the one that presents them. If the log shows vertices going in
     * and none coming out here, the buffer belongs to a different context - if it shows none going
     * in, the accumulation is what fails. */
    {
        static int _fn;
        if (RIX3D_TRACE && _fn < 6)
        {
            ++_fn;
            printf("[W3D] flush Pnb=%u indirect=%d\n", (unsigned)w3d_ctx->Pnb,
                   (w3d_ctx->w3d_state & W3D_INDIRECT) ? 1 : 0);
        }
    }
    w3d_draw_primitive();   /* in case there are buffered primitives left */
    SOFT3D_Flush(w3d_ctx->SC);
    return W3D_SUCCESS;
}

/* W3D_DrawLineStrip: draws a line strip. */
static ULONG w3d_draw_line_strip(W3D_Lines *lines)
{
    W3D_Vertex *v;
    LONG n, Pnb;

    v = lines->v;
    Pnb = lines->vertexcount;

    if (w3d_ctx->state.LineSize != lines->linewidth) {
        w3d_ctx->state.Changed = TRUE;
        w3d_ctx->state.LineSize = lines->linewidth;
        if (w3d_ctx->state.LineSize < 1)
            w3d_ctx->state.LineSize = 1;
    }

    /* v54: ahora desplegar todo como TRIANGLES/POINTS/LINES y bufferizarlos */
    if (MAXPRIM < (w3d_ctx->Pnb + (Pnb - 1) * 2))
        w3d_draw_primitive();
    w3d_set_tex_states(lines->tex
        ? rtg_hal_amiga_ptr((uint32_t)(uintptr_t)lines->tex)
        : NULL, W3D_PRIMITIVE_LINES);

    for (n = 0; n < (Pnb - 1); n++) {
        w3d_get_vertex(&v[n]);
        w3d_get_vertex(&v[n + 1]);
    }

    if (!(w3d_ctx->w3d_state & W3D_INDIRECT))
        w3d_draw_primitive();
    return W3D_SUCCESS;
}

/* W3D_DrawLineLoop: draws a line loop (closes the last with the first). */
static ULONG w3d_draw_line_loop(W3D_Lines *lines)
{
    W3D_Vertex *v;
    LONG n, Pnb;

    v = lines->v;
    Pnb = lines->vertexcount;

    if (w3d_ctx->state.LineSize != lines->linewidth) {
        w3d_ctx->state.Changed = TRUE;
        w3d_ctx->state.LineSize = lines->linewidth;
        if (w3d_ctx->state.LineSize < 1)
            w3d_ctx->state.LineSize = 1;
    }

    /* v54: ahora desplegar todo como TRIANGLES/POINTS/LINES y bufferizarlos */
    if (MAXPRIM < (w3d_ctx->Pnb + (Pnb * 2)))
        w3d_draw_primitive();
    w3d_set_tex_states(lines->tex
        ? rtg_hal_amiga_ptr((uint32_t)(uintptr_t)lines->tex)
        : NULL, W3D_PRIMITIVE_LINES);

    for (n = 0; n < (Pnb - 1); n++) {
        w3d_get_vertex(&v[n]);
        w3d_get_vertex(&v[n + 1]);
    }
    w3d_get_vertex(&v[Pnb - 1]);
    w3d_get_vertex(&v[0]);

    if (!(w3d_ctx->w3d_state & W3D_INDIRECT))
        w3d_draw_primitive();
    return W3D_SUCCESS;
}

/* W3D_ClearDrawRegion: clears the draw region with a color. */
static ULONG w3d_clear_draw_region(ULONG color)
{
    ULONG ARGB32 = color;
    UBYTE *ARGB = (UBYTE *)&ARGB32;
    ULONG x, y, large, high;

    w3d_ctx->state.BackRGBA.b[0] = ARGB[1];
    w3d_ctx->state.BackRGBA.b[1] = ARGB[2];
    w3d_ctx->state.BackRGBA.b[2] = ARGB[3];
    w3d_ctx->state.BackRGBA.b[3] = ARGB[0];

    /* Propagate the BackRGBA to soft3d: SOFT3D_ClearImageBuffer (in DoUpdate)
     * uses SC->state.BackRGBA to clear the ImageBuffer32. Without this, the
     * clear uses the context default BackRGBA and the background comes out
     * with the wrong color. */
    w3d_ctx->state.Changed = TRUE;
    SOFT3D_SetDrawState(w3d_ctx->SC, &w3d_ctx->state);
    w3d_ctx->state.Changed = FALSE;

    if (w3d_ctx->w3d_state & W3D_SCISSOR) {
        x    = w3d_ctx->scissor.left;
        y    = w3d_ctx->scissor.top + w3d_ctx->yoffset;
        high = w3d_ctx->scissor.height;
        large = w3d_ctx->scissor.width;
    } else {
        x    = 0;
        y    = 0 + w3d_ctx->yoffset;
        high = w3d_ctx->height;
        large = w3d_ctx->width;
    }

    if (Wazp3D->UseClearDrawRegion.ON) {
        w3d_services.fill_rect(w3d_ctx->drawregion, x, y, large, high, color);
    }

    /* Cache flush of the framebuffer after the direct clear (fill_rect writes
     * into bmdata). Without this the VDMA might not see the clear.
     *
     * Only when the SOFTWARE renderer wrote those pixels. With the RasterIX core drawing, the
     * pixels arrive from the FPGA over AXI, which does not touch the ARM's cache at all - and a
     * flush here writes back the stale lines the ARM still holds (it reads this same bitmap in
     * w3d_fb_check), on top of what the core drew. On screen that is horizontal bands of an older
     * frame appearing and disappearing over the drawing, which stop once nothing is dirty. */
    if (!rix3d_enabled() && w3d_ctx->bmdata != NULL && w3d_ctx->bprow > 0)
        rtg_hal_flush_cache((uintptr_t)w3d_ctx->bmdata,
                            (uint32_t)w3d_ctx->bprow * (uint32_t)w3d_ctx->height);
    return W3D_SUCCESS;
}

/* W3D_FlushFrame: copies the ImageBuffer32 to the presentation framebuffer. */
static void w3d_flush_frame(void)
{
    w3d_draw_primitive();   /* in case there are buffered primitives left */

    {
        /* The present step, and what it decides with. The picture is in the framebuffer and the
         * screen shows nothing, so this line says whether the frame even reaches the presentation
         * code - and the return value of the update says whether it went out. */
        static int _ff;
        if (RIX3D_TRACE && _ff < 6)
        {
            ++_ff;
            {
                /* The three addresses that have to be the same for a frame to be seen: where the
                 * engine draws, the bitmap the guest thinks it owns, and where the video output is
                 * scanning from. The last one is the only one nobody was checking. */
                extern void *rix3d_fb_ptr(void);
                extern uint32_t rix_plat_display_base(void);
                const uint32_t disp = rix_plat_display_base();
                const uint32_t drawn = (uint32_t)(uintptr_t)rix3d_fb_ptr();

                printf("[W3D] flushframe %d Drawn=%d render=%p bm=%p\n", _ff,
                       (int)w3d_ctx->PrimitivesDrawn,
                       (void *)w3d_ctx->render_bmdata, (void *)w3d_ctx->bmdata);
                printf("[W3D] where: draw %08X display %08X %s (%d bytes apart)\n",
                       (unsigned)drawn, (unsigned)disp,
                       (drawn == disp) ? "SAME" : "DIFFERENT",
                       (int)((int32_t)disp - (int32_t)drawn));
            }
        }
    }

    if (w3d_ctx->PrimitivesDrawn == 0)
        return;

    w3d_ctx->PrimitivesDrawn = 0;

    /* Present to the buffer where it was drawn (render_bmdata), not the current
     * draw region. MiniGL changes the draw region (SetDrawRegion) between the
     * draw and the flush; if we present to the current bmdata, we present an
     * empty buffer and the render is lost. Re-set SC->Image8 to the
     * render_bmdata (same as SOFT3D 1, which draws and presents to the same
     * buffer because it is synchronous). */
    if (w3d_ctx->render_bmdata != NULL &&
        w3d_ctx->render_bmdata != w3d_ctx->bmdata) {
        SOFT3D_SetBitmap(w3d_ctx->SC, w3d_ctx->drawregion,
                         w3d_ctx->render_bmdata, w3d_ctx->bmformat,
                         0, w3d_ctx->yoffset, w3d_ctx->large, w3d_ctx->high);
    }

    {
        static int _fb_ff;
        if (RIX3D_TRACE && _fb_ff < 6) { ++_fb_ff; rix3d_report_fb("before present"); }
    }
    {
        const int upd = SOFT3D_DoUpdate(w3d_ctx->SC);
        static int _u;
        if (RIX3D_TRACE && _u < 6)
        {
            ++_u;
            printf("[W3D] update %d -> %d\n", _u, upd);
            rix3d_report_fb("after present");
        }
        if (!upd)
            return;
    }

    /* No copy to the video output here. It was added on the belief that the guest's bitmap is not
     * what the display scans - the addresses do differ - and the board settled it: the copy paints
     * exactly what Cavallery's own window already shows, so the window is being drawn where it is
     * looked at and this only had the power to cover it. */
    /* SOFT3D_DoUpdate already copied the ImageBuffer32
     * (WriteImageBuffer -> host_framebuffer = bmdata) and THEN cleared the
     * ImageBuffer32 with SOFT3D_ClearImageBuffer. Do NOT copy again here: the
     * ImageBuffer32 is already clean and would overwrite the scene with black. */

    /* Cache flush of the framebuffer: the VDMA reads the framebuffer via AXI and,
     * if L2 retains dirty lines from the CPU writes, the scanout does not see
     * the freshly drawn frame (only the first frame was shown). Software path only, for the same
     * reason as in W3D_ClearDrawRegion: with the core drawing, flushing writes stale lines back
     * over the core's output. */
    if (!rix3d_enabled() && w3d_ctx->bmdata != NULL && w3d_ctx->bprow > 0)
        rtg_hal_flush_cache((uintptr_t)w3d_ctx->bmdata,
                            (uint32_t)w3d_ctx->bprow * (uint32_t)w3d_ctx->height);
}

/* W3D_BindTexture: binds a texture to a TMU. */
static ULONG w3d_bind_texture(ULONG tmu, W3D_Texture *texture)
{
    if (W3D_MAX_TMU <= tmu)
        return W3D_ILLEGALINPUT;

    if (w3d_ctx->CurrentTex[tmu] != texture)
        w3d_ctx->state.Changed = TRUE;
    w3d_ctx->CurrentTex[tmu] = texture;

    if (tmu == 0)
        w3d_set_tex_states(texture, w3d_ctx->state.primitive);

    return W3D_SUCCESS;
}

/* W3D_PinTexture: marca la textura como residente (no-op en soft3d). */
static ULONG w3d_pin_texture(W3D_Texture *texture, BOOL pinning)
{
    (void)pinning;
    if (texture != NULL)
        texture->resident = TRUE;
    return W3D_SUCCESS;
}

/* W3D_SetTextureBlend: configura los blend stages multitextura. */
static ULONG w3d_set_texture_blend(struct TagItem *taglist)
{
    struct w3d_blendstage *S = &w3d_ctx->Stage[0];
    W3D_Color *color;
    ULONG tag, data;
    ULONG stage = 0;

    if (taglist == NULL) {
        if (w3d_ctx->blendstagesready)
            return W3D_SUCCESS;
        else
            return W3D_ILLEGALINPUT;
    }

    w3d_set_state(W3D_GLOBALTEXENV, TRUE);

    while (taglist->ti_Tag != TAG_DONE) {
        if (taglist->ti_Tag == TAG_MORE) {
            taglist = (struct TagItem *)taglist->ti_Data;
            continue;
        }
        tag = taglist->ti_Tag; data = taglist->ti_Data; taglist++;

        if (tag == W3D_BLEND_STAGE) {
            stage = data;
            if (MAXSTAGE <= stage) {
                w3d_ctx->blendstagesready = FALSE;
                return W3D_SUCCESS;
            }
            S = &w3d_ctx->Stage[stage];
        }

        if (W3D_COLOR_ARG_A <= tag)
        if (tag <= W3D_ALPHA_ARG_C)
        if (W3D_ARG_TEXTURE_COLOR <= data)
        if (data <= W3D_ARG_TEXTURE)
            data = data - W3D_ARG_TEXTURE_COLOR + W3D_ARG_TEXTURE0_COLOR + 3 * stage;

        if (tag == W3D_COLOR_ARG_A) S->ColorInputA = data;
        if (tag == W3D_ALPHA_ARG_A) S->AlphaInputA = data;
        if (tag == W3D_COLOR_ARG_B) S->ColorInputB = data;
        if (tag == W3D_ALPHA_ARG_B) S->AlphaInputB = data;
        if (tag == W3D_COLOR_ARG_C) S->ColorInputC = data;
        if (tag == W3D_ALPHA_ARG_C) S->AlphaInputC = data;
        if (tag == W3D_ENV_MODE)      { S->TexEnvMode = data; S->ColorCombineMode = S->AlphaCombineMode = W3D_COMBINE_DISABLED; }
        if (tag == W3D_COLOR_COMBINE) { S->ColorCombineMode = data; S->TexEnvMode = W3D_OFF; }
        if (tag == W3D_ALPHA_COMBINE) { S->AlphaCombineMode = data; S->TexEnvMode = W3D_OFF; }
        if (tag == W3D_COLOR_SCALE)   S->ScaleRGBA[0] = S->ScaleRGBA[1] = S->ScaleRGBA[2] = data;
        if (tag == W3D_ALPHA_SCALE)   S->ScaleRGBA[3] = data;
        if (tag == W3D_BLEND_FACTOR) {
            color = (W3D_Color *)data;
            S->FactorRGBA[0] = (UBYTE)(color->r * 255.0f);
            S->FactorRGBA[1] = (UBYTE)(color->g * 255.0f);
            S->FactorRGBA[2] = (UBYTE)(color->b * 255.0f);
            S->FactorRGBA[3] = 255;
        }

        if (stage == 0)
        if (tag == W3D_ENV_MODE)
        if (W3D_REPLACE <= S->TexEnvMode)
        if (S->TexEnvMode <= W3D_SUB)
            w3d_set_tex_env(w3d_ctx->CurrentTex[stage], S->TexEnvMode,
                            (W3D_Color *)w3d_ctx->globaltexenvcolor);
    }

    if (w3d_ctx->Stage[0].ColorCombineMode == W3D_COMBINE_DOT3RGB) {
        w3d_bind_texture(0, w3d_ctx->CurrentTex[1]);
        w3d_set_tex_env(w3d_ctx->CurrentTex[0], w3d_ctx->Stage[1].TexEnvMode,
                        (W3D_Color *)w3d_ctx->globaltexenvcolor);
    }

    w3d_ctx->blendstagesready = TRUE;
    w3d_ctx->state.Changed = TRUE;
    return W3D_SUCCESS;
}

/* ---------------------------------------------------------------------------
 * Funciones W3D_* de blend/alpha/fog/logicop (portadas de Wazp3D56.c, sin
 * AmigaOS). Operan sobre el struct w3d_ctx global.
 * ------------------------------------------------------------------------- */

/* W3D_SetAlphaMode: configura el modo y el valor de referencia del alpha test. */
static ULONG w3d_set_alpha_mode(ULONG mode, W3D_Float *refval)
{
    w3d_ctx->AlphaMode = mode;
    w3d_ctx->AlphaRef = (UBYTE)(*refval * 256.0);
    if (1.0 <= *refval) w3d_ctx->AlphaRef = 255;
    if (*refval <= 0.0) w3d_ctx->AlphaRef = 0;

    w3d_ctx->state.Changed = TRUE;
    return W3D_SUCCESS;
}

/* W3D_SetFogParams: configures the fogging parameters. */
static ULONG w3d_set_fog_params(W3D_Fog *fogparams, ULONG fogmode)
{
    w3d_ctx->state.FogMode = 0;
    if (fogmode == W3D_FOG_LINEAR) w3d_ctx->state.FogMode = 1;
    if (fogmode == W3D_FOG_EXP)    w3d_ctx->state.FogMode = 2;
    if (fogmode == W3D_FOG_EXP_2)  w3d_ctx->state.FogMode = 3;

    w3d_color_to_rgba(w3d_ctx->state.FogRGBA.b, fogparams->fog_color.r,
                      fogparams->fog_color.g, fogparams->fog_color.b, 1.0);

    if (fogparams->fog_start == 0.0)
        fogparams->fog_start = 0.0001;
    if (fogparams->fog_end == 0.0)
        fogparams->fog_end = 0.0001;

    /* fog_start/fog_end are in 'w-space' (1.0 = front plane, 0.0 = back). */
    w3d_ctx->state.FogZmin = 1.0 - fogparams->fog_start;
    w3d_ctx->state.FogZmax = 1.0 - fogparams->fog_end;

    if (w3d_ctx->state.FogZmin < MINZ)
        w3d_ctx->state.FogZmin = MINZ;
    if (MAXZ < w3d_ctx->state.FogZmax)
        w3d_ctx->state.FogZmax = MAXZ;

    if (fogmode == W3D_FOG_INTERPOLATED)
        fogmode = W3D_FOG_EXP;

    w3d_ctx->state.FogDensity = fogparams->fog_density;
    memcpy(&w3d_ctx->fog, fogparams, sizeof(W3D_Fog));

    /* Fog parameters in w-space (for the rasterizer). */
    w3d_ctx->FogWmin     = fogparams->fog_start;
    w3d_ctx->FogWmax     = fogparams->fog_end;
    w3d_ctx->FogDensityW = fogparams->fog_density;

    w3d_ctx->state.Changed = TRUE;
    return W3D_SUCCESS;
}

/* W3D_SetLogicOp: configures the logic operation (logic op). */
static ULONG w3d_set_logic_op(ULONG operation)
{
    w3d_ctx->LogicOp = operation;
    return W3D_SUCCESS;
}

/* W3D_SetColorMask: configures the RGBA channel mask. */
static ULONG w3d_set_color_mask(W3D_Bool Red, W3D_Bool Green,
                                W3D_Bool Blue, W3D_Bool Alpha)
{
    if (Red)   w3d_ctx->MaskRGBA.b[0] = 255; else w3d_ctx->MaskRGBA.b[0] = 0;
    if (Green) w3d_ctx->MaskRGBA.b[1] = 255; else w3d_ctx->MaskRGBA.b[1] = 0;
    if (Blue)  w3d_ctx->MaskRGBA.b[2] = 255; else w3d_ctx->MaskRGBA.b[2] = 0;
    if (Alpha) w3d_ctx->MaskRGBA.b[3] = 255; else w3d_ctx->MaskRGBA.b[3] = 0;
    return W3D_SUCCESS;
}

/* W3D_SetPenMask: configures the pen mask. */
static ULONG w3d_set_pen_mask(ULONG pen)
{
    w3d_ctx->PenMask = pen;
    return W3D_SUCCESS;
}

/* W3D_SetCurrentColor: configures the current color (CurrentRGBA). */
static ULONG w3d_set_current_color(W3D_Color *color)
{
    ULONG RGBA[1];

    if (color == NULL)
        return W3D_ILLEGALINPUT;
    w3d_color_to_rgba((UBYTE *)RGBA, color->r, color->g, color->b, color->a);

    if (NOTSAMERGBA(w3d_ctx->state.CurrentRGBA.L, RGBA))
        w3d_ctx->state.Changed = TRUE;
    COPYRGBA(w3d_ctx->state.CurrentRGBA.L, RGBA);
    return W3D_SUCCESS;
}

/* W3D_SetScissor: configures the scissor region and the SOFT3D clipping. */
static void w3d_set_scissor(W3D_Scissor *scissor)
{
    if (w3d_ctx->scissor.left   == scissor->left)
    if (w3d_ctx->scissor.top    == scissor->top)
    if (w3d_ctx->scissor.width  == scissor->width)
    if (w3d_ctx->scissor.height == scissor->height)
        return;            /* nothing to do ===> return */

    memcpy(&w3d_ctx->scissor, scissor, sizeof(W3D_Scissor));

    w3d_ctx->Xmin = w3d_ctx->scissor.left;
    w3d_ctx->Ymin = w3d_ctx->scissor.top;
    w3d_ctx->Xmax = w3d_ctx->Xmin + w3d_ctx->scissor.width  - 1;
    w3d_ctx->Ymax = w3d_ctx->Ymin + w3d_ctx->scissor.height - 1;
    if (w3d_ctx->Xmin < 0) w3d_ctx->Xmin = 0;
    if (w3d_ctx->Ymin < 0) w3d_ctx->Ymin = 0;
    if (w3d_ctx->large < w3d_ctx->Xmax) w3d_ctx->Xmax = w3d_ctx->large;
    if (w3d_ctx->high  < w3d_ctx->Ymax) w3d_ctx->Ymax = w3d_ctx->high;

    SOFT3D_SetClipping(w3d_ctx->SC, w3d_ctx->Xmin, w3d_ctx->Xmax,
                       w3d_ctx->Ymin, w3d_ctx->Ymax);
}

/* W3D_SetZCompareMode: configures the Z comparison mode. */
static ULONG w3d_set_z_compare_mode(ULONG mode)
{
    if (mode < W3D_Z_NEVER)
        return W3D_ILLEGALINPUT;
    if (W3D_Z_ALWAYS < mode)
        return W3D_ILLEGALINPUT;

    /* patch: for MiniGL/OS4 that forget to enable the zbuffer */
    if (mode != W3D_Z_ALWAYS)
    if (mode != W3D_Z_NEVER)
        w3d_set_state(W3D_ZBUFFER, W3D_ENABLE);

    if (w3d_ctx->ZCompareMode != mode)
        w3d_ctx->state.Changed = TRUE;
    w3d_ctx->ZCompareMode = mode;
    return W3D_SUCCESS;
}

/* ---------------------------------------------------------------------------
 * Z-buffer (W3D_AllocZBuffer, W3D_FreeZBuffer, W3D_ClearZBuffer,
 * W3D_ReadZPixel, W3D_ReadZSpan, W3D_WriteZPixel, W3D_WriteZSpan).
 * ------------------------------------------------------------------------- */

/* ZbufferCheck: if the zbuffer was left "lost" (the draw region changed size
 * after allocating it), reallocate it. Equivalent to ZbufferCheck() of Wazp3D56.c. */
static void w3d_zbuffer_check(void)
{
    if (w3d_ctx->zbufferlost) {
        w3d_free_z_buffer();
        w3d_alloc_z_buffer();
    }
}

/* W3D_AllocZBuffer: allocates the context z-buffer. */
static ULONG w3d_alloc_z_buffer(void)
{
    if (w3d_ctx->zbufferalloc == TRUE)
        return W3D_SUCCESS;    /* already allocated ? */
    if (w3d_ctx->SC == NULL)
        return W3D_NOGFXMEM;   /* soft3d not started (no bitmap) */
    printf("[W3D] alloc_zbuffer SC=%p zbuffer=%p\n",
           (void*)w3d_ctx->SC, (void*)w3d_ctx->zbuffer);

    w3d_ctx->zbuffer = SOFT3D_AllocZbuffer(w3d_ctx->SC, w3d_ctx->large, w3d_ctx->high);
    w3d_ctx->zbufferalloc = TRUE;
    w3d_ctx->zbufferlost = FALSE;

    if (w3d_ctx->zbuffer == NULL)
        w3d_ctx->zbufferalloc = FALSE;

    if (!w3d_ctx->zbufferalloc)
        return W3D_NOGFXMEM;

    SOFT3D_ClearZBuffer(w3d_ctx->SC, 1.0);

    w3d_ctx->state.Changed = TRUE;    /* now we have a zbuffer */
    return W3D_SUCCESS;
}

/* W3D_FreeZBuffer: frees the context z-buffer. */
static ULONG w3d_free_z_buffer(void)
{
    if (!w3d_ctx->zbufferalloc)
        return W3D_NOZBUFFER;
    w3d_ctx->zbufferalloc = FALSE;
    w3d_ctx->zbufferlost = TRUE;
    SOFT3D_AllocZbuffer(w3d_ctx->SC, 0, 0);    /* will free() zbuffer */
    w3d_ctx->zbuffer = NULL;
    return W3D_SUCCESS;
}

/* W3D_ClearZBuffer: clears the z-buffer with the given value. */
static ULONG w3d_clear_z_buffer(W3D_Double *clearvalue)
{
    float z = 1.0;

    w3d_zbuffer_check();

    if (clearvalue != NULL) {
        /* BE contract: the 68k/host writes the W3D_Double (double, 8 bytes)
         * big-endian. Swap to a local copy (do not mutate). */
        uint64_t d;
        memcpy(&d, clearvalue, sizeof(d));
        d = ((uint64_t)swap32((uint32_t)(d >> 32))) | ((uint64_t)swap32((uint32_t)d) << 32);
        double tmp;
        memcpy(&tmp, &d, sizeof(tmp));
        z = (float)tmp;
    }

    if (!w3d_ctx->zbufferalloc)
        return W3D_NOZBUFFER;
    SOFT3D_ClearZBuffer(w3d_ctx->SC, z);
    return W3D_SUCCESS;
}

/* W3D_ReadZPixel: reads a z pixel. */
static ULONG w3d_read_z_pixel(ULONG x, ULONG y, W3D_Double *z)
{
    if (!w3d_ctx->zbufferalloc)
        return W3D_NOZBUFFER;

    SOFT3D_ReadZSpan(w3d_ctx->SC, x, y, 1, z);
    return W3D_SUCCESS;
}

/* W3D_ReadZSpan: reads a z row. */
static ULONG w3d_read_z_span(ULONG x, ULONG y, ULONG n, W3D_Double *z)
{
    if (!w3d_ctx->zbufferalloc)
        return W3D_NOZBUFFER;

    SOFT3D_ReadZSpan(w3d_ctx->SC, x, y, n, z);
    return W3D_SUCCESS;
}

/* W3D_WriteZPixel: writes a z pixel. */
static void w3d_write_z_pixel(ULONG x, ULONG y, W3D_Double *z)
{
    UBYTE mask = 1;

    if (!w3d_ctx->zbufferalloc)
        return;

    SOFT3D_WriteZSpan(w3d_ctx->SC, x, y, 1, z, &mask);
}

/* W3D_WriteZSpan: writes a z row. */
static void w3d_write_z_span(ULONG x, ULONG y, ULONG n, W3D_Double *z, UBYTE *mask)
{
    w3d_zbuffer_check();

    if (!w3d_ctx->zbufferalloc)
        return;

    SOFT3D_WriteZSpan(w3d_ctx->SC, x, y, n, z, mask);
}

/* ---------------------------------------------------------------------------
 * Stencil buffer (W3D_AllocStencilBuffer, W3D_ClearStencilBuffer,
 * W3D_FillStencilBuffer, W3D_FreeStencilBuffer, W3D_ReadStencilPixel,
 * W3D_ReadStencilSpan, W3D_SetStencilFunc, W3D_SetStencilOp,
 * W3D_SetWriteMask, W3D_WriteStencilPixel, W3D_WriteStencilSpan).
 * ------------------------------------------------------------------------- */

/* W3D_ClearStencilBuffer: clears the stencil buffer. */
static ULONG w3d_clear_stencil_buffer(ULONG *clearvalue)
{
    UBYTE s8;

    if (w3d_ctx->stencilbuffer == NULL)
        return W3D_NOSTENCILBUFFER;
    s8 = (UBYTE)*clearvalue;    /* todo: enhance this conversion */
    memset(w3d_ctx->stencilbuffer, s8, (size_t)w3d_ctx->large * w3d_ctx->high);

    return W3D_SUCCESS;
}

/* W3D_AllocStencilBuffer: allocates the stencil buffer (8-bit). */
static ULONG w3d_alloc_stencil_buffer(void)
{
    ULONG clearvalue[1];

    if (w3d_ctx->stbufferalloc == TRUE)
        return W3D_SUCCESS;

    w3d_ctx->stencilbuffer = heap_alloc((size_t)w3d_ctx->large * w3d_ctx->high);
    if (w3d_ctx->stencilbuffer == NULL)
        return W3D_NOGFXMEM;
    w3d_ctx->stbufferalloc = TRUE;
    clearvalue[0] = 0;
    w3d_clear_stencil_buffer((ULONG *)clearvalue);

    return W3D_SUCCESS;
}

/* W3D_FillStencilBuffer: fills a rectangle of the stencil buffer. */
static ULONG w3d_fill_stencil_buffer(ULONG x, ULONG y, ULONG width,
                                     ULONG height, ULONG depth, void *data)
{
    UBYTE *Stencil8 = (UBYTE *)w3d_ctx->stencilbuffer;
    ULONG offset;
    UBYTE *data8 = (UBYTE *)data;
    UWORD *data16 = (UWORD *)data;
    ULONG *data32 = (ULONG *)data;
    ULONG xx, yy;

    if (w3d_ctx->stencilbuffer == NULL)
        return W3D_NOSTENCILBUFFER;
    offset = x + y * w3d_ctx->large;
    Stencil8 += offset;
    offset = w3d_ctx->large - width;
    if (depth == 8)
        for (yy = 0; yy < height; yy++) {
            for (xx = 0; xx < width; xx++)
                *Stencil8++ = *data8++;
            Stencil8 += offset;
        }
    if (depth == 16)
        for (yy = 0; yy < height; yy++) {
            for (xx = 0; xx < width; xx++)
                *Stencil8++ = (UBYTE)*data16++;
            Stencil8 += offset;
        }
    if (depth == 32)
        for (yy = 0; yy < height; yy++) {
            for (xx = 0; xx < width; xx++)
                *Stencil8++ = (UBYTE)*data32++;
            Stencil8 += offset;
        }
    return W3D_SUCCESS;
}

/* W3D_FreeStencilBuffer: frees the stencil buffer. */
static ULONG w3d_free_stencil_buffer(void)
{
    if (w3d_ctx->stencilbuffer == NULL)
        return W3D_NOSTENCILBUFFER;
    heap_free(w3d_ctx->stencilbuffer);
    w3d_ctx->stencilbuffer = NULL;
    w3d_ctx->stbufferalloc = FALSE;
    return W3D_SUCCESS;
}

/* W3D_ReadStencilSpan: reads a stencil row. */
static ULONG w3d_read_stencil_span(ULONG x, ULONG y, ULONG n, ULONG *st)
{
    UBYTE *Stencil8 = (UBYTE *)w3d_ctx->stencilbuffer;
    ULONG offset;
    ULONG xx;

    if (w3d_ctx->stencilbuffer == NULL)
        return W3D_NOSTENCILBUFFER;
    offset = x + y * w3d_ctx->large;
    Stencil8 += offset;
    for (xx = 0; xx < n; xx++)
        st[xx] = Stencil8[xx];
    return W3D_SUCCESS;
}

/* W3D_ReadStencilPixel: reads a stencil pixel. */
static ULONG w3d_read_stencil_pixel(ULONG x, ULONG y, ULONG *st)
{
    return w3d_read_stencil_span(x, y, 1, st);
}

/* W3D_SetStencilFunc: configures the stencil comparison function. */
static ULONG w3d_set_stencil_func(ULONG func, ULONG refvalue, ULONG mask)
{
    w3d_ctx->StencilFunc = func;
    w3d_ctx->StencilRef = refvalue;
    w3d_ctx->StencilMask = mask;
    return W3D_SUCCESS;
}

/* W3D_SetStencilOp: configures the stencil operations. */
static ULONG w3d_set_stencil_op(ULONG sfail, ULONG dpfail, ULONG dppass)
{
    w3d_ctx->StencilSfail = sfail;
    w3d_ctx->StencilZfail = dpfail;
    w3d_ctx->StencilZpass = dppass;
    return W3D_SUCCESS;
}

/* W3D_SetWriteMask: configures the stencil write mask. */
static ULONG w3d_set_write_mask(ULONG mask)
{
    w3d_ctx->StencilWriteMask = mask;
    return W3D_SUCCESS;
}

/* W3D_WriteStencilSpan: writes a stencil row. */
static ULONG w3d_write_stencil_span(ULONG x, ULONG y, ULONG n, ULONG *st, UBYTE *mask)
{
    UBYTE *Stencil8 = (UBYTE *)w3d_ctx->stencilbuffer;
    ULONG offset;
    ULONG xx;

    if (w3d_ctx->stencilbuffer == NULL)
        return W3D_NOSTENCILBUFFER;
    offset = x + y * w3d_ctx->large;
    Stencil8 += offset;
    for (xx = 0; xx < n; xx++)
        if (mask[xx] == 1)
            Stencil8[xx] = (UBYTE)st[xx];
    return W3D_SUCCESS;
}

/* W3D_WriteStencilPixel: writes a stencil pixel. */
static ULONG w3d_write_stencil_pixel(ULONG x, ULONG y, ULONG st)
{
    UBYTE mask = 1;
    ULONG stencilvalue = st;

    return w3d_write_stencil_span(x, y, 1, &stencilvalue, &mask);
}

/* ---------------------------------------------------------------------------
 * Vertex arrays and draw array/elements (ported from Wazp3D56.c, without AmigaOS)
 * ------------------------------------------------------------------------- */

/* W3D_VertexPointer: configures the vertex pointer. */
static ULONG w3d_vertex_pointer(void *pointer, int stride, ULONG mode, ULONG flags)
{
    w3d_ctx->VertexPointer = pointer;
    w3d_ctx->VPStride = stride;
    w3d_ctx->VPMode = mode;
    w3d_ctx->VPFlags = flags;
    return W3D_SUCCESS;
}

/* W3D_TexCoordPointer: configures the texcoord pointer of a TMU. */
static ULONG w3d_texcoord_pointer(void *pointer, int stride, int unit,
                                  int off_v, int off_w, ULONG flags)
{
    if (W3D_MAX_TMU <= unit)
        return W3D_ILLEGALINPUT;
    w3d_ctx->TexCoordPointer[unit] = pointer;
    w3d_ctx->TPStride[unit] = stride;
    w3d_ctx->TPVOffs[unit] = off_v;
    w3d_ctx->TPWOffs[unit] = off_w;
    w3d_ctx->TPFlags[unit] = flags;
    return W3D_SUCCESS;
}

/* W3D_ColorPointer: configures the color pointer. */
static ULONG w3d_color_pointer(void *pointer, int stride, ULONG format,
                               ULONG mode, ULONG flags)
{
    w3d_ctx->ColorPointer = pointer;
    w3d_ctx->CPStride = stride;
    w3d_ctx->CPMode = mode | format;
    w3d_ctx->CPFlags = flags;
    return W3D_SUCCESS;
}

/* W3D_SecondaryColorPointer: configures the secondary color (portable no-op). */
static ULONG w3d_secondary_color_pointer(void *pointer, int stride, ULONG format,
                                         ULONG mode, ULONG flags)
{
    (void)pointer; (void)stride; (void)format; (void)mode; (void)flags;
    return W3D_SUCCESS;
}

/* W3D_FogCoordPointer: configures the fog coord pointer (portable no-op). */
static ULONG w3d_fog_coord_pointer(void *pointer, int stride, ULONG mode, ULONG flags)
{
    (void)pointer; (void)stride; (void)mode; (void)flags;
    return W3D_SUCCESS;
}

/* GetPoint: reads a point from the vertex/texcoord/color array. */
static void w3d_get_point(ULONG i)
{
    UBYTE *V = (UBYTE *)w3d_ctx->VertexPointer;
    ULONG Vformat = w3d_ctx->VPMode;
    ULONG Vstride = w3d_ctx->VPStride;

    WORD unit = 0;
    UBYTE *UV = (UBYTE *)w3d_ctx->TexCoordPointer[unit];
    ULONG UVformat = w3d_ctx->TPFlags[unit];
    ULONG UVstride = w3d_ctx->TPStride[unit];
    /* off_v/off_w are SIGNED 32-bit offsets (int32_t: same as the
     * `int TPVOffs/TPWOffs` field of the 68k struct). Do NOT use ULONG: if
     * interpreted as unsigned, 0xfffffffc (>2 GB) makes (pt + off) overflow
     * the 64-bit pointer -> EXC_BAD_ACCESS. The 68k tolerated the 32-bit
     * wrap; on ARM64 it must be explicitly signed. */
    int32_t UVoffsetv = w3d_ctx->TPVOffs[unit];
    int32_t UVoffsetw = w3d_ctx->TPWOffs[unit];

    UBYTE *C = (UBYTE *)w3d_ctx->ColorPointer;
    ULONG Cformat = w3d_ctx->CPMode;
    ULONG Cstride = w3d_ctx->CPStride;

    UBYTE *pt;
    float u0, v0, w0;
    float rgbaF[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    ULONG *rgbaB;
    union { ULONG L[1]; uint8_t b[4]; } RGBA;
    struct point3D *P;

    if (!(w3d_ctx->Pnb < MAXPRIM))
        return;

    P = &(w3d_ctx->P[w3d_ctx->Pnb]);
    P->x.f = P->y.f = P->z.f = P->u.f = P->v.f = 0.0;
    COPYRGBA(P->RGBA.L, w3d_ctx->state.CurrentRGBA.L);
    w3d_ctx->Pnb++;

    /* DEBUG: dump the first vertices read in the arrays path (DE/DA).
     * Shows x,y,z,u,v after swap32, to see if they arrive correct or garbage. */
    /* XYZ */
    if (V != NULL) {
        pt = &(V[i * Vstride]);
        /* What the application declared, and the raw bits of the first vertex: Cavallery arrives
         * with real depths and Quake with z 0 and w 1 in every vertex, and this says which layout
         * is which instead of guessing it. Two lines per session, printed from the first vertex. */
        {
            static int _vp_shown;

            if (_vp_shown < 2 && i == 0u) {
                const uint32_t *raw = (const uint32_t *)pt;
                ++_vp_shown;
                printf("[W3D] vp fmt=%u stride=%u flags=%08X raw %08X %08X %08X %08X\n",
                       (unsigned)Vformat, (unsigned)Vstride, (unsigned)w3d_ctx->VPFlags,
                       (unsigned)swap32(raw[0]), (unsigned)swap32(raw[1]),
                       (unsigned)swap32(raw[2]), (unsigned)swap32(raw[3]));
                /* The texture coordinate declaration, which is the contract for w: the flags
                 * (normalised or not) and where v and w live inside the vertex. Whether w is a
                 * distance or its reciprocal is decided here, not by looking at the values. */
                printf("[W3D] tp stride=%u flags=%08X offv=%d offw=%d\n",
                       (unsigned)w3d_ctx->TPStride[0],
                       (unsigned)w3d_ctx->TPFlags[0],
                       (int)w3d_ctx->TPVOffs[0], (int)w3d_ctx->TPWOffs[0]);
            }
        }
        if (Vformat == W3D_VERTEX_F_F_F) {
            /* BE contract: the 68k/host writes the vertex array big-endian.
             * Do NOT mutate the array (indices can repeat a vertex); swap to
             * local variables. */
            uint32_t f0 = swap32(*(uint32_t *)pt);
            uint32_t f1 = swap32(*(uint32_t *)(pt + 4));
            uint32_t f2 = swap32(*(uint32_t *)(pt + 8));
            P->x.f = w3d_u32_bits_to_float(f0);
            P->y.f = w3d_u32_bits_to_float(f1);
            P->z.f = w3d_u32_bits_to_float(f2);
        } else if (Vformat == W3D_VERTEX_F_F_D) {
            uint32_t f0 = swap32(*(uint32_t *)pt);
            uint32_t f1 = swap32(*(uint32_t *)(pt + 4));
            uint64_t d = *(uint64_t *)(pt + 8);
            d = ((uint64_t)swap32((uint32_t)(d >> 32))) | ((uint64_t)swap32((uint32_t)d) << 32);
            P->x.f = w3d_u32_bits_to_float(f0);
            P->y.f = w3d_u32_bits_to_float(f1);
            P->z.f = (float)w3d_u64_bits_to_double(d);
        } else if (Vformat == W3D_VERTEX_D_D_D) {
            uint64_t d0 = *(uint64_t *)pt;
            uint64_t d1 = *(uint64_t *)(pt + 8);
            uint64_t d2 = *(uint64_t *)(pt + 16);
            d0 = ((uint64_t)swap32((uint32_t)(d0 >> 32))) | ((uint64_t)swap32((uint32_t)d0) << 32);
            d1 = ((uint64_t)swap32((uint32_t)(d1 >> 32))) | ((uint64_t)swap32((uint32_t)d1) << 32);
            d2 = ((uint64_t)swap32((uint32_t)(d2 >> 32))) | ((uint64_t)swap32((uint32_t)d2) << 32);
            P->x.f = (float)w3d_u64_bits_to_double(d0);
            P->y.f = (float)w3d_u64_bits_to_double(d1);
            P->z.f = (float)w3d_u64_bits_to_double(d2);
        }
        P->w.f = 1.0f / P->z.f;
#if W3D_TRACE_VERTS
    { static int _v; if(_v<6){ ++_v; printf("[VTX] x=%.1f y=%.1f z=%.3f w=%.6f\n",
        (double)P->x.f,(double)P->y.f,(double)P->z.f,(double)P->w.f); } }
#endif
    }

    /* UV */
    if (UV != NULL) {
        pt = &(UV[i * UVstride]);
        /* BE contract: the 68k/host writes the texcoord array big-endian.
         * Swap to local copies (do not mutate the array). */
        uint32_t uf0 = swap32(*(uint32_t *)pt);
        uint32_t vf0 = swap32(*(uint32_t *)(pt + UVoffsetv));
        uint32_t wf0 = swap32(*(uint32_t *)(pt + UVoffsetw));
        u0 = w3d_u32_bits_to_float(uf0);
        v0 = w3d_u32_bits_to_float(vf0);
        w0 = w3d_u32_bits_to_float(wf0);
#if W3D_TRACE_VERTS
        { static int _u; if(_u<6){ ++_u; printf("[UV] u=%.4f v=%.4f (normalized=%d)\n",
            (double)u0,(double)v0,(UVformat==W3D_TEXCOORD_NORMALIZED)); } }
#endif
        if (UVformat == W3D_TEXCOORD_NORMALIZED) {
            P->u.f = u0;
            P->v.f = v0;
            P->w.f = w0;
        } else {
            P->u.f = u0 * w3d_ctx->uresize;
            P->v.f = v0 * w3d_ctx->vresize;
            P->w.f = w0;
        }
    }

    /* Color */
    if (C != NULL) {
        pt = &(C[i * Cstride]);
        if (Cformat & W3D_COLOR_FLOAT) {
            /* BE contract: the 68k writes the color array in big-endian float.
             * Convert the 4 floats to LE (local copies, do not mutate the array). */
            uint32_t cr0 = swap32(*(uint32_t *)pt);
            uint32_t cr1 = swap32(*(uint32_t *)(pt + 4));
            uint32_t cr2 = swap32(*(uint32_t *)(pt + 8));
            uint32_t cr3 = swap32(*(uint32_t *)(pt + 12));
            rgbaF[0] = w3d_u32_bits_to_float(cr0);
            rgbaF[1] = w3d_u32_bits_to_float(cr1);
            rgbaF[2] = w3d_u32_bits_to_float(cr2);
            rgbaF[3] = w3d_u32_bits_to_float(cr3);
            w3d_color_to_rgba(RGBA.b, rgbaF[0], rgbaF[1], rgbaF[2], rgbaF[3]);
        }
        if (Cformat & W3D_COLOR_UBYTE) {
            rgbaB = (ULONG *)pt;
            COPYRGBA(RGBA.L, rgbaB);
        }
        if (Cformat & W3D_CMODE_RGB)  { P->RGBA.b[0] = RGBA.b[0]; P->RGBA.b[1] = RGBA.b[1]; P->RGBA.b[2] = RGBA.b[2]; P->RGBA.b[3] = 255; }
        if (Cformat & W3D_CMODE_BGR)  { P->RGBA.b[0] = RGBA.b[2]; P->RGBA.b[1] = RGBA.b[1]; P->RGBA.b[2] = RGBA.b[0]; P->RGBA.b[3] = 255; }
        if (Cformat & W3D_CMODE_RGBA) { P->RGBA.b[0] = RGBA.b[0]; P->RGBA.b[1] = RGBA.b[1]; P->RGBA.b[2] = RGBA.b[2]; P->RGBA.b[3] = RGBA.b[3]; }
        if (Cformat & W3D_CMODE_ARGB) { P->RGBA.b[0] = RGBA.b[1]; P->RGBA.b[1] = RGBA.b[2]; P->RGBA.b[2] = RGBA.b[3]; P->RGBA.b[3] = RGBA.b[0]; }
        if (Cformat & W3D_CMODE_BGRA) { P->RGBA.b[0] = RGBA.b[2]; P->RGBA.b[1] = RGBA.b[1]; P->RGBA.b[2] = RGBA.b[0]; P->RGBA.b[3] = RGBA.b[3]; }
    }

    /* DEBUG: dump the real vertex values after swap32. */
}

/* GetPoint2: reads a point by index. */
static void w3d_get_point2(ULONG n, void *indices, ULONG type)
{
    UBYTE *I8 = (UBYTE *)indices;
    UWORD *I16 = (UWORD *)indices;
    ULONG *I32 = (ULONG *)indices;

    if (type == W3D_INDEX_UBYTE) { w3d_get_point(I8[n]); return; }
    if (type == W3D_INDEX_UWORD) { w3d_get_point(I16[n]); return; }
    if (type == W3D_INDEX_ULONG) { w3d_get_point(I32[n]); return; }
}

/* W3D_DrawArray: draws a vertex array. */
static ULONG w3d_draw_array(ULONG primitive, ULONG base, ULONG count)
{
    ULONG n, Pnb, NewPnb, newprimitive;

    if (w3d_ctx->state.PointSize != 1)
    if (primitive == W3D_PRIMITIVE_POINTS) {
        w3d_ctx->state.PointSize = 1; w3d_ctx->state.Changed = TRUE;
    }
    if (w3d_ctx->state.LineSize != 1)
    if (primitive == W3D_PRIMITIVE_LINES) {
        w3d_ctx->state.LineSize = 1; w3d_ctx->state.Changed = TRUE;
    }

    NewPnb = Pnb = count;
    newprimitive = primitive;
    if (primitive == W3D_PRIMITIVE_TRIFAN)     { NewPnb = (Pnb - 2) * 3; newprimitive = W3D_PRIMITIVE_TRIANGLES; }
    if (primitive == W3D_PRIMITIVE_TRISTRIP)   { NewPnb = (Pnb - 2) * 3; newprimitive = W3D_PRIMITIVE_TRIANGLES; }
    if (primitive == W3D_PRIMITIVE_LINESTRIP)  { NewPnb = (Pnb - 1) * 2; newprimitive = W3D_PRIMITIVE_LINES; }
    if (primitive == W3D_PRIMITIVE_LINELOOP)   { NewPnb = (Pnb) * 2;     newprimitive = W3D_PRIMITIVE_LINES; }

    /* PolyHack: convert 4-5-6-7 trifans to polygons. */
    if ((primitive == W3D_PRIMITIVE_TRISTRIP) || (primitive == W3D_PRIMITIVE_TRIFAN))
    if (3 < Pnb)
    if (Pnb <= Wazp3D->MaxPolyHack) {
        if (primitive == W3D_PRIMITIVE_TRIFAN)
            primitive = W3D_PRIMITIVE_POLYGON;
        w3d_set_tex_states(w3d_ctx->CurrentTex[0], primitive);
        for (n = 0; n < Pnb; n++)
            w3d_get_point(base + n);
        w3d_draw_primitive();
        return W3D_SUCCESS;
    }

    if (MAXPRIM < (w3d_ctx->Pnb + NewPnb)) {
        w3d_draw_primitive();
        if (MAXPRIM < (w3d_ctx->Pnb + NewPnb))
            printf("[w3d] LIMIT MAXPRIM en draw_array: primitive=%lu count=%lu NewPnb=%lu excedido\n",
                   (unsigned long)primitive, (unsigned long)count, (unsigned long)NewPnb);
    }

    w3d_set_tex_states(w3d_ctx->CurrentTex[0], newprimitive);

    if (primitive == W3D_PRIMITIVE_TRIFAN)
        for (n = 2; n < Pnb; n++) {
            w3d_get_point(base + 0);
            w3d_get_point(base + n - 1);
            w3d_get_point(base + n);
        }
    if (primitive == W3D_PRIMITIVE_TRISTRIP)
        for (n = 2; n < Pnb; n++) {
            if (n & 1) {
                w3d_get_point(base + n - 1);
                w3d_get_point(base + n - 2);
                w3d_get_point(base + n - 0);
            } else {
                w3d_get_point(base + n - 2);
                w3d_get_point(base + n - 1);
                w3d_get_point(base + n - 0);
            }
        }
    if (primitive == W3D_PRIMITIVE_LINESTRIP)
        for (n = 0; n < (Pnb - 1); n++) {
            w3d_get_point(base + n);
            w3d_get_point(base + n + 1);
        }
    if (primitive == W3D_PRIMITIVE_LINELOOP) {
        for (n = 0; n < (Pnb - 1); n++) {
            w3d_get_point(base + n);
            w3d_get_point(base + n + 1);
        }
        w3d_get_point(base + Pnb - 1);
        w3d_get_point(base + 0);
    }
    if (primitive == newprimitive)
        for (n = 0; n < Pnb; n++)
            w3d_get_point(base + n);

    if (!(w3d_ctx->w3d_state & W3D_INDIRECT))
        w3d_draw_primitive();
    return W3D_SUCCESS;
}

/* W3D_DrawElements: draws using indices. */


static ULONG w3d_draw_elements(ULONG primitive, ULONG type, ULONG count, void *indices)
{
    ULONG n, Pnb, NewPnb, newprimitive;

    if (w3d_ctx->state.PointSize != 1)
    if (primitive == W3D_PRIMITIVE_POINTS) {
        w3d_ctx->state.PointSize = 1; w3d_ctx->state.Changed = TRUE;
    }
    if (w3d_ctx->state.LineSize != 1)
    if (primitive == W3D_PRIMITIVE_LINES) {
        w3d_ctx->state.LineSize = 1; w3d_ctx->state.Changed = TRUE;
    }

//    printf("[w3d] draw_elements: primitive=%lu type=%lu count=%lu\n",
//           (unsigned long)primitive, (unsigned long)type, (unsigned long)count);

    NewPnb = Pnb = count;
    newprimitive = primitive;
    if (primitive == W3D_PRIMITIVE_TRIFAN)     { NewPnb = (Pnb - 2) * 3; newprimitive = W3D_PRIMITIVE_TRIANGLES; }
    if (primitive == W3D_PRIMITIVE_TRISTRIP)   { NewPnb = (Pnb - 2) * 3; newprimitive = W3D_PRIMITIVE_TRIANGLES; }
    if (primitive == W3D_PRIMITIVE_LINESTRIP)  { NewPnb = (Pnb - 1) * 2; newprimitive = W3D_PRIMITIVE_LINES; }
    if (primitive == W3D_PRIMITIVE_LINELOOP)   { NewPnb = (Pnb) * 2;     newprimitive = W3D_PRIMITIVE_LINES; }

    if ((primitive == W3D_PRIMITIVE_TRISTRIP) || (primitive == W3D_PRIMITIVE_TRIFAN))
    if (3 < Pnb)
    if (Pnb <= Wazp3D->MaxPolyHack) {
        if (primitive == W3D_PRIMITIVE_TRIFAN)
            primitive = W3D_PRIMITIVE_POLYGON;
        w3d_set_tex_states(w3d_ctx->CurrentTex[0], primitive);
        for (n = 0; n < Pnb; n++)
            w3d_get_point2(n, indices, type);
        w3d_draw_primitive();
        return W3D_SUCCESS;
    }

    if (MAXPRIM < (w3d_ctx->Pnb + NewPnb)) {
        w3d_draw_primitive();
        if (MAXPRIM < (w3d_ctx->Pnb + NewPnb))
            printf("[w3d] LIMIT MAXPRIM en draw_elements: primitive=%lu type=%lu count=%lu NewPnb=%lu excedido\n",
                   (unsigned long)primitive, (unsigned long)type,
                   (unsigned long)count, (unsigned long)NewPnb);
    }

    w3d_set_tex_states(w3d_ctx->CurrentTex[0], newprimitive);

    if (primitive == W3D_PRIMITIVE_TRIFAN)
        for (n = 2; n < Pnb; n++) {
            w3d_get_point2(0, indices, type);
            w3d_get_point2(n - 1, indices, type);
            w3d_get_point2(n, indices, type);
        }
    if (primitive == W3D_PRIMITIVE_TRISTRIP)
        for (n = 2; n < Pnb; n++) {
            if (n & 1) {
                w3d_get_point2(n - 1, indices, type);
                w3d_get_point2(n - 2, indices, type);
                w3d_get_point2(n - 0, indices, type);
            } else {
                w3d_get_point2(n - 2, indices, type);
                w3d_get_point2(n - 1, indices, type);
                w3d_get_point2(n - 0, indices, type);
            }
        }
    if (primitive == W3D_PRIMITIVE_LINESTRIP)
        for (n = 0; n < (Pnb - 1); n++) {
            w3d_get_point2(n, indices, type);
            w3d_get_point2(n + 1, indices, type);
        }
    if (primitive == W3D_PRIMITIVE_LINELOOP) {
        for (n = 0; n < (Pnb - 1); n++) {
            w3d_get_point2(n, indices, type);
            w3d_get_point2(n + 1, indices, type);
        }
        w3d_get_point2(Pnb - 1, indices, type);
        w3d_get_point2(0, indices, type);
    }
    if (primitive == newprimitive)
        for (n = 0; n < Pnb; n++)
            w3d_get_point2(n, indices, type);

    if (!(w3d_ctx->w3d_state & W3D_INDIRECT))
    {
//        printf("[w3d] draw_elements: calling w3d_draw_primitive\n");
        w3d_draw_primitive();
    }
    return W3D_SUCCESS;
}

/* W3D_DrawTriangleV: draws a triangle with vertex pointers.
 * DRAWBATCH contract: the shim copies the 3 vertices as a flat W3D_Vertex
 * array to scratch, sending v via offset[1] and tex as cpu_ptr via format[1].
 * A shared W3D_TriangleV struct with pointers is no longer used (broken
 * 32/64-bit layout). */
static ULONG w3d_draw_triangle_v(W3D_Vertex *v, W3D_Texture *tex)
{
    if (MAXPRIM < (w3d_ctx->Pnb + 3))
        w3d_draw_primitive();

    w3d_set_tex_states(tex, W3D_PRIMITIVE_TRIANGLES);

    w3d_get_vertex(&v[0]);
    w3d_get_vertex(&v[1]);
    w3d_get_vertex(&v[2]);

    if (!(w3d_ctx->w3d_state & W3D_INDIRECT))
        w3d_draw_primitive();
    return W3D_SUCCESS;
}

/* W3D_DrawTriFanV: draws a triangle fan with pointers.
 * DRAWBATCH contract: v = flat W3D_Vertex array in scratch (offset[1]),
 * count = format[0], tex = cpu_ptr (format[1]). */
static ULONG w3d_draw_tri_fan_v(W3D_Vertex *v, int Pnb, W3D_Texture *tex)
{
    LONG n;

    if (3 < Pnb)
    if (Pnb <= Wazp3D->MaxPolyHack) {
        w3d_set_tex_states(tex, W3D_PRIMITIVE_POLYGON);
        for (n = 0; n < Pnb; n++)
            w3d_get_vertex(&v[n]);
        w3d_draw_primitive();
        return W3D_SUCCESS;
    }

    if (MAXPRIM < (w3d_ctx->Pnb + (Pnb - 2) * 3))
        w3d_draw_primitive();

    w3d_set_tex_states(tex, W3D_PRIMITIVE_TRIANGLES);

    for (n = 2; n < Pnb; n++) {
        w3d_get_vertex(&v[0]);
        w3d_get_vertex(&v[n - 1]);
        w3d_get_vertex(&v[n]);
    }

    if (!(w3d_ctx->w3d_state & W3D_INDIRECT))
        w3d_draw_primitive();
    return W3D_SUCCESS;
}

/* W3D_DrawTriStripV: draws a triangle strip with pointers.
 * DRAWBATCH contract: v = flat array, count = format[0], tex = cpu_ptr. */
static ULONG w3d_draw_tri_strip_v(W3D_Vertex *v, int Pnb, W3D_Texture *tex)
{
    LONG n;

    if (3 < Pnb)
    if (Pnb <= Wazp3D->MaxPolyHack) {
        w3d_set_tex_states(tex, W3D_PRIMITIVE_TRISTRIP);
        for (n = 0; n < Pnb; n++)
            w3d_get_vertex(&v[n]);
        w3d_draw_primitive();
        return W3D_SUCCESS;
    }

    if (MAXPRIM < (w3d_ctx->Pnb + (Pnb - 2) * 3))
        w3d_draw_primitive();

    w3d_set_tex_states(tex, W3D_PRIMITIVE_TRIANGLES);

    for (n = 2; n < Pnb; n++)
        if (n & 1) {
            w3d_get_vertex(&v[n - 1]);
            w3d_get_vertex(&v[n - 2]);
            w3d_get_vertex(&v[n - 0]);
        } else {
            w3d_get_vertex(&v[n - 2]);
            w3d_get_vertex(&v[n - 1]);
            w3d_get_vertex(&v[n - 0]);
        }

    if (!(w3d_ctx->w3d_state & W3D_INDIRECT))
        w3d_draw_primitive();
    return W3D_SUCCESS;
}

/* W3D_InterleavedArray: configura los punteros desde un array interleaved. */
static ULONG w3d_interleaved_array(void *pointer, int stride, ULONG vertexFormat, ULONG flags)
{
    UBYTE *pt = (UBYTE *)pointer;
    ULONG size, TexFlags, error, n;

    if (w3d_ctx->ILpointer == pointer)
    if (w3d_ctx->ILstride == stride)
    if (w3d_ctx->ILvertexFormat == vertexFormat)
    if (w3d_ctx->ILflags == flags)
        return W3D_SUCCESS;

    w3d_ctx->ILpointer = pointer;
    w3d_ctx->ILstride = stride;
    w3d_ctx->ILvertexFormat = vertexFormat;
    w3d_ctx->ILflags = flags;

    size = 3 * sizeof(float);
    error = w3d_vertex_pointer(pt, stride, W3D_VERTEX_F_F_F, 0);
    if (error != W3D_SUCCESS) return error;
    pt = pt + size;

    if ((vertexFormat & W3D_VFORMAT_FOG) != 0) {
        size = 1 * sizeof(float);
        error = w3d_fog_coord_pointer(pt, stride, W3D_FOGCOORD_FLOAT, 0);
        if (error != W3D_SUCCESS) return error;
        pt = pt + size;
    }
    if ((vertexFormat & W3D_VFORMAT_COLOR) != 0) {
        size = 4 * sizeof(float);
        error = w3d_color_pointer(pt, stride, W3D_COLOR_FLOAT, W3D_CMODE_RGBA, 0);
        if (error != W3D_SUCCESS) return error;
        pt = pt + size;
    }
    if ((vertexFormat & W3D_VFORMAT_PACK_COLOR) != 0) {
        size = 4 * sizeof(UBYTE);
        error = w3d_color_pointer(pt, stride, W3D_COLOR_UBYTE, W3D_CMODE_BGRA, 0);
        if (error != W3D_SUCCESS) return error;
        pt = pt + size;
    }
    if ((vertexFormat & W3D_VFORMAT_SCOLOR) != 0) {
        size = 4 * sizeof(float);
        error = w3d_secondary_color_pointer(pt, stride, W3D_COLOR_FLOAT, W3D_CMODE_RGBA, 0);
        if (error != W3D_SUCCESS) return error;
        pt = pt + size;
    }
    if ((vertexFormat & W3D_VFORMAT_PACK_SCOLOR) != 0) {
        size = 4 * sizeof(UBYTE);
        error = w3d_secondary_color_pointer(pt, stride, W3D_COLOR_UBYTE, W3D_CMODE_BGRA, 0);
        if (error != W3D_SUCCESS) return error;
        pt = pt + size;
    }

    if ((flags & W3D_TEXCOORD_NORMALIZED) != 0)
        TexFlags = W3D_TEXCOORD_NORMALIZED;
    else
        TexFlags = 0;

    for (n = 0; n < 16; n++)
        if ((vertexFormat & (W3D_VFORMAT_TCOORD_0 << n)) != 0) {
            size = 3 * sizeof(float);
            error = w3d_texcoord_pointer(pt, stride, n, sizeof(float), 2 * sizeof(float), TexFlags);
            if (error != W3D_SUCCESS) return error;
            pt = pt + size;
        }

    return W3D_SUCCESS;
}

/* W3D_ClearBuffers: limpia color/depth/stencil buffers. */
static ULONG w3d_clear_buffers(W3D_Color *color, W3D_Double *depth, ULONG *stencil)
{
    union rgba3D ClearColor;

    if (color != NULL) {
        w3d_color_to_rgba(&ClearColor.B.RGBA[0], color->a, color->r, color->g, color->b);
        w3d_clear_draw_region(ClearColor.L.RGBA32);
    }
    if (depth != NULL)
    if (*depth == 0.0)
        *depth = 0.999;
    if (depth != NULL)
        w3d_clear_z_buffer(depth);
    if (stencil != NULL)
        w3d_clear_stencil_buffer(stencil);
    return W3D_SUCCESS;
}

/* W3D_SetParameter: configures a state parameter. */
static ULONG w3d_set_parameter(ULONG target, APTR pattern)
{
    W3D_Color *fogcolor = (W3D_Color *)pattern;
    ULONG *ul = (ULONG *)pattern;
    float *f = (float *)pattern;

    if (target == W3D_STIPPLE_LINE)        w3d_ctx->StippleLine = *ul;
    if (target == W3D_STIPPLE_LINE_FACTOR) w3d_ctx->StippleLineFactor = *ul;
    if (target == W3D_STIPPLE_POLYGON)     w3d_ctx->StipplePolygon = *ul;
    if (target == W3D_POINT_SIZE)          w3d_ctx->state.PointSize = *f;
    if (target == W3D_LINE_WIDTH)          w3d_ctx->state.LineSize = *f;
    if (target == W3D_ZFOG_START)          w3d_ctx->state.FogZmin = *f;
    if (target == W3D_ZFOG_END)            w3d_ctx->state.FogZmax = *f;
    if (target == W3D_ZFOG_DENSITY)        w3d_ctx->state.FogDensity = *f;
    if (target == W3D_FOG_MODE)            w3d_ctx->state.FogMode = *ul;
    if (target == W3D_WFOG_START)          w3d_ctx->state.FogZmin = *f;
    if (target == W3D_WFOG_END)            w3d_ctx->state.FogZmax = *f;
    if (target == W3D_WFOG_DENSITY)        w3d_ctx->state.FogDensity = *f;
    if (target == W3D_FOG_COLOR)           w3d_color_to_rgba(w3d_ctx->state.FogRGBA.b, fogcolor->r, fogcolor->g, fogcolor->b, 1.0);

    w3d_ctx->state.Changed = TRUE;
    return W3D_SUCCESS;
}

/* ---------------------------------------------------------------------------
 * AmigaOS-dependent W3D_* functions (ported from Wazp3D56.c using the
 * w3d_services callbacks). Phase 3.
 * ------------------------------------------------------------------------- */

/* W3D_SetDrawRegion: configures the destination bitmap (Amiga BitMap) and the scissor.
 * Ported from W3D_SetDrawRegion() of Wazp3D56.c (without AmigaOS). */
static ULONG w3d_set_draw_region_w3d(void *bm, int yoffset, W3D_Scissor *scissor)
{
    w3d_ctx->CallSetDrawRegion = TRUE;

    /* draw the image if needed (W3D_FlushFrame is the best moment). */
//    printf("[W3D] SetDrawRegion_w3d: antes de flush_frame CallFlushFrame=%d\n",
//           (int)w3d_ctx->CallFlushFrame);
    if (!w3d_ctx->CallFlushFrame)
        w3d_flush_frame();
//    printf("[W3D] SetDrawRegion_w3d: tras flush_frame\n");

    /* do nothing if the program always calls with the same parameters.
     * The shim always writes the W3D_Bitmap in the SAME scratch (fixed pointer bm),
     * so comparing by pointer (drawregion==bm) always gives TRUE and the guard
     * returns early -> bmdata is never updated -> the render always goes to the
     * same buffer (Quake triple buffering broken). Compare the real dest. */
    if (w3d_ctx->w3dbitmap) {
        W3D_Bitmap *w3dbm = (W3D_Bitmap *)bm;
        /* bmdata was already stored translated to a host pointer (rtg_hal_amiga_ptr).
         * dest is the raw Amiga address; translate it to compare equally. */
        void *dest_host = w3dbm->dest ? rtg_hal_amiga_ptr((uint32_t)(uintptr_t)w3dbm->dest) : NULL;
//        printf("[W3D] cmpdest: bmdata=%p dest_host=%p dest_amiga=0x%08X\n",
//               (void*)w3d_ctx->bmdata, dest_host, (unsigned)(uintptr_t)w3dbm->dest);
        if (w3d_ctx->bmdata != dest_host)
            goto drawregion_changed;
    } else {
        if (w3d_ctx->drawregion != bm)
            goto drawregion_changed;
    }
//    printf("[W3D] scissor cmp: ctx={%d,%d,%d,%d} yoff=%d nuevo={%d,%d,%d,%d} yoff=%d scissor=%p\n",
//           (int)w3d_ctx->scissor.left, (int)w3d_ctx->scissor.top,
//           (int)w3d_ctx->scissor.width, (int)w3d_ctx->scissor.height, (int)w3d_ctx->yoffset,
//           scissor ? (int)scissor->left : -1, scissor ? (int)scissor->top : -1,
//           scissor ? (int)scissor->width : -1, scissor ? (int)scissor->height : -1,
//           yoffset, (void*)scissor);
    if (w3d_ctx->yoffset         == yoffset)
    if (w3d_ctx->scissor.left    == scissor->left)
    if (w3d_ctx->scissor.top     == scissor->top)
    if (w3d_ctx->scissor.width   == scissor->width)
    if (w3d_ctx->scissor.height  == scissor->height)
        return W3D_SUCCESS;        /* nothing to do ===> return */

drawregion_changed:
//    printf("[W3D] drawregion_changed -> w3d_set_draw_region bm=%p yoff=%d\n", bm, yoffset);
    w3d_set_draw_region(bm, yoffset);

    /* aplicar el scissor (si se pasa). */
    if (scissor != NULL)
        w3d_set_scissor(scissor);

    return W3D_SUCCESS;
}

/* W3D_SetDrawRegionWBM: configura un W3D_Bitmap como draw region.
 * Portado de W3D_SetDrawRegionWBM() de Wazp3D56.c. */
static ULONG w3d_set_draw_region_wbm(W3D_Bitmap *bm, W3D_Scissor *scissor)
{
    w3d_ctx->w3dbitmap = TRUE;
    return w3d_set_draw_region_w3d((void *)bm, w3d_ctx->yoffset, scissor);
}

/* W3D_SetDrawRegionTexture: usa una textura como draw region.
 * Portado de W3D_SetDrawRegionTexture() de Wazp3D56.c. */
static ULONG w3d_set_draw_region_texture(W3D_Texture *texture, W3D_Scissor *scissor)
{
    W3D_Bitmap w3dbm;
    ULONG bpp2;
    ULONG format = texture->texfmtsrc;

    /* crear un W3D_Bitmap basado en la textura. */
    bpp2 = w3d_bytes_per_pix2(format);                /* formato de textura convertido */
    w3d_ctx->w3dbitmap = TRUE;
    w3dbm.width  = texture->texwidth;
    w3dbm.height = texture->texheight;
    w3dbm.bprow  = texture->texwidth * bpp2;

    if (bpp2 == (32 / 8))
        w3dbm.format = W3D_FMT_R8G8B8A8;
    else
        w3dbm.format = W3D_FMT_R8G8B8;

    if (texture->texdata != NULL)
        w3dbm.dest = texture->texdata;
    else
        w3dbm.dest = texture->texsource;

    /* Backup de los punteros del draw region. */
    w3d_ctx->orig_drawregion     = w3d_ctx->drawregion;
    w3d_ctx->orig_zbuffer        = w3d_ctx->zbuffer;
    w3d_ctx->orig_stencilbuffer  = w3d_ctx->stencilbuffer;
    w3d_ctx->orig_width          = w3d_ctx->width;
    w3d_ctx->orig_height         = w3d_ctx->height;
    w3d_ctx->orig_yoffset        = w3d_ctx->yoffset;
    w3d_ctx->orig_bprow          = w3d_ctx->bprow;
    memcpy(&w3d_ctx->orig_scissor, &w3d_ctx->scissor, sizeof(W3D_Scissor));

    /* luego usar el W3D_Bitmap como DrawRegion. */
    return w3d_set_draw_region_w3d((void *)&w3dbm, 0, scissor);
}

/* W3D_SetBlendMode: configura los modos de blending src/dst.
 * Portado de W3D_SetBlendMode() de Wazp3D56.c (sin AmigaOS). */
static ULONG w3d_set_blend_mode(ULONG srcfunc, ULONG dstfunc)
{
#define GL_CONSTANT_COLOR           0x8001
#define GL_ONE_MINUS_CONSTANT_COLOR 0x8002
#define GL_CONSTANT_ALPHA           0x8003
#define GL_ONE_MINUS_CONSTANT_ALPHA 0x8004

    /* patch: MiniGL/OS4 send some opengl src & dst values not implemented. */
    if (srcfunc == GL_CONSTANT_COLOR)           srcfunc = W3D_CONSTANT_COLOR;
    if (srcfunc == GL_ONE_MINUS_CONSTANT_COLOR) srcfunc = W3D_ONE_MINUS_CONSTANT_COLOR;
    if (srcfunc == GL_CONSTANT_ALPHA)           srcfunc = W3D_CONSTANT_ALPHA;
    if (srcfunc == GL_ONE_MINUS_CONSTANT_ALPHA) srcfunc = W3D_ONE_MINUS_CONSTANT_ALPHA;

    if (dstfunc == GL_CONSTANT_COLOR)           dstfunc = W3D_CONSTANT_COLOR;
    if (dstfunc == GL_ONE_MINUS_CONSTANT_COLOR) dstfunc = W3D_ONE_MINUS_CONSTANT_COLOR;
    if (dstfunc == GL_CONSTANT_ALPHA)           dstfunc = W3D_CONSTANT_ALPHA;
    if (dstfunc == GL_ONE_MINUS_CONSTANT_ALPHA) dstfunc = W3D_ONE_MINUS_CONSTANT_ALPHA;

    if (15 < srcfunc) return W3D_ILLEGALINPUT;
    if (15 < dstfunc) return W3D_ILLEGALINPUT;

    /* dest only */
    if (srcfunc == W3D_SRC_COLOR) return W3D_ILLEGALINPUT;
    if (srcfunc == W3D_ONE_MINUS_SRC_COLOR) return W3D_ILLEGALINPUT;

    /* source only */
    if (dstfunc == W3D_DST_COLOR) return W3D_ILLEGALINPUT;
    if (dstfunc == W3D_ONE_MINUS_DST_COLOR) return W3D_ILLEGALINPUT;
    if (dstfunc == W3D_SRC_ALPHA_SATURATE) return W3D_ILLEGALINPUT;

    /* patch: BlitzQuake/MiniGL use SetBlendMode but forget to enable blending. */
    if (!w3d_ctx->CallSetBlending)
        w3d_set_state(W3D_BLENDING, TRUE);

    /* backdoor: for "TheVague" DiskMag. */
    if (srcfunc == W3D_ZERO)
        if (dstfunc == W3D_ZERO) {
            Wazp3D->UseClearImage.ON = FALSE;   /* always draw in the buffer without clearing */
            Wazp3D->TexMode.ON = 1;             /* always do true coloring */
            Wazp3D->PerspMode.ON = 0;           /* 2D drawings do not need perspective */
        }

    if ((w3d_ctx->SrcFunc != srcfunc) || (w3d_ctx->DstFunc != dstfunc))
        w3d_ctx->state.Changed = TRUE;

    w3d_ctx->SrcFunc = srcfunc;
    w3d_ctx->DstFunc = dstfunc;

    return W3D_SUCCESS;
}

/* W3D_SetCurrentPen: configures the current pen (color) of the context.
 * Ported from W3D_SetCurrentPen() of Wazp3D56.c (without AmigaOS). */
static ULONG w3d_set_current_pen(ULONG pen)
{
    ULONG RGBA[1];

    /* horrible hack to recover the pen as RGB (TODO: better method).
     * In portable there is no rastport: a pixel is filled with the pen via the
     * fill_rect service and the resulting color is read. */
    w3d_services.fill_rect(w3d_ctx->drawregion, 0, 0, 1, 1, pen);
    RGBA[0] = pen;

    if (NOTSAMERGBA(w3d_ctx->state.CurrentRGBA.L, RGBA))
        w3d_ctx->state.Changed = TRUE;
    COPYRGBA(w3d_ctx->state.CurrentRGBA.L, RGBA);
    return W3D_SUCCESS;
}

/* W3D_RequestMode: asks the user for a ModeID (ASL). In portable it delegates
 * to the best_mode_id callback (the consumer decides whether to show a selector
 * or not). Ported from W3D_RequestMode() of Wazp3D56.c (without AmigaOS). */
static ULONG w3d_request_mode(struct TagItem *taglist)
{
    ULONG tag, data;
    ULONG ModeID = INVALID_ID;
    ULONG large = 320, high = 240, bits = 32;

    while (taglist->ti_Tag != TAG_DONE) {
        if (taglist->ti_Tag == TAG_MORE) {
            taglist = (struct TagItem *)taglist->ti_Data;
            continue;
        }
        tag  = taglist->ti_Tag;
        data = taglist->ti_Data;
        taglist++;
        (void)data;   /* the SIZEFILTER/MODEMASK tags are no-op in portable */
        if (tag == W3D_SMR_SIZEFILTER) { /* enable size filter */ }
        if (tag == W3D_SMR_MODEMASK)    { /* AND-mask for modes */ }
    }

    /* In portable there is no ASL: it delegates to the best_mode_id callback. */
    ModeID = w3d_services.best_mode_id(large, high, bits);

    return ModeID;
}

/* W3D_BestModeID: returns the ModeID closest to width/height/depth.
 * Ported from W3D_BestModeID() of Wazp3D56.c (without AmigaOS). */
static ULONG w3d_best_mode_id(struct TagItem *taglist)
{
    ULONG tag, data;
    ULONG ModeID;
    ULONG large = 320, high = 240, bits = 32;

    while (taglist->ti_Tag != TAG_DONE) {
        if (taglist->ti_Tag == TAG_MORE) {
            taglist = (struct TagItem *)taglist->ti_Data;
            continue;
        }
        tag  = taglist->ti_Tag;
        data = taglist->ti_Data;
        taglist++;
        if (tag == W3D_BMI_WIDTH)  large = data;
        if (tag == W3D_BMI_HEIGHT) high  = data;
        if (tag == W3D_BMI_DEPTH)  bits  = data;
    }

    if (Wazp3D->OnlyTrueColor.ON)
        bits = 24;

    ModeID = w3d_services.best_mode_id(large, high, bits);

    if (ModeID == (ULONG)INVALID_ID)
        return INVALID_ID;
    else
        return ModeID;
}

/* W3D_GetDriverTexFmtInfo: consulta el soporte de un formato de textura.
 * Portado de W3D_GetDriverTexFmtInfo() de Wazp3D56.c (sin AmigaOS). */
static ULONG w3d_get_driver_texfmt_info(W3D_Driver *driver, ULONG texfmt, ULONG destfmt)
{
    ULONG support   = W3D_TEXFMT_UNSUPPORTED;
    ULONG supported = W3D_TEXFMT_SUPPORTED + W3D_TEXFMT_FAST + W3D_TEXFMT_ARGBFAST;

    if (driver != NULL)                /* patch: StormMesa puede enviar driver=NULL */
        if (driver != &w3d_driver) return support;

    if (destfmt == 0)                  /* patch: StormMesa puede enviar destfmt=0 (todos) */
        support = supported;

    if (texfmt == W3D_R8G8B8)
        support = supported;

    if (texfmt == W3D_R8G8B8A8)
        support = supported;

    if (Wazp3D->TexFmtLie.ON)
        support = supported;

    if (destfmt != 0)                  /* patch: StormMesa puede enviar destfmt=0 (todos) */
        if ((destfmt & w3d_driver.formats) == 0)
            support = W3D_TEXFMT_UNSUPPORTED;

    return support;
}

/* ---------------------------------------------------------------------------
 * Handler del dispatcher: despacha un opcode W3D_* (REG_ZZ_W3D_OP).
 *
 * Fase 1: esqueleto. Cada opcode es un stub vacío (TODO). La lógica real de las
 * funciones W3D_* se portará en la Fase 2.
 * ------------------------------------------------------------------------- */

/* Contrato BE unificado (structs por puntero): el driver Amiga (68k, big-endian)
 * y el shim host (que emula al Amiga) escriben los structs pasados POR PUNTERO
 * en big-endian; aquí el ARM los convierte a little-endian NATIVO in-place en
 * su copia RTG, igual que ya hace con los arrays de vértices/texcoords/índices
 * y el W3D_Double. Nunca es el driver quien hace el swap, sino el ARM. */
static void w3d_swap_color_inplace(W3D_Color *c)
{
    uint32_t *p;
    if (c == NULL) return;
    p = (uint32_t *)c;
    p[0] = swap32(p[0]);   /* r */
    p[1] = swap32(p[1]);   /* g */
    p[2] = swap32(p[2]);   /* b */
    p[3] = swap32(p[3]);   /* a */
}

static void w3d_swap_scissor_inplace(W3D_Scissor *s)
{
    uint32_t *p;
    if (s == NULL) return;
    p = (uint32_t *)s;
    p[0] = swap32(p[0]);   /* left */
    p[1] = swap32(p[1]);   /* top */
    p[2] = swap32(p[2]);   /* width */
    p[3] = swap32(p[3]);   /* height */
}

/* Swaps cada par (ti_Tag, ti_Data) de un array de TagItem hasta TAG_DONE,
 * y sigue los enlaces TAG_MORE (que también llegan big-endian). In-place. */
static void w3d_swap_tags_inplace(struct TagItem *taglist)
{
    while (taglist != NULL) {
        ULONG tag  = swap32(taglist->ti_Tag);
        ULONG data = swap32(taglist->ti_Data);
        taglist->ti_Tag  = tag;
        taglist->ti_Data = data;
        if (tag == TAG_DONE) return;
        if (tag == TAG_MORE) {
            taglist = (struct TagItem *)(uintptr_t)data;
            continue;
        }
        taglist++ ;
    }
}

/* Contrato BE: el 68k escribe W3D_Vertex big-endian; el ARM lo convierte LE
 * in-place. Layout (idéntico en 68k y ARM): x,y float; z double; w,u,v,tex3d
 * float; color (W3D_Color: r,g,b,a float); spec (W3D_ColorRGB: r,g,b float);
 * l float.
 * IMPORTANTE: los floats se swapean por BYTES EN MEMORIA (no por valor
 * numérico). swap32() sobre un float lo convierte a entero y corrompe el
 * resultado (float->int->bswap->int->float). Usar puntero uint32_t a los bytes. */
static void w3d_swap_vertex_inplace(W3D_Vertex *v)
{
    uint64_t d;
    uint32_t *f;
    if (v == NULL) return;
    f = (uint32_t *)&v->x;  *f = swap32(*f);
    f = (uint32_t *)&v->y;  *f = swap32(*f);
    memcpy(&d, &v->z, sizeof(d));
    d = ((uint64_t)swap32((uint32_t)(d >> 32))) | ((uint64_t)swap32((uint32_t)d) << 32);
    memcpy(&v->z, &d, sizeof(d));
    f = (uint32_t *)&v->w;  *f = swap32(*f);
#if 0
   {
      static unsigned long _svn = 0;
      if (_svn < 8) {
         uint32_t u_raw = *(uint32_t *)&v->u;
         uint32_t v_raw = *(uint32_t *)&v->v;
         printf("[SWAP] u_raw=0x%08lx v_raw=0x%08lx -> u=%f v=%f\n",
                (unsigned long)u_raw, (unsigned long)v_raw,
                v->u, v->v);
         _svn++;
      }
   }
#endif
    f = (uint32_t *)&v->u;  *f = swap32(*f);
    f = (uint32_t *)&v->v;  *f = swap32(*f);
    f = (uint32_t *)&v->tex3d; *f = swap32(*f);
    w3d_swap_color_inplace(&v->color);
    /* spec (W3D_ColorRGB: r,g,b) */
    {
        uint32_t *s = (uint32_t *)&v->spec;
        s[0] = swap32(s[0]);
        s[1] = swap32(s[1]);
        s[2] = swap32(s[2]);
    }
    f = (uint32_t *)&v->l; *f = swap32(*f);
}

/* W3D_Triangle: v1,v2,v3 (W3D_Vertex), tex (puntero), st_pattern (puntero). */
static void w3d_swap_triangle_inplace(W3D_Triangle *tri)
{
    if (tri == NULL) return;
    w3d_swap_vertex_inplace(&tri->v1);
    w3d_swap_vertex_inplace(&tri->v2);
    w3d_swap_vertex_inplace(&tri->v3);
    tri->tex = (W3D_Texture *)(uintptr_t)swap32((uint32_t)(uintptr_t)tri->tex);
    tri->st_pattern = (unsigned char *)(uintptr_t)swap32((uint32_t)(uintptr_t)tri->st_pattern);
}

/* W3D_Line: v1,v2 (W3D_Vertex), tex, linewidth float, st_enable bool,
 * st_pattern u16, st_factor int. */
static void w3d_swap_line_inplace(W3D_Line *line)
{
    if (line == NULL) return;
    w3d_swap_vertex_inplace(&line->v1);
    w3d_swap_vertex_inplace(&line->v2);
    line->tex = (W3D_Texture *)(uintptr_t)swap32((uint32_t)(uintptr_t)line->tex);
    line->linewidth = swap32(line->linewidth);
    line->st_enable = (W3D_Bool)swap32((uint32_t)line->st_enable);
    line->st_pattern = (unsigned short)swap16(line->st_pattern);
    line->st_factor = (int)swap32((uint32_t)line->st_factor);
}

/* W3D_Point: v1 (W3D_Vertex), tex, pointsize float. */
static void w3d_swap_point_inplace(W3D_Point *point)
{
    if (point == NULL) return;
    w3d_swap_vertex_inplace(&point->v1);
    point->tex = (W3D_Texture *)(uintptr_t)swap32((uint32_t)(uintptr_t)point->tex);
    point->pointsize = swap32(point->pointsize);
}

/* W3D_Triangles: vertexcount int, v (array de W3D_Vertex), tex, st_pattern.
 * The v array lives in RTG RAM (the shim copies it there); the vertexcount
 * vertices of the array are swapped BE->LE, plus the container struct. */
static void w3d_swap_triangles_inplace(W3D_Triangles *tris)
{
    LONG n;
    if (tris == NULL) return;
    tris->vertexcount = (int)swap32((uint32_t)tris->vertexcount);
    /* The v array and the texture live in RTG RAM (the shim copies them there);
     * translate the Amiga address to a host pointer (identity on ARM32). */
    if(tris->v!=0)
        tris->v = (W3D_Vertex *)rtg_hal_amiga_ptr(swap32((uint32_t)(uintptr_t)tris->v));
    if(tris->tex!=0)
        tris->tex = (W3D_Texture *)rtg_hal_amiga_ptr(swap32((uint32_t)(uintptr_t)tris->tex));
    tris->st_pattern = (unsigned char *)(uintptr_t)swap32((uint32_t)(uintptr_t)tris->st_pattern);
#if 0
    {
        static unsigned long _tcn = 0;
        if (_tcn < 8 && tris->vertexcount > 0) {
            W3D_Vertex *vv = tris->v;
            printf("[TRIS] vertexcount=%d v=%p u0=0x%08lx v0=0x%08lx (sizeof(W3D_Vertex)=%u)\n",
                   tris->vertexcount, (void*)vv,
                   (unsigned long)*(uint32_t *)&vv[0].u,
                   (unsigned long)*(uint32_t *)&vv[0].v,
                   (unsigned)sizeof(W3D_Vertex));
            _tcn++;
        }
    }
#endif
    for (n = 0; n < tris->vertexcount; n++)
        w3d_swap_vertex_inplace(&tris->v[n]);
}

/* W3D_TriangleV: v1,v2,v3 (pointers to W3D_Vertex), tex, st_pattern.
 * BE contract: the 68k writes the pointers big-endian and the pointed W3D_Vertex
 * big-endian. The 3 vertices and the pointers are swapped in-place (same
 * convention as w3d_swap_triangle_inplace: the ARM mutates its RTG copy). */
static void w3d_swap_triangle_v_inplace(W3D_TriangleV *t)
{
    if (t == NULL) return;
    t->v1 = (W3D_Vertex *)(uintptr_t)swap32((uint32_t)(uintptr_t)t->v1);
    t->v2 = (W3D_Vertex *)(uintptr_t)swap32((uint32_t)(uintptr_t)t->v2);
    t->v3 = (W3D_Vertex *)(uintptr_t)swap32((uint32_t)(uintptr_t)t->v3);
    t->tex = (W3D_Texture *)(uintptr_t)swap32((uint32_t)(uintptr_t)t->tex);
    t->st_pattern = (unsigned char *)(uintptr_t)swap32((uint32_t)(uintptr_t)t->st_pattern);
    if (t->v1) w3d_swap_vertex_inplace(t->v1);
    if (t->v2) w3d_swap_vertex_inplace(t->v2);
    if (t->v3) w3d_swap_vertex_inplace(t->v3);
}

/* W3D_TrianglesV: vertexcount int, v (array of pointers to W3D_Vertex),
 * tex, st_pattern. The vertexcount, the pointer to the pointer array, each
 * array pointer and the pointed W3D_Vertex are swapped. In-place. */
static void w3d_swap_triangles_v_inplace(W3D_TrianglesV *tris)
{
    LONG n;
    if (tris == NULL) return;
    tris->vertexcount = (int)swap32((uint32_t)tris->vertexcount);
    tris->v = (W3D_Vertex **)(uintptr_t)swap32((uint32_t)(uintptr_t)tris->v);
    tris->tex = (W3D_Texture *)(uintptr_t)swap32((uint32_t)(uintptr_t)tris->tex);
    tris->st_pattern = (unsigned char *)(uintptr_t)swap32((uint32_t)(uintptr_t)tris->st_pattern);
    for (n = 0; n < tris->vertexcount; n++) {
        W3D_Vertex *vp = (W3D_Vertex *)(uintptr_t)swap32((uint32_t)(uintptr_t)tris->v[n]);
        tris->v[n] = vp;
        if (vp) w3d_swap_vertex_inplace(vp);
    }
}

/* W3D_Lines: vertexcount int, v (array de W3D_Vertex), tex, linewidth float,
 * st_enable bool, st_pattern u16, st_factor int. */
static void w3d_swap_lines_inplace(W3D_Lines *lines)
{
    LONG n;
    if (lines == NULL) return;
    lines->vertexcount = (int)swap32((uint32_t)lines->vertexcount);
    /* The v array and the texture live in RTG RAM (the shim copies them there);
     * translate the Amiga address to a host pointer (identity on ARM32). */
    if(lines->v!=0)
        lines->v = (W3D_Vertex *)rtg_hal_amiga_ptr(swap32((uint32_t)(uintptr_t)lines->v));
    if(lines->tex!=0)
        lines->tex = (W3D_Texture *)rtg_hal_amiga_ptr(swap32((uint32_t)(uintptr_t)lines->tex));
    lines->linewidth = swap32(lines->linewidth);
    lines->st_enable = (W3D_Bool)swap32((uint32_t)lines->st_enable);
    lines->st_pattern = (unsigned short)swap16(lines->st_pattern);
    lines->st_factor = (int)swap32((uint32_t)lines->st_factor);
    for (n = 0; n < lines->vertexcount; n++)
        w3d_swap_vertex_inplace(&lines->v[n]);
}

/* BE contract: the 68k writes the W3D_Bitmap big-endian (bprow/width/height/
 * format are int32/ULONG; dest is a pointer). The ARM converts to LE. */
static void w3d_swap_w3dbitmap_inplace(W3D_Bitmap *bm)
{
    uint32_t *p;
    if (bm == NULL) return;
    p = (uint32_t *)bm;
    p[0] = swap32(p[0]);   /* bprow */
    p[1] = swap32(p[1]);   /* width */
    p[2] = swap32(p[2]);   /* height */
    p[3] = swap32(p[3]);   /* format */
    p[4] = swap32(p[4]);   /* dest (puntero) */
}

static void w3d_swap_indices_inplace(void *indices, ULONG type, ULONG count)
{
    if (indices == NULL || count == 0) return;
    if (type == W3D_INDEX_UBYTE) {
        /* UBYTE does not need swap */
    } else if (type == W3D_INDEX_UWORD) {
        uint8_t *p = (uint8_t *)indices;
        for (ULONG i = 0; i < count; i++) {
            uint8_t low = p[i*2];
            uint8_t high = p[i*2 + 1];
            p[i*2] = high;
            p[i*2 + 1] = low;
        }
    } else if (type == W3D_INDEX_ULONG) {
        uint8_t *p = (uint8_t *)indices;
        for (ULONG i = 0; i < count; i++) {
            uint8_t *cur = &p[i*4];
            uint8_t tmp = cur[0];
            cur[0] = cur[3];
            cur[3] = tmp;
            tmp = cur[1];
            cur[1] = cur[2];
            cur[2] = tmp;
        }
    }
}

/*
 * The doorbell: the 68k asks for everything up to a head that it put in the register itself.
 *
 * It used to be read out of the ring header, and the header is written by both processors - head
 * by the 68k, tail and this answer by the ARM - so the same line moved between two caches. On the
 * board the count showed up as 7 in one read and 4 in the next, and three commands stayed queued
 * for ever. A number that decides how much work to do now travels in the register, the way every
 * other opcode carries its arguments. tail stays ours alone.
 */
/* The ring is drained here, and only here. */
static uint16_t w3d_ring_head16;
static uint8_t w3d_ring_pending;

static void w3d_ring_drain(void);

/* The doorbell does not run the batch, it only records that there is one.
 *
 * It used to run it, and the write returns before the batch is done, so the 68k went on to its
 * next opcode while this side was still inside the previous batch: on the board that read as a
 * channel that stopped dead after one opcode in three runs out of four, and drew the frame in the
 * fourth. Nothing here can wait for the batch - that is the round trip the ring exists to avoid -
 * so the execution moves to whoever needs the ordering: the next synchronous opcode drains the
 * ring before doing its own work. A burst of queued calls then costs one register write in total
 * and never blocks the channel. */
void w3d_ring_doorbell(uint16_t head16)
{
    w3d_ring_head16 = head16;
    w3d_ring_pending = 1u;
}

static uint32_t w3d_in_drain;

/* Is what sits at RTG_OFF_W3D_QUEUE actually a ring?
 *
 * Every field of that header is guest data: it is written by the 68k library. An old library that
 * never initialised it (the ring is compiled into the firmware, not into the driver the user
 * happens to have on the disk) or a window that does not line up with this side leave whatever was
 * in that heap there, and the header then reads like numbers. Used as a ring, a bogus slot count
 * becomes the mask for the command index: the board took a data abort reading 0x0000D58B, and the
 * log before it shows why - slots 0x1100441, tail 0x2D055, and 0x2D055 & 0x1100440 = 64, which is
 * 0x1C100820 + 64*116 = the address the "raw" line printed. Nothing in the header is trusted until
 * magic and slot count agree, and the check is deliberately not latched: the guest may format the
 * ring late, and it is two loads.
 *
 * What the caller does when this is false is the point: the synchronous opcode path is still there
 * and is exactly what the card did before the ring existed, so a mismatch costs speed, not a crash. */
static int w3d_ring_usable(const w3dq_t *ring)
{
    uint32_t slots;

    if (ring == NULL)
        return 0;
    if (w3dq_magic(ring) != W3DQ_MAGIC)
        return 0;
    if (w3dq_cmd_bytes(ring) != (uint32_t)sizeof(w3dq_cmd_t))
        return 0;

    slots = w3dq_slots(ring);
    if (slots < 2u || slots > W3DQ_SLOTS || (slots & (slots - 1u)) != 0u)
        return 0;

    return 1;
}

static void w3d_ring_drain_locked(void)
{
    w3dq_t *ring = (w3dq_t *)rtg_hal_mem_ptr(RTG_OFF_W3D_QUEUE);
    uint32_t tail;

    /* Drain on every opcode, not only when a doorbell is pending. The board showed why: a command
     * was appended with head 8, the next opcode drained and found nothing to run (the head had not
     * landed yet), and the command stayed in the ring for ever because no further doorbell came.
     * With the ring's section uncached this costs one load per call and it removes that whole
     * class of strand. */
    w3d_ring_pending = 0u;

    /* Before anything touches the header - the map, the invalidate, the answer write and every
     * index into cmd[] below - decide whether this is a ring at all. If it is not, leave quietly:
     * the synchronous opcodes keep working, which is the behaviour the card had before the ring,
     * and one line says why it is not being used. */
    if (!w3d_ring_usable(ring))
    {
        static uint8_t warned;

        if (!warned)
        {
            warned = 1u;
            printf("[W3DQ] not a ring at %p (magic %08X slots %u cmd_bytes %u): queue path off, "
                   "the synchronous opcodes still run\n",
                   (void *)ring, (unsigned)w3dq_magic(ring), (unsigned)w3dq_slots(ring),
                   (unsigned)w3dq_cmd_bytes(ring));
        }
        return;
    }

    if (!w3dq_arm_ready)
    {
        /* The ring is memory the guest writes, so it must not be cached on this side at all. The
         * section also holds struct W3DData, which the guest writes for every call: both are
         * shared the same way and both belong to the same 1 MB section. Caching them and relying
         * on maintenance was the assumption behind every intermittent failure of this transport -
         * the same binary drew a frame on one boot and nothing on the next, because whether a
         * stale line was in the cache depended on what had been read before.
         *
         * A section marked normal non-cacheable has no line to go stale: both processors read and
         * write DDR, which is the only contract two processors can actually keep. */
        rix_plat_map_uncached((uintptr_t)ring);

        w3dq_consumer_init(&w3dq_arm, ring,
                           (uint32_t)(uintptr_t)ring + (uint32_t)offsetof(w3dq_t, cmd),
                           w3dq_arm_invalidate, NULL);
        w3dq_arm_ready = 1;
    }

    w3dq_arm_invalidate(NULL, (uint32_t)(uintptr_t)ring, (uint32_t)offsetof(w3dq_t, cmd));
    w3dq_arm_answer(ring);

    /* One line the first time this side answers, because the library only queues when it sees that
     * answer: the probe zeroes arm_abi, sends one synchronous flush and polls for the magic. If this
     * line appears and the guest still never queues, the answer is not reaching the 68k (its range
     * invalidate) and not this side. If it does not appear, the drain never got here. */
    {
        static uint8_t announced;

        if (!announced)
        {
            announced = 1u;
            printf("[W3DQ] ring at %p answered: magic %08X slots %u head %u tail %u\n",
                   (void *)ring, (unsigned)w3dq_magic(ring), (unsigned)w3dq_slots(ring),
                   (unsigned)w3dq_head(ring), (unsigned)w3dq_tail(ring));
        }
    }

    /* 16 bits rebuilt against our own tail: the difference is what the 68k appended since. */
    tail = w3dq_tail(ring);
    {
        /* The head comes out of memory, and the doorbell only says "look". That register cannot
         * carry it: a value that does not fit in its low half never arrives, which is why the
         * other side saw no doorbell at all while plain opcodes went through. Reading it here was
         * the original design and it failed only because the line was cached; the section is
         * non-cacheable now, so what this reads is what the producer wrote.
         *
         * Clamped to one ring's worth anyway: this is memory the guest writes, and a number read
         * from it is not trusted to be inside the ring. */
        /* The declared head wins when it is ahead, and neither number is trusted: this side's copy
         * in memory lags - the board showed it two commands behind - so running on it alone ran the
         * first of three pointers and left the draw reading stale arrays. Both are clamped to one
         * ring's worth inside w3dq_head_pick, which the host tests against exactly that case. */
        const uint32_t head = w3dq_head_pick(w3d_ring_head16, w3dq_head(ring), tail,
                                            w3dq_slots(ring));
        static uint32_t runs, cmds;

        {
            /* The queue as it stands at the moment of the bell: the head the 68k declared, the one
             * this side can see in memory, the tail, the ring's own idea of its size, and then every
             * command waiting, with its arguments. Four bells' worth is enough to see a boot: if the
             * arguments are wrong here the write is wrong, and if this is right and the draw still
             * reads nothing, the fault is downstream of the transport. */
            static uint32_t shown;
            /* Only when there is something to run: the first four bells of a boot are the app
             * asking about itself with an empty ring, and they spent the whole budget before a
             * single command had ever been queued. */
            if (shown < 4u && head != tail)
            {
                uint32_t i, pending;

                ++shown;
                printf("[W3DQ] bell decl %u mem %u tail %u -> head %u (slots %u)\n",
                       (unsigned)w3d_ring_head16, (unsigned)w3dq_head(ring), (unsigned)tail,
                       (unsigned)head, (unsigned)w3dq_slots(ring));

                pending = head - tail;
                if (pending > 8u)
                {
                    pending = 8u;
                }
                for (i = 0u; i < pending; ++i)
                {
                    const w3dq_cmd_t *c = &ring->cmd[(tail + i) & (w3dq_slots(ring) - 1u)];

                    /* op is a number like the header's, so it comes out big endian and needs the
                     * same conversion; the argument block is the 68k's W3DData verbatim, already in
                     * the order the guest wrote it. */
                    printf("[W3DQ]  q%u op=%02X %08X %08X %08X %08X\n",
                           (unsigned)i,
                           (unsigned)(w3dq_hdr_get(&c->op) & W3DQ_OP_MASK),
                           (unsigned)c->arg[0], (unsigned)c->arg[1],
                           (unsigned)c->arg[2], (unsigned)c->arg[3]);
                }
            }
        }

        {
            /* The command as it sits in memory, before anything converts it. Paired with the
             * library's "push" line this says which of the two is wrong: the write or the read. */
            static uint32_t raw_shown;
            if (raw_shown < 8u && (head != tail))
            {
                const w3dq_cmd_t *c0 = &ring->cmd[tail & (w3dq_slots(ring) - 1u)];
                ++raw_shown;
                printf("[W3DQ] raw at %p: %08X %08X %08X %08X\n", (void *)c0,
                       (unsigned)c0->op, (unsigned)c0->arg[0], (unsigned)c0->arg[1],
                       (unsigned)c0->arg[2]);
            }

            uint32_t n = w3dq_run(&w3dq_arm, head, w3dq_arm_dispatch, NULL);
            {
                /* The head can still land late. This side's store into the ring and the other
                 * side's write into the opcode register leave through different paths, and nothing
                 * forces one to complete before the other: the board showed a doorbell arriving
                 * with head 0 while the producer had already written 1. One re-read here costs a
                 * load and picks up whatever arrived while the batch ran. */
                uint32_t again;
                for (again = 0u; again < 4u; ++again)
                {
                    const uint32_t t2 = w3dq_tail(ring);
                    const uint32_t h2 = w3dq_head_pick(w3d_ring_head16, w3dq_head(ring), t2,
                                                       w3dq_slots(ring));
                    if (h2 == t2)
                    {
                        break;
                    }
                    n += w3dq_run(&w3dq_arm, h2, w3dq_arm_dispatch, NULL);
                }
            }
            {
                static uint32_t _done;
                if (_done < 8u)
                {
                    ++_done;
                    printf("[W3DQ] batch done, %u commands\n", (unsigned)n);
                }
            }

            ++runs;
            cmds += n;
            if ((runs % 500u) == 0u) {
                printf("[W3DQ] %u batches, %u commands, %u.%02u per batch\n",
                       (unsigned)runs, (unsigned)cmds,
                       (unsigned)((cmds * 100u) / runs / 100u),
                       (unsigned)((cmds * 100u) / runs % 100u));
            }
        }
    }

    /* tail moved while we ran, and a dirty line of ours would hide it from the 68k. */
    rtg_hal_flush_cache((uintptr_t)ring, (uint32_t)offsetof(w3dq_t, cmd));
}

/* Commands run inside the drain call handle_w3d_op again, and that call drains first: without
 * this guard a single opcode recurses until the stack is gone. It is the drain's own reentrance,
 * not the application's. */
static void w3d_ring_drain(void)
{
    if (w3d_in_drain)
    {
        return;
    }
    w3d_in_drain = 1u;
    w3d_ring_drain_locked();
    w3d_in_drain = 0u;
}

/* A watchdog for the opcodes that take far too long. A core that has stopped consuming turns every
 * hand-off into a wait, and the machine looks frozen with the CPU at 100% while the mouse still
 * moves - because the interrupts are fine and only the driver is stuck. Nothing in the log said
 * which call it was, so this does: the opcode and the milliseconds it cost. */
static uint32_t w3d_op_slowest;
static uint32_t w3d_op_slow_ms;

static void w3d_op_watch(uint16_t op, uint64_t t0)
{
    const uint32_t ms = (uint32_t)((rix_plat_cycles() - t0) * 15u / 8000000u);

    if (ms >= 50u && ms > w3d_op_slow_ms)
    {
        w3d_op_slow_ms = ms;
        ++w3d_op_slowest;
        printf("[W3D] op %u took %u ms (slowest so far, %u such calls)\n",
               (unsigned)op, (unsigned)ms, (unsigned)w3d_op_slowest);
    }
}

void handle_w3d_op(uint16_t op)
{
    const uint64_t w3d_op_t0 = rix_plat_cycles();

    {
        /* Enter and exit around the handler. Every other trace in this file says what an opcode
         * did; when one never returns, none of them prints and the log just stops. This pair names
         * the opcode that swallowed the call. */
        static uint32_t shown;
        /* Only the frame loop. The start-up enumeration (CheckDriver, Query, GetDriverTexFmtInfo)
         * is thirty-odd calls of ops 6, 11, 15 and 0x0C that used this budget up before the first
         * triangle - twice now. Anything below Flush is setup; what can wedge is what draws. */
        if (op >= (uint16_t)W3D_OP_FLUSH && shown < 40u)
        {
            ++shown;
            printf("[W3D] op %u enter\n", (unsigned)op);
        }
    }
    /* Whatever was queued has to happen before this call: it is the application's own order. */
    w3d_ring_drain();

    /* Which opcode the ARM is in, and how it came out. On the board the channel stops after a
     * SetState that used to work, so knowing the last opcode entered is the difference between a
     * wedge inside the handler and a wedge in the register channel after it. */
    {
        static uint32_t _in;
        /* CheckDriver, Query and GetDrivers are the enumeration at start-up: the same thirty-odd
         * lines every run, and they ate this budget before the first draw. What matters is
         * everything else. */
        if (RIX3D_TRACE && op != 6u && op != 11u && op != 15u && _in < 60u)
        {
            ++_in;
            printf("[W3D] op %u off0 %08X f0 %08X\n", (unsigned)op,
                   w3ddata ? (unsigned)swap32(w3ddata->offset[0]) : 0u,
                   w3ddata ? (unsigned)swap32(w3ddata->format[0]) : 0u);
        }
    }
    /* If the dispatcher did not initialize w3ddata (rtg_reg_dispatch_init was
     * not called in the firmware), point it here. Without this w3ddata==NULL and
     * the ARM reads garbage (the queries gave NOT_SUPPORTED and CreateContext crashed). */
    if (w3ddata == NULL)
        w3ddata = (volatile struct W3DData *)rtg_hal_mem_ptr(RTG_OFF_W3D_DATA);

    /* Multi-context: each opcode (except CREATECONTEXT, which creates a new one)
     * brings the context handle in offset[0]. Resolve it and point w3d_ctx to
     * that context before dispatching. If the handle is 0 (old driver that does
     * not send a context), keep the current context (singleton behavior) to not
     * break compatibility.
     *
     * IMPORTANT: SETPARAMS uses offset[0] as a pointer to the parameters struct,
     * NOT as a context handle. If w3d_ctx were reassigned here, it would hang on
     * the scratch zone and the first SC use (ALLOCZBUFFER, etc.) would crash
     * reading garbage. That is why SETPARAMS is excluded. */
    if (op != W3D_OP_CREATECONTEXT && op != W3D_OP_SETPARAMS) {
        uint32_t handle = swap32(w3ddata->offset[0]);
//        printf("[w3d] op=%u handle=0x%08X w3d_ctx=%p\n",
//               (unsigned)op, (unsigned)handle, (void*)w3d_ctx);
        if (handle != 0) {
            /* Reasignar w3d_ctx solo si el handle traducido es un contexto
             * REAL: un contexto creado por w3d_create_context siempre tiene
             * SC != NULL (w3d_set_draw_region arranca SOFT3D). Varios opcodes
             * (SETPARAMS, o algunos draw que mandan punteros de array/params
             * en offset[0]) ponen un puntero NO-contexto en offset[0]; si lo
             * reasignamos, w3d_ctx queda colgado a la zona de scratch y el
             * primer uso de SC (ALLOCZBUFFER...) crashea leyendo basura.
             *
             * NO usar un rango de direcciones (0x1c000000..0x1d400000): ese
             * rango es el heap RTG del firmware Z3660, pero en el host
             * (fs-uae/Copperline) el heap RTG se asigna según el autoconfig
             * (base 0x10000000/0x40000000/0x50000000 o 0x5xx...), asi que el
             * contexto nunca cae en ese rango y el guard nunca se cumplia.
             * Validar por SC != NULL es portable a firmware y host. */
            struct w3d_ctx *c = NULL;
            if(handle!=0)
                c = rtg_hal_amiga_ptr((uint32_t)(uintptr_t)handle);
            if (c != NULL && c->SC != NULL)
                w3d_ctx = c;
        }
        else {
            // If the handle is 0, w3d_ctx should already be the translated host pointer.
//            printf("[DEBUG LIB] Context handle is 0, using current ctx=%p\n", w3d_ctx);
        }
   
    }

    switch (op) {
    case W3D_OP_CREATECONTEXT: {
        /* offset[0] = puntero al bitmap destino (o NULL), format[0] = flags.
         * flag bit 0: el bitmap es un W3D_Bitmap (no un BitMap Amiga via
         * get_bitmap_data). Devuelve el contexto en REG_ZZ_W3D_STATUS. */
        uint32_t bm = swap32(w3ddata->offset[0]);
        uint32_t flags = swap32(w3ddata->format[0]);
        void *ctx = NULL;
        /* El shim 68k escribe el W3D_Bitmap big-endian; convertirlo a LE
         * antes de que w3d_set_draw_region lo lea (si no, width/height/
         * bprow/dest corruptos -> SOFT3D_AllocImageBuffer con tamaño/dest
         * invalido -> Data abort por dereferencia nula). */
        if (bm && (flags & 1))
            w3d_swap_w3dbitmap_inplace((W3D_Bitmap *)rtg_hal_amiga_ptr(bm));
        if(bm)
            ctx = w3d_create_context(rtg_hal_amiga_ptr(bm), flags);
        printf("[W3D] CREATECONTEXT -> ctx=%p SC=%p\n", (void*)ctx, ctx ? (void*)((struct w3d_ctx*)ctx)->SC : 0);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(rtg_hal_amiga_ptr_inv(ctx)));
        break;
    }
    case W3D_OP_DESTROYCONTEXT:
        /* offset[0] = contexto. */
        printf("[W3D] DESTROYCONTEXT ctx=%p\n", (void*)w3d_ctx);
        w3d_destroy_context();
        break;
    case W3D_OP_SETSTATE: {
        /* offset[0] = contexto, format[0] = state, format[1] = action. */
        ULONG state  = swap32(w3ddata->format[0]);
        ULONG action = swap32(w3ddata->format[1]);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_set_state_w3d(state, action)));
        break;
    }
    case W3D_OP_GETSTATE: {
        /* offset[0] = contexto, format[0] = state. */
        ULONG state = swap32(w3ddata->format[0]);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_get_state(state)));
        break;
    }
    case W3D_OP_SETFRONTFACE: {
        /* offset[0] = contexto, format[0] = direction. */
        ULONG direction = swap32(w3ddata->format[0]);
        w3d_set_front_face(direction);
        break;
    }
    case W3D_OP_HINT: {
        /* offset[0] = contexto, format[0] = mode, format[1] = quality. */
        ULONG mode    = swap32(w3ddata->format[0]);
        ULONG quality = swap32(w3ddata->format[1]);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_hint(mode, quality)));
        break;
    }
    case W3D_OP_CHECKDRIVER:
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_check_driver()));
        break;
    case W3D_OP_LOCKHARDWARE:
        /* offset[0] = contexto. */
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_lock_hardware()));
        break;
    case W3D_OP_UNLOCKHARDWARE:
        /* offset[0] = contexto. */
        w3d_unlock_hardware();
        break;
    case W3D_OP_WAITIDLE:
        /* offset[0] = contexto. */
        w3d_wait_idle();
        break;
    case W3D_OP_CHECKIDLE:
        /* offset[0] = contexto. */
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_check_idle()));
        break;
    case W3D_OP_QUERY: {
        /* offset[0] = contexto, format[0] = query, format[1] = destfmt. */
        ULONG query   = swap32(w3ddata->format[0]);
        ULONG destfmt = swap32(w3ddata->format[1]);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_query(query, destfmt)));
        break;
    }
    case W3D_OP_GETTEXFMTINFO: {
        /* offset[0] = contexto, format[0] = texfmt, format[1] = destfmt. */
        ULONG texfmt  = swap32(w3ddata->format[0]);
        ULONG destfmt = swap32(w3ddata->format[1]);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_get_texfmt_info(&w3d_driver, texfmt, destfmt)));
        break;
    }
    case W3D_OP_GETDRIVERSTATE:
        /* offset[0] = contexto. */
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_get_driver_state()));
        break;
    case W3D_OP_GETDESTFMT:
        /* offset[0] = contexto. */
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_get_dest_fmt()));
        break;
    case W3D_OP_QUERYDRIVER: {
        /* offset[0] = driver, format[0] = query, format[1] = destfmt. */
        W3D_Driver *driver = NULL;
        if(w3ddata->offset[0]!=0)
            driver = rtg_hal_amiga_ptr(swap32(w3ddata->offset[0]));
        ULONG query   = swap32(w3ddata->format[0]);
        ULONG destfmt = swap32(w3ddata->format[1]);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_query_driver(driver, query, destfmt)));
        break;
    }
    case W3D_OP_GETDRIVERS:
        /* Devuelve el puntero al array de drivers (host) en REG_ZZ_W3D_STATUS. */
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(rtg_hal_amiga_ptr_inv(w3d_get_drivers())));
        break;
    case W3D_OP_ALLOCTEXOBJ: {
        /* offset[0] = contexto, offset[1] = cpu_ptr (struct W3D_Texture estable en
         * CPURAM), offset[2] = tags (w/h/fmt/img/palette). El ARM construye su WT
         * desde los tags (layout 68k/ARM difiere) y registra cpu_ptr -> WT. */
        uint32_t cpu_ptr = swap32(w3ddata->offset[1]);
        struct TagItem *tags = NULL;
        if(w3ddata->offset[2]!=0)
        {
            tags = (struct TagItem *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[2]));
            if (tags) w3d_swap_tags_inplace(tags);
        }
        ULONG error = W3D_SUCCESS;
        w3d_alloc_tex_obj(&error, tags, cpu_ptr);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS, swap32(error));
        break;
    }
    case W3D_OP_FREETEXOBJ: {
        /* offset[0] = contexto, offset[1] = textura (puntero CPURAM). */
        uint32_t cpu_ptr = swap32(w3ddata->offset[1]);
        W3D_Texture *tex = w3d_tex_from_cpu(cpu_ptr);
        w3d_tex_unregister(cpu_ptr);
        w3d_free_tex_obj(tex);
        break;
    }
    case W3D_OP_RELEASETEXTURE: {
        /* offset[0] = contexto, offset[1] = textura. */
        W3D_Texture *tex = w3d_tex_from_cpu(swap32(w3ddata->offset[1]));
        w3d_release_texture(tex);
        break;
    }
    case W3D_OP_FLUSHTEXTURES:
        /* offset[0] = contexto. */
        w3d_flush_textures();
        break;
    case W3D_OP_FREEALLTEXOBJ:
        /* offset[0] = contexto. */
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_free_all_tex_obj()));
        break;
    case W3D_OP_SETFILTER: {
        /* offset[0] = contexto, offset[1] = textura, format[0] = MinFilter, format[1] = MagFilter. */
        W3D_Texture *tex = w3d_tex_from_cpu(swap32(w3ddata->offset[1]));
        ULONG minf = swap32(w3ddata->format[0]);
        ULONG magf = swap32(w3ddata->format[1]);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_set_filter(tex, minf, magf)));
        break;
    }
    case W3D_OP_SETTEXENV: {
        /* offset[0] = contexto, offset[1] = textura, format[0] = envparam, offset[2] = envcolor. */
        W3D_Texture *tex = w3d_tex_from_cpu(swap32(w3ddata->offset[1]));
        ULONG envparam = swap32(w3ddata->format[0]);
        W3D_Color *envcolor = NULL;
        if(w3ddata->offset[2]!=0)
        {
            envcolor = (W3D_Color *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[2]));
            w3d_swap_color_inplace(envcolor);
        }
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_set_tex_env(tex, envparam, envcolor)));
        break;
    }
    case W3D_OP_SETWRAPMODE: {
        /* offset[0] = contexto, offset[1] = textura, format[0] = s_mode, format[1] = t_mode, offset[2] = bordercolor. */
        W3D_Texture *tex = w3d_tex_from_cpu(swap32(w3ddata->offset[1]));
        ULONG s_mode = swap32(w3ddata->format[0]);
        ULONG t_mode = swap32(w3ddata->format[1]);
        W3D_Color *bordercolor = NULL;
        if(w3ddata->offset[2]!=0)
        {
            bordercolor = (W3D_Color *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[2]));
            w3d_swap_color_inplace(bordercolor);
        }
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_set_wrap_mode(tex, s_mode, t_mode, bordercolor)));
        break;
    }
    case W3D_OP_UPDATETEXIMAGE: {
        /* offset[0] = contexto, offset[1] = textura, offset[2] = teximage, format[0] = level, offset[3] = palette. */
        W3D_Texture *tex = w3d_tex_from_cpu(swap32(w3ddata->offset[1]));
        void *teximage = NULL;
        if(w3ddata->offset[2]!=0)
            teximage = rtg_hal_amiga_ptr(swap32(w3ddata->offset[2]));
        int level = (int)swap32(w3ddata->format[0]);
        ULONG *palette = NULL;
        if(w3ddata->offset[3]!=0)
            palette = (ULONG *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[3]));
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_update_tex_image(tex, teximage, level, palette)));
        break;
    }
    case W3D_OP_UPDATETEXSUBIMAGE: {
        /* offset[0] = contexto, offset[1] = textura, offset[2] = teximage, format[0] = level, offset[3] = palette, offset[4] = scissor, format[1] = srcbpr. */
        W3D_Texture *tex = w3d_tex_from_cpu(swap32(w3ddata->offset[1]));
        void *teximage = NULL;
        if(w3ddata->offset[2]!=0)
            teximage = rtg_hal_amiga_ptr(swap32(w3ddata->offset[2]));
        ULONG level = swap32(w3ddata->format[0]);
        ULONG *palette = NULL;
        if(w3ddata->offset[3]!=0)
            palette = (ULONG *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[3]));
        W3D_Scissor *scissor = NULL;
        if(w3ddata->offset[4]!=0)
            scissor = (W3D_Scissor *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[4]));
        ULONG srcbpr = swap32(w3ddata->format[1]);
        if (scissor) w3d_swap_scissor_inplace(scissor);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_update_tex_sub_image(tex, teximage, level, palette, scissor, srcbpr)));
        break;
    }
    case W3D_OP_UPLOADTEXTURE: {
        /* offset[0] = contexto, offset[1] = textura. */
        W3D_Texture *tex = NULL;
        if(w3ddata->offset[1]!=0)
            tex = w3d_tex_from_cpu(swap32(w3ddata->offset[1]));
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_upload_texture(tex)));
        break;
    }
    case W3D_OP_SETCHROMATESTBOUNDS: {
        /* offset[0] = contexto, offset[1] = textura, format[0] = rgba_lower, format[1] = rgba_upper, format[2] = mode. */
        W3D_Texture *tex = NULL;
        if(w3ddata->offset[1]!=0)
            w3d_tex_from_cpu(swap32(w3ddata->offset[1]));
        ULONG lower = swap32(w3ddata->format[0]);
        ULONG upper = swap32(w3ddata->format[1]);
        ULONG mode  = swap32(w3ddata->format[2]);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_set_chroma_test_bounds(tex, lower, upper, mode)));
        break;
    }
    case W3D_OP_BINDTEXTURE: {
        /* offset[0] = contexto, format[0] = tmu, offset[1] = textura. */
        ULONG tmu = swap32(w3ddata->format[0]);
        W3D_Texture *tex = NULL;
        if(w3ddata->offset[1]!=0)
            tex = w3d_tex_from_cpu(swap32(w3ddata->offset[1]));
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_bind_texture(tmu, tex)));
        break;
    }
    case W3D_OP_PINTEXTURE: {
        /* offset[0] = contexto, offset[1] = textura, format[0] = pinning. */
        W3D_Texture *tex = NULL;
        if(w3ddata->offset[1]!=0)
            tex = w3d_tex_from_cpu(swap32(w3ddata->offset[1]));
        BOOL pinning = (BOOL)swap32(w3ddata->format[0]);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_pin_texture(tex, pinning)));
        break;
    }
    case W3D_OP_SETTEXTUREBLEND: {
        /* offset[0] = contexto, offset[1] = puntero a tags. */
        struct TagItem *tags = NULL;
        if(w3ddata->offset[1]!=0)
        {
            tags = (struct TagItem *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
            w3d_swap_tags_inplace(tags);
        }
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_set_texture_blend(tags)));
        break;
    }
    case W3D_OP_DRAWTRIANGLE: {
        /* offset[0] = contexto, offset[1] = puntero al W3D_Triangle. */
        W3D_Triangle *tri = NULL;
        if(w3ddata->offset[1]!=0)
        {
            tri = (W3D_Triangle *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
            w3d_swap_triangle_inplace(tri);
        }
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_draw_triangle(tri)));
        break;
    }
    case W3D_OP_DRAWTRIFAN: {
        /* offset[0] = contexto, offset[1] = puntero al W3D_Triangles. */
        W3D_Triangles *tris = NULL;
        if(w3ddata->offset[1]!=0)
        {
            tris = (W3D_Triangles *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
            w3d_swap_triangles_inplace(tris);
        }
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_draw_tri_fan(tris)));
        break;
    }
    case W3D_OP_DRAWTRISTRIP: {
        /* offset[0] = contexto, offset[1] = puntero al W3D_Triangles. */
        W3D_Triangles *tris = NULL;
        if(w3ddata->offset[1]!=0)
        {
            tris = (W3D_Triangles *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
            w3d_swap_triangles_inplace(tris);
        }
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_draw_tri_strip(tris)));
        break;
    }
    case W3D_OP_DRAWLINE: {
        /* offset[0] = contexto, offset[1] = puntero al W3D_Line. */
        W3D_Line *line = NULL;
        if(w3ddata->offset[1]!=0)
        {
            line = (W3D_Line *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
            w3d_swap_line_inplace(line);
        }
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_draw_line(line)));
        break;
    }
    case W3D_OP_DRAWPOINT: {
        /* offset[0] = contexto, offset[1] = puntero al W3D_Point. */
        W3D_Point *point = NULL;
        if(w3ddata->offset[1]!=0)
        {
            point = (W3D_Point *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
            w3d_swap_point_inplace(point);
        }
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_draw_point(point)));
        break;
    }
    case W3D_OP_DRAWLINESTRIP: {
        /* offset[0] = contexto, offset[1] = puntero al W3D_Lines. */
        W3D_Lines *lines = NULL;
        if(w3ddata->offset[1]!=0)
        {
            lines = (W3D_Lines *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
            w3d_swap_lines_inplace(lines);
        }
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_draw_line_strip(lines)));
        break;
    }
    case W3D_OP_DRAWLINELOOP: {
        /* offset[0] = contexto, offset[1] = puntero al W3D_Lines. */
        W3D_Lines *lines = NULL;
        if(w3ddata->offset[1]!=0)
        {
            lines = (W3D_Lines *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
            w3d_swap_lines_inplace(lines);
        }
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_draw_line_loop(lines)));
        break;
    }
    case W3D_OP_FLUSH:
        /* offset[0] = contexto. */
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_flush()));
        break;
    case W3D_OP_FLUSHFRAME:
        /* offset[0] = contexto. */
        w3d_flush_frame();
        break;
    case W3D_OP_CLEARDRAWREGION: {
        /* offset[0] = contexto, format[0] = color. */
        ULONG color = swap32(w3ddata->format[0]);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_clear_draw_region(color)));
        break;
    }
    case W3D_OP_SETALPHAMODE: {
        /* offset[0] = contexto, format[0] = mode, offset[1] = refval (W3D_Float*). */
        ULONG mode = swap32(w3ddata->format[0]);
        W3D_Float *refval = NULL;
        if (w3ddata->offset[1]!= 0)
        {
            refval = (W3D_Float *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
            *refval = swap32(*refval);
        }
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_set_alpha_mode(mode, refval)));
        break;
    }
    case W3D_OP_SETFOGPARAMS: {
        /* offset[0] = contexto, offset[1] = fogparams (W3D_Fog*), format[0] = fogmode. */
        W3D_Fog *fogparams = NULL;
        if(w3ddata->offset[1]!=0)
            fogparams = (W3D_Fog *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
        ULONG fogmode = swap32(w3ddata->format[0]);
        /* Contrato BE: el 68k escribe W3D_Fog big-endian (fog_start/end/density
         * float, fog_color W3D_ColorRGB r,g,b float). El ARM convierte LE. */
        if (fogparams) {
            uint32_t *fp = (uint32_t *)fogparams;
            fp[0] = swap32(fp[0]);   /* fog_start */
            fp[1] = swap32(fp[1]);   /* fog_end */
            fp[2] = swap32(fp[2]);   /* fog_density */
            fp[3] = swap32(fp[3]);   /* fog_color.r */
            fp[4] = swap32(fp[4]);   /* fog_color.g */
            fp[5] = swap32(fp[5]);   /* fog_color.b */
        }
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_set_fog_params(fogparams, fogmode)));
        break;
    }
    case W3D_OP_SETLOGICOP: {
        /* offset[0] = contexto, format[0] = operation. */
        ULONG operation = swap32(w3ddata->format[0]);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_set_logic_op(operation)));
        break;
    }
    case W3D_OP_SETCOLORMASK: {
        /* offset[0] = contexto, format[0] = Red, format[1] = Green, format[2] = Blue, format[3] = Alpha. */
        W3D_Bool Red   = (W3D_Bool)swap32(w3ddata->format[0]);
        W3D_Bool Green = (W3D_Bool)swap32(w3ddata->format[1]);
        W3D_Bool Blue  = (W3D_Bool)swap32(w3ddata->format[2]);
        W3D_Bool Alpha = (W3D_Bool)swap32(w3ddata->format[3]);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_set_color_mask(Red, Green, Blue, Alpha)));
        break;
    }
    case W3D_OP_SETPENMASK: {
        /* offset[0] = contexto, format[0] = pen. */
        ULONG pen = swap32(w3ddata->format[0]);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_set_pen_mask(pen)));
        break;
    }
    case W3D_OP_SETCURRENTCOLOR: {
        /* offset[0] = contexto, offset[1] = color (W3D_Color*). */
        W3D_Color *color = NULL;
        if(w3ddata->offset[1]!=0)
        {
            color = (W3D_Color *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
            w3d_swap_color_inplace(color);
        }
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_set_current_color(color)));
        break;
    }
    case W3D_OP_SETSCISSOR: {
        /* offset[0] = contexto, offset[1] = scissor (W3D_Scissor*). */
        W3D_Scissor *scissor = NULL;
        if(w3ddata->offset[1]!=0)
        {
            scissor = (W3D_Scissor *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
            w3d_swap_scissor_inplace(scissor);
        }
        w3d_set_scissor(scissor);
        break;
    }
    case W3D_OP_SETZCOMPAREMODE: {
        /* offset[0] = contexto, format[0] = mode. */
        ULONG mode = swap32(w3ddata->format[0]);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_set_z_compare_mode(mode)));
        break;
    }
    case W3D_OP_ALLOCZBUFFER: {
        /* offset[0] = contexto. */
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_alloc_z_buffer()));
        break;
    }
    case W3D_OP_FREEZBUFFER: {
        /* offset[0] = contexto. */
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_free_z_buffer()));
        break;
    }
    case W3D_OP_CLEARZBUFFER: {
        /* offset[0] = contexto, offset[1] = clearvalue (W3D_Double*). */
        W3D_Double *clearvalue = NULL;
        if(w3ddata->offset[1]!=0)
            clearvalue = (W3D_Double *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_clear_z_buffer(clearvalue)));
        break;
    }
    case W3D_OP_READZPIXEL: {
        /* offset[0] = contexto, format[0] = x, format[1] = y, offset[1] = z (W3D_Double*). */
        ULONG x = swap32(w3ddata->format[0]);
        ULONG y = swap32(w3ddata->format[1]);
        W3D_Double *z = NULL;
        if(w3ddata->offset[1]!=0)
            z = (W3D_Double *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_read_z_pixel(x, y, z)));
        break;
    }
    case W3D_OP_READZSPAN: {
        /* offset[0] = contexto, format[0] = x, format[1] = y, format[2] = n, offset[1] = z. */
        ULONG x = swap32(w3ddata->format[0]);
        ULONG y = swap32(w3ddata->format[1]);
        ULONG n = swap32(w3ddata->format[2]);
        W3D_Double *z = NULL;
        if(w3ddata->offset[1]!=0)
            z = (W3D_Double *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_read_z_span(x, y, n, z)));
        break;
    }
    case W3D_OP_WRITEZPIXEL: {
        /* offset[0] = contexto, format[0] = x, format[1] = y, offset[1] = z. */
        ULONG x = swap32(w3ddata->format[0]);
        ULONG y = swap32(w3ddata->format[1]);
        W3D_Double *z = NULL;
        if(w3ddata->offset[1]!=0)
            z = (W3D_Double *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
        if (z) {
            uint64_t d = *(uint64_t *)z;
            d = ((uint64_t)swap32((uint32_t)(d >> 32))) | ((uint64_t)swap32((uint32_t)d) << 32);
            *(uint64_t *)z = d;
        }
        w3d_write_z_pixel(x, y, z);
        break;
    }
    case W3D_OP_WRITEZSPAN: {
        /* offset[0] = contexto, format[0] = x, format[1] = y, format[2] = n,
         * offset[1] = z, offset[2] = mask. */
        ULONG x = swap32(w3ddata->format[0]);
        ULONG y = swap32(w3ddata->format[1]);
        ULONG n = swap32(w3ddata->format[2]);
        W3D_Double *z = NULL;
        if(w3ddata->offset[1]!=0)
            z = (W3D_Double *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
        UBYTE *mask = (UBYTE *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[2]));
        if (z) {
            uint64_t d = *(uint64_t *)z;
            d = ((uint64_t)swap32((uint32_t)(d >> 32))) | ((uint64_t)swap32((uint32_t)d) << 32);
            *(uint64_t *)z = d;
        }
        w3d_write_z_span(x, y, n, z, mask);
        break;
    }
    case W3D_OP_ALLOCSTENCILBUFFER: {
        /* offset[0] = contexto. */
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_alloc_stencil_buffer()));
        break;
    }
    case W3D_OP_CLEARSTENCILBUFFER: {
        /* offset[0] = contexto, offset[1] = clearvalue (ULONG*). */
        ULONG *clearvalue = NULL;
        if(w3ddata->offset[1]!=0)
        {
            clearvalue = (ULONG *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
            *clearvalue = swap32(*clearvalue);
        }
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_clear_stencil_buffer(clearvalue)));
        break;
    }
    case W3D_OP_FILLSTENCILBUFFER: {
        /* offset[0] = contexto, format[0] = x, format[1] = y, format[2] = width,
         * format[3] = height, format[4] = depth, offset[1] = data. */
        ULONG x = swap32(w3ddata->format[0]);
        ULONG y = swap32(w3ddata->format[1]);
        ULONG width = swap32(w3ddata->format[2]);
        ULONG height = swap32(w3ddata->format[3]);
        ULONG depth = swap32(w3ddata->format[4]);
        void *data = NULL;
        if(w3ddata->offset[1]!=0)
            data = rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_fill_stencil_buffer(x, y, width, height, depth, data)));
        break;
    }
    case W3D_OP_FREESTENCILBUFFER: {
        /* offset[0] = contexto. */
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_free_stencil_buffer()));
        break;
    }
    case W3D_OP_READSTENCILPIXEL: {
        /* offset[0] = contexto, format[0] = x, format[1] = y, offset[1] = st. */
        ULONG x = swap32(w3ddata->format[0]);
        ULONG y = swap32(w3ddata->format[1]);
        ULONG *st = NULL;
        if(w3ddata->offset[1]!=0)
            st = (ULONG *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_read_stencil_pixel(x, y, st)));
        break;
    }
    case W3D_OP_READSTENCILSPAN: {
        /* offset[0] = contexto, format[0] = x, format[1] = y, format[2] = n, offset[1] = st. */
        ULONG x = swap32(w3ddata->format[0]);
        ULONG y = swap32(w3ddata->format[1]);
        ULONG n = swap32(w3ddata->format[2]);
        ULONG *st = NULL;
        if(w3ddata->offset[1]!=0)
            st = (ULONG *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_read_stencil_span(x, y, n, st)));
        break;
    }
    case W3D_OP_SETSTENCILFUNC: {
        /* offset[0] = contexto, format[0] = func, format[1] = refvalue, format[2] = mask. */
        ULONG func = swap32(w3ddata->format[0]);
        ULONG refvalue = swap32(w3ddata->format[1]);
        ULONG mask = swap32(w3ddata->format[2]);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_set_stencil_func(func, refvalue, mask)));
        break;
    }
    case W3D_OP_SETSTENCILOP: {
        /* offset[0] = contexto, format[0] = sfail, format[1] = dpfail, format[2] = dppass. */
        ULONG sfail = swap32(w3ddata->format[0]);
        ULONG dpfail = swap32(w3ddata->format[1]);
        ULONG dppass = swap32(w3ddata->format[2]);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_set_stencil_op(sfail, dpfail, dppass)));
        break;
    }
    case W3D_OP_SETWRITEMASK: {
        /* offset[0] = contexto, format[0] = mask. */
        ULONG mask = swap32(w3ddata->format[0]);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_set_write_mask(mask)));
        break;
    }
    case W3D_OP_WRITESTENCILPIXEL: {
        /* offset[0] = contexto, format[0] = x, format[1] = y, format[2] = st. */
        ULONG x = swap32(w3ddata->format[0]);
        ULONG y = swap32(w3ddata->format[1]);
        ULONG st = swap32(w3ddata->format[2]);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_write_stencil_pixel(x, y, st)));
        break;
    }
    case W3D_OP_WRITESTENCILSPAN: {
        /* offset[0] = contexto, format[0] = x, format[1] = y, format[2] = n,
         * offset[1] = st, offset[2] = mask. */
        ULONG x = swap32(w3ddata->format[0]);
        ULONG y = swap32(w3ddata->format[1]);
        ULONG n = swap32(w3ddata->format[2]);
        ULONG *st = NULL;
        if(w3ddata->offset[1]!=0)
            st = (ULONG *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
        UBYTE *mask = NULL;
        if(w3ddata->offset[2]!=0)
            mask = (UBYTE *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[2]));
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_write_stencil_span(x, y, n, st, mask)));
        break;
    }
    case W3D_OP_DRAWTRIANGLEV: {
        /* Contrato DRAWBATCH: offset[0] = contexto, offset[1] = array de 3
         * W3D_Vertex en scratch, format[1] = cpu_ptr de la textura. Los
         * punteros viajan por slots de 32 bits, no dentro de un struct (layout
         * 68k 4-byte vs ARM64 8-byte roto). */
        W3D_Vertex *verts = NULL;
        W3D_Texture *tex = NULL;
        if (w3ddata->offset[1] != 0)
            verts = (W3D_Vertex *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
        if (w3ddata->format[1] != 0)
            tex = w3d_tex_from_cpu(swap32(w3ddata->format[1]));
        if (tex == NULL)
            tex = w3d_ctx->CurrentTex[0];
        if (verts != NULL) {
            w3d_swap_vertex_inplace(&verts[0]);
            w3d_swap_vertex_inplace(&verts[1]);
            w3d_swap_vertex_inplace(&verts[2]);
        }
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_draw_triangle_v(verts, tex)));
        break;
    }
    case W3D_OP_DRAWTRIFANV: {
        /* offset[0] = contexto, offset[1] = array W3D_Vertex en scratch,
         * format[0] = vertexcount, format[1] = cpu_ptr textura. */
        W3D_Vertex *verts = NULL;
        ULONG nverts = swap32(w3ddata->format[0]);
        W3D_Texture *tex = NULL;
        if (w3ddata->offset[1] != 0)
            verts = (W3D_Vertex *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
        if (w3ddata->format[1] != 0)
            tex = w3d_tex_from_cpu(swap32(w3ddata->format[1]));
        if (tex == NULL)
            tex = w3d_ctx->CurrentTex[0];
        if (verts != NULL) {
            ULONG n;
            for (n = 0; n < nverts; n++)
                w3d_swap_vertex_inplace(&verts[n]);
        }
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_draw_tri_fan_v(verts, (int)nverts, tex)));
        break;
    }
    case W3D_OP_DRAWTRISTRIPV: {
        /* offset[0] = contexto, offset[1] = array W3D_Vertex en scratch,
         * format[0] = vertexcount, format[1] = cpu_ptr textura. */
        W3D_Vertex *verts = NULL;
        ULONG nverts = swap32(w3ddata->format[0]);
        W3D_Texture *tex = NULL;
        if (w3ddata->offset[1] != 0)
            verts = (W3D_Vertex *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
        if (w3ddata->format[1] != 0)
            tex = w3d_tex_from_cpu(swap32(w3ddata->format[1]));
        if (tex == NULL)
            tex = w3d_ctx->CurrentTex[0];
        if (verts != NULL) {
            ULONG n;
            for (n = 0; n < nverts; n++)
                w3d_swap_vertex_inplace(&verts[n]);
        }
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_draw_tri_strip_v(verts, (int)nverts, tex)));
        break;
    }
    case W3D_OP_VERTEXPOINTER: {
        /* offset[0] = contexto, offset[1] = pointer, format[0] = stride, format[1] = mode, format[2] = flags. */
        void *pointer = NULL;
        if(w3ddata->offset[1]!=0)
            pointer = rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
        int stride = (int)swap32(w3ddata->format[0]);
        ULONG mode = swap32(w3ddata->format[1]);
        ULONG flags = swap32(w3ddata->format[2]);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_vertex_pointer(pointer, stride, mode, flags)));
        break;
    }
    case W3D_OP_TEXCOORDPOINTER: {
        /* offset[0] = contexto, offset[1] = pointer, format[0] = stride, format[1] = unit, format[2] = off_v, format[3] = off_w, format[4] = flags. */
        void *pointer = NULL;
        if(w3ddata->offset[1]!=0)
            pointer = rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
        int stride = (int)swap32(w3ddata->format[0]);
        int unit = (int)swap32(w3ddata->format[1]);
        int off_v = (int)swap32(w3ddata->format[2]);
        int off_w = (int)swap32(w3ddata->format[3]);
        ULONG flags = swap32(w3ddata->format[4]);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_texcoord_pointer(pointer, stride, unit, off_v, off_w, flags)));
        break;
    }
    case W3D_OP_COLORPOINTER: {
        /* offset[0] = contexto, offset[1] = pointer, format[0] = stride, format[1] = format, format[2] = mode, format[3] = flags. */
        void *pointer = NULL;
        if(w3ddata->offset[1]!=0)
            pointer = rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
        int stride = (int)swap32(w3ddata->format[0]);
        ULONG format = swap32(w3ddata->format[1]);
        ULONG mode = swap32(w3ddata->format[2]);
        ULONG flags = swap32(w3ddata->format[3]);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_color_pointer(pointer, stride, format, mode, flags)));
        break;
    }
    case W3D_OP_SECONDARYCOLORPOINTER: {
        /* offset[0] = contexto, offset[1] = pointer, format[0] = stride, format[1] = format, format[2] = mode, format[3] = flags. */
        void *pointer = NULL;
        if(w3ddata->offset[1]!=0)
            pointer = rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
        int stride = (int)swap32(w3ddata->format[0]);
        ULONG format = swap32(w3ddata->format[1]);
        ULONG mode = swap32(w3ddata->format[2]);
        ULONG flags = swap32(w3ddata->format[3]);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_secondary_color_pointer(pointer, stride, format, mode, flags)));
        break;
    }
    case W3D_OP_FOGCOORDPOINTER: {
        /* offset[0] = contexto, offset[1] = pointer, format[0] = stride, format[1] = mode, format[2] = flags. */
        void *pointer = NULL;
        if(w3ddata->offset[1]!=0)
            pointer = rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
        int stride = (int)swap32(w3ddata->format[0]);
        ULONG mode = swap32(w3ddata->format[1]);
        ULONG flags = swap32(w3ddata->format[2]);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_fog_coord_pointer(pointer, stride, mode, flags)));
        break;
    }
    case W3D_OP_INTERLEAVEDARRAY: {
        /* offset[0] = contexto, offset[1] = pointer, format[0] = stride, format[1] = vertexFormat, format[2] = flags. */
        void *pointer = NULL;
        if(w3ddata->offset[1]!=0)
            pointer = rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
        int stride = (int)swap32(w3ddata->format[0]);
        ULONG vertexFormat = swap32(w3ddata->format[1]);
        ULONG flags = swap32(w3ddata->format[2]);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_interleaved_array(pointer, stride, vertexFormat, flags)));
        break;
    }
    case W3D_OP_DRAWARRAY: {
        /* offset[0] = contexto, format[0] = primitive, format[1] = base, format[2] = count. */
        ULONG primitive = swap32(w3ddata->format[0]);
        ULONG base = swap32(w3ddata->format[1]);
        ULONG count = swap32(w3ddata->format[2]);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_draw_array(primitive, base, count)));
        break;
    }
    case W3D_OP_DRAWELEMENTS: {
        /* offset[0] = contexto, format[0] = primitive, format[1] = type, format[2] = count, offset[1] = indices. */
        {
            static int _en;
            if (RIX3D_TRACE && _en < 6)
            {
                ++_en;
                printf("[W3D] elems prim=%u type=%u count=%u idx=%s Pnb %u -> ",
                       (unsigned)swap32(w3ddata->format[0]), (unsigned)swap32(w3ddata->format[1]),
                       (unsigned)swap32(w3ddata->format[2]),
                       swap32(w3ddata->offset[1]) ? "yes" : "no",
                       (unsigned)w3d_ctx->Pnb);
            }
        }
        ULONG primitive = swap32(w3ddata->format[0]);
        ULONG type      = swap32(w3ddata->format[1]);
        ULONG count     = swap32(w3ddata->format[2]);
//        printf("DRAWELEMENTS: primitive=%lu, type=%lu, count=%lu, indices=0x%08lx\n",
//               primitive, type, count, swap32(w3ddata->offset[1]));
        void *indices = NULL;
        if(w3ddata->offset[1]!=0)
            indices = rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
        
        /* Swap indices Big-Endian -> Little-Endian before drawing */
        w3d_swap_indices_inplace(indices, type, count);
        
        {
            ULONG r = w3d_draw_elements(primitive, type, count, indices);
            {
                /* The board stops with "engine out" as the last line, and that is the last thing
                 * rix3d_draw_primitive prints - so the ARM returned from the draw and then went
                 * quiet somewhere between here and the acknowledgement. These two lines say which
                 * side of the status write it went quiet on; there is no abort trace because the
                 * abort handlers print and reboot, and nothing rebooted. */
                static int _ret;
                if (_ret < 6)
                {
                    ++_ret;
                    printf("[W3D] elems returned %lu\n", (unsigned long)r);
                }
            }
            static int _en2;
            if (RIX3D_TRACE && _en2 < 6)
            {
                ++_en2;
                printf("%u indirect=%d\n", (unsigned)w3d_ctx->Pnb,
                       (w3d_ctx->w3d_state & W3D_INDIRECT) ? 1 : 0);
            }
            rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS, swap32(r));
        }
        break;
    }
    case W3D_OP_CLEARBUFFERS: {
        /* offset[0] = contexto, offset[1] = color, offset[2] = depth, offset[3] = stencil. */
        W3D_Color *color = NULL;
        if(w3ddata->offset[1]!=0)
            color = (W3D_Color *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
        W3D_Double *depth = NULL;
        if(w3ddata->offset[2]!=0)
            depth = (W3D_Double *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[2]));
        ULONG *stencil = NULL;
        if(w3ddata->offset[3]!=0)
            stencil = (ULONG *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[3]));
        w3d_swap_color_inplace(color);
        if (depth) {
            uint64_t d = *(uint64_t *)depth;
            d = ((uint64_t)swap32((uint32_t)(d >> 32))) | ((uint64_t)swap32((uint32_t)d) << 32);
            *(uint64_t *)depth = d;
        }
        if (stencil) *stencil = swap32(*stencil);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_clear_buffers(color, depth, stencil)));
        break;
    }
    case W3D_OP_SETPARAMETER: {
        /* offset[0] = contexto, format[0] = target, offset[1] = pattern. */
        ULONG target = swap32(w3ddata->format[0]);
        APTR pattern = NULL;
        if(w3ddata->offset[1]!=0)
            pattern = rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
        /* BE contract: the 68k writes the pattern big-endian. Depending on the target it is
         * a ULONG (stipple/fogmode), a float (pointsize/linewidth/fog range)
         * or a W3D_Color (fog color). The ARM converts to LE. */
        if (pattern) {
            if (target == W3D_FOG_COLOR) {
                w3d_swap_color_inplace((W3D_Color *)pattern);
            } else if (target == W3D_STIPPLE_LINE ||
                       target == W3D_STIPPLE_LINE_FACTOR ||
                       target == W3D_STIPPLE_POLYGON ||
                       target == W3D_FOG_MODE) {
                *(uint32_t *)pattern = swap32(*(uint32_t *)pattern);
            } else {
                /* float: POINT_SIZE, LINE_WIDTH, ZFOG / WFOG range */
                *(uint32_t *)pattern = swap32(*(uint32_t *)pattern);
            }
        }
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_set_parameter(target, pattern)));
        break;
    }
    case W3D_OP_SETPARAMS: {
        /* offset[0] = puntero al struct WAZP3D_parameters (68k). Copia el
         * prefijo portable (hasta MaxPolyHack, antes del #ifdef AMIGA) al
         * w3d_params del ARM para que los cambios de la app de preferencias
         * (Renderer, UseClearImage, HackTexs, ...) se apliquen. El layout del
         * prefijo es idéntico en 68k y ARM. */
        void *src = NULL;
        if(w3ddata->offset[0]!=0)
        {
            src = rtg_hal_amiga_ptr(swap32(w3ddata->offset[0]));
            size_t n = offsetof(struct WAZP3D_parameters, window);
            memcpy(&w3d_params, src, n);
            /* Replica Beta21: el usuario tiene QuakeMatrixPatch.ON=1 por prefs
             * (Wazp3D56.c:618). El SETPARAMS del driver envía la pref del 68k
             * (que puede estar a OFF), pero la vía W3D debe comportarse igual
             * que Beta21 -> forzar a 1. Sin esto, los sprites de Quake se
             * dibujan con REPLACE (BlendMode=33) y el rosa no se descarta. */
            w3d_params.QuakeMatrixPatch.ON = 1;
            /* Replica Beta21 (Wazp3D56.c:1223): HackTexs.ON=3 convierte las
             * texturas A8R8G8B8 (ARGB) a R8G8B8A8 (RGBA) en el alloc. El ARM
             * (little-endian) lee el alpha del byte 3; sin la conversión lee el
             * azul (byte 3 del ARGB) como alpha -> el texel rosa se dibuja
             * opaco. El SETPARAMS del driver puede pisar HackTexs a 1. */
            w3d_params.HackTexs.ON = 3;
        }
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS, swap32(W3D_SUCCESS));
        break;
    }
    case W3D_OP_SETDRAWREGION: {
        /* offset[0] = contexto, offset[1] = bm, format[0] = yoffset,
         * offset[2] = scissor (W3D_Scissor*). */
        void *bm = NULL;
        if(w3ddata->offset[1]!=0)
            bm = rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
        int yoffset = (int)swap32(w3ddata->format[0]);
        W3D_Scissor *scissor = NULL;
        if(w3ddata->offset[2]!=0)
            scissor = (W3D_Scissor *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[2]));
        w3d_swap_scissor_inplace(scissor);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_set_draw_region_w3d(bm, yoffset, scissor)));
        break;
    }
    case W3D_OP_SETDRAWREGIONWBM: {
        /* offset[0] = contexto, offset[1] = bm (W3D_Bitmap*), offset[2] = scissor. */
        W3D_Bitmap *bm = NULL;
        if(w3ddata->offset[1]!=0)
            bm = (W3D_Bitmap *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
        W3D_Scissor *scissor = NULL;
        if(w3ddata->offset[2]!=0)
            scissor = (W3D_Scissor *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[2]));
//        printf("[W3D] SETDRAWREGIONWBM off1=0x%08X bm=%p off2=0x%08X scissor=%p\n",
//               (unsigned)swap32(w3ddata->offset[1]), (void*)bm,
//               (unsigned)swap32(w3ddata->offset[2]), (void*)scissor);
//        if (bm) printf("[W3D]   bm w=%u h=%u bprow=%u dest=0x%08X fmt=%u\n",
//               (unsigned)bm->width, (unsigned)bm->height, (unsigned)bm->bprow,
//               (unsigned)(uintptr_t)bm->dest, (unsigned)bm->format);
        if (bm)
            w3d_swap_w3dbitmap_inplace(bm);
        if (scissor)
            w3d_swap_scissor_inplace(scissor);
//        printf("[W3D]   tras swap bm w=%u h=%u bprow=%u dest=0x%08X fmt=%u\n",
//               (unsigned)bm->width, (unsigned)bm->height, (unsigned)bm->bprow,
//               (unsigned)(uintptr_t)bm->dest, (unsigned)bm->format);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_set_draw_region_wbm(bm, scissor)));
        break;
    }
    case W3D_OP_SETDRAWREGIONTEXTURE: {
        /* offset[0] = contexto, offset[1] = texture (W3D_Texture*), offset[2] = scissor. */
        W3D_Texture *texture = NULL;
        if(w3ddata->offset[1]!=0)
            texture = (W3D_Texture *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
        W3D_Scissor *scissor = NULL;
        if(w3ddata->offset[2]!=0)
        {
            scissor = (W3D_Scissor *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[2]));
            w3d_swap_scissor_inplace(scissor);
        }
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_set_draw_region_texture(texture, scissor)));
        break;
    }
    case W3D_OP_SETBLENDMODE: {
        /* offset[0] = contexto, format[0] = srcfunc, format[1] = dstfunc. */
        ULONG srcfunc = swap32(w3ddata->format[0]);
        ULONG dstfunc = swap32(w3ddata->format[1]);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_set_blend_mode(srcfunc, dstfunc)));
        break;
    }
    case W3D_OP_SETCURRENTPEN: {
        /* offset[0] = contexto, format[0] = pen. */
        ULONG pen = swap32(w3ddata->format[0]);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_set_current_pen(pen)));
        break;
    }
    case W3D_OP_REQUESTMODE: {
        /* offset[0] = contexto, offset[1] = taglist (struct TagItem*). */
        struct TagItem *taglist = NULL;
        if(w3ddata->offset[1]!=0)
            taglist = (struct TagItem *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_request_mode(taglist)));
        break;
    }
    case W3D_OP_BESTMODEID: {
        /* offset[0] = contexto, offset[1] = taglist (struct TagItem*). */
        struct TagItem *taglist = NULL;
        if(w3ddata->offset[1]!=0)
            taglist = (struct TagItem *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_best_mode_id(taglist)));
        break;
    }
    case W3D_OP_GETDRIVERTEXFMTINFO: {
        /* offset[0] = contexto, format[0] = texfmt, format[1] = destfmt. */
        ULONG texfmt  = swap32(w3ddata->format[0]);
        ULONG destfmt = swap32(w3ddata->format[1]);
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS,
                                   swap32(w3d_get_driver_texfmt_info(&w3d_driver, texfmt, destfmt)));
        break;
    }
    case W3D_OP_QUEUERUN: {
        /* Reached only if the doorbell arrives through this dispatcher with no head in it, which
         * would mean a library older than this firmware. Run nothing: the ring is not ours to
         * guess at. The real path is w3d_ring_doorbell(), which takes the head from the register. */
        break;
    }
    case W3D_OP_DRAWBATCH: {
        /* Batch de primitivas sueltas (DrawTriangle/Line/Point) acumuladas por
         * el shim. offset[0] = contexto, offset[1] = array de W3D_Vertex en
         * scratch RTG, format[0] = nº de vértices, format[1] = textura,
         * format[2] = tipo de primitiva (TRIANGLES/LINES/POINTS). Todos los
         * vértices son del mismo tipo y textura (el shim flushea el batch
         * cuando cambian). Swap BE->LE y dibujar todos de una vez. */
        W3D_Vertex *verts = NULL;
        if(w3ddata->offset[1]!=0)
            verts = (W3D_Vertex *)rtg_hal_amiga_ptr(swap32(w3ddata->offset[1]));
        ULONG nverts = swap32(w3ddata->format[0]);
        /* La textura del batch es el handle que el shim manda en format[1]
         * (w3d_batch_flush: (uint32_t)(uintptr_t)bs->tex). bs->tex es el
         * espejo 68k (dirección Amiga, a menudo chipmem 0x00...), NO un
         * puntero host. Resolver el WT interno por cpu_ptr con
         * w3d_tex_from_cpu (igual que BINDTEXTURE), en vez de pasar por
         * rtg_hal_amiga_ptr + w3d_set_tex_states (que hace amiga_ptr_inv y
         * no cubre chipmem -> UseTex=FALSE -> gouraud sin textura, modo 't'
         * de Cow3D). */
        W3D_Texture *tex = w3d_tex_from_cpu(swap32(w3ddata->format[1]));
        ULONG prim = swap32(w3ddata->format[2]);
        ULONG n;
        /* Si el batch llega sin textura (tex=NULL), usar la textura bindeada
         * (CurrentTex[0]). MiniGL bindea con W3D_BindTexture y dibuja
         * triángulos con tex=NULL esperando que se use la bindeada. */
        if (tex == NULL)
            tex = w3d_ctx->CurrentTex[0];
        if (verts != NULL && nverts > 0) {
            for (n = 0; n < nverts; n++)
                w3d_swap_vertex_inplace(&verts[n]);
            w3d_set_tex_states(tex, prim);
            for (n = 0; n < nverts; n++)
                w3d_get_vertex(&verts[n]);
            w3d_draw_primitive();
        }
        {
            static int _ack;
            if (_ack < 6)
            {
                ++_ack;
                printf("[W3D] elems status write\n");
            }
        }
        rtg_hal_write_value_to_reg(REG_ZZ_W3D_STATUS, swap32(W3D_SUCCESS));
        {
            static int _ack2;
            if (_ack2 < 6)
            {
                ++_ack2;
                printf("[W3D] elems status written\n");
            }
        }
        break;
    }
    default:
        /* Opcode desconocido: ignorar. */
        break;
    }
    w3d_op_watch(op, w3d_op_t0);
    {
        /* One line per opcode of the first frame, with what the frame looks like after it: the
         * buffer is uniform turquoise by the time the present runs, and the core did paint, so
         * something in this sequence erases it. Whichever opcode drops the count to zero is the
         * one that does. */
        static uint32_t fb_ops;
        if (RIX3D_TRACE && op >= (uint16_t)W3D_OP_FLUSH && fb_ops < 14u)
        {
            char what[24];

            ++fb_ops;
            what[0] = 'o';
            what[1] = 'p';
            what[2] = '\0';
            {
                /* no snprintf habit here: the number is small and the point is the count */
                char num[8];
                uint32_t v = (uint32_t)op, k = 0u, d;
                do { num[k++] = (char)('0' + (v % 10u)); v /= 10u; } while (v != 0u && k < 8u);
                for (d = 0u; d < k; ++d) { what[2 + d] = num[k - 1u - d]; }
                what[2 + k] = '\0';
            }
            rix3d_report_fb(what);
        }
    }
}
