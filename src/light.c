// Lamp light (light.h).
#include <string.h>

#include "light.h"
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

static uint8_t isLamp(const int8_t *r) {
    if ((uint8_t)r[4] & FACE_RUN_REC) {
        return 0;
    }
    return ((uint8_t)r[3] & (MAT_COUNT - 1)) == MAT_LAMP;
}

void lightScan(chunk_t *ch) {
    ch->light &= CHUNK_LIT;
    for (uint8_t i = 0; i < ch->n; i++) {
        if (isLamp(ch->rec[i])) {
            ch->light |= CHUNK_LAMPS;
            return;
        }
    }
}

// Sets the light of every voxel of the chunk at window position w from the lamps in it and its 8
// neighbours (LAMP_REACH is under a chunk). A lit chunk is drawn without its runs (a run has no
// light bits)
static void lightChunk(uint8_t w) {
    static int8_t lamp[LAMPS_MAX][3];
    chunk_t *ch = win[w];
    uint8_t n = 0;
    const int8_t wx = (int8_t)(w % WINDOW), wz = (int8_t)(w / WINDOW);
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
    if (n == 0 && !(ch->light & CHUNK_LIT)) {
        return;                 // the usual case
    }
    const uint8_t lit = lampLight(ch->rec, ch->n, (const int8_t (*)[3])lamp, n);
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
    const uint8_t wx = w % WINDOW, wz = w / WINDOW;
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
            l[0] = (int8_t)(w % WINDOW * CHUNK_SIZE + r[0]);
            l[1] = (int8_t)(w / WINDOW * CHUNK_SIZE + r[2]);
            l[2] = y;
        }
    }
}

uint8_t groundLevel(int8_t x, int8_t z) {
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

// Light only adds up, so an old chunk changes only if a new chunk beside it brought a lamp (one
// that left the window keeps lighting it, as it should)
void lightWindow(const uint8_t *fresh) {
    uint8_t lamps[WINDOW_N];
    for (uint8_t w = 0; w < WINDOW_N; w++) {
        lamps[w] = fresh[w] && (win[w]->light & CHUNK_LAMPS);
    }
    for (uint8_t w = 0; w < WINDOW_N; w++) {
        if (fresh[w] || near(w, lamps)) {
            lightChunk(w);
        }
    }
    lightGround();
}

void lightEdit(uint8_t w, uint8_t lamp) {
    lightScan(win[w]);
    if (!lamp) {
        lightChunk(w);
        return;
    }
    uint8_t changed[WINDOW_N];          // a lamp came or went: the 3 x 3 chunks around it
    memset(changed, 0, sizeof changed);
    changed[w] = 1;
    for (uint8_t i = 0; i < WINDOW_N; i++) {
        if (near(i, changed)) {
            lightChunk(i);
        }
    }
    lightGround();
}

#pragma clang attribute pop
