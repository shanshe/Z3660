
/*
 * Wazp3D_w3regs.c - Shim for the Wazp3D driver that delegates the entire
 * W3D_* layer to the ARM firmware via the REG_ZZ_W3D_OP/STATUS registers and
 * the `W3DData` struct.
 *
 * It replaces the original W3D_* logic that ran on the 68k (Wazp3D56.c) with
 * a thin translator: each public W3D_* function writes its arguments into
 * `w3ddata` (shared RTG memory) and triggers the corresponding opcode by
 * writing to REG_ZZ_W3D_OP; the ARM side (warp3d.c + handle_w3d_op) performs the
 * work and returns the result via REG_ZZ_W3D_STATUS.
 *
 * Endianness: the 68k is big‑endian. The ARM reads the scalar fields of
 * `w3ddata` (offset[]/format[]/x[]/y[]) performing swap32/swap16, so here we
 * write them in native big‑endian (no swap). Structures passed BY POINTER
 * (W3D_Triangle, W3D_Scissor, W3D_Color, TagItem, …) are also written in
 * native big‑endian; the ARM converts them to little‑endian when reading (a
 * unified BE contract). The 68k never performs a swap – the ARM does it when
 * needed.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * The code is derived from Wazp3D (Alain Thellier) and the MNT ZZ9000 driver.
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <exec/semaphores.h>
#include <proto/exec.h>
#include <proto/expansion.h>
#include <proto/cybergraphics.h>
#include <proto/dos.h>
#include <stdarg.h>
#include <string.h>
#include <stddef.h>

#include <graphics/gfx.h>
#include <proto/graphics.h>

#include <cybergraphics/cybergraphics.h>   /* struct CyberModeNode + CYBR* */
#include <warp3d/Warp3D.h>
#include "../common/z3660_regs.h"

/* LBMI_BASEADDRESS: from the cybergraphx/cybergraphics.h header (0x84001007).
 * Defined locally to avoid pulling in the entire cybergraphx header. */
#ifndef LBMI_BASEADDRESS
#define LBMI_BASEADDRESS (0x84001007)
#endif

/* DISPLAYNAMELEN and INVALID_ID: the warp3d/Warp3D.h SDK does not define them
 * (they are only used). They are defined in the firmware's Warp3D.h. We set
 * them here. */
#ifndef DISPLAYNAMELEN
#define DISPLAYNAMELEN 32
#endif
#ifndef INVALID_ID
#define INVALID_ID (~0)
#endif

/* DEBUG_DSTR: enables DSTR debug (dump of W3D_* structs). Can be defined in
 * the Makefile for debugging. */
#define DEBUG_DSTR

/* SysBase: used by Wazp3D_lib.c (LibInit assigns exec). Normally defined in
 * Wazp3D.h, but we omit that include here (conflict with ExpansionBase from
 * proto/expansion.h). Defined locally. */
extern struct ExecBase *SysBase;

/* CyberGfxBase: required by GetBitMapAttr/LockBitMapTags (cybergraphics).
 * Previously defined in soft3d56.c (removed from the build). It is opened in
 * WAZP3D_Init. */
extern struct Library *CyberGfxBase;

/* GfxBase: needed by GetBitMapAttr (graphics.library). Opened in WAZP3D_Init. */
extern struct GfxBase *GfxBase;

/* ExpansionBase: required by FindConfigDev (open_w3d_shim searches for the Z3660).
 * Opened in WAZP3D_Init before open_w3d_shim() (as the original opened
 * expansion.library in OpenAmigaLibraries before open_soft3d56()). */
extern struct ExpansionBase *ExpansionBase;

#include "Wazp3D.h"
/* Forward declarations so that Wazp3D56.c (included below) can use the ARM
 * debug channel (dstr_hex/registers) instead of Libprintf (Amiga console). */
extern volatile uint32_t *registers;
void dstr_hex(void *regs, const char *tag, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e);
#include "Wazp3D56.c"

#if USE_BETA21_SOFT3D==0
volatile UBYTE* z3660_regs;

UBYTE Wazp3DPrefsName[]  ={PREFSNAME};
BPTR  Wazp3DPrefsNameTag =(BPTR) Wazp3DPrefsName;
struct memory3D *firstME=NULL;        /* Tracked memory-allocation            */
struct WAZP3D_texture *DebugWT=NULL;

/* --- Acceso a los registros de la tarjeta ---
 * Definicion local (reemplaza a soft3d56.c cuando se corta el Makefile).
 * open_w3d_shim() la inicializa. */
volatile uint32_t *registers;
#define ZZ_REGS_WRITE(b, c) do{registers[(b)>>2]=c;}while(0)
#define ZZ_REGS_READ(b) registers[(b)>>2]

/* struct W3DData: resides at RTG_OFF_W3D_DATA (0x04100000). Mirrors the
 * structure used by the firmware in w3d_portable.h. The 68k writes it in
 * big‑endian; the ARM swaps as needed. */
#pragma pack(4)
struct W3DData {
    volatile uint32_t offset[8];  /* punteros a structs */
    volatile uint32_t format[8];  /* valores enteros */
    volatile uint16_t x[4];
    volatile uint16_t y[4];
    volatile float    f[8];
};
#pragma pack()
static volatile struct W3DData *w3ddata;

/* Shared buffer where the 68k copies structs passed BY POINTER
 * (W3D_Triangle, W3D_Scissor, TagItem, arrays, etc.). The ARM reads them from
 * here. This area does NOT collide with staging or texture memory (see skill). */
#define W3D_OFF_SCRATCH_68K 0x00680000u
#define W3D_SCRATCH_SIZE    0x00400000u  /* 4 MB of scratch for structs/arrays */

/* Sub‑buffers inside the scratch zone (0x00680000 + 4 MiB). */
#define W3D_SCRATCH_TAGS    (W3D_OFF_SCRATCH_68K + 0x00000u)   /* TagItem array (AllocTexObj) */
#define W3D_SCRATCH_IMG     (W3D_OFF_SCRATCH_68K + 0x01000u)   /* texture image copied to RTG */
#define W3D_SCRATCH_IMG_CAP (256u * 1024u)                     /* max texture: 256x256x4 = 256 KB */
#define W3D_SCRATCH_TEX     (W3D_OFF_SCRATCH_68K + 0x42000u)   /* temporary structs (color/scissor) */
#define W3D_SCRATCH_VTX     (W3D_OFF_SCRATCH_68K + 0x44000u)   /* W3D_Vertex array for TriFan/TriStrip/Lines */
#define W3D_SCRATCH_VTX_MAX (16u * 1024u)                      /* max vertices per primitive */
/* Array buffers for vertex arrays (T5). Each dedicated to avoid overlap. */
#define W3D_SCRATCH_WBM     (W3D_OFF_SCRATCH_68K + 0x94000u)  /* temporary W3D_Bitmap (SetDrawRegion/CreateContext) */
#define W3D_SCRATCH_ARRAY_V  (W3D_OFF_SCRATCH_68K + 0x84000u)  /* vertex array (256 KB) */
#define W3D_SCRATCH_ARRAY_T  (W3D_OFF_SCRATCH_68K + 0x88000u)  /* texcoord array (256 KB) */
#define W3D_SCRATCH_ARRAY_C  (W3D_OFF_SCRATCH_68K + 0x8C000u)  /* color array (256 KB) */
#define W3D_SCRATCH_ARRAY_I  (W3D_OFF_SCRATCH_68K + 0x90000u)  /* index array (256 KB) */
#define W3D_ARRAY_CAP        (256u * 1024u)
#define W3D_SCRATCH_PARAMS   (W3D_OFF_SCRATCH_68K + 0x98000u)  /* WAZP3D_parameters struct (prefs) */

/* Batch buffer for loose primitives (DrawTriangle/Line/Point). The shim
 * accumulates W3D_Vertex of the same type and texture here and sends them to the
 * ARM in a single DRAWBATCH opcode (one round‑trip instead of one per
 * primitive). It is stored PER CONTEXT (multi‑app): each context has its own
 * slot so one app does not overwrite another's vertices. Uses the free hole
 * 0x48000..0x84000. */
#define W3D_SCRATCH_BATCH_BASE (W3D_OFF_SCRATCH_68K + 0x48000u)
#define W3D_SCRATCH_BATCH_CAP  0xF000u   /* 60 KB per context (~1000 vertices) */

/* Texture image buffer PER CONTEXT (multi‑app). With two apps each copies its
 * texture to the SAME W3D_SCRATCH_IMG, overwriting each other. Each context
 * receives its own 256 KB slot in the free high zone of the scratch (4 MiB
 * total). The context slot is the index in tex_meta_ctx (ctx_handle_slot). */
#define W3D_SCRATCH_IMG_BASE (W3D_OFF_SCRATCH_68K + 0x100000u)

/* Local shim table: maps the W3D_Texture* returned by the ARM to texture
 * information (dimensions/format), needed to copy `teximage` (68k RAM) to the
 * RTG zone with the exact size. The ARM cannot read 68k RAM.
 * Stored PER CONTEXT (multi‑app): each context has its own table, so one app
 * does not overwrite another's metadata. */
#define MAX_W3D_TEXTURES 64
/* Limit of simultaneous contexts (multi-app Warp3D). The ARM allocates
 * dynamically; the driver limits to MAX_W3D_CTX to not exhaust the RTG heap. */
#define MAX_W3D_CTX 4
struct w3d_tex_meta {
    W3D_Texture *tex;          /* 68k mirror texture returned to miniGL (readable) */
    W3D_Texture *tex_arm;      /* real handle in the ARM (firmware) for the calls */
    ULONG width, height;
    ULONG format;        /* W3D_ATO_FORMAT (bytes per pix) */
};
struct w3d_tex_meta_ctx {
    uint32_t ctx_handle;          /* context handle (ARM address) */
    struct w3d_tex_meta meta[MAX_W3D_TEXTURES];
};
static struct w3d_tex_meta_ctx tex_meta_ctx[MAX_W3D_CTX];

/* Mirror textures in 68k RAM (readable by miniGL). The ARM does not share
 * CPURAM with the 68k, so the shim keeps a real W3D_Texture struct in 68k
 * memory (with correct texwidth/texheight) and returns it to the app. The real
 * ARM handle is stored in tex_arm for firmware calls (Bind/Update/Draw...).
 * MAX_W3D_CTX * MAX_W3D_TEXTURES. */
#define MAX_W3D_TEX_ARM (MAX_W3D_CTX * MAX_W3D_TEXTURES)
static W3D_Texture w3d_tex_mirror[MAX_W3D_TEX_ARM];
static W3D_Texture *w3d_tex_arm[MAX_W3D_TEX_ARM];   /* real ARM handle per mirror slot */
static int w3d_tex_mirror_used[MAX_W3D_TEX_ARM];

/* Allocates a free 68k mirror slot and returns its pointer (or NULL). */
static W3D_Texture *w3d_tex_mirror_alloc(void)
{
    int i;
    for (i = 0; i < MAX_W3D_TEX_ARM; i++)
        if (!w3d_tex_mirror_used[i]) {
            memset(&w3d_tex_mirror[i], 0, sizeof(w3d_tex_mirror[i]));
            w3d_tex_mirror_used[i] = 1;
            w3d_tex_arm[i] = NULL;
            return &w3d_tex_mirror[i];
        }
    return NULL;
}

/* Mirror slot to which a 68k pointer belongs (or -1). */
static int w3d_tex_mirror_slot(W3D_Texture *tex)
{
    int i;
    for (i = 0; i < MAX_W3D_TEX_ARM; i++)
        if (w3d_tex_mirror_used[i] && &w3d_tex_mirror[i] == tex)
            return i;
    return -1;
}

/* Translates a 68k pointer (mirror) to the real ARM handle, or leaves it as-is
 * if it is not a mirror (e.g. the pointer arrives raw). Used before w3d_set_offset
 * in the texture calls so the ARM receives ITS handle. */
static W3D_Texture *w3d_tex_to_arm(W3D_Texture *tex)
{
    int s;
    if (tex == NULL) return NULL;
    s = w3d_tex_mirror_slot(tex);
    if (s >= 0 && w3d_tex_arm[s] != NULL)
        return w3d_tex_arm[s];
    return tex;
}

/* Returns the texture metadata table of the given context (creates it if it
 * does not exist). */
static struct w3d_tex_meta *w3d_tex_meta_table(uint32_t ctx_handle)
{
    int i;
    for (i = 0; i < MAX_W3D_CTX; i++)
        if (tex_meta_ctx[i].ctx_handle == ctx_handle)
            return tex_meta_ctx[i].meta;
    for (i = 0; i < MAX_W3D_CTX; i++)
        if (tex_meta_ctx[i].ctx_handle == 0) {
            memset(&tex_meta_ctx[i], 0, sizeof(tex_meta_ctx[i]));
            tex_meta_ctx[i].ctx_handle = ctx_handle;
            return tex_meta_ctx[i].meta;
        }
    return NULL;   /* no free slot */
}

/* Context index (0..MAX_W3D_CTX-1) for per-context buffers. Matches the
 * tex_meta_ctx slot. If the context is not registered, the first free slot is
 * assigned (important: this is called BEFORE AllocTexObj registers the context
 * in tex_meta_ctx, so it must be registered here so each app uses a different
 * image slot). */
static uint32_t ctx_handle_slot(uint32_t ctx_handle)
{
    int i;
    for (i = 0; i < MAX_W3D_CTX; i++)
        if (tex_meta_ctx[i].ctx_handle == ctx_handle)
            return (uint32_t)i;
    /* Not registered: assign the first free slot and register it. */
    for (i = 0; i < MAX_W3D_CTX; i++)
        if (tex_meta_ctx[i].ctx_handle == 0) {
            memset(&tex_meta_ctx[i], 0, sizeof(tex_meta_ctx[i]));
            tex_meta_ctx[i].ctx_handle = ctx_handle;
            return (uint32_t)i;
        }
    return 0;
}

/* Bytes per pixel of a W3D texture format (according to W3D_ATO_FORMAT). */
static ULONG w3d_bytes_per_pix(ULONG fmt)
{
    switch (fmt) {
    case W3D_CHUNKY:   /* 8-bit */
    case W3D_A8:
    case W3D_L8:
    case W3D_I8:       return 1;
    case W3D_A1R5G5B5:
    case W3D_R5G6B5:
    case W3D_A4R4G4B4: return 2;
    case W3D_R8G8B8:   return 3;
    case W3D_A8R8G8B8:
    case W3D_R8G8B8A8:
    case W3D_L8A8:     return 4;
    default:           return 4;
    }
}

/* Registra/encuentra las metadatos de una textura (por su puntero W3D_Texture*)
 * en la tabla del contexto dado. */
static struct w3d_tex_meta *w3d_tex_meta_get(uint32_t ctx_handle, W3D_Texture *tex)
{
    struct w3d_tex_meta *table = w3d_tex_meta_table(ctx_handle);
    int i;
    if (!table) return NULL;
    for (i = 0; i < MAX_W3D_TEXTURES; i++)
        if (table[i].tex == tex) return &table[i];
    for (i = 0; i < MAX_W3D_TEXTURES; i++)
        if (table[i].tex == NULL) { table[i].tex = tex; return &table[i]; }
    return NULL;   /* sin espacio */
}

/* Copia la imagen de la textura (RAM 68k) al buffer RTG del contexto dado y
 * devuelve su dirección Amiga. El ARM la lee de ahí (RTG es visible por ambos).
 * Cada contexto tiene SU PROPIO buffer de imagen de textura (multi-app), para
 * que una app no pise la textura de otra. */
static uint32_t w3d_copy_tex_image_to_rtg(uint32_t ctx_handle, const void *img_68k,
                                          ULONG width, ULONG height, ULONG format)
{
    uint32_t base = (uint32_t)registers;
    void *dst;
    ULONG bpp = w3d_bytes_per_pix(format);
    ULONG nbytes = width * height * bpp;
    if (nbytes > W3D_SCRATCH_IMG_CAP) nbytes = W3D_SCRATCH_IMG_CAP;
    dst = (void *)(base + W3D_SCRATCH_IMG_BASE + ctx_handle_slot(ctx_handle) * W3D_SCRATCH_IMG_CAP);
    if (img_68k != NULL) memcpy(dst, img_68k, nbytes);
    return (uint32_t)(base + W3D_SCRATCH_IMG_BASE + ctx_handle_slot(ctx_handle) * W3D_SCRATCH_IMG_CAP);
}

/* Opcodes W3D_* (deben coincidir con el enum w3d_op del firmware). */
enum w3d_op {
    W3D_OP_CREATECONTEXT, W3D_OP_DESTROYCONTEXT, W3D_OP_SETSTATE, W3D_OP_GETSTATE,
    W3D_OP_SETFRONTFACE, W3D_OP_HINT, W3D_OP_CHECKDRIVER, W3D_OP_LOCKHARDWARE,
    W3D_OP_UNLOCKHARDWARE, W3D_OP_WAITIDLE, W3D_OP_CHECKIDLE, W3D_OP_QUERY,
    W3D_OP_GETTEXFMTINFO, W3D_OP_GETDRIVERSTATE, W3D_OP_GETDESTFMT, W3D_OP_QUERYDRIVER,
    W3D_OP_GETDRIVERS, W3D_OP_ALLOCTEXOBJ, W3D_OP_FREETEXOBJ, W3D_OP_RELEASETEXTURE,
    W3D_OP_FLUSHTEXTURES, W3D_OP_FREEALLTEXOBJ, W3D_OP_SETFILTER, W3D_OP_SETTEXENV,
    W3D_OP_SETWRAPMODE, W3D_OP_UPDATETEXIMAGE, W3D_OP_UPDATETEXSUBIMAGE,
    W3D_OP_UPLOADTEXTURE, W3D_OP_SETCHROMATESTBOUNDS, W3D_OP_BINDTEXTURE,
    W3D_OP_PINTEXTURE, W3D_OP_SETTEXTUREBLEND, W3D_OP_DRAWTRIANGLE, W3D_OP_DRAWTRIFAN,
    W3D_OP_DRAWTRISTRIP, W3D_OP_DRAWLINE, W3D_OP_DRAWPOINT, W3D_OP_DRAWLINESTRIP,
    W3D_OP_DRAWLINELOOP, W3D_OP_FLUSH, W3D_OP_FLUSHFRAME, W3D_OP_CLEARDRAWREGION,
    W3D_OP_SETALPHAMODE, W3D_OP_SETFOGPARAMS, W3D_OP_SETLOGICOP, W3D_OP_SETCOLORMASK,
    W3D_OP_SETPENMASK, W3D_OP_SETCURRENTCOLOR, W3D_OP_SETSCISSOR, W3D_OP_SETZCOMPAREMODE,
    W3D_OP_ALLOCZBUFFER, W3D_OP_FREEZBUFFER, W3D_OP_CLEARZBUFFER, W3D_OP_READZPIXEL,
    W3D_OP_READZSPAN, W3D_OP_WRITEZPIXEL, W3D_OP_WRITEZSPAN, W3D_OP_ALLOCSTENCILBUFFER,
    W3D_OP_CLEARSTENCILBUFFER, W3D_OP_FILLSTENCILBUFFER, W3D_OP_FREESTENCILBUFFER,
    W3D_OP_READSTENCILPIXEL, W3D_OP_READSTENCILSPAN, W3D_OP_SETSTENCILFUNC,
    W3D_OP_SETSTENCILOP, W3D_OP_SETWRITEMASK, W3D_OP_WRITESTENCILPIXEL,
    W3D_OP_WRITESTENCILSPAN, W3D_OP_DRAWTRIANGLEV, W3D_OP_DRAWTRIFANV,
    W3D_OP_DRAWTRISTRIPV, W3D_OP_VERTEXPOINTER, W3D_OP_TEXCOORDPOINTER,
    W3D_OP_COLORPOINTER, W3D_OP_SECONDARYCOLORPOINTER, W3D_OP_FOGCOORDPOINTER,
    W3D_OP_INTERLEAVEDARRAY, W3D_OP_DRAWARRAY, W3D_OP_DRAWELEMENTS, W3D_OP_CLEARBUFFERS,
    W3D_OP_SETPARAMETER, W3D_OP_SETDRAWREGION, W3D_OP_SETDRAWREGIONWBM,
    W3D_OP_SETDRAWREGIONTEXTURE, W3D_OP_SETBLENDMODE, W3D_OP_SETCURRENTPEN,
    W3D_OP_REQUESTMODE, W3D_OP_BESTMODEID, W3D_OP_GETDRIVERTEXFMTINFO,
    W3D_OP_SETPARAMS, W3D_OP_DRAWBATCH, W3D_OP_NUM
};

