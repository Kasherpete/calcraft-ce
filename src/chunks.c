// The chunk window (chunks.h): loading, painter's sort, exposure.
#include <string.h>
#include <fileioc.h>

#include "chunks.h"
#include "camera.h"
#include "collide.h"
#include "display.h"
#include "edit.h"
#include "light.h"
#include "hud.h"

// chunk (cx, cz) lives in slot (cx mod 7) * 7 + (cz mod 7). The first CHUNKS_BSS slots are in
// bss, the next CHUNKS_VRAM in DBL_BUF2, the rest (FILL_REFERENCE only) in the scratch AppVar
// (windowAlloc)
static chunk_t  chunks_bss[CHUNKS_BSS];
static chunk_t *slot[WINDOW_N];
chunk_t *win[WINDOW_N];
int24_t  win_cx, win_cz;
uint8_t  visit_order[WINDOW_N];


// ---- painter's sort ----

// sort.S. gridDist[n] = |d| for d = n - GRID_RANGE as a signed byte: the distance in cells along
// one axis for the low byte of the grid index n (projectRecords' index: n - GRID_RANGE is the box
// cell minus the camera's). Exact for |d| <= 127, which covers every record of the window (MAX_DXZ,
// MAX_DY in chunks.h). Page-aligned. (project.S uses it for the level of detail.)
extern uint8_t gridDist[256];

// sort.S: sorts the n records near to far by key tab[x + bx] + tab[Y + by] + tab[z + bz], through
// scratch[n] and keys[n]. tab is 256-aligned. n must be 1 .. 255. ~480 cycles per record
void sortRecords(int8_t (*rec)[5], int8_t (*scratch)[5], uint8_t *keys, uint8_t n, const uint8_t *tab,
                 uint8_t bx, uint8_t by, uint8_t bz);

static int8_t  sort_scratch[CHUNK_MAX][5];
static uint8_t sort_key[CHUNK_MAX];

static void initGridDist(void) {
    uint8_t n = 0;
    do {
        const int8_t d = (int8_t)(uint8_t)(n - GRID_RANGE);
        gridDist[n] = (uint8_t)(d < 0 ? -d : d);
    } while (++n != 0);
}

// Where the camera cell c is relative to the cells lo .. hi on one axis: below, above, or the
// offset inside. The order of a chunk only changes when one of these does (chunks.h)
#define REL_BELOW  -1
#define REL_ABOVE  0x7fff
static int16_t sortRel(int24_t c, int24_t lo, int24_t hi) {
    if (c < lo) {
        return REL_BELOW;
    }
    if (c > hi) {
        return REL_ABOVE;
    }
    return (int16_t)(c - lo);        // lo .. hi is a chunk: small
}

// ifs, not a combined 0/1 value: see the compiler bug in CLAUDE.md
void sortChunk(chunk_t *ch) {
    const int16_t rx = sortRel(cam_cell_x, ch->ox - 1, ch->ox + CHUNK_SIZE - 2);
    const int16_t ry = sortRel(cam_cell_y, ch->ymin - 1, ch->ymax - 1);
    const int16_t rz = sortRel(cam_cell_z, ch->oz - 1, ch->oz + CHUNK_SIZE - 2);
    if (ch->sorted) {
        if (rx == ch->sort_rx) {
            if (ry == ch->sort_ry) {
                if (rz == ch->sort_rz) {
                    return;
                }
            }
        }
    }
    PROF(const uint24_t t = CYCLES();)
    sortRecords(ch->rec, sort_scratch, sort_key, ch->n, gridDist, (uint8_t)(cam_bias_x + ch->ox),
                (uint8_t)cam_bias_y, (uint8_t)(cam_bias_z + ch->oz));
    PROF(prof_sort_cycles += CYCLES() - t; prof_sorts++;)
    ch->sort_rx = rx;
    ch->sort_ry = ry;
    ch->sort_rz = rz;
    ch->sorted = 1;
}


// ---- loading ----

// chunk.S: the n file records as records {x, y + 1, z, material, faces}, and the least and greatest
// record Y in yrange[0] and [1]
uint8_t copyVoxels(int8_t (*rec)[5], const world_voxel_t *v, uint8_t n, int8_t *yrange);

