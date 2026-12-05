/*
 * RasterIX command layer for the Z3660.
 *
 * Encodes the command stream expected by the RasterIX 3D core that lives in the
 * Z3660 FPGA and pushes it through the AXI4-Stream FIFO at 0x7FC40000.
 *
 * The encoding is taken verbatim from the vendorised RTL, not from guesswork:
 *   - rasterix/RasterIX/RegisterAndDescriptorDefines.vh  (ops, register layout)
 *   - rasterix/RasterIX/FrameStreamingCore.v             (packet framing)
 *   - XACP ZZ9000 firmware, XX19d-RIX                    (proven usage)
 *
 * This file is part of the Z3660 firmware.
 *
 * RasterIX is Copyright (c) 2023 ToNi3141, GPL-3.0-or-later
 * https://github.com/ToNi3141/RasterIX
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

#ifndef RIX_CMD_H_
#define RIX_CMD_H_

#include <stdint.h>

/* ------------------------------------------------------------------------- */
/* Platform hooks                                                            */
/*                                                                            */
/* rix_cmd.c is portable: it never touches a Xilinx header. The platform     */
/* provides absolute 32-bit register access and calls rix_init() once with   */
/* the FIFO base address (XPAR_PROCESSING_AV_SYSTEM_RIX_CMD_FIFO_BASEADDR on  */
/* the Z3660). A host build that does not use the 3D path need not provide   */
/* these hooks: the linker only pulls rix_cmd.o when something references it.*/
/* ------------------------------------------------------------------------- */
uint32_t rix_plat_read32(uint32_t addr);
/* Where the command FIFO lives, supplied by the platform. */
uint32_t rix_plat_fifo_base(void);
/* Amiga RTG window address to the physical DDR address the GPU must use.
 * The ARM maps that window onto the RTG memory with the MMU, but the GPU is a
 * separate bus master and does not go through it. */
uint32_t rix_plat_fb_phys(uint32_t amiga_addr);

/* DDR window the GPU may use for depth buffers and textures (the pool). */
uint32_t rix_plat_pool_base(void);

/* The GPU's view of a buffer, given the pointer the CPU has. On the firmware the two address
 * spaces are the same and this is the identity; a host process may hold the same memory far above
 * 4 GB, where a (uint32_t)(uintptr_t) cast truncates, so its platform hands out an alias. */
uint32_t rix_plat_fb_dev(void *bm);

/* Where the video output is actually scanning from, in the same address space as the framebuffer
 * the engine draws into. Two different numbers here mean everything is drawn into memory nobody
 * looks at, which is a state the drivers cannot detect on their own. */
uint32_t rix_plat_display_base(void);

/* Width of the scanned frame in pixels. Zero when the platform has no such notion. */
uint32_t rix_plat_screen_width(void);

/* ...and back: an address in the GPU's 32-bit space as something the CPU can read or write. The
 * texture pool and the framebuffer are both written this way. */
void *rix_plat_cpu_ptr(uint32_t addr);
#define RIX_POOL_BYTES 0x01000000u
void     rix_plat_write32(uint32_t addr, uint32_t value);

/* ------------------------------------------------------------------------- */
/* AXI4-Stream FIFO (axi_fifo_mm_s), register offsets and bits               */
/* ------------------------------------------------------------------------- */
#define RIX_FIFO_ISR   0x00u  /* interrupt status                  */
#define RIX_FIFO_IER   0x04u  /* interrupt enable                  */
#define RIX_FIFO_TDFR  0x08u  /* transmit reset (write RIX_FIFO_RESET) */
#define RIX_FIFO_TDFV  0x0Cu  /* transmit vacancy, in 32-bit words */
#define RIX_FIFO_TDFD  0x10u  /* transmit data                     */
#define RIX_FIFO_TLF   0x14u  /* transmit length, in bytes         */
#define RIX_FIFO_RDFR  0x18u
#define RIX_FIFO_RDFO  0x1Cu
#define RIX_FIFO_RDFD  0x20u
#define RIX_FIFO_RLF   0x24u
#define RIX_FIFO_LLR   0x28u