#endif /* USE_BETA21_SOFT3D==0 */

#ifdef DEBUG_DSTR
/* --- Debug Helpers --- */
/* Formatea un uint32 como decimal (sin ceros) en dst. Devuelve la longitud.
 * stdio-free: no usamos vsprintf/sprintf para no arrastrar libnix stdio
 * (que referencia `exit` y rompe el link con -noixemul sin -lc). */
static int fmt_u32(char *dst, uint32_t v)
{
    char tmp[12];
    int len = 0, i;
    if (v == 0) { dst[0] = '0'; return 1; }
    while (v) { tmp[len++] = (char)('0' + v % 10); v /= 10; }
    for (i = 0; i < len; i++) dst[i] = tmp[len - 1 - i];
    return len;
}

/* Formatea un uint32 como hex de 8 digitos (mayusculas) en dst. Fijo 8. */
static int fmt_hex(char *dst, uint32_t v)
{
    static const char hexd[] = "0123456789ABCDEF";
    int i;
    for (i = 7; i >= 0; i--) { dst[i] = hexd[v & 0xF]; v >>= 4; }
    return 8;
}

/* Envia un string de debug al ARM (canal serial) via REG_ZZ_DEBUG. Copiado de
 * usb/z3660_usb_device.c (dstr), ya probado en otros drivers. El ARM lo imprime
 * por su serial ([ARM Debug]). No depende de kprintf (limitado y poco fiable en
 * este contexto). El string se copia a un buffer estatico (sin stdio) para que
 * el build con -noixemul enlace sin libnix stdio. */
static void dstr(void *regs, const char *msg)
{
    static char arm_message[128];
    char *p = arm_message;
    int n = 0;
    static int initialized = 0;

    if (!initialized) {
        *((volatile uint32_t *)((uint8_t *)regs + REG_ZZ_DEBUG)) = 0xDB600001;
        initialized = 1;
    }

    /* Copiar el string (con salto de linea y terminador) al buffer estatico. */
    if (msg != NULL)
        while (*msg && n < (int)sizeof(arm_message) - 2) {
            *p++ = *msg++;
            n++;
        }
    *p++ = '\0';

    /* Coherencia de cache: el ARM debe ver el string en memoria. */
    {
        ULONG msg_len = (ULONG)(p - arm_message);
        CachePreDMA((APTR)arm_message, &msg_len, 0);
        *((volatile uint32_t *)((uint8_t *)regs + REG_ZZ_DEBUG)) = (ULONG)arm_message;
        CachePostDMA((APTR)arm_message, &msg_len, 0);
    }
}

/* DEBUG: imprime un tag y hasta 5 words hex por el canal serial del ARM
 * (REG_ZZ_DEBUG). stdio-free, igual que dstr(). Para trazar punteros de
 * arrays que se envian al ARM y ver si se traducen bien. */
void dstr_hex(void *regs, const char *tag, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e)
{
    static char arm_message[112];
    char *p = arm_message;
    uint32_t vals[5];
    int n, k;
    static int initialized = 0;

    vals[0] = a; vals[1] = b; vals[2] = c; vals[3] = d; vals[4] = e;

    if (!initialized) {
        *((volatile uint32_t *)((uint8_t *)regs + REG_ZZ_DEBUG)) = 0xDB600001;
        initialized = 1;
    }

    while (*tag) *p++ = *tag++;
    for (k = 0; k < 5; k++) {
        *p++ = ' ';
        memcpy(p, "0x", 2); p += 2;
        n = fmt_hex(p, vals[k]); p += n;
    }
    memcpy(p, "\n\0", 3); p += 3;

    /* Coherencia de cache: el ARM debe ver el string en memoria. */
    {
        ULONG msg_len = (ULONG)(p - arm_message);
        CachePreDMA((APTR)arm_message, &msg_len, 0);
        *((volatile uint32_t *)((uint8_t *)regs + REG_ZZ_DEBUG)) = (ULONG)arm_message;
        CachePostDMA((APTR)arm_message, &msg_len, 0);
    }
}
#endif

#if USE_BETA21_SOFT3D==0
static uint32_t w3d_op_via_reg(uint16_t op)
{
    /* Cache flush of the W3DData struct (and scratch) to the ARM before
     * firing the opcode: the original soft3d does CachePostDMA over the
     * shared structs. Without this, the ARM reads old physical memory (zeros)
     * → query=0 (NOT_SUPPORTED everywhere), bm=0 (CreateContext crashes). */
    {
        ULONG len = (ULONG)sizeof(struct W3DData);
        CachePostDMA((CONST_APTR)w3ddata, &len, 0);
    }
    ZZ_REGS_WRITE(REG_ZZ_W3D_OP, op);
    /* The ARM writes the result in REG_ZZ_W3D_STATUS; invalidate the cache
     * so the 68k read sees the updated value. */
    {
        ULONG len = 4;
        CachePreDMA((CONST_APTR)(registers + (REG_ZZ_W3D_STATUS >> 2)), &len, 0);
    }
    {
        uint32_t st = ZZ_REGS_READ(REG_ZZ_W3D_STATUS);
        return st;
    }
}

static void w3d_set_offset(unsigned i, uint32_t addr) { w3ddata->offset[i]=addr; }
static void w3d_set_format(unsigned i, uint32_t v)    { w3ddata->format[i]=v; }

/* Address of a struct/array inside the scratch zone (in RTG memory, visible
 * by the ARM). Returns the Amiga address (RTG offset + base) and the host
 * pointer (base + offset) to write to it. */
static uint32_t w3d_scratch_addr(unsigned byte_offset, void **host)
{
    uint32_t base = (uint32_t)registers;   /* cd_BoardAddr (base de la tarjeta) */
    *host = (void *)(base + W3D_OFF_SCRATCH_68K + byte_offset);
    return (base + W3D_OFF_SCRATCH_68K + byte_offset);
}

void open_w3d_shim(void)
{
    struct ConfigDev *cd = NULL;
    /* Mismo mecanismo que open_soft3d56(): buscar la tarjeta. */
    if ((cd = (struct ConfigDev *)FindConfigDev(cd, 0x144B, 0x1)))
        registers = (uint32_t *)(cd->cd_BoardAddr);
    else
        registers = (uint32_t *)0x10000000;   /* fallback */
    w3ddata = (volatile struct W3DData *)(((uint32_t)registers) + 0x04100000u);
    memset((void *)w3ddata, 0, sizeof(struct W3DData));
}

/* ===========================================================================
 * T2 - Texturas
 * ========================================================================= */

/* Contexto global: lo guarda W3D_CreateContext (delegado en el ARM). Como el
 * ARM usa un contexto global estático, el valor es opaco (0 es válido). */
static uint32_t w3d_ctx_amiga;

/* MiniGL (y otras apps) escriben DIRECTAMENTE en el struct W3D_Context
 * (VertexPointer, TexCoordPointer, ColorPointer, CurrentTex...) sin llamar
 * W3D_VertexPointer/TexCoordPointer/ColorPointer (ver Wazp3D56.c GetPoint:
 * "MiniGL bug = it dont use W3D_VertexPointer & W3D_TexCoordPointer &
 * W3D_ColorPointer"). El contexto ARM vive en RAM RTG (0x1C300000, accesible
 * por el 68k via la ventana Zorro + MMU), pero su layout difiere del
 * W3D_Context del API (sin los campos AmigaOS) y el 68k lo escribe en
 * big-endian mientras el ARM lee little-endian. Por eso el shim devuelve un
 * ESPEJO del W3D_Context en RAM 68k (AllocMem) que MiniGL puede escribir en
 * su formato nativo; el handle ARM se guarda en el campo `driver` (offset 0)
 * del espejo. Cada funcion W3D_* traduce el espejo -> handle ARM con
 * w3d_ctx_arm(). */
static W3D_Context *w3d_ctx_mirror[MAX_W3D_CTX];

/* Traduce el puntero del espejo 68k (que MiniGL ve) al handle ARM real.
 *
 * El valor devuelto es un HANDLE OPACO de 32 bits, no un puntero que el 68k
 * vaya a dereferenciar: el 68k solo lo guarda en `driver` y lo reenvía por
 * `offset[0]`. El ARM lo emitió con rtg_hal_amiga_ptr_inv(ctx) y lo consume
 * con rtg_hal_amiga_ptr(handle) al recibirlo (funciones inversas), así que el
 * handle sobrevive el viaje en ambas plataformas:
 *  - Firmware: ptr_inv es identidad -> el handle es la física ARM (0x1C...).
 *  - fs-uae:   ptr_inv traduce -> el handle es la dirección Amiga (0x54...),
 *    y rtg_hal_amiga_ptr lo traduce al puntero host de 64 bits al recibirlo. */
static uint32_t w3d_ctx_arm(W3D_Context *context)
{
    if (context == NULL) return 0;
    return (uint32_t)(uintptr_t)context->driver;
}

/* Limit of simultaneous contexts (multi-app Warp3D). The ARM allocates
 * dynamically; the driver limits to MAX_W3D_CTX to not exhaust the RTG heap. */
static int w3d_ctx_count = 0;

/* Semaphore that serializes access to w3ddata between tasks. `w3ddata` is a
 * GLOBAL shared struct: one task writes its args in offset[]/format[], gets
 * descheduled, another task writes its own, and the first fires the op -> the
 * ARM reads mixed args (race condition, intermittent crash with 2 apps).
 * Each public W3D_* function takes W3D_LOCK() after '{' and releases
 * W3D_UNLOCK() after w3d_op_via_reg / before each return. */
static struct SignalSemaphore Wazp3D_sem;
#define W3D_LOCK()   ObtainSemaphore(&Wazp3D_sem)
#define W3D_UNLOCK() ReleaseSemaphore(&Wazp3D_sem)

/* Vertex arrays state (T5): the shim stores the 68k pointer of each array and
 * copies it to RTG on each DrawElements/DrawArray (the ARM does not read the
 * 68k RAM). Stored PER CONTEXT (multi-app): each context has its own array
 * pointers, so one app does not overwrite another's. */
struct w3d_arr_state {
    uint32_t ctx_handle;          /* context handle (ARM address) */
    void *vertex_ptr;
    int   vertex_stride;
    ULONG vertex_mode;
    void *texcoord_ptr;
    int   texcoord_stride;
    int   texcoord_off_v, texcoord_off_w;
    ULONG texcoord_flags;
    void *color_ptr;
    int   color_stride;
    ULONG color_mode;
};
static struct w3d_arr_state arr_state[MAX_W3D_CTX];

/* Loose primitives batch state (DrawTriangle/Line/Point). Accumulates
 * W3D_Vertex of the same type and texture; flushed to the ARM in a single
 * DRAWBATCH opcode when the type/texture changes, the buffer fills up, or in
 * W3D_Flush/FlushFrame. PER CONTEXT (multi-app). */
struct w3d_batch_state {
    uint32_t ctx_handle;      /* context handle (ARM address) */
    ULONG nverts;             /* accumulated vertices */
    ULONG primitive;          /* type (TRIANGLES/LINES/POINTS) */
    W3D_Texture *tex;         /* batch texture (or NULL) */
    W3D_Texture *cur_tex;     /* current SetTexEnv texture (MiniGL draws with tex=NULL) */
    uint32_t buf_off;         /* RTG offset of the vertex buffer */
};
static struct w3d_batch_state batch_state[MAX_W3D_CTX];

/* Returns the batch state of the given context (creates it if it does not exist). */
static struct w3d_batch_state *w3d_batch_state_get(uint32_t ctx_handle)
{
    int i;
    for (i = 0; i < MAX_W3D_CTX; i++)
        if (batch_state[i].ctx_handle == ctx_handle)
            return &batch_state[i];
    for (i = 0; i < MAX_W3D_CTX; i++)
        if (batch_state[i].ctx_handle == 0) {
            memset(&batch_state[i], 0, sizeof(batch_state[i]));
            batch_state[i].ctx_handle = ctx_handle;
            batch_state[i].buf_off = W3D_SCRATCH_BATCH_BASE + (uint32_t)i * W3D_SCRATCH_BATCH_CAP;
            return &batch_state[i];
        }
    return NULL;   /* sin slot libre */
}

/* Flushea el batch pendiente al ARM en un solo opcode DRAWBATCH. */
static void w3d_batch_flush(struct w3d_batch_state *bs)
{
    uint32_t base = (uint32_t)registers;
    if (bs == NULL || bs->nverts == 0)
        return;
    w3d_set_offset(0, bs->ctx_handle);
    w3d_set_offset(1, base + bs->buf_off);
    w3d_set_format(0, bs->nverts);
    w3d_set_format(1, (uint32_t)(uintptr_t)bs->tex);
    w3d_set_format(2, bs->primitive);
    w3d_op_via_reg(W3D_OP_DRAWBATCH);
    bs->nverts = 0;
}

/* Adds a vertex to the context batch. If the type/texture changes or the
 * buffer fills up, flush first. Returns W3D_SUCCESS or error. */
static ULONG w3d_batch_add(uint32_t ctx_handle, ULONG primitive,
                           W3D_Texture *tex, const W3D_Vertex *v)
{
    struct w3d_batch_state *bs = w3d_batch_state_get(ctx_handle);
    uint32_t base = (uint32_t)registers;
    W3D_Vertex *dst;
    if (bs == NULL) return W3D_NOMEMORY;
    /* Type or texture change -> flush the previous batch. */
    if (bs->nverts > 0 && (bs->primitive != primitive || bs->tex != tex))
        w3d_batch_flush(bs);
    /* Buffer full -> flush. */
    if (bs->nverts >= (W3D_SCRATCH_BATCH_CAP / sizeof(W3D_Vertex)))
        w3d_batch_flush(bs);
    dst = (W3D_Vertex *)(void *)(base + bs->buf_off + bs->nverts * sizeof(W3D_Vertex));
    *dst = *v;
    bs->nverts++;
    bs->primitive = primitive;
    bs->tex = tex;
    return W3D_SUCCESS;
}

/* Returns the arrays state of the given context (creates it if it does not exist). */
static struct w3d_arr_state *w3d_arr_state_get(uint32_t ctx_handle)
{
    int i;
    for (i = 0; i < MAX_W3D_CTX; i++)
        if (arr_state[i].ctx_handle == ctx_handle)
            return &arr_state[i];
    for (i = 0; i < MAX_W3D_CTX; i++)
        if (arr_state[i].ctx_handle == 0) {
            memset(&arr_state[i], 0, sizeof(arr_state[i]));
            arr_state[i].ctx_handle = ctx_handle;
            return &arr_state[i];
        }
    return NULL;   /* sin slot libre */
}

/* Context index (slot) in arr_state, or -1 if it does not exist. */
static int w3d_arr_slot_of(uint32_t ctx_handle)
{
    int i;
    for (i = 0; i < MAX_W3D_CTX; i++)
        if (arr_state[i].ctx_handle == ctx_handle)
            return i;
    return -1;
}

/* RTG offset of the context index buffer. Each context has its own buffer so
 * one app does not overwrite or corrupt another's indices (the ARM swaps the
 * buffer in-place). Reuses the V/T/C array zone (0x84000..0x90000, 64 KB),
 * which is NO LONGER used to copy arrays (the ARM reads the CPU RAM directly);
 * only ARRAY_I was used for indices. Each slot is 16 KB (max 4096 ULONG indices). */
#define W3D_SCRATCH_ARR_I_BASE (W3D_OFF_SCRATCH_68K + 0x84000u)
#define W3D_SCRATCH_ARR_I_CAP 0x4000u   /* 16 KB por contexto */
static uint32_t w3d_idx_buf_off(uint32_t ctx_handle)
{
    int slot = w3d_arr_slot_of(ctx_handle);
    if (slot < 0) slot = 0;   /* no slot: use 0 (default behavior) */
    return (W3D_SCRATCH_ARR_I_BASE + (uint32_t)slot * W3D_SCRATCH_ARR_I_CAP);
}

/* Copies a small struct (W3D_Color, W3D_Scissor, ...) from the 68k to the RTG
 * zone and returns its Amiga address. The ARM reads it and converts BE->LE. */
static uint32_t w3d_copy_struct_to_rtg(const void *src_68k, size_t size)
{
    uint32_t base = (uint32_t)registers;
    void *dst = (void *)(base + W3D_SCRATCH_TEX);
    if (src_68k != NULL) memcpy(dst, src_68k, size);
    return (base + W3D_SCRATCH_TEX);
}

