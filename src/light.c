// Lamp light (light.h).
#include <string.h>

#include "light.h"
#include "colours.h"
#include "world.h"

// Chunk loads and edits only: built for size (CLAUDE.md, "Memory")
#pragma clang attribute push (__attribute__((minsize)), apply_to = function)

// shortcut: lamps that light one chunk, the rest ignored; raise if builds show dark patches
#define LAMPS_MAX    32
_Static_assert(WINDOW * CHUNK_SIZE <= 127, "ground cells relative to the window are int8");

// the level at distance d (0 .. LAMP_REACH + 1) from a lamp, as lampLight computes it
#define LEVEL(d)     ((d) < 2 ? LIGHT_MAX : (LAMP_REACH + 2 - (d)) >> 1)
_Static_assert(LEVEL(0) == LIGHT_MAX && LEVEL(LAMP_REACH) == 1 && LEVEL(LAMP_REACH + 1) == 0, "the falloff");
_Static_assert(LAMP_REACH < CHUNK_SIZE, "lightChunk looks at the 8 neighbours only");

// chunk.S: sets the light bits of every voxel of the n records from its Manhattan distance to the
// nearest of the lamps (a lamp: LIGHT_MAX). Nonzero if any voxel is lit
uint8_t lampLight(int8_t (*rec)[5], uint8_t n, const int8_t (*lamp)[3], uint8_t lamps);

int8_t ground_lamps[GROUND_LAMPS_MAX][3];
uint8_t ground_lamp_count;
uint8_t ground_shades[GROUND_SHADES_MAX][5];
uint8_t ground_shade_count;

static uint8_t isLamp(const int8_t *r) {
    if ((uint8_t)r[4] & FACE_RUN_REC) {
        return 0;
    }
    return ((uint8_t)r[3] & (MAT_COUNT - 1)) == MAT_LAMP;
}

void lightScan(chunk_t *ch) {
    ch->light &= CHUNK_LIT | CHUNK_SHADED;
    for (uint8_t i = 0; i < ch->n; i++) {
        if (isLamp(ch->rec[i])) {
            ch->light |= CHUNK_LAMPS;
            return;
        }
    }
}

// bit x, and 8 z: without the library shifts
static const uint8_t bits[CHUNK_SIZE] = {1, 2, 4, 8, 16, 32, 64, 128};
static const uint8_t row8[CHUNK_SIZE] = {0, 8, 16, 24, 32, 40, 48, 56};