#define RIX_FIFO_RESET     0xA5u
#define RIX_FIFO_ISR_TPOE  0x10000000u  /* transmit packet overrun */
#define RIX_FIFO_ISR_TC    0x08000000u  /* transmit complete       */
#define RIX_FIFO_ISR_TSE   0x02000000u  /* transmit length mismatch */
#define RIX_FIFO_ISR_TRC   0x01000000u  /* transmit reset complete */
#define RIX_FIFO_ISR_ERR   (RIX_FIFO_ISR_TPOE | RIX_FIFO_ISR_TSE)
#define RIX_FIFO_TDFV_MASK 0x3FFFu

/* ------------------------------------------------------------------------- */
/* FrameStreamingCore packet header                                          */
/*                                                                            */
/* RasterIX_0/s_cmd_axis does NOT reach the CommandParser directly: it enters */
/* the FrameStreamingCore, which routes it by a two word header. The parser   */
/* sits on the ST1 output, the input stream is ST0, so every packet is        */
/*   word 0: out=ST1(2) | in=ST0(1) | payload bytes   -> 0x90000000 | bytes   */
/*   word 1: address beat (mandatory, unused for ST0 -> ST1)                  */
/*   word 2..: payload                                                        */
/* ------------------------------------------------------------------------- */
#define RIX_FSC_CH_INT 0u
#define RIX_FSC_CH_ST0 1u
#define RIX_FSC_CH_ST1 2u
#define RIX_FSC_CH_MEM 3u

#define RIX_FSC_HEADER(in, out, bytes) \
    ((((uint32_t)(out)) << 30) | (((uint32_t)(in)) << 28) | (((uint32_t)(bytes)) & 0x0FFFFFFFu))
#define RIX_CMD_HEADER(payload_words) \
    RIX_FSC_HEADER(RIX_FSC_CH_ST0, RIX_FSC_CH_ST1, ((payload_words) * 4u))

/* ------------------------------------------------------------------------- */
/* Opcodes: 4 bits at [31:28], 28 bit immediate                               */
/* ------------------------------------------------------------------------- */
#define RIX_OP_NOP              0u
#define RIX_OP_RENDER_CONFIG    1u
#define RIX_OP_FRAMEBUFFER      2u
#define RIX_OP_TRIANGLE_STREAM  3u
#define RIX_OP_FOG_LUT_STREAM   4u
#define RIX_OP_TEXTURE_STREAM   5u

#define RIX_OPCODE(op, imm) ((((uint32_t)(op)) << 28) | (((uint32_t)(imm)) & 0x0FFFFFFFu))

/* ------------------------------------------------------------------------- */
/* OP_RENDER_CONFIG: register indices (immediate field of the opcode)        */
/* ------------------------------------------------------------------------- */
#define RIX_REG_FEATURE_ENABLE          0u
#define RIX_REG_COLOR_CLEAR_COLOR       1u
#define RIX_REG_DEPTH_CLEAR_DEPTH       2u
#define RIX_REG_FRAGMENT_PIPELINE       3u
#define RIX_REG_STENCIL_BUFFER          4u
#define RIX_REG_FRAGMENT_FOG_COLOR      5u
#define RIX_REG_SCISSOR_START_XY        6u
#define RIX_REG_SCISSOR_END_XY          7u
#define RIX_REG_Y_OFFSET                8u
#define RIX_REG_RENDER_RESOLUTION       9u
#define RIX_REG_TMU0_TEX_ENV           10u
#define RIX_REG_TMU0_TEX_ENV_COLOR     11u
#define RIX_REG_TMU0_TEXTURE_CONFIG    12u
#define RIX_REG_TMU1_TEX_ENV           13u
#define RIX_REG_TMU1_TEX_ENV_COLOR     14u
#define RIX_REG_TMU1_TEXTURE_CONFIG    15u
#define RIX_REG_COLOR_BUFFER_ADDR      16u
#define RIX_REG_DEPTH_BUFFER_ADDR      17u
#define RIX_REG_STENCIL_BUFFER_ADDR    18u
#define RIX_REG_COUNT                  19u

