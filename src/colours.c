// The palette and the material colours (colours.h): the blocks, shaded for the light they are in.
#include <string.h>
#include <graphx.h>

#include "colours.h"
#include "chunks.h"
#include "light.h"
#include "world.h"
#include "day_palettes.h"

// Not per-box code: built for size (CLAUDE.md, "Memory"). Saves ~15 KB of RAM over -O3 inlining
#pragma clang attribute push (__attribute__((minsize)), apply_to = function)

// The blocks: material numbers as in utils/make_world.py, {top, x side, z side, bottom} colour
// bytes mixing the palette (utils/gen_palette.py). A byte of two different colours shows as a
// texture; coal and obsidian swap theirs between top and z side, which keeps the edge visible
const uint8_t blocks[MAT_COUNT][4] = {
    {0x75, 0x88, 0x87, 0x88},   //  0 TNT (MAT_TNT): red, the z side banded white, a grey fuse top
    {0x10, 0x00, 0x01, 0x00},   //  1 obsidian
    {0x44, 0x22, 0x42, 0x22},   //  2 dirt
    {0xbb, 0x22, 0x42, 0x22},   //  3 grass: dirt sides
    {0x94, 0x22, 0x42, 0x22},   //  4 oak log
    {0xd5, 0x55, 0x65, 0x50},   //  5 cobblestone
    {0x66, 0x55, 0x65, 0x55},   //  6 stone
    {0x77, 0xdd, 0x7d, 0xdd},   //  7 snow
    {0x88, 0x22, 0x82, 0x22},   //  8 bricks
    {0x99, 0x44, 0x94, 0x44},   //  9 oak planks
    {0xaa, 0xa9, 0xaa, 0xa9},   // 10 lamp (MAT_LAMP)
    {0x3b, 0x32, 0x33, 0x32},   // 11 oak leaves
    {0xee, 0x11, 0xe1, 0x11},   // 12 water
    {0xc7, 0xcc, 0x7c, 0xcc},   // 13 glass (MAT_GLASS): sky blue and white, opaque
    {0xd6, 0x55, 0x65, 0x55},   // 14 furnace (MAT_FURNACE): stone with a lighter top
    {0xff, 0x99, 0xf9, 0x99},   // 15 sand
};

// the next darker and the next lighter palette colour of each. The darkest colours stay as they
// are, so no block turns black at night
static const uint8_t darker[16]  = {0, 1, 2, 3, 2, 5, 5, 13, 2, 4, 10, 3, 1, 6, 1, 9};
static const uint8_t lighter[16] = {5, 14, 4, 11, 9, 6, 13, 13, 9, 15, 15, 15, 7, 7, 12, 7};

// night (level 0) faces of the blocks whose faces would otherwise match: {block, top, x side,
// z side}, the bottom as the x side
static const uint8_t night_faces[][4] = {
    { 2, 0x40, 0x20, 0x40},     // dirt
    { 4, 0x40, 0x40, 0x20},     // oak log
    { 6, 0x60, 0x50, 0x60},     // stone
    { 8, 0x80, 0x20, 0x40},     // bricks
    {11, 0x30, 0x20, 0x30},     // oak leaves
    {12, 0xe0, 0x10, 0xe0},     // water
};

#define FOG  (SKY_COLOUR & 0x0f)
_Static_assert(MAT_FOGGED == MAT_COUNT && MAT_HI == 2 * MAT_COUNT && MAT_LIGHT == 4 * MAT_COUNT,
               "a material byte: the block, then the fog, highlight and light bits");

uint8_t materials[(LIGHT_MAX + 1) * MAT_LIGHT][4];
uint8_t sky_light;
uint8_t shadows_on = 1;
static uint8_t built_shadows;       // shadows_on as materials[] were built
uint24_t day_time;
uint8_t screen_flash, hurt_flash;
uint24_t ground_colour3[2];
uint24_t bg_dither3[2];
uint8_t bg_rows[3] = {CENTRE_Y, 0, VIEW_H - CENTRE_Y};

// colour byte v, s half steps darker (0 .. 3). The second colour darkens first, so a plain colour
// passes through a checkerboard of itself and the darker one
static uint8_t shade(uint8_t v, uint8_t s) {
    uint8_t a = v >> 4, b = v & 0x0f;
    if (s >= 1) {
        b = darker[b];
    }
    if (s >= 2) {
        a = darker[a];
    }
    if (s >= 3) {
        b = darker[b];
    }
    return (uint8_t)(a << 4 | b);
}

// a background colour byte, 3 times, for even and for odd rows (the checkerboard)
static void rowPair(uint24_t *pair, uint8_t v) {
    pair[0] = v * (uint24_t)0x010101;
    pair[1] = (uint8_t)(v << 4 | v >> 4) * (uint24_t)0x010101;
}

