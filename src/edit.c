// Placing and breaking blocks, and the edit log (edit.h). Runs on key presses and chunk loads,
// not per box: plain C, built for size.
#include <stdlib.h>
#include <string.h>
#include <keypadc.h>
#include <time.h>

#include "edit.h"
#include "hud.h"
#include "light.h"
#include "collide.h"
#include "colours.h"
#include "crosshair.h"
#include "engine.h"
#include "player.h"
#include "projection_tables.h"
#include "scene.h"
#include "world.h"

#pragma clang attribute push (__attribute__((minsize)), apply_to = function)

_Static_assert(sizeof(edit_t) == 5, "edit_t is the 5-byte entry of the file");
_Static_assert(CHUNK_SIZE == 8, "x + 8 z, & 7, >> 3");

edit_t   edits[EDIT_MAX];
uint24_t edit_count = 0;

// one byte from two keypad groups (editKeys): group 1 keys keep their bits, group 3's move down 4
#define KEY_BREAK     kb_Del
#define KEY_AIM_UP    kb_Mode
#define KEY_MATERIAL  kb_Graph
#define KEY_AIM_DOWN  (kb_Apps >> 4)
#define KEY_PLACE     (kb_GraphVar >> 4)
#define KEY_INVENTORY (kb_Prgm >> 2)        // group 4: into a bit the others leave free

static uint8_t editKeys(void) {
    return (kb_Data[1] & (KEY_BREAK | KEY_AIM_UP | KEY_MATERIAL)) |
           ((kb_Data[3] & (kb_Apps | kb_GraphVar)) >> 4) | ((kb_Data[4] & kb_Prgm) >> 2);
}

#define ONE           (1L << 16)
#define REPEAT        (CLOCKS_PER_SEC / 4)    // place again while held
#define DIG_STEP      ((uint24_t)CLOCKS_PER_SEC / 8)  // a step of the crosshair's bar
#define DIG_STEPS     6                       // a block breaks after held this many steps on it
#define DENIED_TIME   (CLOCKS_PER_SEC / 3)    // the X after a refused edit
#define AIM_RAMP      (CLOCKS_PER_SEC / 4)    // pitch speeds up from 0 to 192 LCD rows a second in this
                                              // long, and to twice that in as long again
#define AIM_SNAP      (12 << 8)               // let go this near level (~11 deg, as yaw), it eases onto it
#define NOT_FOUND     0xff

static uint8_t  material = 0;
static uint8_t  keys_last = 0;               // editKeys at the last editUpdate
static uint8_t  keys_seen = 0;               // keys down at an editPoll since then
static uint24_t aim = CROSSHAIR_CENTRE << 8;  // the crosshair's centre, in 1/256 LCD rows
static uint24_t aim_held = 0;                 // clock ticks the aim keys have been held
static uint24_t repeat_time = 0;              // place: since the last; break: held on dig_cell
static int24_t  dig_cell[3];
static uint8_t  attacked = 0;                // this press hit a mob: no repeats
static uint24_t denied_time = 0;
static uint24_t idle_time = 0;
uint8_t edit_active = 1;
uint8_t crosshair_hide = 15;
// what target was cast from: the eye, the step angle, the crosshair row, 0 (STALE there: cast
// again, the world changed or the crosshair was hidden)
static uint8_t target_from[15];
#define STALE  (target_from[14] = 1)


// ---- the log ----

