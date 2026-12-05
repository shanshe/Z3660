/*
 * rix_texfmt.h — the two words the RasterIX sampler decodes, built where they can be checked.
 *
 * Not an opinion: the layout is what RasterIX/TextureBuffer.v decodes, and the two functions there
 * are the specification. With PIXEL_WIDTH = 32, NUMBER_OF_SUB_PIXELS = 4 and the texel 16 bits
 * (PIXEL_WIDTH_INT), SUB_PIXEL_WIDTH is 8, so those lines read, bit by bit of the stored word:
 *
 *   RGB565TO8888        RGB565
 *     A = 0xFF          (the format has no alpha and the sampler hardcodes opaque)
 *     R = pixels[0  +: 5]   -> bits  0.. 4
 *     G = pixels[5  +: 6]   -> bits  5..10
 *     B = pixels[11 +: 5]   -> bits 11..15
 *
 *   RGBA5551TO8888      RGBA5551
 *     A = pixels[0]         -> bit   0      (replicated eight times: it is one bit)
 *     B = pixels[1  +: 5]   -> bits  1.. 5
 *     G = pixels[6  +: 5]   -> bits  6..10
 *     R = pixels[11 +: 5]   -> bits 11..15
 *
 * Both keep red in the high bits, which is why the 565 expression that the board draws correctly is
 * also the shape to build 5551 on: red at 11..15 stays, blue moves up one place to leave bit 0 for
 * the alpha, and green keeps 6..10. Packing it the other way round (red at 1..5, blue at 11..15)
 * swaps red and blue, and the board says so: Cavallery came out blue the one time it was tried.
 *
 * The packing is NOT the cause of CoW3D's colours. That was measured twice before, and this file
 * exists to keep the correct word in one place, not to reopen the question.
 *
 * The stored word also goes up with its two bytes exchanged, which is a property of how the pool
 * is written, not of the format; both builders do it so callers cannot forget.
 *
 * test_rix_texfmt.c checks these against the decode formulas above.
 */

#ifndef RIX_TEXFMT_H_
#define RIX_TEXFMT_H_

#include <stdint.h>

static inline uint16_t rix_swap16(uint16_t v)
{
    return (uint16_t)(((v >> 8) & 0xFFu) | ((v & 0xFFu) << 8));
}

/* RGB565: red at 11, green at 5, blue at 0 - R high, the shape the board draws correctly and
 * the one RGB565TO8888 in the RTL puts B in 0-4, G in 5-10 and R in 11-15. Writing it the other
 * way round (red at 0, blue at 11) exchanges red and blue on screen: measured, it turns
 * Cavallery's red cow blue. The bytes are then exchanged for the pool, as the 5551 does. */
static inline uint16_t rix_rgb565_word(uint8_t r, uint8_t g, uint8_t b)
{
    const uint16_t w = (uint16_t)((((uint32_t)r >> 3) << 11) |
                                  (((uint32_t)g >> 2) << 5) |
                                  (((uint32_t)b >> 3) << 0));
    return rix_swap16(w);
}

/* RGBA5551: alpha at 0, blue at 1, green at 6, red at 11 - red high, the way the 565 that the
 * board already draws correctly has it. The fields are placed and then the bytes exchanged; the
 * alpha is never forced afterwards, because the exchange moves bit 8 to bit 0 and a forced bit
 * would land on a colour field. */
static inline uint16_t rix_rgba5551_word(uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    const uint16_t w = (uint16_t)((((uint32_t)a >> 7) & 1u) |
                                  ((((uint32_t)b >> 3) & 0x1Fu) << 1) |
                                  ((((uint32_t)g >> 3) & 0x1Fu) << 6) |
                                  ((((uint32_t)r >> 3) & 0x1Fu) << 11));
    return rix_swap16(w);
}

#endif /* RIX_TEXFMT_H_ */