W3D_Texture *W3D_AllocTexObj(W3D_Context *context, ULONG *error, struct TagItem *ATOTags)
{
    W3D_LOCK();
    uint32_t img_amiga = 0;
    ULONG width = 0, height = 0, format = W3D_R8G8B8;
    ULONG n;
    struct TagItem *t;
    W3D_Texture *cpu;
    ULONG err = W3D_SUCCESS;

    /* Buscar IMAGE/WIDTH/HEIGHT/FORMAT en los tags originales del 68k. */
    for (t = ATOTags; t && t->ti_Tag != TAG_DONE; t++) {
        if (t->ti_Tag == W3D_ATO_IMAGE) img_amiga = t->ti_Data;
        if (t->ti_Tag == W3D_ATO_WIDTH)  width  = t->ti_Data;
        if (t->ti_Tag == W3D_ATO_HEIGHT) height = t->ti_Data;
        if (t->ti_Tag == W3D_ATO_FORMAT) format = t->ti_Data;
    }
#if 0 //def DEBUG_DSTR
    {
        static int _atn=0;
        if (_atn<200) { _atn++;
            dstr_hex((void *)registers, "[ATO] w= h= fmt= img=",
                (uint32_t)width, (uint32_t)height, (uint32_t)format,
                (uint32_t)img_amiga, 0);
        }
    }
#endif

    /* Modelo SOFT3D 1: el struct W3D_Texture vive en CPURAM (estable, nativo
     * 68k), propiedad del 68k. Se aloca con AllocMem (persistente hasta
     * FreeTexObj) y se rellena en BE para que miniGL lo lea. El puntero
     * devuelto a miniGL es ESTABLE -> miniGL lo cachea y reutiliza (no re-aloca
     * cada frame). El ARM NO lee este struct (el layout difiere entre 68k y
     * ARM): en su lugar recibe los campos por tags (w/h/fmt/img/palette) y el
     * cpu_ptr, construye su descriptor interno y registra cpu_ptr -> WT. */
    cpu = (W3D_Texture *)AllocMem(sizeof(W3D_Texture), MEMF_PUBLIC | MEMF_CLEAR);
    if (cpu == NULL) { W3D_UNLOCK(); if (error) *error = W3D_NOMEMORY; return NULL; }

    /* Rellenar los campos que miniGL consulta (en BE, nativo 68k). */
    cpu->texwidth  = (int)width;
    cpu->texheight = (int)height;
    cpu->texfmtsrc = (int)format;
    cpu->resident  = TRUE;   /* soft3d: siempre resident, como Beta21 */
    cpu->texsource = (void *)img_amiga;
    cpu->mipmap    = FALSE;
    cpu->dirty     = FALSE;
    cpu->matchfmt  = FALSE;
    cpu->texdata   = NULL;
    cpu->texdest   = NULL;
    cpu->driver    = NULL;   /* el ARM no escribe aqui */

    /* Reconstruir los tags en RTG (el ARM los lee y hace swap). El struct
     * W3D_Texture compartido puede tener layout distinto en 68k y ARM, por eso
     * los campos se pasan explícitamente por tags (como SOFT3D 1 manda large/
     * high/format). */
    {
        /* El ARM lee struct TagItem como {ULONG ti_Tag; ULONG ti_Data;}
         * (8 bytes, layout 68k) en TODAS las arquitecturas (ARM32 y ARM64).
         * Escribir cada tag como 2 words (8 bytes): [ti_Tag, ti_Data]. */
        struct TagItem *rtg_tags;
        uint32_t tags_amiga;
        rtg_tags = (struct TagItem *)(((uint32_t)registers) + W3D_SCRATCH_TAGS);
        memset(rtg_tags, 0, 8 * sizeof(struct TagItem));
        for (t = ATOTags, n = 0; t && t->ti_Tag != TAG_DONE && n < 7; t++, n++) {
            rtg_tags[n].ti_Tag  = t->ti_Tag;
            rtg_tags[n].ti_Data = t->ti_Data;
            if (t->ti_Tag == W3D_ATO_IMAGE) rtg_tags[n].ti_Data = img_amiga;
        }
        rtg_tags[n].ti_Tag = TAG_DONE;
        rtg_tags[n].ti_Data = 0;
        tags_amiga = (uint32_t)rtg_tags;
        (void)tags_amiga;
    }

    /* Pasar cpu_ptr (offset[1]) y tags (offset[2]) al ARM. */
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_offset(1, (uint32_t)(uintptr_t)cpu);
    w3d_set_offset(2, ((uint32_t)registers) + W3D_SCRATCH_TAGS);
    err = w3d_op_via_reg(W3D_OP_ALLOCTEXOBJ);
    if (err != W3D_SUCCESS) {
        FreeMem(cpu, sizeof(W3D_Texture));
        W3D_UNLOCK();
        if (error) *error = err;
        return NULL;
    }

    if (error) *error = W3D_SUCCESS;
    W3D_UNLOCK();
    return cpu;
}

void W3D_FreeTexObj(W3D_Context *context, W3D_Texture *texture)
{
    W3D_LOCK();
    static unsigned long _sfn2 = 0;
    _sfn2++;
    if (!texture) { W3D_UNLOCK(); return ; }
    if ((_sfn2 & 0xF) == 0 || _sfn2 < 8)
        dstr_hex((void *)registers, "[ShimFree] n= tex=", (uint32_t)_sfn2,
                 (uint32_t)(uintptr_t)texture, 0, 0, 0);
    /* Pasar el puntero CPURAM tal cual; el ARM lo traduce a su WT interno y
     * desregistra el mapeo. */
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_offset(1, (uint32_t)(uintptr_t)texture);
    w3d_op_via_reg(W3D_OP_FREETEXOBJ);
    /* Liberar el struct CPURAM (AllocMem de W3D_AllocTexObj). */
    FreeMem(texture, sizeof(W3D_Texture));
    W3D_UNLOCK();
}

void W3D_ReleaseTexture(W3D_Context *context, W3D_Texture *texture)
{
    W3D_LOCK();
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_offset(1, (uint32_t)(uintptr_t)texture);
    w3d_op_via_reg(W3D_OP_RELEASETEXTURE);
    W3D_UNLOCK();
}

void W3D_FlushTextures(W3D_Context *context)
{
    W3D_LOCK();
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_op_via_reg(W3D_OP_FLUSHTEXTURES);
    W3D_UNLOCK();
}

ULONG W3D_FreeAllTexObj(W3D_Context *context)
{
    W3D_LOCK();
    struct w3d_tex_meta *table = w3d_tex_meta_table(w3d_ctx_arm(context));
    if (table) memset(table, 0, MAX_W3D_TEXTURES * sizeof(struct w3d_tex_meta));
    w3d_set_offset(0, w3d_ctx_arm(context));
    { ULONG _r = w3d_op_via_reg(W3D_OP_FREEALLTEXOBJ); W3D_UNLOCK(); return _r; }
}

ULONG W3D_SetFilter(W3D_Context *context, W3D_Texture *texture, ULONG min, ULONG mag)
{
    W3D_LOCK();
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_offset(1, (uint32_t)(uintptr_t)texture);
    w3d_set_format(0, min);
    w3d_set_format(1, mag);
    { ULONG _r = w3d_op_via_reg(W3D_OP_SETFILTER); W3D_UNLOCK(); return _r; }
}

ULONG W3D_SetTexEnv(W3D_Context *context, W3D_Texture *texture, ULONG envparam, W3D_Color *envcolor)
{
    W3D_LOCK();
    uint32_t color_amiga = 0;
    /* Flush the pending batch: MiniGL associates the texture via SetTexEnv and
     * draws triangles with tex=NULL. The batch cannot distinguish textures if
     * we group triangles of different textures under a single CurrentTex[0]
     * -> UVs of one texture applied to another -> distortion. By flushing
     * here, each texture change generates its own batch. */
    w3d_batch_flush(w3d_batch_state_get(w3d_ctx_arm(context)));
    /* Save the current SetTexEnv texture to seal the triangles that MiniGL
     * draws with tex=NULL (the batch cannot distinguish them if it only sees
     * NULL). It is translated to the ARM handle to compare with tex_arm. */
    {
        struct w3d_batch_state *bs = w3d_batch_state_get(w3d_ctx_arm(context));
        if (bs) bs->cur_tex = w3d_tex_to_arm(texture);
    }
    if (envcolor) color_amiga = w3d_copy_struct_to_rtg(envcolor, sizeof(W3D_Color));
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_offset(1, (uint32_t)(uintptr_t)texture);
    w3d_set_format(0, envparam);
    w3d_set_offset(2, color_amiga);
    { ULONG _r = w3d_op_via_reg(W3D_OP_SETTEXENV); W3D_UNLOCK(); return _r; }
}

ULONG W3D_SetWrapMode(W3D_Context *context, W3D_Texture *texture, ULONG mode_s, ULONG mode_t, W3D_Color *bordercolor)
{
    W3D_LOCK();
    uint32_t color_amiga = 0;
    if (bordercolor) color_amiga = w3d_copy_struct_to_rtg(bordercolor, sizeof(W3D_Color));
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_offset(1, (uint32_t)(uintptr_t)texture);
    w3d_set_format(0, mode_s);
    w3d_set_format(1, mode_t);
    w3d_set_offset(2, color_amiga);
    { ULONG _r = w3d_op_via_reg(W3D_OP_SETWRAPMODE); W3D_UNLOCK(); return _r; }
}

ULONG W3D_UpdateTexImage(W3D_Context *context, W3D_Texture *texture, void *teximage, int level, ULONG *palette)
{
    W3D_LOCK();
    /* The teximage lives in CPURAM; the ARM reads it directly (rtg_hal_amiga_ptr is
     * identity). Do not copy to RTG. */
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_offset(1, (uint32_t)(uintptr_t)texture);
    w3d_set_offset(2, (uint32_t)(uintptr_t)teximage);
    w3d_set_format(0, (uint32_t)level);
    w3d_set_offset(3, (uint32_t)(uintptr_t)palette);
    { ULONG _r = w3d_op_via_reg(W3D_OP_UPDATETEXIMAGE); W3D_UNLOCK(); return _r; }
}

ULONG W3D_UpdateTexSubImage(W3D_Context *context, W3D_Texture *texture, void *teximage, ULONG level, ULONG *palette, W3D_Scissor *scissor, ULONG srcbpr)
{
    W3D_LOCK();
    uint32_t scissor_amiga = 0;
    if (scissor) scissor_amiga = w3d_copy_struct_to_rtg(scissor, sizeof(W3D_Scissor));
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_offset(1, (uint32_t)(uintptr_t)texture);
    w3d_set_offset(2, (uint32_t)(uintptr_t)teximage);
    w3d_set_format(0, level);
    w3d_set_offset(3, (uint32_t)(uintptr_t)palette);
    w3d_set_offset(4, scissor_amiga);
    w3d_set_format(1, srcbpr);
    { ULONG _r = w3d_op_via_reg(W3D_OP_UPDATETEXSUBIMAGE); W3D_UNLOCK(); return _r; }
}

ULONG W3D_UploadTexture(W3D_Context *context, W3D_Texture *texture)
{
    W3D_LOCK();
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_offset(1, (uint32_t)(uintptr_t)texture);
    { ULONG _r = w3d_op_via_reg(W3D_OP_UPLOADTEXTURE); W3D_UNLOCK(); return _r; }
}

ULONG W3D_SetChromaTestBounds(W3D_Context *context, W3D_Texture *texture, ULONG rgba_lower, ULONG rgba_upper, ULONG mode)
{
    W3D_LOCK();
#ifdef DEBUG_DSTR
    {
        static unsigned long _ctn = 0;
        if (_ctn < 20)
            dstr_hex((void *)registers, "[CT] tex= lower= upper= mode=",
                     (uint32_t)(uintptr_t)texture, rgba_lower, rgba_upper, mode, 0);
        _ctn++;
    }
#endif
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_offset(1, (uint32_t)(uintptr_t)texture);
    w3d_set_format(0, rgba_lower);
    w3d_set_format(1, rgba_upper);
    w3d_set_format(2, mode);
    { ULONG _r = w3d_op_via_reg(W3D_OP_SETCHROMATESTBOUNDS); W3D_UNLOCK(); return _r; }
}

ULONG W3D_BindTexture(W3D_Context *context, ULONG tmu, W3D_Texture *texture)
{
    W3D_LOCK();
#if 0 //def DEBUG_DSTR
    {
        static unsigned long _btn = 0;
        if (_btn < 40)
            dstr_hex((void *)registers, "[BT] tmu= tex= ctx=",
                     tmu, (uint32_t)(uintptr_t)texture,
                     w3d_ctx_arm(context), 0, 0);
        _btn++;
    }
#endif
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_format(0, tmu);
    w3d_set_offset(1, (uint32_t)(uintptr_t)texture);
    { ULONG _r = w3d_op_via_reg(W3D_OP_BINDTEXTURE); W3D_UNLOCK(); return _r; }
}

ULONG W3D_PinTexture(W3D_Context *context, W3D_Texture *texture, BOOL pinning)
{
    W3D_LOCK();
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_offset(1, (uint32_t)(uintptr_t)texture);
    w3d_set_format(0, (uint32_t)pinning);
    { ULONG _r = w3d_op_via_reg(W3D_OP_PINTEXTURE); W3D_UNLOCK(); return _r; }
}

ULONG W3D_SetTextureBlend(W3D_Context *context, struct TagItem *tagList)
{
    W3D_LOCK();
    struct TagItem *rtg_tags;
    struct TagItem *t;
    ULONG n;
    /* Copy the tags array to RTG (BE). The ARM converts it. The ARM reads the
     * TagItem struct as {ULONG ti_Tag; ULONG ti_Data;} (8 bytes, 68k layout)
     * on ALL architectures. */
    rtg_tags = (struct TagItem *)(((uint32_t)registers) + W3D_SCRATCH_TAGS);
    for (t = tagList, n = 0; t && t->ti_Tag != TAG_DONE && n < 64; t++, n++) {
        rtg_tags[n].ti_Tag  = t->ti_Tag;
        rtg_tags[n].ti_Data = t->ti_Data;
    }
    rtg_tags[n].ti_Tag = TAG_DONE; rtg_tags[n].ti_Data = 0;
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_offset(1, (uint32_t)registers + W3D_SCRATCH_TAGS);
    { ULONG _r = w3d_op_via_reg(W3D_OP_SETTEXTUREBLEND); W3D_UNLOCK(); return _r; }
}

ULONG W3D_SetCurrentColor(W3D_Context *context, W3D_Color *color)
{
    W3D_LOCK();
    uint32_t color_amiga = 0;
    if (color) color_amiga = w3d_copy_struct_to_rtg(color, sizeof(W3D_Color));
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_offset(1, color_amiga);
    { ULONG _r = w3d_op_via_reg(W3D_OP_SETCURRENTCOLOR); W3D_UNLOCK(); return _r; }
}

/* ===========================================================================
 * T3 - Drawing
 * ========================================================================= */

ULONG W3D_DrawTriangle(W3D_Context *context, W3D_Triangle *triangle)
{
    W3D_LOCK();
    ULONG r;
    W3D_Texture *tex_arm;
    if (!triangle) { W3D_UNLOCK(); return W3D_ILLEGALINPUT; }
    /* Translate the 68k mirror pointer to the real ARM handle (the ARM cannot
     * read the 68k RAM). Once per triangle (not per vertex) to not penalize
     * the batch. Same as in DrawTriangleV/DrawTriFanV/DrawTriStripV. */
    tex_arm = w3d_tex_to_arm(triangle->tex);
    /* MiniGL draws with tex=NULL and associates the texture via SetTexEnv. Seal the
     * triangle with the current SetTexEnv texture so the batch does not mix
     * triangles of different textures (each with its own UVs/dimensions). */
    if (tex_arm == NULL) {
        struct w3d_batch_state *bs = w3d_batch_state_get(w3d_ctx_arm(context));
        if (bs) tex_arm = bs->cur_tex;
    }
    /* Batch: accumulate the 3 vertices and send them to the ARM in a single
     * DRAWBATCH opcode (1 round-trip instead of 1 per triangle). */
    r = w3d_batch_add(w3d_ctx_arm(context), W3D_PRIMITIVE_TRIANGLES,
                      tex_arm, &triangle->v1);
    if (r == W3D_SUCCESS)
        r = w3d_batch_add(w3d_ctx_arm(context), W3D_PRIMITIVE_TRIANGLES,
                          tex_arm, &triangle->v2);
    if (r == W3D_SUCCESS)
        r = w3d_batch_add(w3d_ctx_arm(context), W3D_PRIMITIVE_TRIANGLES,
                          tex_arm, &triangle->v3);
    W3D_UNLOCK();
    return r;
}

/* DrawTriFan/DrawTriStrip/DrawLineStrip/DrawLineLoop: the W3D_Triangles /
 * W3D_Lines struct carries a `v` pointer to a W3D_Vertex array in 68k RAM. The
 * ARM cannot read the 68k RAM, so the shim copies the vertex array to the RTG
 * zone (W3D_SCRATCH_VTX) and re-points v to that copy. The container struct
 * (vertexcount, tex, ...) is copied to W3D_SCRATCH_TEX. */
static ULONG w3d_draw_vertices_struct(uint32_t ctx_handle, uint16_t op, const void *s, size_t ssz,
                                      const W3D_Vertex *verts, ULONG nverts)
{
    uint32_t base = (uint32_t)registers;
    W3D_Triangles *rtg_t;
    void *vtx_dst;
    if (nverts > W3D_SCRATCH_VTX_MAX) return W3D_NOMEMORY;
    if (!verts) return W3D_ILLEGALINPUT;

    /* Copy the vertex array (68k RAM) to W3D_SCRATCH_VTX. */
    vtx_dst = (void *)(base + W3D_SCRATCH_VTX);
    memcpy(vtx_dst, verts, (size_t)nverts * sizeof(W3D_Vertex));

#if 0 //def DEBUG_DSTR
    if (nverts > 0) {
        const W3D_Vertex *v0 = &verts[0];
        dstr_hex((void *)registers, "[shim] v0 u/v bruto",
                 (uint32_t)(uintptr_t)&v0->u, (uint32_t)(uintptr_t)&v0->v,
                 (uint32_t)v0->u, (uint32_t)v0->v,
                 (uint32_t)nverts);
    }
#endif

    /* Copy the container struct to W3D_SCRATCH_TEX and re-point v. */
    rtg_t = (W3D_Triangles *)(void *)(base + W3D_SCRATCH_TEX);
    memcpy(rtg_t, s, ssz);
    rtg_t->v = (W3D_Vertex *)(uintptr_t)(base + W3D_SCRATCH_VTX);

    w3d_set_offset(0, ctx_handle);
    w3d_set_offset(1, (uint32_t)registers + W3D_SCRATCH_TEX);
    return (ULONG)w3d_op_via_reg(op);
}

ULONG W3D_DrawTriFan(W3D_Context *context, W3D_Triangles *triangles)
{
    W3D_LOCK();
    if (!triangles) { W3D_UNLOCK(); return W3D_ILLEGALINPUT; }
    W3D_UNLOCK();
    dstr((void *)registers, "[shim] DrawTriFan");
    return w3d_draw_vertices_struct(w3d_ctx_arm(context), W3D_OP_DRAWTRIFAN, triangles, sizeof(*triangles),
                                    triangles->v, triangles->vertexcount);
}

