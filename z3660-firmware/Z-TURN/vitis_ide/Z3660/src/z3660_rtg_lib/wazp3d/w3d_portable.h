/*
 * w3d_portable.h - Capa W3D_* portable (API pública Warp3D) para la librería RTG
 *
 * Esqueleto de la capa de alto nivel W3D_* (Warp3D) portada del driver Amiga
 * (Z3660_Wazp3D/Wazp3D56.c) a la librería portable libz3660_rtg.a. La capa
 * W3D_* llama a SOFT3D_* DIRECTAMENTE (mismo proceso que el rasterizador),
 * NO por REG_ZZ_SOFT3D_OP.
 *
 * El driver Amiga escribe los opcodes W3D_* en REG_ZZ_W3D_OP y lee el resultado
 * de REG_ZZ_W3D_STATUS. Los argumentos variados de cada función W3D_* se pasan
 * por el struct W3DData en RTG_OFF_W3D_DATA (análogo a Soft3DData pero con más
 * campos).
 *
 * NOTA: este header se llama w3d_portable.h (no warp3d.h) porque en un
 * filesystem case-insensitive (macOS) warp3d.h colisionaría con Warp3D.h.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * GNU General Public License v3.0 or later
 *
 * El código deriva de Wazp3D (Alain Thellier) y del driver MNT ZZ9000.
 */
#ifndef W3D_PORTABLE_H_
#define W3D_PORTABLE_H_

#include <stdint.h>

#include "rtg_types.h"   /* ULONG, LONG, u8/u16/u32, FALSE */
#include "Warp3D.h"      /* structs W3D_* y constantes */
#include "Wazp3D.h"      /* struct state3D, point3D, Soft3DData, ... */

/* ---------------------------------------------------------------------------
 * Struct de datos compartido con el driver Amiga (análogo a Soft3DData pero
 * con más campos para los argumentos variados de las funciones W3D_*).
 * Vive en RTG_OFF_W3D_DATA. El driver escribe aquí los argumentos y el ARM los
 * lee (big-endian, hay que deshacer el swap como en Soft3DData).
 * ------------------------------------------------------------------------- */
#pragma pack(4)
struct W3DData {
    volatile uint32_t offset[8];  /* punteros a structs (Context, Texture, Vertex, etc.) */
    volatile uint32_t format[8];  /* valores enteros (formatos, flags, counts) */
    volatile uint16_t x[4];       /* valores 16-bit */
    volatile uint16_t y[4];
    volatile float    f[8];       /* valores float (fog, clearvalue, etc.) */
};
#pragma pack()

/* ---------------------------------------------------------------------------
 * Opcodes de la capa W3D_* (uno por función W3D_* portada). El driver escribe
 * estos valores en REG_ZZ_W3D_OP.
 * ------------------------------------------------------------------------- */