// materials[] and the ground colours for sky_light. A set of MAT_LIGHT per block light level, each
// showing the brighter of that and the sky. The lamp itself is never shaded
static void build(void) {
    built_shadows = shadows_on;
    uint8_t (*mat)[4] = materials;
    for (uint8_t block = 0; block <= LIGHT_MAX; block++, mat += MAT_LIGHT) {
        const uint8_t level = block > sky_light ? block : sky_light;
        for (uint8_t m = 0; m < MAT_COUNT; m++) {
            uint8_t face[4];
            for (uint8_t f = 0; f < 4; f++) {
                face[f] = shade(blocks[m][f], m == MAT_LAMP ? 0 : LIGHT_MAX - level);
            }
            // by day the SHADE_* sets are a block in shadow (light.h): its top darker
            if (shadows_on && sky_light >= LIGHT_MAX && m != MAT_LAMP) {
                if (block == SHADE_FULL) {
                    face[MAT_TOP] = shade(face[MAT_TOP], 2);
                } else if (block == SHADE_HALF) {
                    face[MAT_TOP] = shade(face[MAT_TOP], 1);
                }
            }
            // at level 0 (night) every face is half black (one that starts black has it already). At
            // level 1 (dusk), sides that came out as one solid colour get it on the x side, to keep
            // the edge
            const uint8_t side = face[MAT_XSIDE];
            if (level == 0 && m != MAT_LAMP) {
                for (uint8_t f = 0; f < 4; f++) {
                    if (face[f] & 0xf0) {
                        face[f] &= 0xf0;
                    }
                }
                for (uint8_t i = 0; i < sizeof night_faces / sizeof night_faces[0]; i++) {
                    if (night_faces[i][0] == m) {
                        face[MAT_TOP] = night_faces[i][1];
                        face[MAT_XSIDE] = face[MAT_BOTTOM] = night_faces[i][2];
                        face[MAT_ZSIDE] = night_faces[i][3];
                    }
                }
            } else if (level == 1 && side == face[MAT_ZSIDE] && side >> 4 == (side & 0x0f)) {
                face[MAT_XSIDE] = side & 0xf0;
            }
            // the oak log (4) keeps its x side the lighter one whenever the sky is not at full
            // light, as in its night_faces: its sides swap
            if (m == 4 && level && sky_light < LIGHT_MAX) {
                const uint8_t x = face[MAT_XSIDE];
                face[MAT_XSIDE] = face[MAT_ZSIDE];
                face[MAT_ZSIDE] = x;
            }
            for (uint8_t f = 0; f < 4; f++) {
                const uint8_t v = face[f];
                mat[m][f] = v;
                // fogged: half the first colour, half the sky. Highlighted: the first colour and
                // the next lighter one of the second
                mat[MAT_FOGGED + m][f] = (uint8_t)((v & 0xf0) | FOG);
                mat[MAT_HI + m][f] = (uint8_t)((v & 0xf0) | lighter[v & 0x0f]);
                mat[MAT_HI + MAT_FOGGED + m][f] = mat[MAT_HI + m][f];
            }
        }
    }
    uint8_t g = shade(GROUND_COLOUR, LIGHT_MAX - sky_light);
    if (world && world->ground != WORLD_NO_GROUND) {
        g = materials[world->ground][MAT_TOP];
    }
    rowPair(ground_colour3, g);
    rowPair(bg_dither3, (uint8_t)((g & 0xf0) | FOG));
}

void coloursUpdate(uint8_t menu) {
    const uint8_t sky = menu ? LIGHT_MAX : day_light[day_time >> 17];
    if (sky != sky_light || shadows_on != built_shadows) {
        const uint8_t was_day = sky_light >= LIGHT_MAX;
        sky_light = sky;
        build();
        if (was_day != (sky >= LIGHT_MAX) && win_cx != CHUNK_NONE) {
            lightRefresh();             // shadows <-> lamp light
        }
    }
}

void coloursShow(uint8_t menu) {
    if (screen_flash && !menu) {
        screen_flash--;
        memset(gfx_palette, 0xff, 32);
        return;
    }
    const uint8_t *day = day_palettes[menu ? 0 : day_map[day_time >> 17]];
    memcpy(gfx_palette, day, 32);
    if (hurt_flash && !menu) {
        hurt_flash--;
        // 1555: every channel halved, then half of full red added
        for (uint8_t i = 0; i < 16; i++) {
            gfx_palette[i] = (uint16_t)((((const uint16_t *)day)[i] >> 1 & 0x3def) | 0x4000);
        }
    }
}

void coloursInit(void) {
    day_time = world ? (uint24_t)world->time << 16 : 0;
    sky_light = LIGHT_MAX;
    build();
}

#pragma clang attribute pop