ULONG W3D_DrawTriStrip(W3D_Context *context, W3D_Triangles *triangles)
{
    W3D_LOCK();
    if (!triangles) { W3D_UNLOCK(); return W3D_ILLEGALINPUT; }
    W3D_UNLOCK();
    return w3d_draw_vertices_struct(w3d_ctx_arm(context), W3D_OP_DRAWTRISTRIP, triangles, sizeof(*triangles),
                                    triangles->v, triangles->vertexcount);
}

ULONG W3D_DrawLine(W3D_Context *context, W3D_Line *line)
{
    W3D_LOCK();
    ULONG r;
    W3D_Texture *tex_arm;
    if (!line) { W3D_UNLOCK(); return W3D_ILLEGALINPUT; }
    tex_arm = w3d_tex_to_arm(line->tex);
    /* Batch: accumulate the 2 vertices and send them to the ARM in a single opcode. */
    r = w3d_batch_add(w3d_ctx_arm(context), W3D_PRIMITIVE_LINES,
                      tex_arm, &line->v1);
    if (r == W3D_SUCCESS)
        r = w3d_batch_add(w3d_ctx_arm(context), W3D_PRIMITIVE_LINES,
                          tex_arm, &line->v2);
    W3D_UNLOCK();
    return r;
}

ULONG W3D_DrawPoint(W3D_Context *context, W3D_Point *point)
{
    W3D_LOCK();
    ULONG r;
    W3D_Texture *tex_arm;
    if (!point) { W3D_UNLOCK(); return W3D_ILLEGALINPUT; }
    tex_arm = w3d_tex_to_arm(point->tex);
    /* Batch: accumulate the vertex and send it to the ARM in a single opcode. */
    r = w3d_batch_add(w3d_ctx_arm(context), W3D_PRIMITIVE_POINTS,
                      tex_arm, &point->v1);
    W3D_UNLOCK();
    return r;
}

ULONG W3D_DrawLineStrip(W3D_Context *context, W3D_Lines *lines)
{
    W3D_LOCK();
    ULONG r = W3D_SUCCESS;
    ULONG n;
    W3D_Texture *tex_arm;
    if (!lines) { W3D_UNLOCK(); return W3D_ILLEGALINPUT; }
    tex_arm = w3d_tex_to_arm(lines->tex);
    /* Batch: si linewidth==1 y sin stipple, desplegar el strip en pares de
     * vértices y acumularlos como LINES (1 round-trip en vez de 1 por strip).
     * Si no, mandar por el path normal (preserva linewidth/stipple). */
    if (lines->linewidth == 1.0f && !lines->st_enable) {
        for (n = 0; n + 1 < (ULONG)lines->vertexcount && r == W3D_SUCCESS; n++) {
            r = w3d_batch_add(w3d_ctx_arm(context), W3D_PRIMITIVE_LINES,
                              tex_arm, &lines->v[n]);
            if (r == W3D_SUCCESS)
                r = w3d_batch_add(w3d_ctx_arm(context), W3D_PRIMITIVE_LINES,
                                  tex_arm, &lines->v[n + 1]);
        }
        W3D_UNLOCK();
        return r;
    }
    W3D_UNLOCK();
    return w3d_draw_vertices_struct(w3d_ctx_arm(context), W3D_OP_DRAWLINESTRIP, lines, sizeof(*lines),
                                    lines->v, lines->vertexcount);
}

ULONG W3D_DrawLineLoop(W3D_Context *context, W3D_Lines *lines)
{
    W3D_LOCK();
    ULONG r = W3D_SUCCESS;
    ULONG n;
    W3D_Texture *tex_arm;
    if (!lines) { W3D_UNLOCK(); return W3D_ILLEGALINPUT; }
    tex_arm = w3d_tex_to_arm(lines->tex);
    /* Batch: si linewidth==1 y sin stipple, desplegar el loop en pares de
     * vértices (cerrando el último con el primero) y acumularlos como LINES. */
    if (lines->linewidth == 1.0f && !lines->st_enable) {
        for (n = 0; n + 1 < (ULONG)lines->vertexcount && r == W3D_SUCCESS; n++) {
            r = w3d_batch_add(w3d_ctx_arm(context), W3D_PRIMITIVE_LINES,
                              tex_arm, &lines->v[n]);
            if (r == W3D_SUCCESS)
                r = w3d_batch_add(w3d_ctx_arm(context), W3D_PRIMITIVE_LINES,
                                  tex_arm, &lines->v[n + 1]);
        }
        if (r == W3D_SUCCESS && lines->vertexcount > 1) {
            r = w3d_batch_add(w3d_ctx_arm(context), W3D_PRIMITIVE_LINES,
                              tex_arm, &lines->v[lines->vertexcount - 1]);
            if (r == W3D_SUCCESS)
                r = w3d_batch_add(w3d_ctx_arm(context), W3D_PRIMITIVE_LINES,
                                  tex_arm, &lines->v[0]);
        }
        W3D_UNLOCK();
        return r;
    }
    W3D_UNLOCK();
    return w3d_draw_vertices_struct(w3d_ctx_arm(context), W3D_OP_DRAWLINELOOP, lines, sizeof(*lines),
                                    lines->v, lines->vertexcount);
}

/* Configura los vertex arrays avisando al ARM (opcodes VERTEXPOINTER/
 * TEXCOORDPOINTER/COLORPOINTER). MiniGL escribe los punteros DIRECTAMENTE en
 * el struct W3D_Context (espejo 68k) sin llamar W3D_VertexPointer (ver
 * Wazp3D56.c GetPoint: "MiniGL bug = it dont use W3D_VertexPointer &
 * W3D_TexCoordPointer & W3D_ColorPointer"). Se leen del espejo y se envían al
 * ARM. El ARM convierte los floats BE->LE al leer. Se llama antes de
 * DrawArray/DrawElements. */
static void w3d_setup_arrays_to_rtg(W3D_Context *context)
{
    uint32_t ctx_handle = w3d_ctx_arm(context);
    if (context == NULL) return;
    /* MiniGL escribe context->CurrentTex[0] DIRECTAMENTE en el espejo 68k
     * (sin llamar W3D_BindTexture/SetTexEnv; ver Wazp3D56.c: "MiniGL/OS4 can
     * change context->CurrentTex without using W3D_BindTexture"). El ARM usa
     * su propio w3d_ctx->CurrentTex[0], que solo se actualiza vía SetTexEnv.
     * Sincronizar: si el espejo tiene una textura distinta, enviar BINDTEXTURE
     * para que el ARM la use en el DrawElements/DrawArray siguiente. */
    if (context->CurrentTex[0] != NULL) {
        W3D_Texture *tex_arm = w3d_tex_to_arm(context->CurrentTex[0]);
        w3d_set_offset(0, ctx_handle);
        w3d_set_format(0, 0);   /* tmu 0 */
        w3d_set_offset(1, (uint32_t)(uintptr_t)tex_arm);
        w3d_op_via_reg(W3D_OP_BINDTEXTURE);
    }
    /* El ARM comparte CPURAM con el 68k (rtg_hal_amiga_ptr = identidad), asi
     * que el array de vertices original en RAM 68k es visible por el ARM
     * directamente. NO copiar a RTG (espacio de la tarjeta 0xE7xxxxxx, que el
     * ARM no puede traducir -> translation fault en w3d_get_point). El ARM
     * convierte los floats BE->LE al leer. */
    if (context->VertexPointer) {
        w3d_set_offset(0, ctx_handle);
        w3d_set_offset(1, (uint32_t)(uintptr_t)context->VertexPointer);
        w3d_set_format(0, (uint32_t)context->VPStride);
        w3d_set_format(1, context->VPMode);
        w3d_set_format(2, 0);
        w3d_op_via_reg(W3D_OP_VERTEXPOINTER);
    }
    if (context->TexCoordPointer[0]) {
        w3d_set_offset(0, ctx_handle);
        w3d_set_offset(1, (uint32_t)(uintptr_t)context->TexCoordPointer[0]);
        w3d_set_format(0, (uint32_t)context->TPStride[0]);
        w3d_set_format(1, 0);   /* unit */
        w3d_set_format(2, (uint32_t)context->TPVOffs[0]);
        w3d_set_format(3, (uint32_t)context->TPWOffs[0]);
        w3d_set_format(4, context->TPFlags[0]);
        w3d_op_via_reg(W3D_OP_TEXCOORDPOINTER);
    }
    if (context->ColorPointer) {
        w3d_set_offset(0, ctx_handle);
        w3d_set_offset(1, (uint32_t)(uintptr_t)context->ColorPointer);
        w3d_set_format(0, (uint32_t)context->CPStride);
        w3d_set_format(1, (context->CPMode & W3D_COLOR_FLOAT) ? W3D_COLOR_FLOAT : W3D_COLOR_UBYTE);
        w3d_set_format(2, context->CPMode & 0x1F);   /* CMODE */
        w3d_set_format(3, 0);
        w3d_op_via_reg(W3D_OP_COLORPOINTER);
    }
}

ULONG W3D_DrawArray(W3D_Context *context, ULONG primitive, ULONG base, ULONG count)
{
    W3D_LOCK();
    w3d_setup_arrays_to_rtg(context);
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_format(0, primitive);
    w3d_set_format(1, base);
    w3d_set_format(2, count);
    { ULONG _r = w3d_op_via_reg(W3D_OP_DRAWARRAY); W3D_UNLOCK(); return _r; }
}

ULONG W3D_DrawElements(W3D_Context *context, ULONG primitive, ULONG type, ULONG count, void *indices)
{
    W3D_LOCK();
    uint32_t base = (uint32_t)registers;
    uint32_t idx_off = w3d_idx_buf_off(w3d_ctx_arm(context));
    void *rtg_idx;
    size_t idxsize;
    if (count > 4096) { W3D_UNLOCK(); return W3D_NOMEMORY; }
    idxsize = (type == W3D_INDEX_UBYTE) ? count
            : (type == W3D_INDEX_UWORD) ? count * 2
            : count * 4;
    /* Copy the indices (68k RAM) to the context buffer. The ARM reads them from there. */
    rtg_idx = (void *)(base + idx_off);
    memcpy(rtg_idx, indices, idxsize);
    /* Configure the vertex arrays (68k pointers) in the ARM. */
    w3d_setup_arrays_to_rtg(context);
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_format(0, primitive);
    w3d_set_format(1, type);
    w3d_set_format(2, count);
    w3d_set_offset(1, base + idx_off);
    { ULONG _r = w3d_op_via_reg(W3D_OP_DRAWELEMENTS); W3D_UNLOCK(); return _r; }
}

ULONG W3D_ClearDrawRegion(W3D_Context *context, ULONG color)
{
    W3D_LOCK();
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_format(0, color);
    { ULONG _r = w3d_op_via_reg(W3D_OP_CLEARDRAWREGION); W3D_UNLOCK(); return _r; }
}

/* ===========================================================================
 * T4 - Estado (blend/fog/z/stencil)
 * ========================================================================= */

/* Constantes V5 de SetParameter que faltan en el Warp3D.h V4 del 68k (skill
 * lote8). Solo se usan aquí para elegir el tamaño del pattern. */
#ifndef W3D_STIPPLE_LINE
#define W3D_STIPPLE_LINE        0
#define W3D_STIPPLE_LINE_FACTOR 1
#define W3D_STIPPLE_POLYGON     2
#define W3D_POINT_SIZE          3
#define W3D_LINE_WIDTH          4
#define W3D_ZFOG_START          5
#define W3D_ZFOG_END            6
#define W3D_ZFOG_DENSITY        7
#define W3D_FOG_MODE            8
#define W3D_FOG_COLOR           9
#define W3D_WFOG_START          10
#define W3D_WFOG_END            11
#define W3D_WFOG_DENSITY        12
#endif

/* Copia un buffer de la zona RTG de vuelta a la RAM 68k (resultados de read). */
static void w3d_copy_rtg_to_68k(void *dst_68k, uint32_t rtg_off, size_t size)
{
    uint32_t base = (uint32_t)registers;
    if (dst_68k == NULL) return;
    memcpy(dst_68k, (void *)(base + rtg_off), size);
}

ULONG W3D_SetAlphaMode(W3D_Context *context, ULONG mode, W3D_Float *refval)
{
    W3D_LOCK();
    uint32_t ref_amiga = 0;
    if (refval) ref_amiga = w3d_copy_struct_to_rtg(refval, sizeof(W3D_Float));
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_format(0, mode);
    w3d_set_offset(1, ref_amiga);
    { ULONG _r = w3d_op_via_reg(W3D_OP_SETALPHAMODE); W3D_UNLOCK(); return _r; }
}

ULONG W3D_SetBlendMode(W3D_Context *context, ULONG srcfunc, ULONG dstfunc)
{
    W3D_LOCK();
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_format(0, srcfunc);
    w3d_set_format(1, dstfunc);
    { ULONG _r = w3d_op_via_reg(W3D_OP_SETBLENDMODE); W3D_UNLOCK(); return _r; }
}

ULONG W3D_SetFogParams(W3D_Context *context, W3D_Fog *fogparams, ULONG fogmode)
{
    W3D_LOCK();
    uint32_t fog_amiga = 0;
    if (fogparams) fog_amiga = w3d_copy_struct_to_rtg(fogparams, sizeof(W3D_Fog));
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_offset(1, fog_amiga);
    w3d_set_format(0, fogmode);
    { ULONG _r = w3d_op_via_reg(W3D_OP_SETFOGPARAMS); W3D_UNLOCK(); return _r; }
}

ULONG W3D_SetLogicOp(W3D_Context *context, ULONG operation)
{
    W3D_LOCK();
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_format(0, operation);
    { ULONG _r = w3d_op_via_reg(W3D_OP_SETLOGICOP); W3D_UNLOCK(); return _r; }
}

ULONG W3D_SetColorMask(W3D_Context *context, W3D_Bool red, W3D_Bool green, W3D_Bool blue, W3D_Bool alpha)
{
    W3D_LOCK();
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_format(0, (ULONG)red);
    w3d_set_format(1, (ULONG)green);
    w3d_set_format(2, (ULONG)blue);
    w3d_set_format(3, (ULONG)alpha);
    { ULONG _r = w3d_op_via_reg(W3D_OP_SETCOLORMASK); W3D_UNLOCK(); return _r; }
}

ULONG W3D_SetPenMask(W3D_Context *context, ULONG pen)
{
    W3D_LOCK();
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_format(0, pen);
    { ULONG _r = w3d_op_via_reg(W3D_OP_SETPENMASK); W3D_UNLOCK(); return _r; }
}

ULONG W3D_SetCurrentPen(W3D_Context *context, ULONG pen)
{
    W3D_LOCK();
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_format(0, pen);
    { ULONG _r = w3d_op_via_reg(W3D_OP_SETCURRENTPEN); W3D_UNLOCK(); return _r; }
}

void W3D_SetScissor(W3D_Context *context, W3D_Scissor *scissor)
{
    W3D_LOCK();
    uint32_t sc_amiga = 0;
    if (scissor) sc_amiga = w3d_copy_struct_to_rtg(scissor, sizeof(W3D_Scissor));
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_offset(1, sc_amiga);
    w3d_op_via_reg(W3D_OP_SETSCISSOR);
    W3D_UNLOCK();
}

ULONG W3D_SetZCompareMode(W3D_Context *context, ULONG mode)
{
    W3D_LOCK();
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_format(0, mode);
    { ULONG _r = w3d_op_via_reg(W3D_OP_SETZCOMPAREMODE); W3D_UNLOCK(); return _r; }
}

ULONG W3D_AllocZBuffer(W3D_Context *context)
{
    W3D_LOCK();
    w3d_set_offset(0, w3d_ctx_arm(context));
    { ULONG _r = w3d_op_via_reg(W3D_OP_ALLOCZBUFFER); W3D_UNLOCK(); return _r; }
}

ULONG W3D_FreeZBuffer(W3D_Context *context)
{
    W3D_LOCK();
    w3d_set_offset(0, w3d_ctx_arm(context));
    { ULONG _r = w3d_op_via_reg(W3D_OP_FREEZBUFFER); W3D_UNLOCK(); return _r; }
}

ULONG W3D_ClearZBuffer(W3D_Context *context, W3D_Double *clearvalue)
{
    W3D_LOCK();
    uint32_t z_amiga = 0;
    if (clearvalue) z_amiga = w3d_copy_struct_to_rtg(clearvalue, sizeof(W3D_Double));
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_offset(1, z_amiga);
    { ULONG _r = w3d_op_via_reg(W3D_OP_CLEARZBUFFER); W3D_UNLOCK(); return _r; }
}

ULONG W3D_ReadZPixel(W3D_Context *context, ULONG x, ULONG y, W3D_Double *z)
{
    W3D_LOCK();
    uint32_t z_amiga = w3d_copy_struct_to_rtg(NULL, sizeof(W3D_Double));
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_format(0, x);
    w3d_set_format(1, y);
    w3d_set_offset(1, z_amiga);
    /* El ARM escribe el W3D_Double en RTG; copiarlo de vuelta al 68k. */
    w3d_op_via_reg(W3D_OP_READZPIXEL);
    if (z) w3d_copy_rtg_to_68k(z, W3D_SCRATCH_TEX, sizeof(W3D_Double));
    W3D_UNLOCK();
    return W3D_SUCCESS;
}

ULONG W3D_ReadZSpan(W3D_Context *context, ULONG x, ULONG y, ULONG n, W3D_Double *z)
{
    W3D_LOCK();
    uint32_t z_amiga = w3d_copy_struct_to_rtg(NULL, (size_t)n * sizeof(W3D_Double));
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_format(0, x);
    w3d_set_format(1, y);
    w3d_set_format(2, n);
    w3d_set_offset(1, z_amiga);
    w3d_op_via_reg(W3D_OP_READZSPAN);
    if (z) w3d_copy_rtg_to_68k(z, W3D_SCRATCH_TEX, (size_t)n * sizeof(W3D_Double));
    W3D_UNLOCK();
    return W3D_SUCCESS;
}

void W3D_WriteZPixel(W3D_Context *context, ULONG x, ULONG y, W3D_Double *z)
{
    W3D_LOCK();
    uint32_t z_amiga = 0;
    if (z) z_amiga = w3d_copy_struct_to_rtg(z, sizeof(W3D_Double));
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_format(0, x);
    w3d_set_format(1, y);
    w3d_set_offset(1, z_amiga);
    w3d_op_via_reg(W3D_OP_WRITEZPIXEL);
    W3D_UNLOCK();
}