// By day: the shadows of one chunk (a column does not leave it). Sets every voxel's light bits, and
// the ground cells under a block (not those a block stands on). lit: lampLight just set the bits
// to the lamp levels, which brighten the shadows
static void shadeChunk(chunk_t *ch, uint8_t lit) {
    static int8_t top[CHUNK_SIZE * CHUNK_SIZE];     // per column, the least record Y (the highest)
    // nothing above anything, and no light bits to clear
    if (!lit && !(ch->light & (CHUNK_LIT | CHUNK_SHADED)) && (!ch->n || (ch->ymin == ch->ymax && ch->ymin >= 0))) {
        ch->light &= CHUNK_LAMPS;
        return;
    }
    memset(top, 127, sizeof top);
    memset(ch->shade, 0, sizeof ch->shade);
    memset(ch->stand, 0, sizeof ch->stand);
    for (uint8_t i = 0; i < ch->n; i++) {
        const int8_t *r = ch->rec[i];
        if ((uint8_t)r[4] & FACE_RUN_REC) {
            continue;
        }
        int8_t *t = &top[row8[(uint8_t)r[2]] + (uint8_t)r[0]];
        if (r[1] < *t) {
            *t = r[1];
        }
        // Y 0 and 1: the cells on the ground and in its surface
        if (r[1] == 0 || r[1] == 1) {
            ch->stand[(uint8_t)r[2]] |= bits[(uint8_t)r[0]];
        }
    }
    uint8_t shaded = 0;
    for (uint8_t i = 0; i < ch->n; i++) {
        int8_t *r = ch->rec[i];
        if ((uint8_t)r[4] & FACE_RUN_REC) {
            continue;
        }
        uint8_t m = (uint8_t)r[3] & (MAT_LIGHT - 1);
        const uint8_t lamp_bits = lit ? (uint8_t)r[3] - m : 0;
        if (lamp_bits < LIGHT_MAX * MAT_LIGHT && ((uint8_t)r[4] & FACE_TOP) && (m & (MAT_COUNT - 1)) != MAT_LAMP &&
            top[row8[(uint8_t)r[2]] + (uint8_t)r[0]] < r[1]) {
            m |= lamp_bits ? SHADE_HALF * MAT_LIGHT : SHADE_FULL * MAT_LIGHT;
            shaded = 1;
        }
        r[3] = (int8_t)m;
    }
    if (world->ground != WORLD_NO_GROUND) {
        const int8_t *t = top;
        for (uint8_t z = 0; z < CHUNK_SIZE; z++) {
            uint8_t row = 0;
            for (uint8_t bit = 1; bit; bit <<= 1, t++) {
                if (*t < 0) {
                    row |= bit;
                }
            }
            row &= (uint8_t)~ch->stand[z];
            ch->shade[z] = row;
            if (row) {
                shaded = 1;
            }
        }
    }
    ch->light &= CHUNK_LAMPS;
    if (shaded) {
        ch->light |= CHUNK_SHADED;
    }
}

// the light level of ground cell (x, z) from the lamps (ground_lamps)
static uint8_t lampGround(int8_t x, int8_t z) {
    uint8_t level = 0;
    for (uint8_t i = 0; i < ground_lamp_count; i++) {
        const int8_t *l = ground_lamps[i];
        const int8_t dx = (int8_t)(x - l[0]), dz = (int8_t)(z - l[1]);
        const int8_t d = (int8_t)((dx < 0 ? -dx : dx) + (dz < 0 ? -dz : dz) - l[2]);
        if (d <= LAMP_REACH && LEVEL(d) > level) {
            level = LEVEL(d);
        }
    }
    return level;
}

// The cells need[] (a row per z, bit x) of a chunk whose first cell is (x0, z0) as rectangles of
// one kind. A rectangle may also take cells a block stands on (nothing of them shows), so a tree
// is one
static void shadeRects(const uint8_t *cells, const uint8_t *stand, uint8_t x0, uint8_t z0, uint8_t kind) {
    uint8_t need[CHUNK_SIZE];
    memcpy(need, cells, sizeof need);
    for (uint8_t z = 0; z < CHUNK_SIZE; z++) {
        while (need[z]) {
            const uint8_t ok = cells[z] | stand[z];
            uint8_t x = 0, bit = 1;
            while (!(need[z] & bit)) {
                x++;
                bit <<= 1;
            }
            uint8_t m = 0, nx = 0, nz = 1;
            for (; ok & bit; bit <<= 1, nx++) {     // bit ends as 0 past x = 7
                m |= bit;
            }
            need[z] &= (uint8_t)~m;
            while (z + nz < CHUNK_SIZE && (need[z + nz] & m) && ((cells[z + nz] | stand[z + nz]) & m) == m) {
                need[z + nz] &= (uint8_t)~m;
                nz++;
            }
            if (ground_shade_count == GROUND_SHADES_MAX) {
                return;
            }
            uint8_t *s = ground_shades[ground_shade_count++];
            s[0] = (uint8_t)(x0 + x);
            s[1] = (uint8_t)(z0 + z);
            s[2] = nx;
            s[3] = nz;
            s[4] = kind;
        }
    }
}