/* RIX_REG_FEATURE_ENABLE */
#define RIX_FEAT_FOG            (1u << 0)
#define RIX_FEAT_BLENDING       (1u << 1)
#define RIX_FEAT_DEPTH_TEST     (1u << 2)
#define RIX_FEAT_ALPHA_TEST     (1u << 3)
#define RIX_FEAT_STENCIL_TEST   (1u << 4)
#define RIX_FEAT_SCISSOR        (1u << 5)
#define RIX_FEAT_TMU0           (1u << 6)
#define RIX_FEAT_TMU1           (1u << 7)
#define RIX_FEAT_LOGIC_OP       (1u << 8)

/* RIX_REG_FRAGMENT_PIPELINE field positions */
#define RIX_FRAG_DEPTH_FUNC_POS     0u
#define RIX_FRAG_ALPHA_FUNC_POS     3u
#define RIX_FRAG_ALPHA_REF_POS      6u
#define RIX_FRAG_DEPTH_MASK_POS    14u
#define RIX_FRAG_COLOR_MASK_A_POS  15u
#define RIX_FRAG_COLOR_MASK_B_POS  16u
#define RIX_FRAG_COLOR_MASK_G_POS  17u
#define RIX_FRAG_COLOR_MASK_R_POS  18u
#define RIX_FRAG_BLEND_S_POS       19u
#define RIX_FRAG_BLEND_D_POS       23u
#define RIX_FRAG_LOGIC_OP_POS      27u

#define RIX_COLOR_MASK_ALL (0xFu << RIX_FRAG_COLOR_MASK_A_POS)

/* RIX_REG_STENCIL_BUFFER field positions */
#define RIX_STENCIL_FUNC_POS        0u
#define RIX_STENCIL_MASK_POS        3u
#define RIX_STENCIL_REF_POS         7u
#define RIX_STENCIL_OP_ZPASS_POS   11u
#define RIX_STENCIL_OP_ZFAIL_POS   14u
#define RIX_STENCIL_OP_FAIL_POS    17u
#define RIX_STENCIL_CLEAR_POS      20u
#define RIX_STENCIL_CLEAR_MASK_POS 24u

/* RIX_REG_TMUn_TEX_ENV field positions */
#define RIX_TEXENV_COMBINE_RGB_POS    0u
#define RIX_TEXENV_COMBINE_ALPHA_POS  3u
#define RIX_TEXENV_SRC_RGB0_POS       6u
#define RIX_TEXENV_SRC_RGB1_POS       8u
#define RIX_TEXENV_SRC_RGB2_POS      10u
#define RIX_TEXENV_SRC_A0_POS        12u
#define RIX_TEXENV_SRC_A1_POS        14u
#define RIX_TEXENV_SRC_A2_POS        16u
#define RIX_TEXENV_OP_RGB0_POS       18u
#define RIX_TEXENV_OP_RGB1_POS       20u
#define RIX_TEXENV_OP_RGB2_POS       22u
#define RIX_TEXENV_OP_A0_POS         24u
#define RIX_TEXENV_OP_A1_POS         25u
#define RIX_TEXENV_OP_A2_POS         26u
#define RIX_TEXENV_SHIFT_RGB_POS     27u
#define RIX_TEXENV_SHIFT_A_POS       29u

/* Argument values. The reference driver's own TEX_ENV (0x00A9C709) is MODULATE with
 * TEXTURE, PREVIOUS and CONSTANT as the three sources and SRC_COLOR in every RGB argument;
 * that is the only combination confirmed on a board and in simulation. With the arguments
 * left at zero the mixer saturates and every textured pixel comes out white. */
#define RIX_TEXARGS_SRC_COLOR        2u
#define RIX_TEXARGS_ZERO             0u

/* RIX_REG_TMUn_TEXTURE_CONFIG field positions */
#define RIX_TEXCFG_WIDTH_POS        0u   /* log2(size), see TextureSampler's mask math */
#define RIX_TEXCFG_MAG_FILTER_POS   10u  /* 0 nearest, 1 bilinear */
#define RIX_TEXCFG_MIN_FILTER_POS   11u
#define RIX_TEXCFG_HEIGHT_POS       4u   /* log2(size)-1 */
#define RIX_TEXCFG_CLAMP_S_POS      8u
#define RIX_TEXCFG_CLAMP_T_POS      9u
#define RIX_TEXCFG_MAG_FILTER_POS  10u   /* 1 = linear */
#define RIX_TEXCFG_MIN_FILTER_POS  11u   /* 1 = linear */
#define RIX_TEXCFG_FORMAT_POS      12u

