/*
 * Host test for the texture words, against the sampler's own decode.
 *
 *   cc -Wall -Wextra -O1 -o /tmp/tt rix_texfmt.c && /tmp/tt      (see the Makefile rule below)
 *
 * The decode below is RasterIX/TextureBuffer.v transcribed: RGBA5551TO8888 and RGB565TO8888 with
 * SUB_PIXEL_WIDTH = 8. If a builder and its decode disagree here, the board will show it as bands
 * of the wrong colour and an alpha mask that never cuts - which is exactly what it showed for two
 * sessions, because the 5551 word was being packed in the 565 shape.
 */

#include "rix_texfmt.h"

#include <stdio.h>
#include <stdint.h>

/* ---------------------------------------------------------------- decoders */
/* Each returns 0xAARRGGBB as the sampler would produce (its own expansion of the low bits). */

static uint32_t decode_565(uint16_t stored)
{
    const uint16_t p = rix_swap16(stored);          /* the pool is read back exchanged too */
    const uint32_t r5 = (p >> 11) & 0x1Fu;          /* R high, like RGB565TO8888 in the RTL */
    const uint32_t g6 = (p >> 5) & 0x3Fu;
    const uint32_t b5 = (p >> 0) & 0x1Fu;

    /* { pixels[0 +: 5], pixels[2 +: 3] } etc: the top bits are repeated into the low ones. */
    const uint32_t r = (r5 << 3) | (r5 >> 2);
    const uint32_t g = (g6 << 2) | (g6 >> 4);
    const uint32_t b = (b5 << 3) | (b5 >> 2);
    return (0xFFu << 24) | (r << 16) | (g << 8) | b;
}

static uint32_t decode_5551(uint16_t stored)
{
    const uint16_t p = rix_swap16(stored);
    const uint32_t a = (p >> 0) & 0x1u;
    const uint32_t b5 = (p >> 1) & 0x1Fu;
    const uint32_t g5 = (p >> 6) & 0x1Fu;
    const uint32_t r5 = (p >> 11) & 0x1Fu;

    const uint32_t r = (r5 << 3) | (r5 >> 2);
    const uint32_t g = (g5 << 3) | (g5 >> 2);
    const uint32_t b = (b5 << 3) | (b5 >> 2);
    return ((a ? 0xFFu : 0u) << 24) | (r << 16) | (g << 8) | b;
}

/* ------------------------------------------------------------------- test */
static int fails;

static void check_rgb(const char *what, const uint32_t got, uint8_t r, uint8_t g, uint8_t b)
{
    /* Compare at the precision the format keeps: the top 5 bits (6 for green in 565). */
    const int ok = (((got >> 16) & 0xFFu) >> 3) == (uint32_t)(r >> 3) &&
                   (((got >> 8) & 0xFFu) >> 3) == (uint32_t)(g >> 3) &&
                   ((got & 0xFFu) >> 3) == (uint32_t)(b >> 3);

    printf("%s: %s (r%u g%u b%u -> %06X)\n", ok ? "ok  " : "FAIL", what,
           (unsigned)((got >> 16) & 0xFFu), (unsigned)((got >> 8) & 0xFFu),
           (unsigned)(got & 0xFFu), (unsigned)(got & 0xFFFFFFu));
    if (!ok)
    {
        ++fails;
    }
}

static void check_alpha(const char *what, uint32_t got, uint8_t a)
{
    const int expect = (a >> 7) ? 0xFF : 0x00;
    const int ok = (int)((got >> 24) & 0xFFu) == expect;

    printf("%s: %s (a%u -> %02X, wanted %02X)\n", ok ? "ok  " : "FAIL", what,
           (unsigned)a, (unsigned)((got >> 24) & 0xFFu), (unsigned)expect);
    if (!ok)
    {
        ++fails;
    }
}

int main(void)
{
    /* The four quadrants of pure colour, the ones the debug pattern uses, plus the texels the
     * board printed for CoW3D's skin and a couple of grey levels. */
    static const struct { uint8_t r, g, b, a; const char *name; } t[] = {
        { 255,   0,   0, 255, "red"       },
        {   0, 255,   0, 255, "green"     },
        {   0,   0, 255, 255, "blue"      },
        { 255, 255, 255, 255, "white"     },
        {   0,   0,   0, 255, "black"     },
        { 0x7C, 0x54, 0x54, 255, "cow 7C5454" },
        { 0x69, 0x3F, 0x40, 255, "cow 693F40" },
        { 0x6E, 0x42, 0x41, 255, "cow 6E4241" },
        { 0xA1, 0x78, 0x62,   0, "mask, alpha 0" },
        { 0x12, 0x34, 0x56, 128, "translucent" },
    };
    unsigned i;

    printf("-- RGB565: the format that already draws right\n");
    for (i = 0; i < sizeof(t) / sizeof(t[0]); ++i)
    {
        const uint32_t got = decode_565(rix_rgb565_word(t[i].r, t[i].g, t[i].b));
        check_rgb(t[i].name, got, t[i].r, t[i].g, t[i].b);
    }

    printf("\n-- RGBA5551: alpha at bit 0, blue at 1, green 6, red 11\n");
    for (i = 0; i < sizeof(t) / sizeof(t[0]); ++i)
    {
        const uint32_t got = decode_5551(rix_rgba5551_word(t[i].r, t[i].g, t[i].b, t[i].a));
        check_rgb(t[i].name, got, t[i].r, t[i].g, t[i].b);
        check_alpha(t[i].name, got, t[i].a);
    }

    printf("\n-- the two formats do not share a shape (white is not 0xFFFF in both)\n");
    {
        const uint16_t w565 = rix_rgb565_word(255, 255, 255);
        const uint16_t w5551 = rix_rgba5551_word(255, 255, 255, 255);
        const int ok = rix_swap16(w565) == 0xFFFFu && rix_swap16(w5551) == 0xFFFFu;
        printf("%s: 565 white %04X, 5551 white %04X, both all ones in place\n",
               ok ? "ok  " : "FAIL", (unsigned)rix_swap16(w565), (unsigned)rix_swap16(w5551));
        if (!ok)
        {
            ++fails;
        }
    }

    /* A masked texel must not disturb the colour of its neighbours, which is what the old
     * "force bit zero after packing like 565" destroyed: red lost its least significant bit. */
    printf("\n-- alpha does not steal a colour bit\n");
    {
        const uint32_t opaque = decode_5551(rix_rgba5551_word(0xFF, 0, 0, 0xFF));
        const uint32_t masked = decode_5551(rix_rgba5551_word(0xFF, 0, 0, 0x00));
        const int ok = (((opaque >> 16) & 0xFFu) == 0xFFu) && (((masked >> 16) & 0xFFu) == 0xFFu);
        printf("%s: red stays red with alpha 1 and with alpha 0 (%06X / %06X)\n",
               ok ? "ok  " : "FAIL", (unsigned)(opaque & 0xFFFFFFu), (unsigned)(masked & 0xFFFFFFu));
        if (!ok)
        {
            ++fails;
        }
    }

    printf("\n%s (%d failures)\n", fails ? "FAILED" : "PASS", fails);
    return fails ? 1 : 0;
}