void W3D_WriteZSpan(W3D_Context *context, ULONG x, ULONG y, ULONG n, W3D_Double *z, UBYTE *mask)
{
    W3D_LOCK();
    uint32_t z_amiga = 0, mask_amiga = 0;
    if (z) z_amiga = w3d_copy_struct_to_rtg(z, (size_t)n * sizeof(W3D_Double));
    if (mask) mask_amiga = w3d_copy_struct_to_rtg(mask, n);
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_format(0, x);
    w3d_set_format(1, y);
    w3d_set_format(2, n);
    w3d_set_offset(1, z_amiga);
    w3d_set_offset(2, mask_amiga);
    w3d_op_via_reg(W3D_OP_WRITEZSPAN);
    W3D_UNLOCK();
}

ULONG W3D_AllocStencilBuffer(W3D_Context *context)
{
    W3D_LOCK();
    w3d_set_offset(0, w3d_ctx_arm(context));
    { ULONG _r = w3d_op_via_reg(W3D_OP_ALLOCSTENCILBUFFER); W3D_UNLOCK(); return _r; }
}

ULONG W3D_ClearStencilBuffer(W3D_Context *context, ULONG *clearvalue)
{
    W3D_LOCK();
    uint32_t cv_amiga = 0;
    if (clearvalue) cv_amiga = w3d_copy_struct_to_rtg(clearvalue, sizeof(ULONG));
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_offset(1, cv_amiga);
    { ULONG _r = w3d_op_via_reg(W3D_OP_CLEARSTENCILBUFFER); W3D_UNLOCK(); return _r; }
}

ULONG W3D_FillStencilBuffer(W3D_Context *context, ULONG x, ULONG y, ULONG width, ULONG height, ULONG depth, void *data)
{
    W3D_LOCK();
    uint32_t data_amiga = 0;
    if (data) data_amiga = w3d_copy_struct_to_rtg(data, (size_t)width * height * sizeof(ULONG));
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_format(0, x);
    w3d_set_format(1, y);
    w3d_set_format(2, width);
    w3d_set_format(3, height);
    w3d_set_format(4, depth);
    w3d_set_offset(1, data_amiga);
    { ULONG _r = w3d_op_via_reg(W3D_OP_FILLSTENCILBUFFER); W3D_UNLOCK(); return _r; }
}

ULONG W3D_FreeStencilBuffer(W3D_Context *context)
{
    W3D_LOCK();
    w3d_set_offset(0, w3d_ctx_arm(context));
    { ULONG _r = w3d_op_via_reg(W3D_OP_FREESTENCILBUFFER); W3D_UNLOCK(); return _r; }
}

ULONG W3D_ReadStencilPixel(W3D_Context *context, ULONG x, ULONG y, ULONG *st)
{
    W3D_LOCK();
    uint32_t st_amiga = w3d_copy_struct_to_rtg(NULL, sizeof(ULONG));
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_format(0, x);
    w3d_set_format(1, y);
    w3d_set_offset(1, st_amiga);
    w3d_op_via_reg(W3D_OP_READSTENCILPIXEL);
    if (st) w3d_copy_rtg_to_68k(st, W3D_SCRATCH_TEX, sizeof(ULONG));
    W3D_UNLOCK();
    return W3D_SUCCESS;
}

ULONG W3D_ReadStencilSpan(W3D_Context *context, ULONG x, ULONG y, ULONG n, ULONG *st)
{
    W3D_LOCK();
    uint32_t st_amiga = w3d_copy_struct_to_rtg(NULL, (size_t)n * sizeof(ULONG));
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_format(0, x);
    w3d_set_format(1, y);
    w3d_set_format(2, n);
    w3d_set_offset(1, st_amiga);
    w3d_op_via_reg(W3D_OP_READSTENCILSPAN);
    if (st) w3d_copy_rtg_to_68k(st, W3D_SCRATCH_TEX, (size_t)n * sizeof(ULONG));
    W3D_UNLOCK();
    return W3D_SUCCESS;
}

ULONG W3D_SetStencilFunc(W3D_Context *context, ULONG func, ULONG refvalue, ULONG mask)
{
    W3D_LOCK();
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_format(0, func);
    w3d_set_format(1, refvalue);
    w3d_set_format(2, mask);
    { ULONG _r = w3d_op_via_reg(W3D_OP_SETSTENCILFUNC); W3D_UNLOCK(); return _r; }
}

ULONG W3D_SetStencilOp(W3D_Context *context, ULONG sfail, ULONG dpfail, ULONG dppass)
{
    W3D_LOCK();
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_format(0, sfail);
    w3d_set_format(1, dpfail);
    w3d_set_format(2, dppass);
    { ULONG _r = w3d_op_via_reg(W3D_OP_SETSTENCILOP); W3D_UNLOCK(); return _r; }
}

ULONG W3D_SetWriteMask(W3D_Context *context, ULONG mask)
{
    W3D_LOCK();
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_format(0, mask);
    { ULONG _r = w3d_op_via_reg(W3D_OP_SETWRITEMASK); W3D_UNLOCK(); return _r; }
}

ULONG W3D_WriteStencilPixel(W3D_Context *context, ULONG x, ULONG y, ULONG st)
{
    W3D_LOCK();
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_format(0, x);
    w3d_set_format(1, y);
    w3d_set_format(2, st);
    { ULONG _r = w3d_op_via_reg(W3D_OP_WRITESTENCILPIXEL); W3D_UNLOCK(); return _r; }
}

ULONG W3D_WriteStencilSpan(W3D_Context *context, ULONG x, ULONG y, ULONG n, ULONG *st, UBYTE *mask)
{
    W3D_LOCK();
    uint32_t st_amiga = 0, mask_amiga = 0;
    if (st) st_amiga = w3d_copy_struct_to_rtg(st, (size_t)n * sizeof(ULONG));
    if (mask) mask_amiga = w3d_copy_struct_to_rtg(mask, n);
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_format(0, x);
    w3d_set_format(1, y);
    w3d_set_format(2, n);
    w3d_set_offset(1, st_amiga);
    w3d_set_offset(2, mask_amiga);
    { ULONG _r = w3d_op_via_reg(W3D_OP_WRITESTENCILSPAN); W3D_UNLOCK(); return _r; }
}

ULONG W3D_ClearBuffers(W3D_Context *context, W3D_Color *color, W3D_Double *depth, ULONG *stencil)
{
    W3D_LOCK();
    uint32_t c_amiga = 0, d_amiga = 0, s_amiga = 0;
    if (color) c_amiga = w3d_copy_struct_to_rtg(color, sizeof(W3D_Color));
    if (depth) d_amiga = w3d_copy_struct_to_rtg(depth, sizeof(W3D_Double));
    if (stencil) s_amiga = w3d_copy_struct_to_rtg(stencil, sizeof(ULONG));
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_offset(1, c_amiga);
    w3d_set_offset(2, d_amiga);
    w3d_set_offset(3, s_amiga);
    { ULONG _r = w3d_op_via_reg(W3D_OP_CLEARBUFFERS); W3D_UNLOCK(); return _r; }
}

ULONG W3D_SetParameter(W3D_Context *context, ULONG target, void *pattern)
{
    W3D_LOCK();
    uint32_t pat_amiga = 0;
    if (pattern) {
        /* The pattern size depends on the target (ULONG, float or W3D_Color). */
        ULONG sz;
        switch (target) {
        case W3D_FOG_COLOR: sz = sizeof(W3D_Color); break;
        case W3D_STIPPLE_LINE:
        case W3D_STIPPLE_LINE_FACTOR:
        case W3D_STIPPLE_POLYGON:
        case W3D_FOG_MODE:
        case W3D_POINT_SIZE:
        case W3D_LINE_WIDTH:
        case W3D_ZFOG_START: case W3D_ZFOG_END: case W3D_ZFOG_DENSITY:
        case W3D_WFOG_START: case W3D_WFOG_END: case W3D_WFOG_DENSITY:
            sz = sizeof(ULONG); break;
        default: sz = sizeof(ULONG); break;
        }
        pat_amiga = w3d_copy_struct_to_rtg(pattern, sz);
    }
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_format(0, target);
    w3d_set_offset(1, pat_amiga);
    { ULONG _r = w3d_op_via_reg(W3D_OP_SETPARAMETER); W3D_UNLOCK(); return _r; }
}

/* ===========================================================================
 * T5 - Vertex arrays and modes
 * ========================================================================= */

/* Copies an array from the 68k to the RTG arrays zone and returns its Amiga address. */
static uint32_t w3d_copy_array_to_rtg(const void *src_68k, size_t size, uint32_t rtg_off)
{
    uint32_t base = (uint32_t)registers;
    void *dst = (void *)(base + rtg_off);
    if (src_68k == NULL) return 0;
    if (size > W3D_ARRAY_CAP) size = W3D_ARRAY_CAP;
    memcpy(dst, src_68k, size);
    return (base + rtg_off);
}

ULONG W3D_VertexPointer(W3D_Context *context, void *pointer, int stride, ULONG mode, ULONG flags)
{
    W3D_LOCK();
    /* The array pointer lives in 68k RAM. If it is in CPURAM
     * (0x08000000-0x0FFFFFFF), the ARM reads it DIRECTLY (rtg_hal_amiga_ptr
     * is identity in the firmware) and swap32s each float when reading it
     * (w3d_get_point). No need to copy to RTG. It is only copied to RTG if the
     * array lives outside CPURAM/RTG (e.g. chip RAM), which the ARM does not
     * translate. Here only the pointer is stored; it is sent to the ARM on each
     * DrawArray/DrawElements via w3d_setup_arrays_to_rtg. Stored PER CONTEXT so
     * each app has its own arrays. */
    struct w3d_arr_state *st = w3d_arr_state_get(w3d_ctx_arm(context));
    (void)flags;
    if (!st) { W3D_UNLOCK(); return W3D_NOMEMORY; }
    /* Escribir en el espejo 68k del W3D_Context (que MiniGL y las apps leen/
     * escriben directamente) Y en arr_state (compatibilidad). w3d_setup_arrays
     * lee del espejo. */
    if (context) {
        context->VertexPointer = pointer;
        context->VPStride = stride;
        context->VPMode = mode;
    }
    st->vertex_ptr = pointer;
    st->vertex_stride = stride;
    st->vertex_mode = mode;
    W3D_UNLOCK();
    return W3D_SUCCESS;
}

ULONG W3D_TexCoordPointer(W3D_Context *context, void *pointer, int stride, int unit, int off_v, int off_w, ULONG flags)
{
    W3D_LOCK();
    struct w3d_arr_state *st = w3d_arr_state_get(w3d_ctx_arm(context));
    if (!st) { W3D_UNLOCK(); return W3D_NOMEMORY; }
    if (context && unit < W3D_MAX_TMU) {
        context->TexCoordPointer[unit] = pointer;
        context->TPStride[unit] = stride;
        context->TPVOffs[unit] = off_v;
        context->TPWOffs[unit] = off_w;
        context->TPFlags[unit] = flags;
    }
    st->texcoord_ptr = pointer;
    st->texcoord_stride = stride;
    st->texcoord_off_v = off_v;
    st->texcoord_off_w = off_w;
    st->texcoord_flags = flags;
    W3D_UNLOCK();
    return W3D_SUCCESS;
}

ULONG W3D_ColorPointer(W3D_Context *context, void *pointer, int stride, ULONG format, ULONG mode, ULONG flags)
{
    W3D_LOCK();
    struct w3d_arr_state *st = w3d_arr_state_get(w3d_ctx_arm(context));
    (void)flags;
    if (!st) { W3D_UNLOCK(); return W3D_NOMEMORY; }
    if (context) {
        context->ColorPointer = pointer;
        context->CPStride = stride;
        context->CPMode = format | mode;
    }
    st->color_ptr = pointer;
    st->color_stride = stride;
    st->color_mode = format | mode;
    W3D_UNLOCK();
    return W3D_SUCCESS;
}

ULONG W3D_SecondaryColorPointer(W3D_Context *context, void *pointer, int stride, ULONG format, ULONG mode, ULONG flags)
{
    W3D_LOCK();
    (void)context;
    (void)pointer;
    (void)stride;
    (void)format;
    (void)mode;
    (void)flags;
    W3D_UNLOCK();
    return W3D_SUCCESS;
}

ULONG W3D_FogCoordPointer(W3D_Context *context, void *pointer, int stride, ULONG mode, ULONG flags)
{
    W3D_LOCK();
    (void)context;
    (void)pointer;
    (void)stride;
    (void)mode;
    (void)flags;
    W3D_UNLOCK();
    return W3D_SUCCESS;
}

ULONG W3D_InterleavedArray(W3D_Context *context, void *pointer, int stride, ULONG format, ULONG flags)
{
    W3D_LOCK();
    (void)context;
    (void)pointer;
    (void)stride;
    (void)format;
    (void)flags;
    W3D_UNLOCK();
    return W3D_SUCCESS;
}

ULONG W3D_DrawTriangleV(W3D_Context *context, W3D_TriangleV *triangle)
{
    W3D_LOCK();
    /* DRAWBATCH contract: copy the 3 vertices as a flat W3D_Vertex array to
     * W3D_SCRATCH_VTX and send v via offset[1], tex as cpu_ptr via format[1].
     * We do not share a W3D_TriangleV struct with pointers (68k 4-byte layout vs
     * ARM64 8-byte -> tex/v shifted). */
    uint32_t base = (uint32_t)registers;
    W3D_Vertex *dst;
    W3D_Texture *cpu_tex;
    if (!triangle) { W3D_UNLOCK(); return W3D_ILLEGALINPUT; }
    dst = (W3D_Vertex *)(void *)(base + W3D_SCRATCH_VTX);
    if (triangle->v1) dst[0] = *triangle->v1;
    if (triangle->v2) dst[1] = *triangle->v2;
    if (triangle->v3) dst[2] = *triangle->v3;
    cpu_tex = w3d_tex_to_arm(triangle->tex);
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_offset(1, base + W3D_SCRATCH_VTX);
    w3d_set_format(1, (uint32_t)(uintptr_t)cpu_tex);
    { ULONG _r = w3d_op_via_reg(W3D_OP_DRAWTRIANGLEV); W3D_UNLOCK(); return _r; }
}

ULONG W3D_DrawTriFanV(W3D_Context *context, W3D_TrianglesV *triangles)
{
    W3D_LOCK();
    /* DRAWBATCH contract: copy the vertices (pointer array) to a flat
     * W3D_Vertex array in scratch, send v via offset[1], count via format[0],
     * tex as cpu_ptr via format[1]. We do not share a struct with pointers. */
    uint32_t base = (uint32_t)registers;
    W3D_Vertex *dst;
    W3D_Texture *cpu_tex;
    ULONG i;
    if (!triangles) { W3D_UNLOCK(); return W3D_ILLEGALINPUT; }
    if (triangles->vertexcount > (int)W3D_SCRATCH_VTX_MAX) { W3D_UNLOCK(); return W3D_NOMEMORY; }
    dst = (W3D_Vertex *)(void *)(base + W3D_SCRATCH_VTX);
    for (i = 0; i < (ULONG)triangles->vertexcount; i++)
        if (triangles->v[i]) dst[i] = *triangles->v[i];
    cpu_tex = w3d_tex_to_arm(triangles->tex);
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_offset(1, base + W3D_SCRATCH_VTX);
    w3d_set_format(0, (uint32_t)triangles->vertexcount);
    w3d_set_format(1, (uint32_t)(uintptr_t)cpu_tex);
    { ULONG _r = w3d_op_via_reg(W3D_OP_DRAWTRIFANV); W3D_UNLOCK(); return _r; }
}

ULONG W3D_DrawTriStripV(W3D_Context *context, W3D_TrianglesV *triangles)
{
    W3D_LOCK();
    /* Contrato DRAWBATCH: igual que DrawTriFanV pero opcode TRISTRIPV. */
    uint32_t base = (uint32_t)registers;
    W3D_Vertex *dst;
    W3D_Texture *cpu_tex;
    ULONG i;
    if (!triangles) { W3D_UNLOCK(); return W3D_ILLEGALINPUT; }
    if (triangles->vertexcount > (int)W3D_SCRATCH_VTX_MAX) { W3D_UNLOCK(); return W3D_NOMEMORY; }
    dst = (W3D_Vertex *)(void *)(base + W3D_SCRATCH_VTX);
    for (i = 0; i < (ULONG)triangles->vertexcount; i++)
        if (triangles->v[i]) dst[i] = *triangles->v[i];
    cpu_tex = w3d_tex_to_arm(triangles->tex);
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_offset(1, base + W3D_SCRATCH_VTX);
    w3d_set_format(0, (uint32_t)triangles->vertexcount);
    w3d_set_format(1, (uint32_t)(uintptr_t)cpu_tex);
    { ULONG _r = w3d_op_via_reg(W3D_OP_DRAWTRISTRIPV); W3D_UNLOCK(); return _r; }
}

/* Driver local del shim (visible por el 68k). Los queries se delegan al ARM,
 * que identifica su driver global; aqui solo se necesita una instancia valida
 * para W3D_TestMode / W3D_ScreenMode.Driver. */
W3D_Driver *W3D_TestMode(ULONG ModeID);   /* definido abajo (usado antes) */
static W3D_Driver *w3d_local_driver(void)
{
    static W3D_Driver driver;
    static char name[] = "Wazp3D (soft3d)";
    driver.ChipID   = W3D_CHIP_UNKNOWN;
    driver.formats  = W3D_FMT_A8R8G8B8 | W3D_FMT_R8G8B8;
    driver.name     = name;
    driver.swdriver = W3D_TRUE;
    return &driver;
}

ULONG W3D_BestModeID(struct TagItem *tags)
{
    W3D_LOCK();
    ULONG large = 320, high = 240, bits = 32;
    ULONG ModeID;
    struct TagItem *t;

    /* Parsear los tags W3D_BMI_* (el modo se resuelve en el 68k con
     * cybergraphics, no en el ARM que devuelve 0). */
    for (t = tags; t && t->ti_Tag != TAG_DONE; t++) {
        if (t->ti_Tag == TAG_MORE) { t = (struct TagItem *)t->ti_Data; continue; }
        if (t->ti_Tag == W3D_BMI_WIDTH)  large = t->ti_Data;
        if (t->ti_Tag == W3D_BMI_HEIGHT) high  = t->ti_Data;
        if (t->ti_Tag == W3D_BMI_DEPTH)  bits  = t->ti_Data;
    }

    ModeID = BestCModeIDTags(
        CYBRBIDTG_Depth,        bits,
        CYBRBIDTG_NominalWidth, large,
        CYBRBIDTG_NominalHeight, high,
        TAG_DONE);

    if (W3D_TestMode(ModeID) == NULL) {
        W3D_UNLOCK();
        return (ULONG)INVALID_ID;
    }
    W3D_UNLOCK();
    return ModeID;
}

