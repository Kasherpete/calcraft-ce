// The palette and the material colours (colours.h).
#include <string.h>
#include <graphx.h>

#include "colours.h"
#include "world.h"
#include "day_palettes.h"

// Not per-box code: built for size (CLAUDE.md, "Memory"). Saves ~15 KB of RAM over -O3 inlining
#pragma clang attribute push (__attribute__((minsize)), apply_to = function)

// The blocks: material numbers as in utils/make_world.py, {top, x side, z side, bottom} colour
// bytes mixing the palette (utils/gen_palette.py). A byte of two different colours shows as a
// texture; coal and obsidian swap theirs between top and z side, which keeps the edge visible
#define BLOCKS(F) \
    B(F, 0x05, 0x00, 0x50, 0x00),   /*  0 coal block */ \
    B(F, 0x10, 0x00, 0x01, 0x00),   /*  1 obsidian */ \
    B(F, 0x44, 0x22, 0x42, 0x22),   /*  2 dirt */ \
    B(F, 0xbb, 0x22, 0x42, 0x22),   /*  3 grass: dirt sides */ \
    B(F, 0x94, 0x22, 0x42, 0x22),   /*  4 oak log */ \
    B(F, 0xd5, 0x55, 0x65, 0x50),   /*  5 cobblestone */ \
    B(F, 0x66, 0x55, 0x65, 0x55),   /*  6 stone */ \
    B(F, 0x77, 0xdd, 0x7d, 0xdd),   /*  7 snow */ \
    B(F, 0x88, 0x22, 0x82, 0x22),   /*  8 bricks */ \
    B(F, 0x99, 0x44, 0x94, 0x44),   /*  9 oak planks */ \
    B(F, 0xaa, 0xa9, 0xaa, 0xa9),   /* 10 lamp */ \
    B(F, 0x3b, 0x32, 0x33, 0x32),   /* 11 oak leaves */ \
    B(F, 0xee, 0x11, 0xe1, 0x11),   /* 12 water */ \
    B(F, 0xd4, 0x52, 0x64, 0x52),   /* 13 gravel */ \
    B(F, 0x3d, 0x35, 0x65, 0x35),   /* 14 mossy cobblestone */ \
    B(F, 0xff, 0x99, 0xf9, 0x99)    /* 15 sand */
#define B(F, top, x, z, bottom) {F(top), F(x), F(z), F(bottom)}
#define PLAIN(v)             (v)
// Fogged (materials[MAT_FOGGED + m]): every byte half its first colour, half the sky (FOG)
#define FOG                  (SKY_COLOUR & 0x0f)
#define FOGGED(v)            (((v) & 0xf0) | FOG)
// Highlighted (materials[MAT_HI + m]): every byte its first colour and the next lighter one of its
// second. LIGHT: that colour of palette colour n in nibble n
#define LIGHT(n)             ((unsigned)(0x7C77FFF9DD69B4E5ULL >> (4 * (n))) & 15)
#define HIGHLIGHT(v)         (((v) & 0xf0) | LIGHT((v) & 0x0f))
const uint8_t materials[4 * MAT_COUNT][4] = {
    BLOCKS(PLAIN),
    BLOCKS(FOGGED),
    BLOCKS(HIGHLIGHT),
    BLOCKS(HIGHLIGHT),
};
_Static_assert(MAT_FOGGED == MAT_COUNT, "the fogged materials follow the plain ones");
_Static_assert(MAT_HI == 2 * MAT_COUNT, "the highlighted materials follow the fogged ones");

uint24_t day_time;
uint24_t ground_colour3;
uint24_t bg_dither3;
uint8_t bg_rows[3] = {CENTRE_Y, 0, VIEW_H - CENTRE_Y};

void coloursShow(uint8_t menu) {
    memcpy(gfx_palette, day_palettes[menu ? 0 : day_map[day_time >> 17]], 32);
}

void coloursInit(void) {
    day_time = world ? (uint24_t)world->time << 16 : 0;
    uint8_t g = GROUND_COLOUR;
    if (world && world->ground != WORLD_NO_GROUND) {
        g = materials[world->ground][MAT_TOP];
    }
    ground_colour3 = g * (uint24_t)0x010101;
    bg_dither3 = (uint8_t)((g & 0xf0) | FOG) * (uint24_t)0x010101;
}

#pragma clang attribute pop