// Copies chunk (cx, cz) from the world file into ch (an empty chunk outside the world). 1 if the
// file holds it as runs: no faces yet (computeExposure, once its neighbours are loaded)
static uint8_t loadChunk(chunk_t *ch, int24_t cx, int24_t cz) {
    uint8_t n;
    const world_voxel_t *v = worldChunk(cx, cz, &n);
    const uint8_t runs = world_chunk_runs;
    ch->cx = cx;
    ch->cz = cz;
    ch->ox = cx * CHUNK_SIZE + 1;
    ch->oz = cz * CHUNK_SIZE + 1;
    ch->n = n;
    ch->sorted = 0;
    const uint8_t found = copyVoxels(ch->rec, v, n, &ch->ymin);
    ch->edited = 0;
    ch->patch_n = PATCH_STALE;
    ch->light = 0;
    if (edit_count) {
        editApplyChunk(ch);     // (no call without edits: chunk loads are ~5% faster)
        lightScan(ch);          // the edits may have placed or broken a lamp
    } else {
        ch->light = found;          // what lightScan finds (copyVoxels looked)
    }
    return runs;
}


// ---- exposure ----
// Faces that no other voxel covers: a face shared with a neighbouring voxel can never be seen, so
// projectRecords never hands it to the rasterizer. With a ground plane, everything at y >= 0
// counts as solid: a voxel standing on the ground has no bottom face, a path tile only a top.
//
// The world file stores every voxel's faces (make_world.py computes them with the whole world at
// hand), so loading a chunk is a copy. computeExposure is for runtime changes and must give exactly
// what make_world.py gives (the bench checks that).
//
// computeExposure(w) marks the chunk, and the voxels of its 4 neighbours that touch it, in an
// occupancy grid: the chunk's cells plus a border of one, from one layer above its highest voxel
// to one below its lowest (and every cell at y >= 0 with a ground plane). Then each voxel looks at
// its 6 neighbouring cells. A neighbour chunk outside the window counts as empty: the faces
// towards it point away from the camera (the camera is in the centre chunk), so they are never
// drawn anyway. The grid is in DBL_BUF1, the span list's frame: fill.S only uses it between
// fillBegin and drawSpans, and the grid is cleared on every call, so nothing in it has to last.
#define OCC          ((uint8_t *)DBL_BUF1)
#define OCC_LAYERS   (WORLD_Y_MAX - WORLD_Y_MIN + 3)          // y: a chunk's range, plus one each side
_Static_assert(OCC_ROW == CHUNK_SIZE + 2 && OCC_LAYER == OCC_ROW * OCC_ROW, "x and z: -1 .. 8");
_Static_assert(OCC_ROW + 1 + OCC_LAYERS * OCC_LAYER <= DBL_BUF2 - DBL_BUF1, "the occupancy grid must fit DBL_BUF1");

// occ_layer[L]: the address of cell (x 0, layer L, z 0), so cell (x, L, z) is at
// occ_layer[L] + OCC_ROW z + x for x and z from -1 to CHUNK_SIZE. Layer L is Y - ymin + 1.
// Read by chunk.S
uint8_t *occ_layer[OCC_LAYERS];

static void initOccupancy(uint8_t *base) {
    uint8_t *p = base + OCC_ROW + 1;
    for (uint8_t i = 0; i < OCC_LAYERS; i++) {
        occ_layer[i] = p;
        p += OCC_LAYER;
    }
}

// chunk.S, layer L = Y - ybase (n may be 0):
// occMark sets the cell of each record to 1.
// occNeighbour marks the records of a neighbour chunk whose coordinate axis (0: x, 2: z) is edge
// and whose layer is 1 .. ylen, at offset `at` (x = -1 or CHUNK_SIZE; for z, that times OCC_ROW).
// occExpose stores the FACE_* bits of each voxel's empty neighbour cells in rec[i][4].
void occMark(const int8_t (*rec)[5], uint8_t n, uint8_t ybase);
void occNeighbour(const int8_t (*rec)[5], uint8_t n, uint8_t axis, uint8_t edge, int24_t at,
                  uint8_t ybase, uint8_t ylen);