// the first entry whose key is at least key (edit_count if none)
static uint24_t lowerBound(uint32_t key) {
    uint24_t lo = 0, hi = edit_count;
    while (lo < hi) {
        const uint24_t mid = (lo + hi) >> 1;
        if (editKey(&edits[mid]) < key) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo;
}

void editLoad(const edit_t *e, uint24_t n) {
    memcpy(edits, e, n * sizeof(edit_t));
    edit_count = n;
}

// the chunk index of (cx, cz), or -1 outside the world
static int24_t chunkIndex(int24_t cx, int24_t cz) {
    if (cx < 0 || cz < 0) {
        return -1;
    }
    if (cx >= world->size_x || cz >= world->size_z) {
        return -1;
    }
    return cz * world->size_x + cx;
}

// what the world file holds in a cell: its material, or EDIT_AIR (runs are not voxels)
static uint8_t fileMaterial(int24_t cx, int24_t cz, uint8_t xz, int8_t y) {
    uint8_t n, runs;
    const world_voxel_t *v = worldChunk(cx, cz, &n, &runs);
    for (; n != 0; n--, v++) {
        if (v->xz == xz && v->y == y && !(v->faces & FACE_RUN_REC)) {
            return v->mat;
        }
    }
    return EDIT_AIR;
}

// The log entry of a cell becomes mat. No entry when that is what the file holds. 0 if the log is
// full
static uint8_t logSet(int24_t cx, int24_t cz, uint8_t xz, int8_t y, uint8_t mat) {
    edit_t e = {(uint16_t)chunkIndex(cx, cz), xz, y, mat};
    const uint32_t key = editKey(&e);
    const uint24_t i = lowerBound(key);
    const uint8_t found = i < edit_count && editKey(&edits[i]) == key;
    const uint8_t same = mat == fileMaterial(cx, cz, xz, y);
    if (found) {
        if (same) {
            edit_count--;
            memmove(&edits[i], &edits[i + 1], (edit_count - i) * sizeof(edit_t));
        } else {
            edits[i].mat = mat;
        }
        return 1;
    }
    if (same) {
        return 1;
    }
    if (edit_count == EDIT_MAX) {
        return 0;
    }
    memmove(&edits[i + 1], &edits[i], (edit_count - i) * sizeof(edit_t));
    edits[i] = e;
    edit_count++;
    return 1;
}


// ---- chunk records ----

#pragma clang attribute pop     // per frame: for speed

// the voxel record of chunk-local cell (x, Y = y + 1, z), or NOT_FOUND (runs are skipped): chunk.S
// (raycast calls it every frame the ray moves, for each cell in the chunk's Y range)
uint8_t findRecord(const int8_t (*rec)[5], uint8_t n, uint8_t x, int8_t Y, uint8_t z);
_Static_assert(NOT_FOUND == 0xff && FACE_RUN_REC == 0x80, "chunk.S findRecord");
#define findRecord(ch, x, Y, z)  findRecord((const int8_t (*)[5])(ch)->rec, (ch)->n, (x), (Y), (z))

#pragma clang attribute push (__attribute__((minsize)), apply_to = function)

// the voxel records of a chunk (runs not counted)
static uint8_t voxelCount(const chunk_t *ch) {
    uint8_t n = 0;
    for (uint8_t i = 0; i < ch->n; i++) {
        if (!((uint8_t)ch->rec[i][4] & FACE_RUN_REC)) {
            n++;
        }
    }
    return n;
}

void stripRuns(chunk_t *ch) {
    uint8_t k = 0;
    for (uint8_t i = 0; i < ch->n; i++) {
        if (!((uint8_t)ch->rec[i][4] & FACE_RUN_REC)) {
            if (k != i) {
                memcpy(ch->rec[k], ch->rec[i], 5);
            }
            k++;
        }
    }
    ch->n = k;
    ch->nruns = 0;
    ch->runs = WORLD_RUNS_NONE;
    ch->mixed = 0;
    ch->sorted = 0;
}

static void removeRecord(chunk_t *ch, uint8_t i) {
    ch->n--;
    if (i != ch->n) {
        memcpy(ch->rec[i], ch->rec[ch->n], 5);
    }
}

static void addRecord(chunk_t *ch, uint8_t x, int8_t Y, uint8_t z, uint8_t mat) {
    int8_t *r = ch->rec[ch->n++];
    r[0] = (int8_t)x;
    r[1] = Y;
    r[2] = (int8_t)z;
    r[3] = (int8_t)mat;
    r[4] = 0;                   // computeExposure sets them
}

// ymin / ymax from the records (n > 0), and a new sort
static void chunkRange(chunk_t *ch) {
    if (ch->n) {
        int8_t lo = ch->rec[0][1], hi = lo;
        for (uint8_t i = 1; i < ch->n; i++) {
            const int8_t Y = ch->rec[i][1];
            if (Y < lo) {
                lo = Y;
            }
            if (Y > hi) {
                hi = Y;
            }
        }
        ch->ymin = lo;
        ch->ymax = hi;
    }
    ch->sorted = 0;
}

uint8_t editChunkHas(int24_t cx, int24_t cz) {
    const int24_t c = chunkIndex(cx, cz);
    if (c < 0) {
        return 0;
    }
    const edit_t first = {(uint16_t)c, 0, -128, 0};
    const uint24_t i = lowerBound(editKey(&first));
    return i < edit_count && edits[i].chunk == (uint16_t)c;
}

void editApplyChunk(chunk_t *ch) {
    if (edit_count == 0) {
        return;                 // (the usual case: no multiply)
    }
    const int24_t c = chunkIndex(ch->cx, ch->cz);
    if (c < 0) {
        return;
    }
    const edit_t first = {(uint16_t)c, 0, -128, 0};
    uint24_t i = lowerBound(editKey(&first));
    const uint24_t start = i;
    while (i < edit_count && edits[i].chunk == (uint16_t)c) {
        i++;
    }
    if (i == start) {
        return;
    }
    stripRuns(ch);
    // removals and changes first, then the voxels new to the chunk: it never holds more than
    // CHUNK_MAX at once (editSet made sure the result fits)
    for (uint24_t k = start; k < i; k++) {
        const edit_t *e = &edits[k];
        const uint8_t r = findRecord(ch, e->xz & 7, (int8_t)(e->y + 1), e->xz >> 3);
        if (r != NOT_FOUND) {
            if (e->mat == EDIT_AIR) {
                removeRecord(ch, r);
            } else {
                ch->rec[r][3] = (int8_t)e->mat;
            }
        }
    }
    for (uint24_t k = start; k < i; k++) {
        const edit_t *e = &edits[k];
        if (e->mat != EDIT_AIR && ch->n < CHUNK_MAX &&
            findRecord(ch, e->xz & 7, (int8_t)(e->y + 1), e->xz >> 3) == NOT_FOUND) {
            addRecord(ch, e->xz & 7, (int8_t)(e->y + 1), e->xz >> 3, e->mat);
        }
    }
    chunkRange(ch);
    ch->edited = 1;
}


// ---- editing ----

// the window position of chunk ch (in the window)
static uint8_t windowPos(const chunk_t *ch) {
    return (uint8_t)((ch->cz - win_cz + WINDOW_HALF) * WINDOW + (ch->cx - win_cx + WINDOW_HALF));
}

// window positions whose exposed faces editFinish recomputes: EXPOSE, plus RELIGHT for the chunk
// edited itself (LAMP: a lamp came or went)
#define EXPOSE   1
#define RELIGHT  2
#define LAMP     4
static uint8_t expose_due[WINDOW_N];

// Cell (x, y, z) becomes material mat (EDIT_AIR: empty): the log and the chunk's records; the
// exposed faces, light and collision wait for editFinish (an explosion does many cells, then one
// recompute per chunk). 0 if it cannot be done (outside the world or the window, the chunk or
// the log full)
static uint8_t editCell(int24_t x, int24_t y, int24_t z, uint8_t mat) {
    const int24_t cx = x >> 3, cz = z >> 3;
    if (chunkIndex(cx, cz) < 0 || y < WORLD_Y_MIN || y > WORLD_Y_MAX) {
        return 0;
    }
    chunk_t *ch = windowChunk(cx, cz);
    if (ch == NULL) {
        return 0;
    }
    const uint8_t lx = x & 7, lz = z & 7, xz = (uint8_t)(lx + (lz << 3));
    const int8_t Y = (int8_t)(y + 1);
    const uint8_t r = findRecord(ch, lx, Y, lz);
    if (r == NOT_FOUND && mat == EDIT_AIR) {
        return 0;
    }
    if (r == NOT_FOUND && voxelCount(ch) >= CHUNK_MAX) {
        return 0;
    }
    if (!logSet(cx, cz, xz, (int8_t)y, mat)) {
        return 0;
    }

    const uint8_t lamp = mat == MAT_LAMP ||
                         (r != NOT_FOUND && ((uint8_t)ch->rec[r][3] & (MAT_COUNT - 1)) == MAT_LAMP);

    // the records: runs off first (stripping them moves the records)
    stripRuns(ch);
    const uint8_t i = findRecord(ch, lx, Y, lz);
    if (mat == EDIT_AIR) {
        removeRecord(ch, i);
    } else if (i != NOT_FOUND) {
        ch->rec[i][3] = (int8_t)mat;
    } else {
        addRecord(ch, lx, Y, lz, mat);
    }
    chunkRange(ch);
    ch->edited = 1;

    // the exposed faces: the chunk, and a neighbour the cell touches
    const uint8_t w = windowPos(ch);
    expose_due[w] |= (uint8_t)(EXPOSE | RELIGHT | (lamp ? LAMP : 0));
    if (lx == 0 && win_wx[w] > 0) {
        expose_due[w - 1] |= EXPOSE;
    }
    if (lx == CHUNK_SIZE - 1 && win_wx[w] < WINDOW - 1) {
        expose_due[w + 1] |= EXPOSE;
    }
    if (lz == 0 && w >= WINDOW) {
        expose_due[w - WINDOW] |= EXPOSE;
    }
    if (lz == CHUNK_SIZE - 1 && w < WINDOW_N - WINDOW) {
        expose_due[w + WINDOW] |= EXPOSE;
    }
    return 1;
}

// after editCell: the exposed faces, light and collision of the chunks it changed
static void editFinish(void) {
    for (uint8_t w = 0; w < WINDOW_N; w++) {
        if (expose_due[w]) {
            computeExposure(w);
        }
    }
    for (uint8_t w = 0; w < WINDOW_N; w++) {
        if (expose_due[w] & RELIGHT) {
            lightEdit(w, expose_due[w] & LAMP);
        }
    }
    memset(expose_due, 0, sizeof expose_due);
    collideInvalidate();
    STALE;
}

static uint8_t editSet(int24_t x, int24_t y, int24_t z, uint8_t mat) {
    const uint8_t ok = editCell(x, y, z, mat);
    if (ok) {
        editFinish();
    }
    return ok;
}

#pragma clang attribute pop     // per frame: for speed

// what a ray meets in cell (x, y, z): a material, EDIT_AIR, or OUTSIDE (beyond the window)
#define OUTSIDE  0xfe
static uint8_t cellAt(int24_t x, int24_t y, int24_t z) {
    if (y < WORLD_Y_MIN || y > WORLD_Y_MAX) {
        return EDIT_AIR;
    }
    const chunk_t *ch = windowChunk(x >> 3, z >> 3);
    if (ch == NULL) {
        return OUTSIDE;
    }
    // most ray cells are above or below the chunk's records: no search (raycast runs every frame)
    if (ch->n == 0 || y + 1 < ch->ymin || y + 1 > ch->ymax) {
        return EDIT_AIR;
    }
    const uint8_t r = findRecord(ch, x & 7, (int8_t)(y + 1), z & 7);
    return r == NOT_FOUND ? EDIT_AIR : (uint8_t)ch->rec[r][3] & (MAT_COUNT - 1);     // not its light
}

uint8_t editWaterAt(int24_t x, int24_t z) {
    if (world == NULL) {
        return 0;
    }
    const uint8_t m = cellAt(x, 0, z);
    return m == MAT_WATER || (m == EDIT_AIR && world->ground == MAT_WATER);
}

// what the crosshair points at
typedef struct {
    int24_t cell[3];             // the cell hit (x, y, z)
    int24_t before[3];           // the empty cell the ray came from (shares a face with it)
    uint8_t ground;              // the cell hit is the ground (y >= 0), not a voxel
    uint8_t mob;                 // the mob hit (then only before is also set), MOB_MAX if none
} hit_t;

static hit_t   target;          // what the crosshair points at, for the highlight
static uint8_t target_ok = 0;

// From the eye through the crosshair: along the view direction at the step angle (as the camera:
// setupCamera), and down (row - CROSSHAIR_CENTRE) / 128 per unit forward (the projection: a
// logical row is 2 LCD rows, the focal length 64 logical pixels). Cell by cell (Amanatides & Woo)
// until EDIT_REACH units forward. Direction (dx, dy, dz) with |(dx, dz)| = 128, so the ray
// parameter t is the distance forward, in 1/256 units: everything fits 24 bits (32-bit maths
// was three times the code)
#define T_ONE  256
static uint8_t raycast(hit_t *h, uint8_t row, uint8_t mobs_too) {
    h->mob = MOB_MAX;
    const uint8_t angle = ((const uint8_t *)&player_yaw)[2];
    const int24_t d[3] = {sinOf(angle), (int24_t)row - CROSSHAIR_CENTRE,
                          sinOf((uint8_t)(angle + 64))};
    // the eye's cells, and the high bytes of its fractions (1/256 units). Read from the globals:
    // CELL_OF of a local copy read stack bytes clang never stored (an int16_t read of an int32_t
    // breaks strict aliasing, so at -Oz it dropped the copy: player.h)
    int24_t c[3] = {CELL_OF(player_x), CELL_OF(player_y), CELL_OF(player_z)};
    const uint8_t f[3] = {((const volatile uint8_t *)&player_x)[1],
                          ((const volatile uint8_t *)&player_y)[1],
                          ((const volatile uint8_t *)&player_z)[1]};
    int8_t step[3];
    int24_t tmax[3], tdelta[3];
    for (uint8_t a = 0; a < 3; a++) {
        step[a] = 0;
        tmax[a] = INT24_MAX;
        tdelta[a] = 0;
        if (d[a] != 0) {
            const uint24_t ad = (uint24_t)(d[a] < 0 ? -d[a] : d[a]);
            uint24_t dist = f[a];                  // to the next cell face
            step[a] = -1;
            if (d[a] > 0) {
                dist = T_ONE - dist;
                step[a] = 1;
            }
            tmax[a] = (int24_t)(dist * 128 / ad);
            tdelta[a] = (int24_t)(T_ONE * 128 / ad);
        }
    }
    for (uint8_t k = 0; k < 4 * EDIT_REACH + 8; k++) {
        uint8_t a = 0;
        if (tmax[1] < tmax[a]) {
            a = 1;
        }
        if (tmax[2] < tmax[a]) {
            a = 2;
        }
        if (tmax[a] > EDIT_REACH * T_ONE) {
            return 0;
        }
        memcpy(h->before, c, sizeof c);
        c[a] += step[a];
        tmax[a] += tdelta[a];
        memcpy(h->cell, c, sizeof c);
        if (mobs_too) {
            h->mob = mobAt(c[0], c[1], c[2]);
            if (h->mob != MOB_MAX) {
                return 1;
            }
        }
        const uint8_t m = cellAt(c[0], c[1], c[2]);
        if (m == OUTSIDE) {
            return 0;
        }
        // a voxel, or the ground plane (the floor of a world without one: the player never goes
        // below y 0)
        h->ground = m == EDIT_AIR;
        if (m != EDIT_AIR || c[1] >= 0) {
            return 1;
        }
    }
    return 0;
}

#pragma clang attribute push (__attribute__((minsize)), apply_to = function)

// The aim keys shear the view (camera.c cam_shear) instead of moving the crosshair: the crosshair
// stays at the centre, and the ray goes through the LCD row of the unsheared view under it
#define AIM_MIN  (CROSSHAIR_CENTRE - 2 * SHEAR_MAX)
#define AIM_MAX  (CROSSHAIR_CENTRE + 2 * SHEAR_MAX)
static uint8_t aimRow(void) {
    return (uint8_t)(CROSSHAIR_CENTRE - 2 * cam_shear);
}

// The cell a torch in (x, y, z) hangs on, as torchDraw (scene.c) reads its exposed byte: the face
// towards it (FACE_BOT: the cell below), 0 if no torch there or it stands in the air
static uint8_t torchSupport(int24_t x, int24_t y, int24_t z) {
    if (y < WORLD_Y_MIN || y > WORLD_Y_MAX) {
        return 0;
    }
    const chunk_t *ch = windowChunk(x >> 3, z >> 3);
    if (ch == NULL) {
        return 0;
    }
    const uint8_t r = findRecord(ch, x & 7, (int8_t)(y + 1), z & 7);
    if (r == NOT_FOUND || ((uint8_t)ch->rec[r][3] & (MAT_COUNT - 1)) != MAT_LAMP) {
        return 0;
    }
    const uint8_t e = (uint8_t)ch->rec[r][4];
    if (!(e & FACE_BOT)) {
        return FACE_BOT;
    }
    const uint8_t walls = (uint8_t)(~e & (FACE_XP | FACE_XN | FACE_ZP | FACE_ZN));
    return (uint8_t)(walls & -walls);   // the first wall, in torchDraw's order
}

// the 5 cells a torch held by a cell can be in, and the face of each towards that cell
static const int8_t torch_at[5][3] = {{-1, 0, 0}, {1, 0, 0}, {0, 0, -1}, {0, 0, 1}, {0, -1, 0}};
static const uint8_t torch_face[5] = {FACE_XP, FACE_XN, FACE_ZP, FACE_ZN, FACE_BOT};

#define WALK_REST  (CLOCKS_PER_SEC / 4)   // a blocked monster tries again after this

// a hit mob moves one cell away from the player, along the axis they are farther apart on, unless a
// block or the edge of the world (a mob outside it would fail mobCheck) is in the way
static void knockBack(uint8_t i) {
    mob_t *m = &mobs[i];
    // 1/256 units: bytes 1 .. 3 of the 16.16 values, as mobSetup
    const int24_t dx = m->x - *(const int24_t *)((const uint8_t *)&player_x + 1);
    const int24_t dz = m->z - *(const int24_t *)((const uint8_t *)&player_z + 1);
    int24_t x = m->x, z = m->z;
    if ((dx < 0 ? -dx : dx) > (dz < 0 ? -dz : dz)) {
        x += dx < 0 ? -256 : 256;
    } else {
        z += dz < 0 ? -256 : 256;
    }
    const int24_t cx = x >> 8, cz = z >> 8, feet = (m->y - 1) >> 8;
    if ((uint24_t)cx >= (uint24_t)world->size_x * CHUNK_SIZE ||
        (uint24_t)cz >= (uint24_t)world->size_z * CHUNK_SIZE) {
        return;
    }
    // the feet cell and, unless a chicken, the one above (a torch is not solid)
    for (int24_t y = feet - (m->type != MOB_CHICKEN); y <= feet; y++) {
        const uint8_t b = cellAt(cx, y, cz);
        if (b != EDIT_AIR && b != MAT_LAMP) {
            return;
        }
    }
    m->x = x;
    m->z = z;
    mob_walk_t *w = &mob_walk[i];
    if (w->rem) {           // hit mid-step: stop at the centre of the cell it was knocked into
        m->x = (x & ~0xff) | 128;
        m->z = (z & ~0xff) | 128;
        w->rem = 0;
    }
    w->left = 0;
    w->wait = WALK_REST * 2;
}

#define SPAWN_TICKS  (4 * CLOCKS_PER_SEC)   // playing time between attempts
#define CHICKEN_ONE_IN  3       // attempts that go on to place one, by kind
#define MONSTER_IN  2           // monsters: 2 in 7 (was 1 in 5: +43%)
#define MONSTER_OF  7
#define SPAWN_CAP    4          // of chickens, and of monsters: together MOB_MAX
#define SPAWN_MIN    6          // cells from the player (x or z), at least
#define SPAWN_MAX    12         // and at most, each way
#define DESPAWN      32         // farther than this a mob is gone
#define BURN         8          // monsters farther than this vanish in full daylight
_Static_assert(2 * SPAWN_CAP <= MOB_MAX, "mobs[] holds both kinds");

void mobSpawn(uint24_t dt) {
    static uint24_t wait;
    wait += dt;
    if (wait < SPAWN_TICKS || world == NULL) {
        return;
    }
    wait = 0;
    const int24_t px = CELL_OF(player_x), pz = CELL_OF(player_z);
    const uint8_t day = sky_light >= LIGHT_MAX;
    uint8_t chickens = 0, monsters = 0;
    for (uint8_t i = mob_count; i--;) {         // downwards: mobRemove moves the last one to i
        const int24_t dx = (mobs[i].x >> 8) - px, dz = (mobs[i].z >> 8) - pz;
        const int24_t ax = dx < 0 ? -dx : dx, az = dz < 0 ? -dz : dz;
        const int24_t far = ax > az ? ax : az;
        const uint8_t chicken = mobs[i].type == MOB_CHICKEN;
        if (far > DESPAWN || (day && !chicken && far > BURN)) {
            mobRemove(i);
        } else if (chicken) {
            chickens++;
        } else {
            monsters++;
        }
    }
    // chickens in full daylight, monsters in the dark, nothing at dusk and dawn
    uint8_t type = MOB_CHICKEN;
    if (day) {
        if (chickens >= SPAWN_CAP) {
            return;
        }
    } else {
        if (sky_light > 1 || monsters >= SPAWN_CAP) {
            return;
        }
        type = rand() & 1 ? MOB_ZOMBIE : MOB_CREEPER;
    }
    if (day ? rand() % CHICKEN_ONE_IN != 0 : rand() % MONSTER_OF >= MONSTER_IN) {
        return;
    }
    if (mob_count >= MOB_MAX) {     // a world file may hold more of one kind than the cap
        return;
    }
    const int24_t dx = rand() % (2 * SPAWN_MAX + 1) - SPAWN_MAX;
    const int24_t dz = rand() % (2 * SPAWN_MAX + 1) - SPAWN_MAX;
    if (dx > -SPAWN_MIN && dx < SPAWN_MIN && dz > -SPAWN_MIN && dz < SPAWN_MIN) {
        return;                     // too close: the next attempt
    }
    const int24_t x = px + dx, z = pz + dz;
    if ((uint24_t)x >= (uint24_t)world->size_x * CHUNK_SIZE ||
        (uint24_t)z >= (uint24_t)world->size_z * CHUNK_SIZE) {
        return;
    }
    // down from a little above the player to the first block, or the ground (y 0)
    int24_t y = CELL_OF(player_y) - 4;
    uint8_t under = EDIT_AIR;
    for (; y <= 0; y++) {
        under = cellAt(x, y, z);
        if (under != EDIT_AIR && under != MAT_LAMP) {
            break;
        }
    }
    if (y > 0) {                    // no block: the ground plane, if the world has one
        if (world->ground == WORLD_NO_GROUND) {
            return;
        }
        y = 0;
    }
    if (under == OUTSIDE || under == MAT_WATER || (y == 0 && editWaterAt(x, z))) {
        return;
    }
    if (cellAt(x, y - 1, z) != EDIT_AIR || mobAt(x, y - 1, z) != MOB_MAX) {
        return;
    }
    if (type != MOB_CHICKEN && (cellAt(x, y - 2, z) != EDIT_AIR || mobAt(x, y - 2, z) != MOB_MAX)) {
        return;
    }
    mob_t *m = &mobs[mob_count];
    m->x = x * 256 + 128;
    m->z = z * 256 + 128;
    m->y = y * 256;
    m->type = type;
    mob_walk[mob_count] = (mob_walk_t){0};
    mob_hurt[mob_count++] = 0;
}

// ---- walking: one cell at a time along x or z, cell centre to cell centre. Cells are only looked
// up when a step starts (~1 a second a mob); a frame is a few additions per moving mob ----
#define WALK_DROP  3        // cells a mob steps down at most (a step up is 1)
#define WALK_STARTS 2       // steps tried per frame at most: a lookup is up to ~10k cycles

// look: the block is not known to be air yet (cellAt is a linear search of the chunk's records)
static uint8_t walkFree(int24_t x, int24_t y, int24_t z, uint8_t look) {
    if (look) {
        const uint8_t b = cellAt(x, y, z);
        if (b != EDIT_AIR && b != MAT_LAMP) {
            return 0;
        }
    }
    return mobAt(x, y, z) == MOB_MAX && !playerInCell(x, y, z);
}

// the y of the block a mob stepping into column (x, z) would stand on, or 1 if it cannot go there
static int24_t walkTo(const mob_t *m, int24_t x, int24_t z) {
    if ((uint24_t)x >= (uint24_t)world->size_x * CHUNK_SIZE ||
        (uint24_t)z >= (uint24_t)world->size_z * CHUNK_SIZE) {
        return 1;
    }
    int24_t y = m->y >> 8;              // the block it stands on now
    uint8_t b = cellAt(x, y - 1, z);    // its feet cell, beside it
    if (b == OUTSIDE || b == MAT_WATER) {
        return 1;
    }
    const uint8_t up = b != EDIT_AIR && b != MAT_LAMP;
    if (up) {
        y--;                            // a step up onto it
    } else {
        for (uint8_t k = 0;; k++) {     // down to a block or the ground
            if (k > WALK_DROP) {
                return 1;
            }
            b = cellAt(x, y, z);
            if (b == OUTSIDE || b == MAT_WATER) {
                return 1;
            }
            if (b != EDIT_AIR && b != MAT_LAMP) {
                break;
            }
            if (y == 0) {               // the ground plane
                if (world->ground == WORLD_NO_GROUND || world->ground == MAT_WATER) {
                    return 1;
                }
                break;
            }
            y++;
        }
    }
    // the feet cell is known to be air unless it stepped up
    if (!walkFree(x, y - 1, z, up) || (m->type != MOB_CHICKEN && !walkFree(x, y - 2, z, 1))) {
        return 1;
    }
    return y;
}

static uint8_t walkStart(uint8_t i, uint8_t dir) {
    const mob_t *m = &mobs[i];
    int24_t x = MOB_CELL(m->x), z = MOB_CELL(m->z);
    const int24_t d = dir & 1 ? -1 : 1;
    if (dir & 2) {
        z += d;
    } else {
        x += d;
    }
    const int24_t y = walkTo(m, x, z);
    if (y > 0) {
        return 0;
    }
    mob_walk_t *w = &mob_walk[i];
    w->ny = y * 256;
    w->dir = dir;
    w->rem = 256;
    return 1;
}

#define ZOMBIE_DAMAGE   4                       // half hearts
#define CREEPER_DAMAGE  8
#define TNT_DAMAGE      10
#define CREEPER_R2      12      // blocks within sqrt(12) = 3.5 cells of a creeper break
static void explode(int24_t x, int24_t y, int24_t z, uint8_t r2, uint8_t damage);
#define HURT_FRAMES     4                       // of red screen
#define HURT_COOL       CLOCKS_PER_SEC          // between zombie hits
#define FUSE_TIME       (5 * CLOCKS_PER_SEC / 2)
#define FUSE_LIGHT      4       // cells (x + z) from the player a creeper lights at
#define FUSE_OUT        6       // farther than this it goes out

// at 0 the player starts again at the world's spawn (playerSpawn), with full health: returns 0
uint8_t hurtPlayer(uint8_t damage) {
    hurt_flash = HURT_FRAMES;
    if (hud_health > damage) {
        hud_health -= damage;
        return 1;
    } else {
        hud_health = 0;
        playerSpawn();
        hud_health = HEALTH_MAX;
        hud_hunger = 20;
    }
    return 0;
}

// shortcut: two mobs may step into one cell at once, and a block may be placed in the cell a mob is
// stepping into (mobAt sees its old one); upgrade if it shows
void mobMove(uint24_t dt) {
    if (!mob_count || world == NULL) {
        return;
    }
    const uint24_t h = dt >> 8;     // half a cell a second
    const uint24_t slow = h + (h >> 1), fast = h + h + h;     // 0.75, 1.5 cells/s
    uint8_t starts = WALK_STARTS;   // the rest wait for the next frame
    static uint24_t hurt_cool;
    hurt_cool = hurt_cool > dt ? hurt_cool - dt : 0;
    // the eye in 1/256 units, as mobSetup
    const int24_t eye = *(const int24_t *)((const uint8_t *)&player_y + 1);
    mob_t *m = mobs;
    mob_walk_t *w = mob_walk;
    for (uint8_t i = 0; i < mob_count; i++, m++, w++) {
        if (m->type != MOB_CHICKEN) {
            const int24_t dx = CELL_OF(player_x) - MOB_CELL(m->x), dz = CELL_OF(player_z) - MOB_CELL(m->z);
            const int24_t away = (dx < 0 ? -dx : dx) + (dz < 0 ? -dz : dz);
            const int24_t dy = m->y - eye - 384;    // 0: its feet level with a standing player's
            const int24_t high = dy < 0 ? -dy : dy;
            if (m->type == MOB_ZOMBIE) {
                if (!hurt_cool && away <= 2 && high < 512) {
                    hurt_cool = HURT_COOL;
                    hurtPlayer(ZOMBIE_DAMAGE);
                    break;          // the player may have respawned
                }
            } else if (!w->fuse) {
                // shortcut: distance only, so it lights through walls; a line of sight if it shows
                if (away <= FUSE_LIGHT && high < 512) {
                    w->fuse = 1;
                }
            } else if (away > FUSE_OUT || high > FUSE_OUT * 256) {
                w->fuse = 0;
            } else if ((w->fuse += dt) >= FUSE_TIME) {
                const int24_t x = MOB_CELL(m->x), y = MOB_CELL(m->y) - 1, z = MOB_CELL(m->z);
                mobRemove(i);
                explode(x, y, z, CREEPER_R2, CREEPER_DAMAGE);
                break;
            }
        }
        if (w->rem) {
            uint24_t v = m->type == MOB_CHICKEN ? slow : fast;
            if (v > w->rem) {
                v = w->rem;
            }
            w->rem -= v;
            int24_t *p = w->dir & 2 ? &m->z : &m->x;
            const uint8_t cell = ((const uint8_t *)p)[1];   // a step is under 256: the low byte tells
            *p += w->dir & 1 ? -(int24_t)v : (int24_t)v;
            if (((const uint8_t *)p)[1] != cell) {
                m->y = w->ny;           // into the next cell: up or down there
            }
            if (w->rem) {
                continue;
            }
        }
        if (m->type == MOB_CHICKEN) {
            if (!w->left && w->wait > dt) {
                w->wait -= dt;
                continue;
            }
            if (!starts) {
                continue;
            }
            starts--;
            if (!w->left) {
                w->wait = (uint24_t)(2 + rand() % 6) * CLOCKS_PER_SEC;    // the pause after this walk
                w->dir = (uint8_t)(rand() & 3);
                w->left = (uint8_t)(1 + rand() % 4);
            }
            w->left--;
            if (!walkStart(i, w->dir)) {
                w->left = 0;
            }
        } else if (mob_vis[i] && !w->fuse) {   // only on screen: nothing creeps up from behind
            if (w->wait > dt) {
                w->wait -= dt;
                continue;
            }
            w->wait = 0;
            const int24_t dx = CELL_OF(player_x) - MOB_CELL(m->x), dz = CELL_OF(player_z) - MOB_CELL(m->z);
            const int24_t ax = dx < 0 ? -dx : dx, az = dz < 0 ? -dz : dz;
            if (ax + az <= 1) {
                continue;               // beside the player
            }
            const uint8_t xs = dx < 0, zs = (uint8_t)(2 + (dz < 0));
            const uint8_t x_first = ax >= az;
            if (!starts) {
                continue;
            }
            starts--;
            if (walkStart(i, x_first ? xs : zs)) {
                continue;
            }
            if ((x_first ? dz : dx) != 0) {
                if (!starts) {
                    continue;
                }
                starts--;
                if (walkStart(i, x_first ? zs : xs)) {
                    continue;
                }
            }
            w->wait = WALK_REST + (rand() & 0x1fff);    // staggered: blocked mobs do not retry together
        }
    }
}

// dig 0: only a mob is hit, else 1 if a block is there to dig
static uint8_t breakBlock(uint8_t dig) {
    hit_t h;
    if (!raycast(&h, aimRow(), 1)) {
        return 0;
    }
    if (h.mob != MOB_MAX) {
        const uint8_t type = mobs[h.mob].type;
        knockBack(h.mob);    // first: mobHit may remove it
        const mob_t m = mobs[h.mob];
        if (mobHit(h.mob)) {
            particleSmoke(&m);
            inventoryAdd(MAT_COUNT + type);
        }
        attacked = 1;   // so holding the key does not go on to break the blocks behind
        return 1;
    }
    if (h.ground) {
        return 0;
    }
    if (!dig) {
        return 1;
    }
    // the torches held by this cell, found before its break recomputes their faces
    uint8_t held = 0;
    for (uint8_t i = 0; i < 5; i++) {
        if (torchSupport(h.cell[0] + torch_at[i][0], h.cell[1] + torch_at[i][1], h.cell[2] + torch_at[i][2]) ==
            torch_face[i]) {
            held |= (uint8_t)(1 << i);
        }
    }
    const uint8_t broken = cellAt(h.cell[0], h.cell[1], h.cell[2]);
    if (!editSet(h.cell[0], h.cell[1], h.cell[2], EDIT_AIR)) {
        return 0;
    }
    particleCrumbs(h.cell[0], h.cell[1], h.cell[2], broken);
    achieve(ACH_BREAK);
    for (uint8_t i = 0; i < 5; i++) {
        if (held & (1 << i)) {
            editSet(h.cell[0] + torch_at[i][0], h.cell[1] + torch_at[i][1], h.cell[2] + torch_at[i][2], EDIT_AIR);
        }
    }
    return 1;
}

// ---- TNT: lit by place aimed at it, it flashes white (its record's block swapped with snow's
// every 1/4 s: not in the log, so never saved) and explodes after TNT_FUSE. Creepers explode too
#define TNT_MAX      8
#define TNT_FUSE     (3 * CLOCKS_PER_SEC)
#define TNT_CHAIN    (CLOCKS_PER_SEC / 2)       // TNT lit by an explosion
#define TNT_R2       25                         // blocks within sqrt(r2) = 5 cells break
#define MAT_SNOW     7
typedef struct {
    int24_t  x, y, z;
    uint24_t fuse;              // clock ticks left
    uint8_t  white;             // shown as snow now
} tnt_t;
static tnt_t tnt[TNT_MAX];
static uint8_t tnt_n;

static tnt_t *tntAt(int24_t x, int24_t y, int24_t z) {
    for (uint8_t i = 0; i < tnt_n; i++) {
        if (tnt[i].x == x && tnt[i].y == y && tnt[i].z == z) {
            return &tnt[i];
        }
    }
    return NULL;
}

static void tntLight(int24_t x, int24_t y, int24_t z, uint24_t fuse) {
    if (tnt_n < TNT_MAX && !tntAt(x, y, z)) {
        tnt_t *t = &tnt[tnt_n++];
        t->x = x;
        t->y = y;
        t->z = z;
        t->fuse = fuse;
        t->white = 0;
    }
}

// Blocks within sqrt(r2) (at most 5) cells of (x, y, z) break (not the ground), TNT there lights,
// mobs there die (their drops into the inventory); the player near it is hurt
static void explode(int24_t x, int24_t y, int24_t z, uint8_t r2, uint8_t damage) {
    for (int8_t dy = -5; dy <= 5; dy++) {
        for (int8_t dz = -5; dz <= 5; dz++) {
            for (int8_t dx = -5; dx <= 5; dx++) {
                if (dx * dx + dy * dy + dz * dz > r2) {
                    continue;
                }
                const int24_t cx = x + dx, cy = y + dy, cz = z + dz;
                const uint8_t i = mobAt(cx, cy, cz);
                if (i != MOB_MAX) {
                    inventoryAdd(MAT_COUNT + mobs[i].type);
                    mobRemove(i);
                }
                const uint8_t m = cellAt(cx, cy, cz);
                if (cy >= 0 || m == EDIT_AIR || m == OUTSIDE || ((dx | dy | dz) && tntAt(cx, cy, cz))) {
                    continue;
                }
                if (m == MAT_TNT && (dx | dy | dz)) {
                    tntLight(cx, cy, cz, TNT_CHAIN);
                } else {
                    editCell(cx, cy, cz, EDIT_AIR);
                }
            }
        }
    }
    editFinish();
    particleCrumbs(x, y, z, 6);         // stone
    screen_flash = 2;
    const int24_t px = CELL_OF(player_x) - x, py = CELL_OF(player_y) - y, pz = CELL_OF(player_z) - z;
    if ((px < 0 ? -px : px) + (pz < 0 ? -pz : pz) <= 7 && py >= -5 && py <= 5) {
        if (hurtPlayer(damage)) {
            achieve(ACH_BLAST);
        }
    }
}

void tntUpdate(uint24_t dt) {
    for (uint8_t i = 0; i < tnt_n;) {
        tnt_t *t = &tnt[i];
        chunk_t *ch = windowChunk(t->x >> 3, t->z >> 3);
        const uint8_t r = ch ? findRecord(ch, t->x & 7, (int8_t)(t->y + 1), t->z & 7) : NOT_FOUND;
        if (r == NOT_FOUND) {           // broken, or out of the window: it goes out
            *t = tnt[--tnt_n];
            continue;
        }
        if (t->fuse <= dt) {
            const int24_t x = t->x, y = t->y, z = t->z;
            *t = tnt[--tnt_n];          // first: explode may light more
            explode(x, y, z, TNT_R2, TNT_DAMAGE);
            continue;
        }
        t->fuse -= dt;
        const uint8_t white = (uint8_t)(t->fuse >> 13) & 1;
        if (white != t->white) {
            t->white = white;
            int8_t *b = &ch->rec[r][3];
            *b = (int8_t)(((uint8_t)*b & ~(MAT_COUNT - 1)) | (white ? MAT_SNOW : MAT_TNT));
        }
        i++;
    }
}

// 1 placed (or eaten, or TNT lit), 0 refused, 2 aimed at a furnace (its menu instead)
static uint8_t placeBlock(void) {
    hit_t h;
    const uint8_t hit = raycast(&h, aimRow(), 1) && h.mob == MOB_MAX;
    const uint8_t aimed = hit && !h.ground ? cellAt(h.cell[0], h.cell[1], h.cell[2]) : EDIT_AIR;
    if (aimed == MAT_FURNACE) {
        furnaceAt(h.cell[0], h.cell[1], h.cell[2]);
        return 2;
    }
    if (aimed == MAT_TNT) {
        tntLight(h.cell[0], h.cell[1], h.cell[2], TNT_FUSE);
        achieve(ACH_FUSE);
        return 1;
    }
    if (material == ITEM_COOKED || material == ITEM_CHICKEN) {
        if (!hudEat(hotbar_slot)) {
            return 0;
        }
        material = hotbar_items[hotbar_slot];   // the last one eaten empties the slot
        crosshairSetMaterial(material);
        return 1;
    }
    if (!hit || material >= MAT_COUNT) {        // an item or an empty slot
        return 0;
    }
    // water aimed at ground level goes into the ground: it takes the place of the surface there
    // (and a second press on it does not stack a block of water on top)
    if (material == MAT_WATER && h.cell[1] == 0 && world->ground != WORLD_NO_GROUND) {
        if (editWaterAt(h.cell[0], h.cell[2])) {
            return 0;
        }
        if (h.ground) {
            return editSet(h.cell[0], 0, h.cell[2], MAT_WATER);
        }
    }
    const int24_t *b = h.before;
    // never inside the ground (the eye can be at a cell face) nor in the player's way
    if (b[1] >= 0 || playerInCell(b[0], b[1], b[2])) {
        return 0;
    }
    if (!editSet(b[0], b[1], b[2], material)) {
        return 0;
    }
    achieve(material == MAT_LAMP ? ACH_TORCH : ACH_PLACE);
    return 1;
}

static void denied(void) {
    denied_time = DENIED_TIME;
    crosshairDenied(1);
}

void editResume(void) {
    keys_last = editKeys();
    keys_seen = 0;
    repeat_time = aim_held = idle_time = 0;
    edit_active = 1;
    material = hotbar_items[hotbar_slot];
    crosshairSetMaterial(material);
    STALE;                      // a world opened or the game resumed
}

void editPoll(void) {
    keys_seen |= editKeys();
}

uint8_t editUpdate(uint24_t dt) {
    const uint8_t keys = editKeys();
    const uint8_t down = keys | keys_seen;      // down now, or at an editPoll since the last frame
    const uint8_t pressed = down & ~keys_last;
    keys_seen = 0;
    keys_last = keys;

    // the pitch (cam_shear)
    const uint8_t aim_keys = down & (KEY_AIM_UP | KEY_AIM_DOWN);
    // any editing key held or tapped keeps the crosshair up
    if (down & (KEY_AIM_UP | KEY_AIM_DOWN | KEY_MATERIAL | KEY_BREAK | KEY_PLACE)) {
        idle_time = 0;
        edit_active = 1;
    } else if (edit_active && crosshair_hide &&
               (idle_time += dt) >= (uint24_t)crosshair_hide * CLOCKS_PER_SEC) {
        edit_active = 0;
    }

    if (aim_keys == KEY_AIM_UP || aim_keys == KEY_AIM_DOWN) {
        if (pressed & aim_keys) {
            aim_held = 0;
        }
        aim_held += dt;
        const uint24_t t = aim_held < 2 * AIM_RAMP ? aim_held : 2 * AIM_RAMP;
        const uint24_t move = (dt * (t >> 6) * 3) >> 8; // 1.5 dt (1/256 rows) at AIM_RAMP
        if (aim_keys == KEY_AIM_UP) {
            aim = aim > ((uint24_t)AIM_MIN << 8) + move ? aim - move : (uint24_t)AIM_MIN << 8;
        } else {
            aim += move;
            if (aim > (uint24_t)AIM_MAX << 8) {
                aim = (uint24_t)AIM_MAX << 8;
            }
        }
    } else if (!aim_keys &&
               aim - (((uint24_t)CROSSHAIR_CENTRE << 8) - AIM_SNAP) <= 2 * AIM_SNAP) {
        const uint24_t level = (uint24_t)CROSSHAIR_CENTRE << 8, step = dt << 1;
        if (aim < level) {
            aim = level - aim > step ? aim + step : level;
        } else {
            aim = aim - level > step ? aim - step : level;
        }
    }
    cam_shear = (int8_t)((CROSSHAIR_CENTRE + 1 - (int24_t)(aim >> 8)) >> 1);

    if (pressed & KEY_MATERIAL) {
        hotbarSelect(hotbar_slot == HOTBAR_SLOTS - 1 ? 0 : hotbar_slot + 1);
        material = hotbar_items[hotbar_slot];
        crosshairSetMaterial(material);
    }

    // place: on the press, then every REPEAT while held. Break (first if both): a mob on the
    // press; a block once held DIG_STEPS on the same target cell (last frame's highlight ray),
    // with the crosshair's bar and crumbs every other step
    uint8_t dig = 0, menu = (pressed & KEY_INVENTORY) ? EDIT_INVENTORY : 0;
    if (pressed & (KEY_BREAK | KEY_PLACE)) {
        repeat_time = 0;
        attacked = 0;
        const uint8_t done = (pressed & KEY_BREAK) ? breakBlock(0) : placeBlock();
        if (!done) {
            denied();       // the X once per press
        } else if (done == 2) {
            menu = EDIT_FURNACE;
        }
    } else if (!attacked && (keys & KEY_BREAK)) {
        if (target_ok && !target.ground) {
            if (memcmp(dig_cell, target.cell, sizeof dig_cell) != 0) {
                memcpy(dig_cell, target.cell, sizeof dig_cell);
                repeat_time = 0;
            }
            const uint8_t was = (uint8_t)(repeat_time / DIG_STEP);
            repeat_time += dt;
            dig = (uint8_t)(repeat_time / DIG_STEP);
            if (dig >= DIG_STEPS) {
                repeat_time = 0;
                dig = 0;
                if (!breakBlock(1)) {
                    denied();
                }
            } else {
                if (dig != was && !(dig & 1)) {
                    particleCrumbs(dig_cell[0], dig_cell[1], dig_cell[2],
                                   cellAt(dig_cell[0], dig_cell[1], dig_cell[2]));
                }
                dig++;
            }
        }
    } else if (!attacked && (keys & KEY_PLACE)) {
        repeat_time += dt;
        if (repeat_time >= REPEAT) {
            repeat_time -= REPEAT;
            placeBlock();       // no X on repeats
        }
    }
    crosshairProgress(dig);

    if (denied_time) {
        if (denied_time > dt) {
            denied_time -= dt;
        } else {
            denied_time = 0;
            crosshairDenied(0);
        }
    }
    if (mob_flash_time) {
        mob_flash_time = mob_flash_time > dt ? mob_flash_time - dt : 0;
    }

    // after the edits: the highlight shows the world as it is now. Cast only when something moved
    // (a few hundred cycles per cell of the ray)
    uint8_t from[15];
    memcpy(from, (const void *)&player_x, 4);
    memcpy(from + 4, (const void *)&player_y, 4);
    memcpy(from + 8, (const void *)&player_z, 4);
    from[12] = ((const uint8_t *)&player_yaw)[2];
    from[13] = aimRow();
    from[14] = 0;
    if (!edit_active) {
        target_ok = 0;
        STALE;
    } else if (memcmp(from, target_from, sizeof from) != 0) {
        memcpy(target_from, from, sizeof from);
        target_ok = raycast(&target, aimRow(), 0);
    }
    return menu;
}

#pragma clang attribute pop

// ---- the highlight: asked for by projectScene every frame, so built for speed ----

uint8_t editTargetRecord(const chunk_t *ch) {
    if (!target_ok || target.ground) {
        return NOT_FOUND;
    }
    // chunk local by subtraction: a 24-bit shift is a library call, and this is every chunk drawn
    const int24_t x = target.cell[0] - (ch->ox - 1), z = target.cell[2] - (ch->oz - 1);
    if ((uint24_t)x >= CHUNK_SIZE || (uint24_t)z >= CHUNK_SIZE) {
        return NOT_FOUND;
    }
    return findRecord(ch, (uint8_t)x, (int8_t)(target.cell[1] + 1), (uint8_t)z);
}

const int24_t *editTargetGround(uint8_t *mat) {
    *mat = EDIT_AIR;
    if (!target_ok) {
        return NULL;
    }
    if (target.ground) {
        return target.cell;
    }
    if (target.cell[1] != 0 || world->ground == WORLD_NO_GROUND) {
        return NULL;
    }
    *mat = cellAt(target.cell[0], 0, target.cell[2]);
    return target.cell;
}