ULONG W3D_RequestMode(struct TagItem *taglist)
{
    W3D_LOCK();
    /* Sin requester ASL: devolver un modo valido a partir de las tags de
     * tamano (comportamiento portable igual al host). Se conservan las tags
     * W3D_SMR_* utiles y se delega en W3D_BestModeID. */
    struct TagItem tags[8];
    ULONG n = 0, t, d;
    struct TagItem *p;

    if (taglist == NULL) { W3D_UNLOCK(); return (ULONG)INVALID_ID; }

    /* Copiar las tags que W3D_BestModeID entiende (W3D_BMI_*); descartar
     * el resto (W3D_SMR_DRIVER/DESTFMT/TYPE/MODEMASK y ASL). */
    n = 0;
    for (p = taglist; p && p->ti_Tag != TAG_DONE; p++) {
        if (p->ti_Tag == TAG_MORE) { p = (struct TagItem *)p->ti_Data; continue; }
        t = p->ti_Tag; d = p->ti_Data;
        if (t == W3D_BMI_WIDTH || t == W3D_BMI_HEIGHT || t == W3D_BMI_DEPTH) {
            if (n < 6) { tags[n].ti_Tag = t; tags[n].ti_Data = d; n++; }
        }
    }
    tags[n].ti_Tag = TAG_DONE; tags[n].ti_Data = 0;

    W3D_UNLOCK();
    return W3D_BestModeID(tags);
}

/* Lista estatica de modos (max 50, como el original). Se rellena con
 * AllocCModeListTags al primer uso. */
static W3D_ScreenMode w3d_smodelist[50];
static int w3d_smode_count = -1;

W3D_ScreenMode *W3D_GetScreenmodeList(void)
{
    struct CyberModeNode *cmodelist, *cmode;
    W3D_ScreenMode *smode;
    int n;

    if (w3d_smode_count >= 0)
        return (w3d_smode_count > 0) ? w3d_smodelist : (W3D_ScreenMode *)0;
    w3d_smode_count = 0;

    cmodelist = (struct CyberModeNode *)AllocCModeListTags(
        CYBRMREQ_MinDepth, 15, CYBRMREQ_MaxDepth, 32, TAG_DONE);
    if (!cmodelist) return (W3D_ScreenMode *)0;

    smode = w3d_smodelist;
    n = 0;
    cmode = cmodelist;
    while ((cmode = (struct CyberModeNode *)cmode->Node.ln_Succ) != NULL
           && cmode->Node.ln_Succ != NULL && n < 50) {
        smode->ModeID   = cmode->DisplayID;
        smode->Width    = cmode->Width;
        smode->Height   = cmode->Height;
        smode->Depth    = cmode->Depth;
        CopyMem(cmode->ModeText, smode->DisplayName, DISPLAYNAMELEN);
        smode->DisplayName[DISPLAYNAMELEN - 1] = 0;
        smode->Driver   = W3D_TestMode(smode->ModeID);
        smode->Next     = &smode[1];
        smode++; n++;
    }
    if (n > 0)
        (smode - 1)->Next = NULL;
    else
        w3d_smode_count = -1;

    FreeCModeList((struct List *)cmodelist);
    w3d_smode_count = n;
    return (n > 0) ? w3d_smodelist : (W3D_ScreenMode *)0;
}

void W3D_FreeScreenmodeList(W3D_ScreenMode *list)
{
    /* Lista estatica incluida en la libreria: no se puede liberar. */
    (void)list;
}

W3D_Driver *W3D_TestMode(ULONG ModeID)
{
    ULONG bits, bytesperpixel;

    if (ModeID == (ULONG)INVALID_ID) return NULL;
    if (!IsCyberModeID(ModeID))      return NULL;

    bits          = GetCyberIDAttr(CYBRIDATTR_DEPTH, ModeID);
    bytesperpixel = GetCyberIDAttr(CYBRIDATTR_BPPIX, ModeID);

    /* Soft to bitmap: necesita al menos 8bpp y 1 byte/pixel. */
    if (bits < 8)           return NULL;
    if (bytesperpixel < 1)  return NULL;

    return w3d_local_driver();
}

/* ===========================================================================
 * T1 - Contexto, query y estado (completo)
 * ========================================================================= */

ULONG W3D_GetState(W3D_Context *context, ULONG state)
{
    W3D_LOCK();
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_format(0, state);
    { ULONG _r = w3d_op_via_reg(W3D_OP_GETSTATE); W3D_UNLOCK(); return _r; }
}

ULONG W3D_SetState(W3D_Context *context, ULONG state, ULONG action)
{
    W3D_LOCK();
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_format(0, state);
    w3d_set_format(1, action);
    { ULONG _r = w3d_op_via_reg(W3D_OP_SETSTATE); W3D_UNLOCK(); return _r; }
}

ULONG W3D_CheckDriver(void)
{
    W3D_LOCK();
    { ULONG _r = w3d_op_via_reg(W3D_OP_CHECKDRIVER); W3D_UNLOCK(); return _r; }
}

ULONG W3D_LockHardware(W3D_Context *context)
{
    W3D_LOCK();
    w3d_set_offset(0, w3d_ctx_arm(context));
    { ULONG _r = w3d_op_via_reg(W3D_OP_LOCKHARDWARE); W3D_UNLOCK(); return _r; }
}

void W3D_UnLockHardware(W3D_Context *context)
{
    W3D_LOCK();
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_op_via_reg(W3D_OP_UNLOCKHARDWARE);
#ifdef DEBUG_DSTR
//    dstr_hex((void *)registers, "[ULH]", w3d_ctx_arm(context), 0, 0, 0, 0);
#endif
    /* patch: for Quake = draw the image if the usual update-functions are
     * never called. MiniGL presenta el frame via UnLockHardware (no via
     * FlushFrame/Flush). El firmware w3d_flush_frame ya hace return si no hay
     * primitivas dibujadas, asi que es seguro llamarlo siempre. */
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_op_via_reg(W3D_OP_FLUSHFRAME);
    W3D_UNLOCK();
}

void W3D_WaitIdle(W3D_Context *context)
{
    W3D_LOCK();
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_op_via_reg(W3D_OP_WAITIDLE);
    W3D_UNLOCK();
}

ULONG W3D_CheckIdle(W3D_Context *context)
{
    W3D_LOCK();
    w3d_set_offset(0, w3d_ctx_arm(context));
    { ULONG _r = w3d_op_via_reg(W3D_OP_CHECKIDLE); W3D_UNLOCK(); return _r; }
}

ULONG W3D_Query(W3D_Context *context, ULONG query, ULONG destfmt)
{
    ULONG r;
    W3D_LOCK();
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_format(0, query);
    w3d_set_format(1, destfmt);
    r = w3d_op_via_reg(W3D_OP_QUERY);
#if 0 //def DEBUG_DSTR
    {
        static int _qn=0;
        if (_qn<25) { _qn++;
            dstr_hex((void *)registers, "[ShimQ] query= df= result=",
                (uint32_t)query, (uint32_t)destfmt, (uint32_t)r, 0, 0);
        }
    }
#endif
    W3D_UNLOCK(); return r;
}

ULONG W3D_GetTexFmtInfo(W3D_Context *context, ULONG format, ULONG destfmt)
{
    ULONG r;
    W3D_LOCK();
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_format(0, format);
    w3d_set_format(1, destfmt);
    r = w3d_op_via_reg(W3D_OP_GETTEXFMTINFO);
#ifdef DEBUG_DSTR
    {
        static int _tfn=0;
        if (_tfn<25) { _tfn++;
            dstr_hex((void *)registers, "[ShimTF] fmt= df= result=",
                (uint32_t)format, (uint32_t)destfmt, (uint32_t)r, 0, 0);
        }
    }
#endif
    W3D_UNLOCK(); return r;
}

ULONG SupportedFormats(void);

W3D_Driver **W3D_GetDrivers(void)
{
    /* El ARM devuelve el puntero a su array de drivers en RAM del firmware, que
     * el 68k NO puede leer. Construir un driver local (accesible) como hace el
     * shim host, y delegar los queries al ARM (que identifica el driver por su
     * direccion). */
    static W3D_Driver *drivers[2] = { NULL, NULL };
    static W3D_Driver driver;
    static char name[] = "Wazp3D (soft3d)";
    driver.ChipID   = W3D_CHIP_UNKNOWN;
    driver.formats  = SupportedFormats();
    driver.name     = name;
    driver.swdriver = W3D_TRUE;
    drivers[0] = &driver;
    return drivers;
}

struct WAZP3D_parameters parameters;
struct WAZP3D_parameters *Wazp3D=&parameters;
/*==================================================================================*/
ULONG SupportedFormats(void)
{
ULONG formats=0;

    if(Wazp3D->Renderer.ON==0)       /* use Soft to Image */
        formats=HIGHCOLORFORMATS;
    if(Wazp3D->Renderer.ON==1)       /* use Soft to bitmap */
        formats=ALLCOLORFORMATS;     /* v46: now support 8/15/16/24/32 bits */
#ifdef SOFT3DLIB                     /* if is winuae PC */
    if(Wazp3D->Renderer.ON==2)       /* use Hard */
        formats=W3D_FMT_B8G8R8A8;
    if(Wazp3D->Renderer.ON==3)       /* use Hard(Overlay)*/
        formats=ALLCOLORFORMATS;
#else                            /* is aros/morphos */
    if(Wazp3D->Renderer.ON==2)       /* use Hard */
        formats=ALLCOLORFORMATS;
    if(Wazp3D->Renderer.ON==3)       /* use Hard(Overlay)*/
        formats=ALLCOLORFORMATS;
#endif
    if(Wazp3D->OnlyTrueColor.ON)
        formats=TRUECOLORFORMATS;
    return(formats);
}
/*==================================================================================*/
/* Sincroniza el struct `parameters` (68k) con el w3d_params del ARM. Se copia el
 * prefijo portable (hasta MaxPolyHack, antes del #ifdef AMIGA) a la zona RTG y se
 * dispara W3D_OP_SETPARAMS. El layout del prefijo es identico en 68k y ARM. */
static void w3d_sync_params_to_arm(void)
{
    uint32_t base = (uint32_t)registers;
    size_t n = offsetof(struct WAZP3D_parameters, window);
    memcpy((void *)(base + W3D_SCRATCH_PARAMS), &parameters, n);
    w3d_set_offset(0, base + W3D_SCRATCH_PARAMS);
    w3d_op_via_reg(W3D_OP_SETPARAMS);
}
/*==================================================================================*/
static void process_window_events(struct Window *mywin,struct button3D *B)
{
    struct IntuiMessage *imsg;
    struct Gadget *gad;
    BOOL  terminated = FALSE;
    struct button3D *ThisB;
    ULONG value;

    while (!terminated)
    {
        Wait (1 << mywin->UserPort->mp_SigBit);

        /* Use GT_GetIMsg() and GT_ReplyIMsg() for handling */
        /* IntuiMessages with GadTools gadgets.             */
        while ((!terminated) && (imsg = GT_GetIMsg(mywin->UserPort)))
        {
            /* GT_ReplyIMsg() at end of loop */

            switch (imsg->Class)
            {
            case IDCMP_GADGETUP:       /* Buttons only report GADGETUP */
                gad = (struct Gadget *)imsg->IAddress;
                ThisB=&B[gad->GadgetID];

                if(ThisB->CycleNb!=0)
                {
                GT_GetGadgetAttrs(gad, mywin, NULL,GTCY_Active,(ULONG)&value,TAG_DONE);
                ThisB->ON=value;
                }
                else
                {
                ThisB->ON=!ThisB->ON;
                }
                /* Aplicar el cambio al ARM inmediatamente (no esperar a cerrar). */
                w3d_sync_params_to_arm();
                break;

            case IDCMP_CLOSEWINDOW:
                terminated = TRUE;
                break;
            case IDCMP_REFRESHWINDOW:
                /* This handling is REQUIRED with GadTools. */
                GT_BeginRefresh(mywin);
                GT_EndRefresh(mywin, TRUE);
                break;
            }
            /* Use the toolkit message-replying function here... */
            GT_ReplyIMsg(imsg);
        }
    }
}
/*=================================================================*/
void WAZP3D_Settings()
{
    struct button3D *B=&Wazp3D->HardwareLie;
    struct TextAttr Topaz80 = { (STRPTR)"topaz.font", 8, 0, 0, };
    struct Screen    *mysc;
    struct Window    *mywin;
    struct Gadget    *glist=NULL;
    struct Gadget    *gad;
    struct NewGadget ng;
    void   *vi;
    WORD Bnb,n,x,y;
    ULONG value;

    Wazp3D->PrefsIsOpened=TRUE;
#ifdef WAZP3DDEBUG
    Bnb=1+((LONG)&Wazp3D->DebugMemUsage -(LONG)&Wazp3D->HardwareLie)/sizeof(struct button3D);
#else
    Bnb=1+((LONG)&Wazp3D->DebugWazp3D  - (LONG)&Wazp3D->HardwareLie)/sizeof(struct button3D);
#endif
    Wazp3D->DebugWazp3D.ON=LibDebug;

    if ( (mysc = LockPubScreen(NULL)) != NULL )
    {
        if ( (vi = GetVisualInfo(mysc, TAG_END)) != NULL )
        {
            /* GadTools gadgets require this step to be taken */
            gad = CreateContext(&glist);

            NLOOP(Bnb)
            {
                x=220 + mysc->WBorLeft;
                y=12*n + 6 + mysc->WBorTop + (mysc->Font->ta_YSize + 1);
                if((Bnb/2) < n)
                {
                    x=x+230; y=y-Bnb/2*12;
                }
                /* create a button gadget centered below the window title */
                ng.ng_TextAttr    = &Topaz80;
                ng.ng_VisualInfo    = vi;
                ng.ng_LeftEdge    = x;
                ng.ng_TopEdge    = y;
                ng.ng_Width        = 24;
                ng.ng_Height    = 12;
                ng.ng_GadgetText    = (UBYTE*)B[n].name;
                ng.ng_GadgetID    = n;
                ng.ng_Flags        = 0;

                if(B[n].CycleNb!=0)
                {
                    ng.ng_Width        = 24+120;
                    ng.ng_LeftEdge    =  x-120;
                    value            = B[n].ON;
                    gad = CreateGadget(CYCLE_KIND      , gad, &ng, GTCY_Labels,(ULONG)B[n].cyclenames,GTCY_Active,value, TAG_DONE);
                }
                else
                {
                    gad = CreateGadget(CHECKBOX_KIND, gad, &ng, GT_Underscore, '_',  GTCB_Scaled, TRUE,GTCB_Checked,B[n].ON,TAG_DONE);
                }
            }

            if (gad != NULL)
            {
                if ( (mywin = OpenWindowTags(NULL,
                            WA_Title,  Wazp3DPrefsNameTag ,
                            WA_Gadgets, (ULONG)  glist,      WA_AutoAdjust,    TRUE,
                            WA_InnerWidth,       260+220,      WA_InnerHeight,    20+12*Bnb/2,
                            WA_DragBar,    TRUE,      WA_DepthGadget,   TRUE,
                            WA_Activate,   TRUE,      WA_CloseGadget,   TRUE,
                            WA_IDCMP, IDCMP_CLOSEWINDOW |IDCMP_REFRESHWINDOW | BUTTONIDCMP,
                            WA_PubScreen,  (ULONG) mysc,
                            TAG_END)) != NULL )
                {
                    GT_RefreshWindow(mywin, NULL);

                    process_window_events(mywin,B);

                    CloseWindow(mywin);
                }
            }
            /* FreeGadgets() must be called after the context has been
            ** created.  It does nothing if glist is NULL
            */
            FreeGadgets(glist);
            FreeVisualInfo(vi);
        }

        UnlockPubScreen(NULL, mysc);
    }
    LibDebug=Wazp3D->DebugWazp3D.ON;
    Wazp3D->PrefsIsOpened=FALSE;
}

ULONG W3D_QueryDriver(W3D_Driver *driver, ULONG query, ULONG destfmt)
{
    W3D_LOCK();
    /* El driver local del 68k no es la direccion ARM; delegamos al ARM pasando
     * 0 (el firmware usa un driver global, ignora el puntero). */
    (void)driver;
#define W3D_Q_SETTINGS 9999
    if(query==W3D_Q_SETTINGS)
        {
        /* WAZP3D_Settings() es MODAL (bloquea el hilo hasta cerrar la ventana).
         * Liberar el semaforo ANTES de abrirla para que el render loop de la
         * app (otro hilo) pueda seguir dibujando, igual que en el original
         * Wazp3D56.c (que no tiene lock). Si se mantiene el lock, la app se
         * congela hasta cerrar las preferencias. */
        W3D_UNLOCK();
        WAZP3D_Settings();        /* 'backdoor' that start the Wazp3D-Prefs interface */
        /* Tras cerrar la ventana de prefs, sincronizar por si el ultimo cambio
         * no se aplico (los cambios por boton ya se aplican en GADGETUP). */
        w3d_sync_params_to_arm();
        return(W3D_FULLY_SUPPORTED);
        }

    w3d_set_offset(0, 0);
    w3d_set_format(0, query);
    w3d_set_format(1, destfmt);
    { ULONG _r = w3d_op_via_reg(W3D_OP_QUERYDRIVER); W3D_UNLOCK(); return _r; }
}

ULONG W3D_GetDriverTexFmtInfo(W3D_Driver *driver, ULONG format, ULONG destfmt)
{
    W3D_LOCK();
    (void)driver;
    w3d_set_offset(0, 0);
    w3d_set_format(0, format);
    w3d_set_format(1, destfmt);
    { ULONG _r = w3d_op_via_reg(W3D_OP_GETDRIVERTEXFMTINFO); W3D_UNLOCK(); return _r; }
}

ULONG W3D_GetDestFmt(void)
{
    W3D_LOCK();
    { ULONG _r = w3d_op_via_reg(W3D_OP_GETDESTFMT); W3D_UNLOCK(); return _r; }
}

ULONG W3D_GetDriverState(W3D_Context *context)
{
    W3D_LOCK();
    w3d_set_offset(0, w3d_ctx_arm(context));
    { ULONG _r = w3d_op_via_reg(W3D_OP_GETDRIVERSTATE); W3D_UNLOCK(); return _r; }
}

ULONG W3D_Flush(W3D_Context *context)
{
    W3D_LOCK();
    /* Flushear el batch de primitivas sueltas pendiente antes del flush. */
    w3d_batch_flush(w3d_batch_state_get(w3d_ctx_arm(context)));
    w3d_set_offset(0, w3d_ctx_arm(context));
    {
        ULONG _r = w3d_op_via_reg(W3D_OP_FLUSH);
#ifdef DEBUG_DSTR
//        dstr_hex((void *)registers, "[FLUSH]", w3d_ctx_arm(context), 0, 0, 0, 0);
#endif
        W3D_UNLOCK(); return _r;
    }
}