void occExpose(int8_t (*rec)[5], uint8_t n, uint8_t ybase);

void computeExposure(uint8_t w) {
    win[w]->patch_n = PATCH_STALE;     // the faces patchGround took away come back
    chunk_t *ch = win[w];
    if (ch->n == 0) {
        return;
    }
    const int8_t ymin = ch->ymin, ymax = ch->ymax;
    const uint8_t ybase = (uint8_t)(ymin - 1);
    // layers 0 .. ymax - ymin + 2 (at most OCC_LAYERS - 1), from cell (-1, 0, -1). With a ground
    // plane, the layers of Y >= 1 (y cell >= 0) are all solid
    const uint8_t last = (uint8_t)(ymax - ymin + 2);
    uint8_t *const start = occ_layer[0] - OCC_ROW - 1;
    uint8_t *const end = occ_layer[last] + OCC_LAYER - OCC_ROW - 1;
    uint8_t *solid = end;                   // the first solid layer
    if (world->ground != WORLD_NO_GROUND) {
        const int24_t l = 2 - (int24_t)ymin;    // the layer of Y = 1
        if (l <= 0) {
            solid = start;
        } else if (l <= last) {
            solid = occ_layer[l] - OCC_ROW - 1;
        }
    }
    memset(start, 0, (size_t)(solid - start));
    memset(solid, 1, (size_t)(end - solid));

    const uint8_t ylen = (uint8_t)(ymax - ymin + 1);

    occMark(ch->rec, ch->n, ybase);
    const uint8_t wx = win_wx[w];
    if (wx > 0) {
        const chunk_t *nb = win[w - 1];
        occNeighbour(nb->rec, nb->n, 0, CHUNK_SIZE - 1, -1, ybase, ylen);
    }
    if (wx < WINDOW - 1) {
        const chunk_t *nb = win[w + 1];
        occNeighbour(nb->rec, nb->n, 0, 0, CHUNK_SIZE, ybase, ylen);
    }
    if (w >= WINDOW) {
        const chunk_t *nb = win[w - WINDOW];
        occNeighbour(nb->rec, nb->n, 2, CHUNK_SIZE - 1, -OCC_ROW, ybase, ylen);
    }
    if (w < WINDOW_N - WINDOW) {
        const chunk_t *nb = win[w + WINDOW];
        occNeighbour(nb->rec, nb->n, 2, 0, CHUNK_SIZE * OCC_ROW, ybase, ylen);
    }
    occExpose(ch->rec, ch->n, ybase);
}


// ---- merging (Save & Quit: worldMerge) ----

// The occupancy grid in DBL_BUF2 instead (worldMerge builds the new file from BUFFER_2 on, over
// DBL_BUF1): its chunk slots are not used from here on. The window is gone (windowInit to use it)
void chunkMergeBegin(void) {
    _Static_assert(DBL_BUF2 + OCC_ROW + 1 + OCC_LAYERS * OCC_LAYER <= DBL_BUF2_END, "the occupancy grid must fit DBL_BUF2");
    initOccupancy((uint8_t *)DBL_BUF2);
}

// chunk (cx, cz) with the edit log applied and its exposed faces computed again from its four
// neighbours (also with the log applied), in the bss slots 0 .. 4 as window positions 24 (the
// centre) and its neighbours
const chunk_t *chunkMerged(int24_t cx, int24_t cz) {
    static const int8_t dx[5] = {0, -1, 1, 0, 0}, dz[5] = {0, 0, 0, -1, 1};
    static const uint8_t pos[5] = {24, 23, 25, 24 - WINDOW, 24 + WINDOW};
    _Static_assert(WINDOW_N / 2 == 24 && CHUNKS_BSS >= 5, "the centre and its neighbours, in bss");
    for (uint8_t i = 0; i < 5; i++) {
        win[pos[i]] = slot[i];
        loadChunk(slot[i], cx + dx[i], cz + dz[i]);
    }
    computeExposure(24);
    return slot[0];
}