#define RIX_TEXFMT_RGBA4444 0u
#define RIX_TEXFMT_RGBA5551 1u
#define RIX_TEXFMT_RGB565   2u

/* Comparison functions (depth, alpha, stencil) */
#define RIX_FUNC_ALWAYS   0u
#define RIX_FUNC_NEVER    1u
#define RIX_FUNC_LESS     2u
#define RIX_FUNC_EQUAL    3u
#define RIX_FUNC_LEQUAL   4u
#define RIX_FUNC_GREATER  5u
#define RIX_FUNC_NOTEQUAL 6u
#define RIX_FUNC_GEQUAL   7u

/* Stencil operations */
#define RIX_STENCIL_KEEP       0u
#define RIX_STENCIL_ZERO       1u
#define RIX_STENCIL_REPLACE    2u
#define RIX_STENCIL_INCR       3u
#define RIX_STENCIL_INCR_WRAP  4u
#define RIX_STENCIL_DECR       5u
#define RIX_STENCIL_DECR_WRAP  6u
#define RIX_STENCIL_INVERT     7u

/* Blend factors */
#define RIX_BLEND_ZERO                0u
#define RIX_BLEND_ONE                 1u
#define RIX_BLEND_DST_COLOR           2u
#define RIX_BLEND_SRC_COLOR           3u
#define RIX_BLEND_ONE_MINUS_DST_COLOR 4u
#define RIX_BLEND_ONE_MINUS_SRC_COLOR 5u
#define RIX_BLEND_SRC_ALPHA           6u
#define RIX_BLEND_ONE_MINUS_SRC_ALPHA 7u
#define RIX_BLEND_DST_ALPHA           8u
#define RIX_BLEND_ONE_MINUS_DST_ALPHA 9u
#define RIX_BLEND_SRC_ALPHA_SATURATE 10u

/* Logic operations */
#define RIX_LOGIC_CLEAR        0u
#define RIX_LOGIC_SET          1u
#define RIX_LOGIC_COPY         2u
#define RIX_LOGIC_COPY_INVERT  3u
#define RIX_LOGIC_NOOP         4u
#define RIX_LOGIC_INVERT       5u
#define RIX_LOGIC_AND          6u
#define RIX_LOGIC_NAND         7u
#define RIX_LOGIC_OR           8u
#define RIX_LOGIC_NOR          9u
#define RIX_LOGIC_XOR         10u
#define RIX_LOGIC_EQUIV       11u
#define RIX_LOGIC_AND_REVERSE 12u
#define RIX_LOGIC_AND_INVERT  13u
#define RIX_LOGIC_OR_REVERSE  14u
#define RIX_LOGIC_OR_INVERT   15u

/* Texture environment combine functions */
#define RIX_TEXENV_REPLACE     0u
#define RIX_TEXENV_MODULATE    1u
#define RIX_TEXENV_ADD         2u
#define RIX_TEXENV_ADD_SIGNED  3u
#define RIX_TEXENV_INTERPOLATE 4u
#define RIX_TEXENV_SUBTRACT    5u
#define RIX_TEXENV_DOT3_RGB    6u
#define RIX_TEXENV_DOT3_RGBA   7u

/* Texture environment sources */
#define RIX_TEXSRC_TEXTURE      0u
#define RIX_TEXSRC_CONSTANT     1u
#define RIX_TEXSRC_PRIMARY      2u
#define RIX_TEXSRC_PREVIOUS     3u

/* RGBA8888 in a single word, as used for clear and fog colors */
#define RIX_RGBA(r, g, b, a) \
    ((((uint32_t)(r)) << 24) | (((uint32_t)(g)) << 16) | (((uint32_t)(b)) << 8) | ((uint32_t)(a)))

/* Packed x/y used by resolution and scissor registers */
#define RIX_XY(x, y) ((((uint32_t)(x)) & 0x7FFu) | ((((uint32_t)(y)) & 0x7FFu) << 16))