// The shadowed ground of the window, nearest chunks first (the cap). Lamps brighten it cell by
// cell, so ground_lamps must be listed first (lightGround)
static void shadeGround(void) {
    ground_shade_count = 0;
    for (uint8_t k = 0; k < WINDOW_N; k++) {
        const uint8_t w = visit_order[k];
        const chunk_t *ch = win[w];
        if (!(ch->light & CHUNK_SHADED)) {
            continue;
        }
        const uint8_t x0 = (uint8_t)(win_wx[w] * CHUNK_SIZE), z0 = (uint8_t)(win_wz[w] * CHUNK_SIZE);
        uint8_t full[CHUNK_SIZE], half[CHUNK_SIZE];
        memcpy(full, ch->shade, sizeof full);
        memset(half, 0, sizeof half);
        if (ground_lamp_count) {
            for (uint8_t z = 0; z < CHUNK_SIZE; z++) {
                uint8_t bit = 1;
                for (uint8_t x = 0; x < CHUNK_SIZE; x++, bit <<= 1) {
                    if (!(full[z] & bit)) {
                        continue;
                    }
                    const uint8_t level = lampGround((int8_t)(x0 + x), (int8_t)(z0 + z));
                    if (level) {
                        full[z] &= (uint8_t)~bit;
                        if (level < LIGHT_MAX) {
                            half[z] |= bit;
                        }
                    }
                }
            }
        }
        shadeRects(full, ch->stand, x0, z0, SHADE_FULL);
        shadeRects(half, ch->stand, x0, z0, SHADE_HALF);
    }
}

// Sets the light of every voxel of the chunk at window position w from the lamps in it and its 8
// neighbours (LAMP_REACH is under a chunk). A lit chunk is drawn without its runs (a run has no
// light bits)
static void lightChunk(uint8_t w) {
    static int8_t lamp[LAMPS_MAX][3];
    chunk_t *ch = win[w];
    const uint8_t day = sky_light >= LIGHT_MAX;
    uint8_t n = 0;
    const int8_t wx = (int8_t)(win_wx[w]), wz = (int8_t)(win_wz[w]);
    for (int8_t dz = -1; dz <= 1; dz++) {
        for (int8_t dx = -1; dx <= 1; dx++) {
            const uint8_t nx = (uint8_t)(wx + dx), nz = (uint8_t)(wz + dz);
            if (nx >= WINDOW || nz >= WINDOW) {
                continue;
            }
            const chunk_t *nb = win[nz * WINDOW + nx];
            if (!(nb->light & CHUNK_LAMPS)) {
                continue;
            }
            for (uint8_t i = 0; i < nb->n && n < LAMPS_MAX; i++) {
                const int8_t *r = nb->rec[i];
                if (!isLamp(r)) {
                    continue;
                }
                const int8_t x = (int8_t)(r[0] + dx * CHUNK_SIZE), z = (int8_t)(r[2] + dz * CHUNK_SIZE);
                if (x < -LAMP_REACH || x >= CHUNK_SIZE + LAMP_REACH ||
                    z < -LAMP_REACH || z >= CHUNK_SIZE + LAMP_REACH) {
                    continue;
                }
                lamp[n][0] = x;
                lamp[n][1] = r[1];
                lamp[n][2] = z;
                n++;
            }
        }
    }
    if (!day && n == 0 && !(ch->light & (CHUNK_LIT | CHUNK_SHADED))) {
        return;                 // the usual case
    }
    // by day without lamps there is nothing to ask lampLight (it would only clear the bits)
    const uint8_t lit = n || !day ? lampLight(ch->rec, ch->n, (const int8_t (*)[3])lamp, n) : 0;
    if (day) {
        shadeChunk(ch, lit);    // no runs lost: only top faces are shaded
        return;
    }
    ch->light &= CHUNK_LAMPS;
    if (lit) {
        ch->light |= CHUNK_LIT;
        // shortcut: no runs until reloaded (a run has no light); split runs by light if too slow
        if (ch->runs != WORLD_RUNS_NONE) {
            stripRuns(ch);
        }
    }
}

