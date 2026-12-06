// Placing and breaking blocks, and the edit log (edit.h). Runs on key presses and chunk loads,
// not per box: plain C, built for size.
#include <string.h>
#include <keypadc.h>
#include <time.h>

#include "edit.h"
#include "hud.h"
#include "light.h"
#include "collide.h"
#include "crosshair.h"
#include "engine.h"
#include "player.h"
#include "projection_tables.h"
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

static uint8_t editKeys(void) {
    return (kb_Data[1] & (KEY_BREAK | KEY_AIM_UP | KEY_MATERIAL)) |
           ((kb_Data[3] & (kb_Apps | kb_GraphVar)) >> 4);
}

#define ONE           (1L << 16)
#define REPEAT        (CLOCKS_PER_SEC / 4)    // place / break again while held
#define DENIED_TIME   (CLOCKS_PER_SEC / 3)    // the X after a refused edit
#define AIM_DELAY     (CLOCKS_PER_SEC / 4)    // a tap moves the crosshair one logical pixel, then
                                              // held it moves at 96 LCD rows a second (dt * 3 / 4
                                              // in 1/256 rows: dt is 1/32768 s)
#define AIM_TAP       (2 << 8)                // 1/256 LCD rows
#define NOT_FOUND     0xff

static uint8_t  material = 0;
static uint8_t  keys_last = 0;               // editKeys at the last editUpdate
static uint8_t  keys_seen = 0;               // keys down at an editPoll since then
static uint24_t aim = CROSSHAIR_CENTRE << 8;  // the crosshair's centre, in 1/256 LCD rows
static uint24_t aim_held = 0;                 // clock ticks the aim keys have been held
static uint24_t repeat_time = 0;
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