// ---- the window ----

#define SCRATCH_SLOTS (WINDOW_N - CHUNKS_BSS - CHUNKS_VRAM)
#define SCRATCH_SIZE  (SCRATCH_SLOTS * sizeof(chunk_t))
_Static_assert(SCRATCH_SIZE < 65000, "an AppVar holds at most 65505 bytes");
_Static_assert(CHUNKS_VRAM * sizeof(chunk_t) <= DBL_BUF2_END - DBL_BUF2, "the chunks must fit DBL_BUF2");
#ifndef FILL_REFERENCE
_Static_assert(SCRATCH_SLOTS == 0, "release builds keep every chunk in bss or VRAM");
#endif

#if SCRATCH_SLOTS > 0
static uint8_t scratch_handle;
#endif

// The AppVar's data pointer stays valid as long as no variable is created, deleted, resized or
// (un)archived: nothing does that between here and windowFree. The VRAM slots are only written
// from windowInit on, after displayInit (which does not use DBL_BUF2)
uint8_t windowAlloc(void) {
#if SCRATCH_SLOTS > 0
    scratch_handle = ti_Open(CHUNKS_APPVAR, "w");
    if (!scratch_handle || ti_Resize(SCRATCH_SIZE, scratch_handle) != (int)SCRATCH_SIZE) {
        windowFree();
        displayError("Not enough free RAM for the", "chunk window");
        return 0;
    }
    chunk_t *p = ti_GetDataPtr(scratch_handle);
#endif
    chunk_t *vram = (chunk_t *)DBL_BUF2;
    for (uint8_t i = 0; i < WINDOW_N; i++) {
        if (i < CHUNKS_BSS) {
            slot[i] = &chunks_bss[i];
        } else if (i < CHUNKS_BSS + CHUNKS_VRAM) {
            slot[i] = vram++;
        }
#if SCRATCH_SLOTS > 0
        else {
            slot[i] = p++;
        }
#endif
    }
    return 1;
}

void windowFree(void) {
#if SCRATCH_SLOTS > 0
    if (scratch_handle) {
        ti_Close(scratch_handle);
        scratch_handle = 0;
    }
#endif
    ti_Delete(CHUNKS_APPVAR);       // (also one left by an older version)
}

void windowInit(void) {
    initGridDist();
    initOccupancy(OCC);

    // visit_order: the window positions by Manhattan distance from the centre
    uint8_t k = 0;
    for (uint8_t d = 0; d <= 2 * WINDOW_HALF; d++) {
        for (uint8_t w = 0; w < WINDOW_N; w++) {
            const int8_t dx = (int8_t)win_wx[w] - WINDOW_HALF, dz = (int8_t)win_wz[w] - WINDOW_HALF;
            if ((dx < 0 ? -dx : dx) + (dz < 0 ? -dz : dz) == d) {
                visit_order[k++] = w;
            }
        }
    }
    for (uint8_t i = 0; i < WINDOW_N; i++) {
        slot[i]->cx = CHUNK_NONE;
    }
    win_cx = CHUNK_NONE;
}

_Static_assert(WINDOW == 7, "win_wx, win_wz");
const uint8_t win_wx[WINDOW_N] = {0, 1, 2, 3, 4, 5, 6, 0, 1, 2, 3, 4, 5, 6, 0, 1, 2, 3, 4, 5, 6, 0, 1, 2, 3, 4,
                                  5, 6, 0, 1, 2, 3, 4, 5, 6, 0, 1, 2, 3, 4, 5, 6, 0, 1, 2, 3, 4, 5, 6};
const uint8_t win_wz[WINDOW_N] = {0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 3, 3, 3, 3, 3,
                                  3, 3, 4, 4, 4, 4, 4, 4, 4, 5, 5, 5, 5, 5, 5, 5, 6, 6, 6, 6, 6, 6, 6};

// v mod WINDOW in 0 .. WINDOW - 1 (a division: once per axis and window update)
static uint8_t modWindow(int24_t v) {
    const int24_t m = v % WINDOW;
    return (uint8_t)(m < 0 ? m + WINDOW : m);
}