void W3D_FlushFrame(W3D_Context *context)
{
    W3D_LOCK();
    /* Flushear el batch de primitivas sueltas pendiente antes del flush. */
    w3d_batch_flush(w3d_batch_state_get(w3d_ctx_arm(context)));
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_op_via_reg(W3D_OP_FLUSHFRAME);
#ifdef DEBUG_DSTR
//    dstr_hex((void *)registers, "[FLUSH]", w3d_ctx_arm(context), 0, 0, 0, 0);
#endif
    W3D_UNLOCK();
}

ULONG W3D_Hint(W3D_Context *context, ULONG mode, ULONG quality)
{
    W3D_LOCK();
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_format(0, mode);
    w3d_set_format(1, quality);
    { ULONG _r = w3d_op_via_reg(W3D_OP_HINT); W3D_UNLOCK(); return _r; }
}

void W3D_SetFrontFace(W3D_Context *context, ULONG direction)
{
    W3D_LOCK();
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_format(0, direction);
    w3d_op_via_reg(W3D_OP_SETFRONTFACE);
    W3D_UNLOCK();
}

/* ===========================================================================
 * Funciones *Tags (varargs): rellenan un array TagItem y delegan en la version
 * no-Tags. Requeridas por CavalleryW3D y otras apps (W3D_CreateContextTags,
 * W3D_AllocTexObjTags, ...). Sin ellas la app salta a un vector inexistente
 * -> Address Error #80000003.
 * ========================================================================= */
/* Prototipos: las versiones no-Tags se definen mas abajo en el archivo (C99). */
W3D_Context *W3D_CreateContext(ULONG *error, struct TagItem *CCTags);
W3D_Texture *W3D_AllocTexObj(W3D_Context *context, ULONG *error, struct TagItem *ATOTags);
ULONG W3D_RequestMode(struct TagItem *taglist);
ULONG W3D_BestModeID(struct TagItem *tags);
ULONG W3D_SetTextureBlend(W3D_Context *context, struct TagItem *tagList);

W3D_Context *W3D_CreateContextTags(ULONG *error, Tag tag1, ...)
{
    static struct TagItem tag[100];
    va_list va;
    WORD n = 0;
    tag[0].ti_Tag = tag1;
    tag[0].ti_Data = 0;
    va_start(va, tag1);
    do {
        n++;
        tag[n].ti_Tag = va_arg(va, ULONG);
        tag[n].ti_Data = 0;
        if (n & 2) if (tag[n].ti_Tag == TAG_DONE) break;
    } while (n < 100);
    va_end(va);
    return W3D_CreateContext(error, tag);
}

W3D_Texture *W3D_AllocTexObjTags(W3D_Context *context, ULONG *error, Tag tag1, ...)
{
    static struct TagItem tag[100];
    va_list va;
    WORD n = 0;
    tag[n].ti_Tag = tag1;
    tag[n].ti_Data = 0;
    va_start(va, tag1);
    do {
        n++;
        tag[n].ti_Tag = va_arg(va, ULONG);
        tag[n].ti_Data = 0;
        if (n & 2) if (tag[n].ti_Tag == TAG_DONE) break;
    } while (n < 100);
    va_end(va);
    return W3D_AllocTexObj(context, error, tag);
}

ULONG W3D_RequestModeTags(Tag tag1, ...)
{
    static struct TagItem tag[100];
    va_list va;
    WORD n = 0;
    tag[n].ti_Tag = tag1;
    tag[n].ti_Data = 0;
    va_start(va, tag1);
    do {
        n++;
        tag[n].ti_Tag = va_arg(va, ULONG);
        tag[n].ti_Data = 0;
        if (n & 2) if (tag[n].ti_Tag == TAG_DONE) break;
    } while (n < 100);
    va_end(va);
    return W3D_RequestMode(tag);
}

ULONG W3D_BestModeIDTags(Tag tag1, ...)
{
    static struct TagItem tag[100];
    va_list va;
    WORD n = 0;
    tag[n].ti_Tag = tag1;
    tag[n].ti_Data = 0;
    va_start(va, tag1);
    do {
        n++;
        tag[n].ti_Tag = va_arg(va, ULONG);
        tag[n].ti_Data = 0;
        if (n & 2) if (tag[n].ti_Tag == TAG_DONE) break;
    } while (n < 100);
    va_end(va);
    return W3D_BestModeID(tag);
}

ULONG W3D_SetTextureBlendTags(W3D_Context *context, Tag tag1, ...)
{
    static struct TagItem tag[100];
    va_list va;
    WORD n = 0;
    tag[n].ti_Tag = tag1;
    tag[n].ti_Data = 0;
    va_start(va, tag1);
    do {
        n++;
        tag[n].ti_Tag = va_arg(va, ULONG);
        tag[n].ti_Data = 0;
        if (n & 2) if (tag[n].ti_Tag == TAG_DONE) break;
    } while (n < 100);
    va_end(va);
    return W3D_SetTextureBlend(context, tag);
}

/* ===========================================================================
 * T6 - Integracion (contexto con BitMap y draw region)
 * ========================================================================= */

/* Construye un W3D_Bitmap en RTG a partir de un framebuffer Amiga (direccion
 * 32-bit que el ARM ve directamente por identidad) y devuelve su direccion
 * Amiga en la zona RTG. El ARM lee el struct directo (w3dbitmap=TRUE). */
static uint32_t w3d_make_w3dbitmap(uint32_t dest_addr, int width, int height, int bprow, ULONG format)
{
    uint32_t base = (uint32_t)registers;
    W3D_Bitmap *bm = (W3D_Bitmap *)(void *)(base + W3D_SCRATCH_WBM);
    bm->bprow  = bprow;
    bm->width  = width;
    bm->height = height;
    bm->format = format;
    bm->dest   = (void *)(uintptr_t)dest_addr;
    return (base + W3D_SCRATCH_WBM);
}

/* W3D_CreateContext: parsea los CCTags, construye un W3D_Bitmap en RTG
 * apuntando al framebuffer destino (que el ARM ve por identidad, RTG/CPURAM)
 * y lo pasa al firmware con el flag bit 0 de format[0]=1 (w3dbitmap=TRUE).
 *
 * Tags soportados:
 *  - W3D_CC_W3DBM  (W3D_Bitmap*): usar sus campos directamente.
 *  - W3D_CC_BITMAP (struct BitMap* Amiga): leer width/height/depth con
 *    GetBitMapAttr y el base del framebuffer con LockBitMapTags(LBMI_BASEADDRESS).
 * Sin bitmap, SOFT3D no arranca (el ARM devuelve NULL); se crea el contexto
 * igualmente y la app configura el draw region luego con SetDrawRegionWBM. */
W3D_Context *W3D_CreateContext(ULONG *error, struct TagItem *CCTags)
{
    W3D_LOCK();
    uint32_t bm_amiga = 0;
    uint32_t flags = 1;   /* bit 0: W3D_Bitmap */
    W3D_Context *ctx;
    struct TagItem *t;

    for (t = CCTags; t && t->ti_Tag != TAG_DONE; t++) {
        if (t->ti_Tag == W3D_CC_W3DBM && t->ti_Data) {
            W3D_Bitmap *w3dbm = (W3D_Bitmap *)(uintptr_t)t->ti_Data;
            bm_amiga = w3d_make_w3dbitmap((uint32_t)(uintptr_t)w3dbm->dest,
                                          w3dbm->width, w3dbm->height,
                                          w3dbm->bprow, w3dbm->format);
        }
        else if (t->ti_Tag == W3D_CC_BITMAP && t->ti_Data) {
            /* struct BitMap* Amiga: leer width/height/depth del bitmap. */
            struct BitMap *bm = (struct BitMap *)(uintptr_t)t->ti_Data;
            LONG w = GetBitMapAttr(bm, BMA_WIDTH);
            LONG h = GetBitMapAttr(bm, BMA_HEIGHT);
            LONG d = GetBitMapAttr(bm, BMA_DEPTH);
            /* Base del framebuffer: para un AllocBitMap RTG, el plano 0 ya es
             * la direccion del chunky (evita LockBitMapTags, que puede colgar
             * el 68k en cybergraphics). */
            void *base = (void *)(uintptr_t)bm->Planes[0];
            if (base) {
                ULONG fmt;
                if (d == 32) fmt = W3D_FMT_A8R8G8B8;
                else if (d == 24) fmt = W3D_FMT_R8G8B8;
                else fmt = 0;
                bm_amiga = w3d_make_w3dbitmap((uint32_t)(uintptr_t)base,
                                              w, h, bm->BytesPerRow, fmt);
            } else if (bm_amiga == 0) {
                /* fallback: sin base, se crea sin bitmap */
                bm_amiga = 0;
            }
        }
    }

    /* Fallback determinista: si no se obtuvo un bitmap valido, construir uno
     * por defecto (dest en un buffer RTG scratch) para que w3d_create_context
     * SIEMPRE arranque SOFT3D (SC != NULL). Si no, AllocZBuffer/AllocImageBuffer
     * crashean por SC nulo (Data abort ARM). */
    if (bm_amiga == 0) {
        uint32_t base = (uint32_t)registers;
        uint32_t fb = base + W3D_OFF_SCRATCH_68K + 0x50000u;
        bm_amiga = w3d_make_w3dbitmap(fb, 640, 480, 640 * 4, W3D_FMT_A8R8G8B8);
    }

    w3d_set_offset(0, bm_amiga);
    w3d_set_format(0, flags);
    /* Limit of simultaneous contexts (multi-app). If exceeded, reject. */
    if (w3d_ctx_count >= MAX_W3D_CTX) {
        if (error) *error = W3D_NOMEMORY;
        W3D_UNLOCK();
        return NULL;
    }
    ctx = (W3D_Context *)(uintptr_t)w3d_op_via_reg(W3D_OP_CREATECONTEXT);
    if (ctx) {
        /* Save the context handle (RTG offset) returned by the ARM. It is sent
         * in offset[0] on each subsequent call. */
        w3d_ctx_amiga = (uint32_t)(uintptr_t)ctx;
        w3d_ctx_count++;
        if (error) *error = W3D_SUCCESS;
    } else {
        if (error) *error = W3D_NOMEMORY;
    }
    /* MiniGL escribe DIRECTAMENTE en el struct W3D_Context (VertexPointer,
     * TexCoordPointer, ColorPointer, CurrentTex...) sin llamar las funciones
     * W3D_VertexPointer/TexCoordPointer/ColorPointer (ver Wazp3D56.c GetPoint:
     * "MiniGL bug = it dont use W3D_VertexPointer & W3D_TexCoordPointer &
     * W3D_ColorPointer"). El contexto ARM vive en RAM RTG (0x1C300000,
     * accesible por el 68k via la ventana Zorro + MMU), pero su layout difiere
     * del W3D_Context del API y el 68k lo escribe en big-endian. Devolver un
     * ESPEJO del W3D_Context en RAM 68k (AllocMem) que MiniGL pueda escribir
     * en su formato nativo; el handle ARM se guarda en el campo `driver`
     * (offset 0) del espejo. Cada funcion W3D_* traduce el espejo -> handle
     * ARM con w3d_ctx_arm(). */
    if (ctx) {
        W3D_Context *mirror = (W3D_Context *)AllocMem(sizeof(W3D_Context), MEMF_PUBLIC | MEMF_CLEAR);
        if (mirror == NULL) {
            /* Sin RAM 68k para el espejo: devolver el handle ARM (fallback,
             * MiniGL no podrá escribir los arrays pero el resto funciona). */
            W3D_UNLOCK();
            return ctx;
        }
        mirror->driver = ctx;   /* handle ARM en offset 0 */
        /* Copiar los campos de solo-lectura que MiniGL consulta (width/height/
         * format/bprow/depth) desde el contexto ARM. El ARM los devuelve en el
         * struct W3D_Context que creó; el shim no los conoce, así que se dejan
         * 0 (MiniGL usa los del bitmap, no los del contexto). */
        w3d_ctx_mirror[w3d_ctx_count - 1] = mirror;
        W3D_UNLOCK();
        return mirror;
    }
    W3D_UNLOCK();
    return ctx;
}

void W3D_DestroyContext(W3D_Context *context)
{
    W3D_LOCK();
    if (context) {
        w3d_set_offset(0, w3d_ctx_arm(context));
        w3d_op_via_reg(W3D_OP_DESTROYCONTEXT);
        if (w3d_ctx_count > 0) w3d_ctx_count--;
        /* Liberar el slot de arrays de este contexto. */
        {
            int i;
            for (i = 0; i < MAX_W3D_CTX; i++)
                if (arr_state[i].ctx_handle == w3d_ctx_arm(context)) {
                    memset(&arr_state[i], 0, sizeof(arr_state[i]));
                    break;
                }
        }
        /* Liberar la tabla de texturas de este contexto. */
        {
            int i;
            for (i = 0; i < MAX_W3D_CTX; i++)
                if (tex_meta_ctx[i].ctx_handle == w3d_ctx_arm(context)) {
                    memset(&tex_meta_ctx[i], 0, sizeof(tex_meta_ctx[i]));
                    break;
                }
        }
        /* Liberar el espejo 68k del W3D_Context (si es un espejo, no el handle
         * ARM). El espejo se alocó con AllocMem en W3D_CreateContext. */
        {
            int i;
            for (i = 0; i < MAX_W3D_CTX; i++)
                if (w3d_ctx_mirror[i] == context) {
                    FreeMem(context, sizeof(W3D_Context));
                    w3d_ctx_mirror[i] = NULL;
                    break;
                }
        }
    }
    W3D_UNLOCK();
}

ULONG W3D_SetDrawRegion(W3D_Context *context, struct BitMap *bm, int yoffset, W3D_Scissor *scissor)
{
    W3D_LOCK();
    /* El BitMap Amiga vive en RAM 68k; el shim lo traduce a un W3D_Bitmap en
     * RTG. Leemos width/height/depth con GetBitMapAttr y el base del
     * framebuffer con LockBitMapTags(LBMI_BASEADDRESS), construimos un
     * W3D_Bitmap y lo delegamos a SETDRAWREGIONWBM (el ARM lo usa para
     * clear/pen y render). */
    W3D_Scissor sc;
    uint32_t base_addr = 0;
    ULONG fmt;
    LONG w, h, d;
    uint32_t bm_amiga, sc_amiga = 0;

    if (!bm) { W3D_UNLOCK(); return W3D_ILLEGALINPUT; }

    w = GetBitMapAttr(bm, BMA_WIDTH);
    h = GetBitMapAttr(bm, BMA_HEIGHT);
    d = GetBitMapAttr(bm, BMA_DEPTH);

    /* Base del framebuffer: para un AllocBitMap RTG, el plano 0 ya es la
     * direccion del chunky. Evitar LockBitMapTags, que puede colgar el 68k
     * en cybergraphics (ver W3D_CreateContext). */
    base_addr = (uint32_t)(uintptr_t)bm->Planes[0];
    if (!base_addr) { W3D_UNLOCK(); return W3D_ILLEGALINPUT; }

#ifdef DEBUG_DSTR
//    dstr_hex((void *)registers, "[SDR]", w3d_ctx_arm(context),
//             base_addr, (uint32_t)w, (uint32_t)h, (uint32_t)bm->BytesPerRow);
#endif

    if (d == 32) fmt = W3D_FMT_A8R8G8B8;
    else if (d == 24) fmt = W3D_FMT_R8G8B8;
    else fmt = 0;

    bm_amiga = w3d_make_w3dbitmap(base_addr, (int)w, (int)h, bm->BytesPerRow, fmt);

    /* Aplicar yoffset al scissor (si lo da la app). */
    if (scissor) {
        sc = *scissor;
        sc.top += yoffset;
        sc.height -= yoffset;
        sc_amiga = w3d_copy_struct_to_rtg(&sc, sizeof(W3D_Scissor));
    }

    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_offset(1, bm_amiga);
    w3d_set_offset(2, sc_amiga);
    { ULONG _r = w3d_op_via_reg(W3D_OP_SETDRAWREGIONWBM); W3D_UNLOCK(); return _r; }
}

ULONG W3D_SetDrawRegionWBM(W3D_Context *context, W3D_Bitmap *bitmap, W3D_Scissor *scissor)
{
    W3D_LOCK();
    uint32_t bm_amiga = 0, sc_amiga = 0;
    if (bitmap) bm_amiga = w3d_make_w3dbitmap((int32_t)(uintptr_t)bitmap->dest,
                                              bitmap->width, bitmap->height,
                                              bitmap->bprow, bitmap->format);
    if (scissor) sc_amiga = w3d_copy_struct_to_rtg(scissor, sizeof(W3D_Scissor));
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_offset(1, bm_amiga);
    w3d_set_offset(2, sc_amiga);
    { ULONG _r = w3d_op_via_reg(W3D_OP_SETDRAWREGIONWBM); W3D_UNLOCK(); return _r; }
}

ULONG W3D_SetDrawRegionTexture(W3D_Context *context, W3D_Texture *texture, W3D_Scissor *scissor)
{
    W3D_LOCK();
    uint32_t sc_amiga = 0;
    if (scissor) sc_amiga = w3d_copy_struct_to_rtg(scissor, sizeof(W3D_Scissor));
    w3d_set_offset(0, w3d_ctx_arm(context));
    w3d_set_offset(1, (uint32_t)(uintptr_t)texture);
    w3d_set_offset(2, sc_amiga);
    { ULONG _r = w3d_op_via_reg(W3D_OP_SETDRAWREGIONTEXTURE); W3D_UNLOCK(); return _r; }
}

/* ===========================================================================
 * Ciclo de vida de la libreria (reemplaza a Wazp3D56.c al cortar el Makefile).
 * Wazp3D_lib.c llama a WAZP3D_Open/Init/Close/Expunge.
 * ========================================================================= */

void WAZP3D_Open(void)
{
    /* Sin preferencias de fichero en el shim: no-op. */
}