// Cell (x, y, z) becomes material mat (EDIT_AIR: empty): the log, the chunk's records, the
// exposed faces, the collision grid. 0 if it cannot be done (outside the world or the window, the
// chunk or the log full)
static uint8_t editSet(int24_t x, int24_t y, int24_t z, uint8_t mat) {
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
    computeExposure(w);
    if (lx == 0 && win_wx[w] > 0) {
        computeExposure(w - 1);
    }
    if (lx == CHUNK_SIZE - 1 && win_wx[w] < WINDOW - 1) {
        computeExposure(w + 1);
    }
    if (lz == 0 && w >= WINDOW) {
        computeExposure(w - WINDOW);
    }
    if (lz == CHUNK_SIZE - 1 && w < WINDOW_N - WINDOW) {
        computeExposure(w + WINDOW);
    }
    lightEdit(w, lamp);
    collideInvalidate();
    STALE;
    return 1;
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
static uint8_t raycast(hit_t *h, uint8_t row) {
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

// A tap of the aim keys: the crosshair to the next block on screen up (dir -1) or down (+1),
// whatever its depth: rows are cast every AIM_SCAN from the crosshair until the ray hits another
// cell than now (the ground's cells count), and the crosshair goes to the middle of that cell's
// rows. 0 if no other cell is hit before the edge of the screen (the caller moves it a pixel).
// Up to ~100 rays (~25k cycles each at most): a hitch on the tap only
#define AIM_SCAN  2                           // LCD rows: one logical row
static uint8_t aimBlock(int8_t dir) {
    hit_t cur, h;
    uint8_t cur_ok = raycast(&cur, (uint8_t)(aim >> 8));
    uint8_t first = 0, last = 0;
    for (int24_t r = (int24_t)(aim >> 8) + dir * AIM_SCAN; r >= CROSSHAIR_MIN && r <= CROSSHAIR_MAX;
         r += dir * AIM_SCAN) {
        const uint8_t ok = raycast(&h, (uint8_t)r);
        const uint8_t same = ok && cur_ok && memcmp(h.cell, cur.cell, sizeof cur.cell) == 0;
        if (!first) {
            if (ok && !same) {
                first = last = (uint8_t)r;   // a new cell: now the one to stay on
                cur = h;
                cur_ok = 1;
            }
        } else if (same) {
            last = (uint8_t)r;
        } else {
            break;
        }
    }
    if (!first) {
        return 0;
    }
    aim = (uint24_t)((first + last) >> 1) << 8;
    return 1;
}

// After an edit: the crosshair to the middle of the rows around it that hit the voxel now under it
// (none: it stays). Of those rows, only the ones entering by the face on side (-1 or 1) of axis, if
// there are any (side 2: no face, the whole voxel). The crosshair only moves up and down
static void aimCentre(uint8_t axis, int8_t side) {
    const uint8_t row = (uint8_t)(aim >> 8);
    hit_t cur, h;
    if (!raycast(&cur, row) || cur.ground) {
        return;
    }
    uint8_t lo = row, hi = row, face_lo = 0xff, face_hi = 0;
    for (int8_t step = -AIM_SCAN; step <= AIM_SCAN; step += 2 * AIM_SCAN) {
        for (int24_t r = row; r >= CROSSHAIR_MIN && r <= CROSSHAIR_MAX; r += step) {
            if (!raycast(&h, (uint8_t)r) || memcmp(h.cell, cur.cell, sizeof cur.cell) != 0) {
                break;
            }
            if (r < lo) {
                lo = (uint8_t)r;
            }
            if (r > hi) {
                hi = (uint8_t)r;
            }
            if (h.before[axis] - h.cell[axis] == side) {
                if (r < face_lo) {
                    face_lo = (uint8_t)r;
                }
                if (r > face_hi) {
                    face_hi = (uint8_t)r;
                }
            }
        }
    }
    if (face_hi) {
        lo = face_lo;
        hi = face_hi;
    }
    aim = (uint24_t)((lo + hi) >> 1) << 8;
    crosshairSetRow((uint8_t)(aim >> 8));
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

static uint8_t breakBlock(void) {
    hit_t h;
    if (!raycast(&h, (uint8_t)(aim >> 8)) || h.ground) {
        return 0;
    }
    // the torches held by this cell, found before its break recomputes their faces
    uint8_t held = 0;
    for (uint8_t i = 0; i < 5; i++) {
        if (torchSupport(h.cell[0] + torch_at[i][0], h.cell[1] + torch_at[i][1], h.cell[2] + torch_at[i][2]) ==
            torch_face[i]) {
            held |= (uint8_t)(1 << i);
        }
    }
    if (!editSet(h.cell[0], h.cell[1], h.cell[2], EDIT_AIR)) {
        return 0;
    }
    for (uint8_t i = 0; i < 5; i++) {
        if (held & (1 << i)) {
            editSet(h.cell[0] + torch_at[i][0], h.cell[1] + torch_at[i][1], h.cell[2] + torch_at[i][2], EDIT_AIR);
        }
    }
    aimCentre(0, 2);
    return 1;
}

static uint8_t placeBlock(void) {
    hit_t h;
    if (!raycast(&h, (uint8_t)(aim >> 8))) {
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
    // the side face towards the player, by the axis the view runs along most (NNE: south face,
    // ENE: west face; +z is north)
    const uint8_t angle = ((const uint8_t *)&player_yaw)[2];
    const int24_t dx = sinOf(angle), dz = sinOf((uint8_t)(angle + 64));
    const int24_t ax = dx < 0 ? -dx : dx, az = dz < 0 ? -dz : dz;
    if (ax > az) {
        aimCentre(0, dx > 0 ? -1 : 1);
    } else {
        aimCentre(2, dz > 0 ? -1 : 1);
    }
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

void editUpdate(uint24_t dt) {
    const uint8_t keys = editKeys();
    const uint8_t down = keys | keys_seen;      // down now, or at an editPoll since the last frame
    const uint8_t pressed = down & ~keys_last;
    keys_seen = 0;
    keys_last = keys;

    // the crosshair: a tap moves it one logical pixel, holding it moves it steadily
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
        uint24_t move = 0;
        if (pressed & aim_keys) {
            aim_held = 0;
            if (!aimBlock(aim_keys == KEY_AIM_UP ? -1 : 1)) {
                move = AIM_TAP;
            }
        } else {
            aim_held += dt;
            if (aim_held > AIM_DELAY) {
                move = (dt >> 1) + (dt >> 2);
            }
        }
        if (aim_keys == KEY_AIM_UP) {
            aim = aim > ((uint24_t)CROSSHAIR_MIN << 8) + move ? aim - move : (uint24_t)CROSSHAIR_MIN << 8;
        } else {
            aim += move;
            if (aim > (uint24_t)CROSSHAIR_MAX << 8) {
                aim = (uint24_t)CROSSHAIR_MAX << 8;
            }
        }
        crosshairSetRow((uint8_t)(aim >> 8));
    }

    if (pressed & KEY_MATERIAL) {
        hotbarSelect(hotbar_slot == HOTBAR_SLOTS - 1 ? 0 : hotbar_slot + 1);
        material = hotbar_items[hotbar_slot];
        crosshairSetMaterial(material);
    }

    // place or break: on the press, then every REPEAT while held (break first if both)
    uint8_t act = 0;
    if (pressed & (KEY_BREAK | KEY_PLACE)) {
        act = pressed;
        repeat_time = 0;
    } else if (keys & (KEY_BREAK | KEY_PLACE)) {
        repeat_time += dt;
        if (repeat_time >= REPEAT) {
            repeat_time -= REPEAT;
            act = keys;
        }
    }
    if (act & (KEY_BREAK | KEY_PLACE)) {
        const uint8_t ok = (act & KEY_BREAK) ? breakBlock() : placeBlock();
        if (!ok && (pressed & (KEY_BREAK | KEY_PLACE))) {     // the X once per press, not on repeats
            denied();
        }
    }

    if (denied_time) {
        if (denied_time > dt) {
            denied_time -= dt;
        } else {
            denied_time = 0;
            crosshairDenied(0);
        }
    }

    // after the edits: the highlight shows the world as it is now. Cast only when something moved
    // (a few hundred cycles per cell of the ray)
    uint8_t from[15];
    memcpy(from, (const void *)&player_x, 4);
    memcpy(from + 4, (const void *)&player_y, 4);
    memcpy(from + 8, (const void *)&player_z, 4);
    from[12] = ((const uint8_t *)&player_yaw)[2];
    from[13] = (uint8_t)(aim >> 8);
    from[14] = 0;
    if (!edit_active) {
        target_ok = 0;
        STALE;
    } else if (memcmp(from, target_from, sizeof from) != 0) {
        memcpy(target_from, from, sizeof from);
        target_ok = raycast(&target, (uint8_t)(aim >> 8));
    }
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