/* ------------------------------------------------------------------------- */
/* OP_FRAMEBUFFER control bits (low byte of the immediate)                   */
/* ------------------------------------------------------------------------- */
#define RIX_FB_COMMIT     (1u << 0)  /* stream the buffer content to memory  */
#define RIX_FB_MEMSET     (1u << 1)  /* clear with the configured clear value */
#define RIX_FB_SWAP       (1u << 2)  /* swap, acknowledged through fb_swapped */
#define RIX_FB_READ       (1u << 3)  /* read the buffer back                  */
#define RIX_FB_COLOR      (1u << 4)  /* select the color buffer               */
#define RIX_FB_DEPTH      (1u << 5)  /* select the depth buffer               */
#define RIX_FB_STENCIL    (1u << 6)  /* select the stencil buffer             */
#define RIX_FB_SWAP_VSYNC (1u << 7)  /* swap waits for vertical sync          */

/* ------------------------------------------------------------------------- */
/* Triangle descriptor                                                       */
/*                                                                            */
/* Fixed 49 words / 196 bytes, always, even with TMU_COUNT = 1: the TEX1 and  */
/* padding words are part of the wire format (TRIANGLE_STREAM_SIZE in         */
/* RegisterAndDescriptorDefines.vh). Word k of this struct is beat k of the   */
/* stream, so it must stay packed and little endian.                         */
/*                                                                            */
/* Bounding box is S15.0 in both halves; W coefficients are fixed point with */
/* RASTERIZER_FIXPOINT_PRECISION; color, depth and texture coefficients are  */
/* IEEE-754 single precision. Filling these in from the vertex data is the   */
/* triangle setup, which lives in the renderer, not here.                    */
/* ------------------------------------------------------------------------- */
typedef struct
{
    uint32_t reserved;          /*  0 */
    uint32_t bb_start;          /*  1  x[15:0], y[31:16], S15.0 */
    uint32_t bb_end;            /*  2  x[15:0], y[31:16], S15.0 */
    uint32_t w_init[3];         /*  3..5   */
    uint32_t w_x_inc[3];        /*  6..8   */
    uint32_t w_y_inc[3];        /*  9..11  */
    float    color[4];          /* 12..15  RGBA */
    float    color_x_inc[4];    /* 16..19  */
    float    color_y_inc[4];    /* 20..23  */
    float    depth_zw[2];       /* 24..25  z, w */
    float    depth_zw_x_inc[2]; /* 26..27  */
    float    depth_zw_y_inc[2]; /* 28..29  */
    float    tex0_stq[3];       /* 30..32  s, t, q */
    float    tex0_stq_x_inc[3]; /* 33..35  */
    float    tex0_stq_y_inc[3]; /* 36..38  */
    float    tex1_stq[3];       /* 39..41  unused with TMU_COUNT = 1 */
    float    tex1_stq_x_inc[3]; /* 42..44  */
    float    tex1_stq_y_inc[3]; /* 45..47  */
    uint32_t padding;           /* 48 */
} rix_tri_t;

#define RIX_TRI_WORDS 49u
typedef char rix_tri_size_check_[(sizeof(rix_tri_t) == (RIX_TRI_WORDS * 4u)) ? 1 : -1];

#define RIX_FOG_LUT_WORDS 33u
#define RIX_TEXTURE_PAGE_SIZE 2048u

/* ------------------------------------------------------------------------- */
/* Packet API                                                                */
/*                                                                            */
/* One packet is one FrameStreamingCore transfer, so it must fit entirely in */
/* the FIFO: payload + header + address beat must fit in the vacancy. The part */
/* reports 508 words of vacancy when idle, not 512, so the usable payload is    */
/* 506. 500 leaves room for ten triangles (1 opcode + 49 words each) exactly.  */
/* ------------------------------------------------------------------------- */
/* One packet has to fit in one staging buffer, header and address beat included: rix_dma_stage()
 * refuses anything larger than RIX_DMA_WORDS and returns -1, the packet is not sent and - the part
 * that cost a whole afternoon - is not emptied either, so every flush after it fails too. The run
 * drew one frame and then nothing, for ever. 500 words plus the two beats is 502 in a buffer of
 * 448. */
/* Has to fit one staging transfer with its two beats (RIX_DMA_WORDS - 2). */
#define RIX_PKT_WORDS 446u

typedef struct
{
    uint32_t words[RIX_PKT_WORDS];
    uint32_t count;
} rix_pkt_t;