enum w3d_op {
    W3D_OP_CREATECONTEXT,
    W3D_OP_DESTROYCONTEXT,
    W3D_OP_SETSTATE,
    W3D_OP_GETSTATE,
    W3D_OP_SETFRONTFACE,
    W3D_OP_HINT,
    W3D_OP_CHECKDRIVER,
    W3D_OP_LOCKHARDWARE,
    W3D_OP_UNLOCKHARDWARE,
    W3D_OP_WAITIDLE,
    W3D_OP_CHECKIDLE,
    W3D_OP_QUERY,
    W3D_OP_GETTEXFMTINFO,
    W3D_OP_GETDRIVERSTATE,
    W3D_OP_GETDESTFMT,
    W3D_OP_QUERYDRIVER,
    W3D_OP_GETDRIVERS,
    W3D_OP_ALLOCTEXOBJ,
    W3D_OP_FREETEXOBJ,
    W3D_OP_RELEASETEXTURE,
    W3D_OP_FLUSHTEXTURES,
    W3D_OP_FREEALLTEXOBJ,
    W3D_OP_SETFILTER,
    W3D_OP_SETTEXENV,
    W3D_OP_SETWRAPMODE,
    W3D_OP_UPDATETEXIMAGE,
    W3D_OP_UPDATETEXSUBIMAGE,
    W3D_OP_UPLOADTEXTURE,
    W3D_OP_SETCHROMATESTBOUNDS,
    W3D_OP_BINDTEXTURE,
    W3D_OP_PINTEXTURE,
    W3D_OP_SETTEXTUREBLEND,
    W3D_OP_DRAWTRIANGLE,
    W3D_OP_DRAWTRIFAN,
    W3D_OP_DRAWTRISTRIP,
    W3D_OP_DRAWLINE,
    W3D_OP_DRAWPOINT,
    W3D_OP_DRAWLINESTRIP,
    W3D_OP_DRAWLINELOOP,
    W3D_OP_FLUSH,
    W3D_OP_FLUSHFRAME,
    W3D_OP_CLEARDRAWREGION,
    W3D_OP_SETALPHAMODE,
    W3D_OP_SETFOGPARAMS,
    W3D_OP_SETLOGICOP,
    W3D_OP_SETCOLORMASK,
    W3D_OP_SETPENMASK,
    W3D_OP_SETCURRENTCOLOR,
    W3D_OP_SETSCISSOR,
    W3D_OP_SETZCOMPAREMODE,
    W3D_OP_ALLOCZBUFFER,
    W3D_OP_FREEZBUFFER,
    W3D_OP_CLEARZBUFFER,
    W3D_OP_READZPIXEL,
    W3D_OP_READZSPAN,
    W3D_OP_WRITEZPIXEL,
    W3D_OP_WRITEZSPAN,
    W3D_OP_ALLOCSTENCILBUFFER,
    W3D_OP_CLEARSTENCILBUFFER,
    W3D_OP_FILLSTENCILBUFFER,
    W3D_OP_FREESTENCILBUFFER,
    W3D_OP_READSTENCILPIXEL,
    W3D_OP_READSTENCILSPAN,
    W3D_OP_SETSTENCILFUNC,
    W3D_OP_SETSTENCILOP,
    W3D_OP_SETWRITEMASK,
    W3D_OP_WRITESTENCILPIXEL,
    W3D_OP_WRITESTENCILSPAN,
    W3D_OP_DRAWTRIANGLEV,
    W3D_OP_DRAWTRIFANV,
    W3D_OP_DRAWTRISTRIPV,
    W3D_OP_VERTEXPOINTER,
    W3D_OP_TEXCOORDPOINTER,
    W3D_OP_COLORPOINTER,
    W3D_OP_SECONDARYCOLORPOINTER,
    W3D_OP_FOGCOORDPOINTER,
    W3D_OP_INTERLEAVEDARRAY,
    W3D_OP_DRAWARRAY,
    W3D_OP_DRAWELEMENTS,
    W3D_OP_CLEARBUFFERS,
    W3D_OP_SETPARAMETER,
    W3D_OP_SETDRAWREGION,
    W3D_OP_SETDRAWREGIONWBM,
    W3D_OP_SETDRAWREGIONTEXTURE,
    W3D_OP_SETBLENDMODE,
    W3D_OP_SETCURRENTPEN,
    W3D_OP_REQUESTMODE,
    W3D_OP_BESTMODEID,
    W3D_OP_GETDRIVERTEXFMTINFO,
    W3D_OP_SETPARAMS,
    W3D_OP_DRAWBATCH,   /* NUEVO: batch de primitivas sueltas (DrawTriangle/Line/Point) */
    /* Runs the command ring the library filled (w3d_queue.h). format[0] carries the head the
     * caller reached. Appended, so every existing value stays where it was. */
    W3D_OP_QUEUERUN,
    W3D_OP_NUM,
};

/* ---------------------------------------------------------------------------
 * Bitmap destino portable (equivalente al BitMap Amiga para el dibujado).
 * ------------------------------------------------------------------------- */
struct w3d_bitmap {
    void *data;         /* puntero a los datos del bitmap */
    int width;
    int height;
    int bprow;          /* bytes por fila */
    int depth;          /* profundidad en bits */
};

/* ---------------------------------------------------------------------------
 * AmigaOS-dependent services that the portable W3D_* layer needs. The
 * consumer (firmware or emulator) registers them with w3d_services_set(). If
 * not registered, dummies returning default values are used.
 * ------------------------------------------------------------------------- */
struct w3d_services {
    /* Returns the ModeID closest to width/height/depth (W3D_BestModeID). */
    ULONG (*best_mode_id)(ULONG width, ULONG height, ULONG depth);
    /* Returns the Amiga bitmap data (W3D_SetDrawRegion). */
    void *(*get_bitmap_data)(void *bm, int *width, int *height, int *bprow, int *depth);
    /* Fills a rectangle in the Amiga bitmap (W3D_ClearDrawRegion). */
    void (*fill_rect)(void *bm, int x, int y, int w, int h, ULONG color);
};

/* Registers the AmigaOS-dependent services table. */
void w3d_services_set(const struct w3d_services *svc);

/* Handler del dispatcher: despacha un opcode W3D_* (REG_ZZ_W3D_OP). */
void handle_w3d_op(uint16_t op);

/* The doorbell of the command ring: head in the upper half of the register (w3d_queue.h). */
void w3d_ring_doorbell(uint16_t head16);

/* Puntero al struct W3DData en la memoria RTG (RTG_OFF_W3D_DATA). Lo apunta el
 * dispatcher en rtg_reg_dispatch_init(). */
extern volatile struct W3DData *w3ddata;

#endif /* W3D_PORTABLE_H_ */