BOOL WAZP3D_Init(void *exec)
{
    /* Inicializar los registros de la tarjeta y el struct W3DData
     * (encuentra la Z3660 via FindConfigDev). */
 
    struct button3D *B=(struct button3D *)&Wazp3D->HardwareLie;
WORD Bnb,n,x,large;
    //if(OpenAmigaLibraries(exec)==FALSE) return(FALSE);
    OpenAmigaLibraries(exec);
    open_w3d_shim();
    /* Inicializar el semaforo que serializa el acceso a w3ddata (multi-app). */
    InitSemaphore(&Wazp3D_sem);

    SREM(WAZP3D_Init)
    firstME=NULL;    /* Tracked memory-allocation    */

    NLOOP(MAXFUNCTIONS)
    {
        Libstrcpy(Wazp3D->FunctionName[1+n],"W3D_");
        Wazp3D->FunctionCalls[1+n]=0;
    }
    Wazp3D->FunctionCallsAll=0;
    Wazp3D->CrashFunctionCall=0;        /*to start the step-by-step with this call */

    Libstrcat(Wazp3D->FunctionName[ 1],"CreateContext");
    Libstrcat(Wazp3D->FunctionName[ 2],"CreateContextTags");
    Libstrcat(Wazp3D->FunctionName[ 3],"DestroyContext");
    Libstrcat(Wazp3D->FunctionName[ 4],"GetState");
    Libstrcat(Wazp3D->FunctionName[ 5],"SetState");
    Libstrcat(Wazp3D->FunctionName[ 6],"Hint");
    Libstrcat(Wazp3D->FunctionName[ 7],"CheckDriver");
    Libstrcat(Wazp3D->FunctionName[ 8],"LockHardware");
    Libstrcat(Wazp3D->FunctionName[ 9],"UnLockHardware");
    Libstrcat(Wazp3D->FunctionName[10],"WaitIdle");
    Libstrcat(Wazp3D->FunctionName[11],"CheckIdle");
    Libstrcat(Wazp3D->FunctionName[12],"Query");
    Libstrcat(Wazp3D->FunctionName[13],"GetTexFmtInfo");
    Libstrcat(Wazp3D->FunctionName[14],"GetDriverState");
    Libstrcat(Wazp3D->FunctionName[15],"GetDestFmt");
    Libstrcat(Wazp3D->FunctionName[16],"GetDrivers");
    Libstrcat(Wazp3D->FunctionName[17],"QueryDriver");
    Libstrcat(Wazp3D->FunctionName[18],"GetDriverTexFmtInfo");
    Libstrcat(Wazp3D->FunctionName[19],"RequestMode");
    Libstrcat(Wazp3D->FunctionName[20],"RequestModeTags");
    Libstrcat(Wazp3D->FunctionName[21],"TestMode");
    Libstrcat(Wazp3D->FunctionName[22],"AllocTexObj");
    Libstrcat(Wazp3D->FunctionName[23],"AllocTexObjTags");
    Libstrcat(Wazp3D->FunctionName[24],"FreeTexObj");
    Libstrcat(Wazp3D->FunctionName[25],"ReleaseTexture");
    Libstrcat(Wazp3D->FunctionName[26],"FlushTextures");
    Libstrcat(Wazp3D->FunctionName[27],"SetFilter");
    Libstrcat(Wazp3D->FunctionName[28],"SetTexEnv");
    Libstrcat(Wazp3D->FunctionName[29],"SetWrapMode");
    Libstrcat(Wazp3D->FunctionName[30],"UpdateTexImage");
    Libstrcat(Wazp3D->FunctionName[31],"UpdateTexSubImage");
    Libstrcat(Wazp3D->FunctionName[32],"UploadTexture");
    Libstrcat(Wazp3D->FunctionName[33],"FreeAllTexObj");
    Libstrcat(Wazp3D->FunctionName[34],"SetChromaTestBounds");
    Libstrcat(Wazp3D->FunctionName[35],"DrawLine");
    Libstrcat(Wazp3D->FunctionName[36],"DrawPoint");
    Libstrcat(Wazp3D->FunctionName[37],"DrawTriangle");
    Libstrcat(Wazp3D->FunctionName[38],"DrawTriFan");
    Libstrcat(Wazp3D->FunctionName[39],"DrawTriStrip");
    Libstrcat(Wazp3D->FunctionName[40],"Flush");
    Libstrcat(Wazp3D->FunctionName[41],"DrawLineStrip");
    Libstrcat(Wazp3D->FunctionName[42],"DrawLineLoop");
    Libstrcat(Wazp3D->FunctionName[43],"ClearDrawRegion");
    Libstrcat(Wazp3D->FunctionName[44],"SetAlphaMode");
    Libstrcat(Wazp3D->FunctionName[45],"SetBlendMode");
    Libstrcat(Wazp3D->FunctionName[46],"SetDrawRegion");
    Libstrcat(Wazp3D->FunctionName[47],"SetDrawRegionWBM");
    Libstrcat(Wazp3D->FunctionName[48],"SetFogParams");
    Libstrcat(Wazp3D->FunctionName[49],"SetLogicOp");
    Libstrcat(Wazp3D->FunctionName[50],"SetColorMask");
    Libstrcat(Wazp3D->FunctionName[51],"SetPenMask");
    Libstrcat(Wazp3D->FunctionName[52],"SetCurrentColor");
    Libstrcat(Wazp3D->FunctionName[53],"SetCurrentPen");
    Libstrcat(Wazp3D->FunctionName[54],"SetScissor");
    Libstrcat(Wazp3D->FunctionName[55],"FlushFrame");
    Libstrcat(Wazp3D->FunctionName[56],"AllocZBuffer");
    Libstrcat(Wazp3D->FunctionName[57],"FreeZBuffer");
    Libstrcat(Wazp3D->FunctionName[58],"ClearZBuffer");
    Libstrcat(Wazp3D->FunctionName[59],"ReadZPixel");
    Libstrcat(Wazp3D->FunctionName[60],"ReadZSpan");
    Libstrcat(Wazp3D->FunctionName[61],"SetZCompareMode");
    Libstrcat(Wazp3D->FunctionName[62],"WriteZPixel");
    Libstrcat(Wazp3D->FunctionName[63],"WriteZSpan");
    Libstrcat(Wazp3D->FunctionName[64],"AllocStencilBuffer");
    Libstrcat(Wazp3D->FunctionName[65],"ClearStencilBuffer");
    Libstrcat(Wazp3D->FunctionName[66],"FillStencilBuffer");
    Libstrcat(Wazp3D->FunctionName[67],"FreeStencilBuffer");
    Libstrcat(Wazp3D->FunctionName[68],"ReadStencilPixel");
    Libstrcat(Wazp3D->FunctionName[69],"ReadStencilSpan");
    Libstrcat(Wazp3D->FunctionName[70],"SetStencilFunc");
    Libstrcat(Wazp3D->FunctionName[71],"SetStencilOp");
    Libstrcat(Wazp3D->FunctionName[72],"SetWriteMask");
    Libstrcat(Wazp3D->FunctionName[73],"WriteStencilPixel");
    Libstrcat(Wazp3D->FunctionName[74],"WriteStencilSpan");
    Libstrcat(Wazp3D->FunctionName[75],"DrawTriangleV");
    Libstrcat(Wazp3D->FunctionName[76],"DrawTriFanV");
    Libstrcat(Wazp3D->FunctionName[77],"DrawTriStripV");
    Libstrcat(Wazp3D->FunctionName[78],"GetScreenmodeList");
    Libstrcat(Wazp3D->FunctionName[79],"FreeScreenmodeList");
    Libstrcat(Wazp3D->FunctionName[80],"BestModeID");
    Libstrcat(Wazp3D->FunctionName[81],"BestModeIDTags");
    Libstrcat(Wazp3D->FunctionName[82],"VertexPointer");
    Libstrcat(Wazp3D->FunctionName[83],"TexCoordPointer");
    Libstrcat(Wazp3D->FunctionName[84],"ColorPointer");
    Libstrcat(Wazp3D->FunctionName[85],"BindTexture");
    Libstrcat(Wazp3D->FunctionName[86],"DrawArray");
    Libstrcat(Wazp3D->FunctionName[87],"DrawElements"),
    Libstrcat(Wazp3D->FunctionName[88],"SetFrontFace");
#ifdef WARP3DV5
    Libstrcat(Wazp3D->FunctionName[89],"SetTextureBlend");
    Libstrcat(Wazp3D->FunctionName[90],"SetTextureBlendTags");
    Libstrcat(Wazp3D->FunctionName[91],"SecondaryColorPointer");
    Libstrcat(Wazp3D->FunctionName[92],"FogCoordPointer");
    Libstrcat(Wazp3D->FunctionName[93],"InterleavedArray");
    Libstrcat(Wazp3D->FunctionName[94],"ClearBuffers");
    Libstrcat(Wazp3D->FunctionName[95],"SetParameter");
    Libstrcat(Wazp3D->FunctionName[96],"PinTexture");
    Libstrcat(Wazp3D->FunctionName[97],"SetDrawRegionTexture");
#endif

    Libstrcpy(Wazp3D->HardwareLie.name,"+HardwareDriver Lie");
    Libstrcpy(Wazp3D->TexFmtLie.name,"+TexFmt Lie");
    Libstrcpy(Wazp3D->HackTexs.name,"+Hack Texs|No (safe)|RGBA (fast)|RGBA/RGB|RGBA/RGB/ARGB");
    Libstrcpy(Wazp3D->UseRatioAlpha.name,"+Use RatioAlpha(20%)");
    Libstrcpy(Wazp3D->UseAlphaMinMax.name,"+Use AlphaMin&Max");
    Libstrcpy(Wazp3D->OnlyTrueColor.name,"+Only TrueColor 24&32");
    Libstrcpy(Wazp3D->SmoothTextures.name,"+Smooth Textures");
    Libstrcpy(Wazp3D->DoMipMaps.name,"+Do MipMaps");
#ifdef SOFT3DLIB
    Libstrcpy(Wazp3D->Renderer.name,"+Renderer|Soft to Image|Soft to bitmap|Hard|Hard(overlay)");
#else

#ifdef __amigaos4__
    Libstrcpy(Wazp3D->Renderer.name,"+Renderer|SoftPPC to Image|SoftPPC to bitmap|Compositing2D");
#else
    Libstrcpy(Wazp3D->Renderer.name,"+Renderer|Soft68k to Image|Soft68k to bitmap");
#endif

#ifdef __AROS__
    Libstrcpy(Wazp3D->Renderer.name,"+Renderer|Soft to Image|Soft to bitmap|Hard|Hard(overlay)");
#endif

#endif
    Libstrcpy(Wazp3D->ReloadTextures.name,"+Reload new Textures");

#ifdef __MORPHOS__
    Libstrcpy(Wazp3D->Renderer.name,"+Renderer|Soft to Image|Soft to bitmap|Hard");
#endif



    Libstrcpy(Wazp3D->PolyMode.name,"PolyHack|No (normal)|Hack:up to 5|More:up to 7");
    Libstrcpy(Wazp3D->PerspMode.name,"Perspective|No (fast)  |Edges only|Simulated");
    Libstrcpy(Wazp3D->TexMode.name,"Texture|No Coloring|GL Coloring|Hacked: Gouraud|Hacked: Flat|No blending");

    Libstrcpy(Wazp3D->UseFog.name,"Use Fog");
    Libstrcpy(Wazp3D->UseColorHack.name,"Use BGcolor Hack");
    Libstrcpy(Wazp3D->UseClearDrawRegion.name,"Use ClearDrawRegion");
    Libstrcpy(Wazp3D->UseClearImage.name,"Use Clear Image");
    Libstrcpy(Wazp3D->UseMinUpdate.name,"Use Min. Update");
    Libstrcpy(Wazp3D->UseAntiImage.name,"AntiAlias Image");
    Libstrcpy(Wazp3D->UseFiltering.name,"Use Filtering");

    Libstrcpy(Wazp3D->QuakeMatrixPatch.name,"Quake,glMatrix Patch");
    Libstrcpy(Wazp3D->IndirectMode.name,"Force IndirectMode");
    Libstrcpy(Wazp3D->UseStateTracker.name,"Use StateTracker");

    Libstrcpy(Wazp3D->DebugWazp3D.name,">>> Enable Debugger >>>");
    Libstrcpy(Wazp3D->DisplayFPS.name,"Display FPS");
    Libstrcpy(Wazp3D->DebugFunction.name,"Debug Function");
    Libstrcpy(Wazp3D->StepFunction.name, "[Step]  Function");
    Libstrcpy(Wazp3D->DebugCalls.name,"Debug Calls");
    Libstrcpy(Wazp3D->DebugAdresses.name,"Debug Adresses");
    Libstrcpy(Wazp3D->DebugAsJSR.name,"Debug as JSR");
    Libstrcpy(Wazp3D->DebugVar.name,"Debug Var name ");
    Libstrcpy(Wazp3D->DebugVal.name,"Debug Var value");
    Libstrcpy(Wazp3D->DebugDoc.name,"Debug Var doc  ");
    Libstrcpy(Wazp3D->DebugState.name,"Debug State");
    Libstrcpy(Wazp3D->DebugDriver.name,"Debug Driver");
    Libstrcpy(Wazp3D->DebugContext.name,"Debug Context");
    Libstrcpy(Wazp3D->DebugTexture.name,"Debug Texture");
    Libstrcpy(Wazp3D->DebugTexNumber.name,"Debug Tex number");
    Libstrcpy(Wazp3D->DebugTexColor.name,"Debug Tex as Color");
    Libstrcpy(Wazp3D->DebugBlendFunction.name,"Debug BlendFunction");
    Libstrcpy(Wazp3D->DebugPoint.name,"Debug Point");
    Libstrcpy(Wazp3D->DebugError.name,"Debug Error");
    Libstrcpy(Wazp3D->DebugWC.name,"Debug WC");
    Libstrcpy(Wazp3D->DebugWT.name,"Debug WT");
    Libstrcpy(Wazp3D->DebugSOFT3D.name,"Debug SOFT3D");
    Libstrcpy(Wazp3D->StepUpdate.name,"[Step] Update");
    Libstrcpy(Wazp3D->StepDrawPoly.name,"[Step] DrawPoly");
    Libstrcpy(Wazp3D->StepSOFT3D.name, "[Step]  SOFT3D");
    Libstrcpy(Wazp3D->StepFunction50.name, "[Step] 50 Functions");
    Libstrcpy(Wazp3D->DebugSC.name,"Debug SC & Debug Hard");
    Libstrcpy(Wazp3D->DebugST.name,"Debug ST");
    Libstrcpy(Wazp3D->DebugSepiaImage.name,"Debug Sepia Image");
    Libstrcpy(Wazp3D->DebugClipper.name,"Debug Clipper");
    Libstrcpy(Wazp3D->DumpTextures.name,"Dump Textures");
    Libstrcpy(Wazp3D->DumpObject.name,"Dump .OBJ(scaled)");
    Libstrcpy(Wazp3D->DebugMemList.name,"Debug MemList");
    Libstrcpy(Wazp3D->DebugMemUsage.name,"Debug MemUsage");

    Bnb=1+((LONG)&Wazp3D->DebugMemUsage -(LONG)&Wazp3D->HardwareLie)/sizeof(struct button3D);
/* get names for cycle-gadgets */
    NLOOP(Bnb)
    {
        B->ON=FALSE;
        B->CycleNb=0;
        B->cyclenames[0]=B->cyclenames[1]=B->cyclenames[2]=B->cyclenames[3]=B->cyclenames[4]=NULL;
        large=Libstrlen(B->name);
        XLOOP(large)
            if(B->name[x]=='|')
                if(B->CycleNb < 5)
                {
                    B->name[x]=0;
                    B->cyclenames[B->CycleNb]=&B->name[x+1];
                    B->CycleNb++;
                }
        B++;
    }

/* default values for checkbox-gadgets */
    Wazp3D->HardwareLie.ON=TRUE;
    Wazp3D->TexFmtLie.ON=TRUE;
    Wazp3D->HackTexs.ON=3;        /* reuse RGBA/RGB/ARGB tex data*/
    Wazp3D->UseColorHack.ON=TRUE;
    Wazp3D->UseClearDrawRegion.ON=TRUE;
    Wazp3D->UseClearImage.ON=TRUE;
    Wazp3D->UseMinUpdate.ON=TRUE;
    Wazp3D->UseRatioAlpha.ON=TRUE;
    Wazp3D->UseAlphaMinMax.ON=TRUE;
    Wazp3D->UseStateTracker.ON=TRUE;
    Wazp3D->UseDLL=FALSE;
    Wazp3D->IndirectMode.ON=TRUE;        /* default = force to (faster) indirect mode */

/* default values for cycle-gadgets */
    Wazp3D->Renderer.ON=1;            /* use Soft to bitmap */
    Wazp3D->PolyMode.ON=1;
    Wazp3D->PerspMode.ON=1;
    Wazp3D->TexMode.ON=0;

#if defined(__AROS__)
    Wazp3D->TexMode.ON=1;             /* we assume that AROS' cpu is fast enough to enable nice features */
    Wazp3D->PerspMode.ON=2;
#endif

#ifdef __MORPHOS__
    Wazp3D->Renderer.ON=2;            /* use hard via TinyGL            */
    Wazp3D->PerspMode.ON=0;           /* not supported via TinyGL :-(    */
    Wazp3D->UseFiltering.ON=1;        /* nice and hard done            */
#endif

#ifdef __amigaos4__
    Wazp3D->TexMode.ON=1;             /* we assume AmigaOS4's cpu is fast enough to enable nice features */
    Wazp3D->PerspMode.ON=1;           /* but sam440 is too slow to emulate perspective... */
    Wazp3D->IndirectMode.ON=FALSE;    /* direct mode only on OS4 */
#endif

    Wazp3D->smode=(W3D_ScreenMode *)&Wazp3D->smodelist;
    Wazp3D->drivertype=W3D_DRIVER_CPU;
    Wazp3D->DriverList[0]=&Wazp3D->driver;
    Wazp3D->DriverList[1]=NULL;

    Libstrcpy(Wazp3D->DriverName,DRIVERNAME);
    Wazp3D->driver.name      =Wazp3D->DriverName;
    Wazp3D->driver.ChipID    =W3D_CHIP_UNKNOWN;
    Wazp3D->driver.formats   =SupportedFormats();
    Wazp3D->driver.swdriver  =W3D_TRUE;

    if(Wazp3D->HardwareLie.ON)
    {
        Wazp3D->drivertype=W3D_DRIVER_3DHW;
        Wazp3D->driver.swdriver=W3D_FALSE;
    }

    return TRUE;
}

void WAZP3D_Close(void)
{
    /* No-op: la tarjeta sigue montada entre opens de la libreria. */
}

void WAZP3D_Expunge(void)
{
    /* Cerrar cybergraphics.library si se abrio. */
    if (CyberGfxBase) {
        CloseLibrary((struct Library *)CyberGfxBase);
        CyberGfxBase = NULL;
    }
    /* Cerrar graphics.library si se abrio. */
    if (GfxBase) {
        CloseLibrary((struct Library *)GfxBase);
        GfxBase = NULL;
    }
    /* Cerrar expansion.library si se abrio. */
    if (ExpansionBase) {
        CloseLibrary((struct Library *)ExpansionBase);
        ExpansionBase = NULL;
    }
}

#endif // USE_BETA21_SOFT3D