/* Returns 0 on success, negative on FIFO error/timeout. */
int  rix_init(uint32_t fifo_base);
int  rix_send_raw(const uint32_t *words, uint32_t count);

/* ------------------------------------------------------------------------- */
/* Command DMA: reads a command list out of DDR and streams it into the core. */
/* Same wire format the FIFO carried: header, address beat, payload.          */
/* ------------------------------------------------------------------------- */
/* Where the command DMA's registers are. The platform answers with the address
 * the block design gave them (xparameters); zero means there is no DMA. */
uint32_t rix_plat_dma_base(void);
#define RIX_DMA_DMACR     0x00u
#define RIX_DMA_DMASR     0x04u
#define RIX_DMA_SA        0x18u
#define RIX_DMA_LENGTH    0x28u
#define RIX_DMA_SR_HALTED (1u << 0)
/* Send the commands by DMA. On, because that is what the build that ran Cavallery at 26 FPS was
 * doing: the log of that run says "command dma at 0x7FCA0000, 2 x 448 words". The FIFO path is kept
 * whole behind this switch for comparison, not because it is known to be better. */
#ifndef RIX_SEND_DMA
#define RIX_SEND_DMA 1
#endif

#define RIX_DMA_CR_IOC_EN (1u << 12)
#define RIX_DMA_SR_IDLE   (1u << 1)
#define RIX_DMA_SR_IOC    (1u << 12)   /* transfer complete, status only */
#define RIX_DMA_SR_ERR    (1u << 14)
#define RIX_DMA_SR_ERRMASK 0x00000070u /* not ready / slv err / dec err */

/* Sends whatever is staged and returns once the core has taken all of it. */
int rix_wait_idle(void);
uint32_t rix_get_send_mode(void);

/* Platform clock for the transport accounting (XTime ticks, CPU/2). */
uint64_t rix_plat_cycles(void);
void rix_plat_map_fifo(uintptr_t base);
/* Marks the 1 MB section that contains addr as normal non-cacheable, so both processors see DDR
 * directly and no line can go stale. Used for memory the guest writes. */
void rix_plat_map_uncached(uintptr_t addr);
void rix_plat_flush_dcache(uintptr_t addr, uint32_t bytes);
uint64_t rix_tx_get_cycles(void);
uint32_t rix_tx_get_words(void);

/* Last interrupt status register value seen, for bring-up diagnostics: decode
 * it with the RIX_FIFO_ISR_* bits. Also handy to spot a FIFO that is not where
 * we think it is (an unmapped or wrong register reads as rubbish). */
uint32_t rix_last_isr(void);
/* Transmit vacancy in words, as last read. 512 on an idle 512 deep FIFO. */
uint32_t rix_last_vacancy(void);

/* Bring-up trace of the last send, index 0..7:
 *   0 vacancy before, 1 vacancy after the payload, 2 ISR after the payload,
 *   3 ISR right after TLF, 4 last ISR, 5 spins spent waiting for TC,
 *   6 packet words, 7 reserved. All zero until a packet is sent. */
uint32_t rix_trace(uint32_t index);

/* Packet send sequence. The FIFO does not behave like the ZZ9000 reference on
 * this board (it transmits cut through and never reports TC), so the sequence is
 * selectable while we find the one that actually works:
 *   0 = payload then TLF, wait TC   (Xilinx documented order, reference)
 *   1 = TLF then payload, wait TC
 *   2 = payload only, no TLF, no TC (the core counts its own beats, it needs
 *       neither TLAST nor a FIFO packet boundary) */
void rix_set_send_mode(uint32_t mode);

void rix_pkt_reset(rix_pkt_t *p);
int  rix_pkt_flush(rix_pkt_t *p);

/* Command builders. Each one appends to the packet, flushing it first when the
 * command does not fit, so a command is never split across two packets. */
int rix_set_reg(rix_pkt_t *p, uint32_t reg, uint32_t value);
int rix_framebuffer(rix_pkt_t *p, uint32_t pixels, uint32_t control);
int rix_triangle(rix_pkt_t *p, const rix_tri_t *tri);
int rix_fog_lut(rix_pkt_t *p, const uint32_t *lut);
int rix_texture_pages(rix_pkt_t *p, uint32_t tmu, const uint32_t *pages, uint32_t count);

#endif /* RIX_CMD_H_ */