// whether flag is set for window position w or one of its 8 neighbours
static uint8_t near(uint8_t w, const uint8_t *flag) {
    const uint8_t wx = win_wx[w], wz = win_wz[w];
    for (uint8_t z = wz ? wz - 1 : 0; z <= wz + 1 && z < WINDOW; z++) {
        for (uint8_t x = wx ? wx - 1 : 0; x <= wx + 1 && x < WINDOW; x++) {
            if (flag[z * WINDOW + x]) {
                return 1;
            }
        }
    }
    return 0;
}

// The lamps that light the ground plane (its surface is cell y 0, Y 1), those of the nearest
// chunks first (the cap)
static void lightGround(void) {
    ground_lamp_count = 0;
    if (world->ground == WORLD_NO_GROUND) {
        return;
    }
    for (uint8_t k = 0; k < WINDOW_N; k++) {
        const uint8_t w = visit_order[k];
        const chunk_t *ch = win[w];
        if (!(ch->light & CHUNK_LAMPS)) {
            continue;
        }
        for (uint8_t i = 0; i < ch->n; i++) {
            const int8_t *r = ch->rec[i];
            const int8_t y = (int8_t)(r[1] - 1);
            // a lamp under the ground lights nothing of its surface
            if (!isLamp(r) || y > 0 || y < -LAMP_REACH) {
                continue;
            }
            if (ground_lamp_count == GROUND_LAMPS_MAX) {
                return;
            }
            int8_t *l = ground_lamps[ground_lamp_count++];
            l[0] = (int8_t)(win_wx[w] * CHUNK_SIZE + r[0]);
            l[1] = (int8_t)(win_wz[w] * CHUNK_SIZE + r[2]);
            l[2] = y;
        }
    }
}

uint8_t groundLevel(int8_t x, int8_t z) {
    if (sky_light >= LIGHT_MAX) {
        for (uint8_t i = 0; i < ground_shade_count; i++) {
            const uint8_t *s = ground_shades[i];
            if ((uint8_t)(x - s[0]) < s[2] && (uint8_t)(z - s[1]) < s[3]) {
                return s[4];
            }
        }
        return 0;
    }
    return lampGround(x, z);
}

// Light only adds up, so an old chunk changes only if a new chunk beside it brought a lamp (one
// that left the window keeps lighting it, as it should)
void lightWindow(const uint8_t *fresh) {
    uint8_t lamps[WINDOW_N];
    uint8_t any = 0;                    // a new chunk has lamps: then old ones next to it too
    for (uint8_t w = 0; w < WINDOW_N; w++) {
        lamps[w] = 0;                   // (ifs: see the compiler bug in CLAUDE.md)
        if (fresh[w]) {
            if (win[w]->light & CHUNK_LAMPS) {
                lamps[w] = any = 1;
            }
        }
    }
    for (uint8_t w = 0; w < WINDOW_N; w++) {
        if (fresh[w] || (any && near(w, lamps))) {
            lightChunk(w);
        }
    }
    lightGround();
    if (sky_light >= LIGHT_MAX) {
        shadeGround();
    }
}

void lightRefresh(void) {
    uint8_t all[WINDOW_N];
    memset(all, 1, sizeof all);
    lightWindow(all);
}

void lightEdit(uint8_t w, uint8_t lamp) {
    lightScan(win[w]);
    if (!lamp) {
        lightChunk(w);
    } else {
        uint8_t changed[WINDOW_N];      // a lamp came or went: the 3 x 3 chunks around it
        memset(changed, 0, sizeof changed);
        changed[w] = 1;
        for (uint8_t i = 0; i < WINDOW_N; i++) {
            if (near(i, changed)) {
                lightChunk(i);
            }
        }
        lightGround();
    }
    if (sky_light >= LIGHT_MAX) {
        shadeGround();
    }
}

#pragma clang attribute pop