// whether flag is set for a window neighbour of w (fresh[], or win[]->edited with fresh NULL)
__attribute__((minsize)) static uint8_t neighbourSet(uint8_t w, const uint8_t *fresh) {
    const uint8_t wx = win_wx[w];
    uint8_t nb[4], k = 0;
    if (wx > 0) {
        nb[k++] = w - 1;
    }
    if (wx < WINDOW - 1) {
        nb[k++] = w + 1;
    }
    if (w >= WINDOW) {
        nb[k++] = w - WINDOW;
    }
    if (w < WINDOW_N - WINDOW) {
        nb[k++] = w + WINDOW;
    }
    while (k--) {
        if (fresh ? fresh[nb[k]] : win[nb[k]]->edited) {
            return 1;
        }
    }
    return 0;
}

// After loading chunks: the exposed faces the file gives are wrong next to edits. Computed again
// for a chunk just loaded that has edits or an edited neighbour, and for an edited chunk with a
// neighbour just loaded (its faces towards it were computed with that neighbour outside the
// window, as empty). All loaded first: computeExposure reads the neighbours' records
__attribute__((minsize, noinline)) static void exposeEdited(const uint8_t *fresh) {
    for (uint8_t w = 0; w < WINDOW_N; w++) {
        uint8_t need = 0;
        if (fresh[w]) {
            if (win[w]->edited || neighbourSet(w, NULL)) {
                need = 1;
            }
        } else if (win[w]->edited && neighbourSet(w, fresh)) {
            need = 1;
        }
        if (need) {
            computeExposure(w);
        }
    }
}

static void updateWindow(int24_t cx, int24_t cz) {
    PROF(const uint24_t t = CYCLES();)
    uint8_t fresh[WINDOW_N];        // window positions loaded now
    uint8_t w = 0;
    const uint8_t mx0 = modWindow(cx - WINDOW_HALF);
    uint8_t mz = modWindow(cz - WINDOW_HALF);
    for (int24_t dz = -WINDOW_HALF; dz <= WINDOW_HALF; dz++) {
        uint8_t mx = mx0;
        for (int24_t dx = -WINDOW_HALF; dx <= WINDOW_HALF; dx++, w++) {
            chunk_t *ch = slot[(mx << 3) - mx + mz];  // mx * WINDOW
            if (++mx == WINDOW) {
                mx = 0;
            }
            win[w] = ch;
            fresh[w] = 0;
            if (ch->cx != cx + dx || ch->cz != cz + dz) {
                fresh[w] = 1 + loadChunk(ch, cx + dx, cz + dz);     // 2: faces to compute
            }
        }
        if (++mz == WINDOW) {
            mz = 0;
        }
    }
    win_cx = cx;
    win_cz = cz;
    // chunks stored as runs have no faces: all loaded first (computeExposure reads the neighbours)
    for (uint8_t i = 0; i < WINDOW_N; i++) {
        if (fresh[i] > 1) {
            computeExposure(i);
        }
    }
    if (edit_count) {
        exposeEdited(fresh);
    }
    lightWindow(fresh);             // after the exposure
    collideInvalidate();
    PROF(prof_load_cycles += CYCLES() - t; prof_loads++;)
}

void windowFollow(void) {
    _Static_assert(CHUNK_SIZE == 8, "chunk of a cell");
    const int24_t cx = cam_cell_x >> 3, cz = cam_cell_z >> 3;
    if (cx != win_cx || cz != win_cz) {
        updateWindow(cx, cz);
    }
}

chunk_t *windowChunk(int24_t cx, int24_t cz) {
    const int24_t dx = cx - win_cx + WINDOW_HALF, dz = cz - win_cz + WINDOW_HALF;
    if (dx < 0 || dx >= WINDOW) {
        return NULL;
    }
    if (dz < 0 || dz >= WINDOW) {
        return NULL;
    }
    _Static_assert(WINDOW == 7, "dz * WINDOW below");
    return win[(dz << 3) - dz + dx];       // dz * WINDOW without a library multiply
}
