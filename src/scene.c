// The scene (scene.h): chunk culling and projection.
#include "scene.h"
#include "camera.h"
#include "colours.h"
#include "fill.h"
#include "hud.h"
#include "edit.h"
#include "light.h"
#include "player.h"
#include "world.h"

#define MIN(x, y) (((x) < (y)) ? (x) : (y))
#define MAX(x, y) (((x) > (y)) ? (x) : (y))

// the layout fill.S reads. IntelliSense sizes int24_t differently from ez80-clang and would flag
// these; the real build checks them
#ifndef __INTELLISENSE__
_Static_assert(sizeof(projected_box_t) == PB_SIZE, "engine.h PB_SIZE out of sync");
_Static_assert(__builtin_offsetof(projected_box_t, kind) == PB_KIND, "engine.h PB_KIND out of sync");
_Static_assert(__builtin_offsetof(projected_box_t, faces) == PB_FACES, "engine.h PB_FACES out of sync");
_Static_assert(__builtin_offsetof(projected_box_t, mat) == PB_MAT, "engine.h PB_MAT out of sync");
_Static_assert(__builtin_offsetof(projected_box_t, v) == PB_V, "engine.h PB_V out of sync");
#endif

projected_box_t projected[PROJECT_BATCH];
uint24_t num_projected;
#ifdef FILL_REFERENCE
projected_box_t projected_log[PROJECTED_LOG];
uint24_t num_logged;
#endif
uint8_t chunk_visible[WINDOW_N];
uint8_t chunks_done;
uint8_t occlusion_enabled = 1;

// For chunkSeen (occlude.S), per frame: the least and greatest offsets of a chunk's 4 corners from
// its first (cullLoop leaves the first corners)
int24_t occ_dzmin, occ_dzmax, occ_dxmin, occ_dxmax;
uint8_t chunkSeen(uint8_t w, int24_t yt, int24_t yb);

// occlude.S: the loop of cullChunks over the window, from the first chunk's corner (row_x, row_z),
// in steps u = (cull_ux, cull_uz) along world x and v = (-cull_uz, cull_ux) along world z: writes
// chunk_visible[] (and the corners for chunkSeen). cull_* are the corner extremes with CULL_SLACK
int24_t cull_xmin, cull_xmax, cull_zmin, cull_zmax, cull_ux, cull_uz;
void cullLoop(int24_t row_x, int24_t row_z);


// The colour of a BOX_RECT box by its FACE_* bits (fill.h, lod_slot): far away a side shows far
// more than a top (that shrinks with height / depth), so a side if visible, else the top or bottom.
// project.S has already kept only the side that points at the camera position most (.Llod_side),
// so the order here doesn't matter and the table is fixed
void sceneInit(void) {
    fillInit();
    for (uint8_t m = 0; m < 64; m++) {
        uint8_t slot = (m & FACE_TOP) ? MAT_TOP : MAT_BOTTOM;
        if (m & (FACE_ZP | FACE_ZN)) {
            slot = MAT_ZSIDE;
        } else if (m & (FACE_XP | FACE_XN)) {
            slot = MAT_XSIDE;
        }
        lod_slot[m] = slot;
    }
}


// ---- chunk culling ----
// A chunk column is skipped when no voxel in it could pass projectRecords' culling: its corners'
// camera-space bounding box (x and z, columns have no vertical bound) all nearer than the near
// plane, all at or beyond the far plane, or all left or right of the view (the same 4 x vs 5 z
// tests as for a box, engine.h). A box's corners lie inside its chunk's, so its own bounds are
// inside those. CULL_SLACK covers the rounding of the per-frame tables. Per frame, in 1/SUB units:
// the window's first corner, then steps of a chunk along x and z, by addition
#define CULL_SLACK   (SUB / 4)
_Static_assert(CULL_SLACK == 32 && WINDOW == 7, "OCC_SLACK and WINDOW in occlude.S");

// Per frame, so C, but without library calls in the loop: 5 z is (z << 2) + z (a multiply by 5
// would be a ~380 cycle call, 50 of them), and / SUB a shift (a divide is ~2k cycles)
static void cullChunks(void) {
    const int24_t s = cam_sin, c = cam_cos;
    // camera space of world point (8 (win_cx - 3), 8 (win_cz - 3)): rotate (point - player). The
    // position in 1/SUB units from bytes 1 .. 3 of the 16.16 value (>> 8, then >> 1: no 32-bit
    // shift), rounded down: off by under 1/SUB, which CULL_SLACK covers
    const int24_t px = ((int24_t)((win_cx - WINDOW_HALF) * CHUNK_SIZE) << 7)
                       - (*(const int24_t *)((const uint8_t *)&player_x + 1) >> 1);
    const int24_t pz = ((int24_t)((win_cz - WINDOW_HALF) * CHUNK_SIZE) << 7)
                       - (*(const int24_t *)((const uint8_t *)&player_z + 1) >> 1);
    const int24_t row_x = (px * c - pz * s) >> 7;   // / SUB, rounded down: CULL_SLACK covers it
    const int24_t row_z = (px * s + pz * c) >> 7;
    // a chunk step along world x moves (8c, 8s) in camera space, along world z (-8s, 8c)
    const int24_t ux = c << 3, uz = s << 3, vx = -uz, vz = ux;
    _Static_assert(CHUNK_SIZE == 8 && SUB == 128, "shifts");
    // the corners of a chunk relative to its first: min and max over 0, u, v, u + v (+ slack)
    const int24_t xmin = MIN(0, ux) + MIN(0, vx) - CULL_SLACK, xmax = MAX(0, ux) + MAX(0, vx) + CULL_SLACK;
    const int24_t zmin = MIN(0, uz) + MIN(0, vz) - CULL_SLACK, zmax = MAX(0, uz) + MAX(0, vz) + CULL_SLACK;
    // chunkSeen: the extremes of the corner offsets 0, u, v, u + v (v = (-uz, ux))
    occ_dzmin = MIN(0, uz) + MIN(0, vz);
    occ_dzmax = MAX(0, uz) + MAX(0, vz);
    occ_dxmin = MIN(0, ux) + MIN(0, vx);
    occ_dxmax = MAX(0, ux) + MAX(0, vx);
    cull_xmin = xmin;
    cull_xmax = xmax;
    cull_zmin = zmin;
    cull_zmax = zmax;
    cull_ux = ux;
    cull_uz = uz;
    cullLoop(row_x, row_z);
}


// |d| of the cell of a chunk nearest the camera's along one axis, from d, its first cell minus the
// camera's (at most MAX_DXZ: the window)
static uint8_t nearestCell(int24_t d) {
    if (d > 0) {
        return (uint8_t)d;
    }
    d += CHUNK_SIZE - 1;
    if (d < 0) {
        return (uint8_t)(0 - d);
    }
    return 0;
}
_Static_assert(GRID_RANGE + MAX_DXZ < RAD_FOG, "radTab[RAD_CULL + GRID_RANGE + dx] stays in the cull table");

// the faces a chunk's runs draw, by chunk_t.mode (WORLD_RUNS_*)
static const uint8_t run_faces[3] = {0, FACE_XP | FACE_XN, FACE_ZP | FACE_ZN};

// fillBoxes of the first n of projected[] (and the bench's copy of them)
static uint8_t fillLogged(uint8_t n) {
#ifdef FILL_REFERENCE
    for (uint8_t i = 0; i < n && num_logged < PROJECTED_LOG; i++) {
        projected_log[num_logged++] = projected[i];
    }
#endif
    return fillBoxes(projected, n);
}

// Projects and fills records rec[0 .. n), ox and oz their origin (chunk_t), a batch at a time. 0 when the frame is done:
// every row covered or the most boxes projected
__attribute__((noinline)) static uint8_t projectRange(int24_t ox, int24_t oz, const int8_t (*rec)[5], uint8_t n, uint8_t runs,
                                                     uint8_t y_in) {
    for (;;) {
        PROF(const uint24_t tp = CYCLES();)
        uint8_t room = PROJECT_BATCH;
        if (MAX_PROJECTED - num_projected < PROJECT_BATCH) {
            room = (uint8_t)(MAX_PROJECTED - num_projected);
        }
        project_full = 0;
        const uint8_t kept = projectRecords(rec, n, projected, room,
                                            cam_bias_x + ox, cam_bias_z + oz, runs, y_in);
        PROF(const uint24_t tf = CYCLES(); prof_proj_cycles += tf - tp;)
        num_projected += kept;
        const uint8_t open = fillLogged(kept);
        PROF(prof_fill_cycles += CYCLES() - tf;)
        if (!open) {
            return 0;                   // every row is covered: the rest is hidden
        }
        if (!project_full) {
            return 1;
        }
        if (num_projected >= MAX_PROJECTED || !kept) {
            return 0;                   // the most boxes per frame (or a run would pass it)
        }
        // projected[] was full: the rest of the chunk
        rec += n - project_left;
        n = project_left;
        if (!n) {
            return 1;
        }
    }
}

// shortcut: shadows this many cells away or farther are not drawn (a few pixels there, and each
// costs the same as a near one); raise if they visibly pop in
#define SHADE_DIST   12

// shared: run_exposed while chunks are drawn, groundRects's tables after (bss is short)
#define RECT_K0      (GRID_RANGE - 1 + CHUNK_SIZE)    // ks[k + RECT_K0], |k| <= RECT_K0
static union {
    uint8_t run_exposed[CHUNK_MAX];
    struct {
        int24_t ks[2 * RECT_K0 + 1], kc[2 * RECT_K0 + 1];               // k sin, k cos
        int24_t hs[CHUNK_SIZE + 1], hc[CHUNK_SIZE + 1];                 // n sin / 2, n cos / 2
    } rect;
} scratch;
#define run_exposed scratch.run_exposed

// projectRecords with no runs takes every record for a voxel (runs are normally left out by n:
// they come last in a plain sort). For the highlighted block's chunk, sorted with its runs among the
// voxels, they are hidden for the moment instead: exposed byte 0, "no face can show"
static void hideRuns(chunk_t *ch, uint8_t hide) {
    for (uint8_t i = 0; i < ch->n; i++) {
        int8_t *e = &ch->rec[i][4];
        if (hide) {
            run_exposed[i] = (uint8_t)*e & FACE_RUN_REC ? (uint8_t)*e : 0;
            if (run_exposed[i]) {
                *e = 0;
            }
        } else if (run_exposed[i]) {
            *e = (int8_t)run_exposed[i];
        }
    }
}

// The ground under the crosshair is background, not a box: its top face is filled after every box,
// so only in the pixels nothing covers
static void highlightGround(void) {
    uint8_t m;
    const int24_t *cell = editTargetGround(&m);
    if (cell != NULL) {
        static int8_t rec[1][5] = {{0, 0, 0, 0, FACE_TOP}};
        rec[0][1] = (int8_t)(cell[1] + 1);
        if (m == EDIT_AIR) {
            const uint8_t g = world->ground != WORLD_NO_GROUND ? world->ground : GROUND_COLOUR & 0x0f;
            // lit by a lamp: highlight its lit colour
            const int8_t x = (int8_t)(cell[0] - (win_cx - WINDOW_HALF) * CHUNK_SIZE);
            const int8_t z = (int8_t)(cell[2] - (win_cz - WINDOW_HALF) * CHUNK_SIZE);
            m = (uint8_t)(g + groundLevel(x, z) * MAT_LIGHT);
        }
        rec[0][3] = (int8_t)(m + MAT_HI);
        fillBoxes(projected, projectRecords((const int8_t (*)[5])rec, 1, projected, 1,
                                            cam_bias_x + cell[0] + 1, cam_bias_z + cell[2] + 1, 0, 0));
    }
}

// ---- the ground lit by lamps (light.h) ----
// Each lamp lights a diamond of the ground per level L: the cells with |dx| + |dz| <= R, drawn as
// the square with corners R + 1/2 from the cell centre along x and z (its straight edges pass
// through the middle of the cells' steps). After every box, so only in pixels nothing covers, and
// brightest first, so where lamps overlap the brightest shows; levels no brighter than the sky
// would look like the background. groundQuads (ground.S) clips each diamond in camera space to
// z >= half the eye height (the ground there is below the screen), z before the far plane and
// |x| <= 16 z (keeps every projection inside expTable), projects it through the log tables and
// writes it as quads (the top faces of GEN boxes): 1 to 3 per diamond instead of a face per cell.
// the polygon of the n points of ground_corners (ground.S)
uint8_t groundQuads(int24_t cx, int24_t cz, int24_t r, projected_box_t *out, uint8_t n, uint8_t mat);
extern int24_t ground_zn, ground_zf, ground_lh, ground_corners[2 * GROUND_POINTS];
_Static_assert(GROUND_POINTS == 4 * CHUNK_SIZE && PROJECT_BATCH >= GROUND_QUADS, "a rectangle fits");

// logTable of a >= 0 (x3), past its end by halving (an octave is 3 TABLE_LOG_STEPS)
static int24_t logOf(int24_t a) {
    int24_t e = 0;
    while (a >= LOG_TABLE_LEN) {
        a >>= 1;
        e += 3 * TABLE_LOG_STEPS;
    }
    return *(const int24_t *)((const uint8_t *)logTable + a + a + a) + e;
}

// The ground's setup for this frame (ground.S), and the centre of the window's first cell from the
// player, 1/SUB units from bytes 1 .. 3 of the 16.16 values (as cullChunks). 0: the eye is not
// above the ground
static int24_t ground_ox, ground_oz;
static uint8_t groundSetup(void) {
    const int24_t h = -(*(const int24_t *)((const uint8_t *)&player_y + 1) >> 1);
    if (h <= 0) {
        return 0;
    }
    ground_zn = h >> 1;
    if (ground_zn < NEAR_PLANE) {
        ground_zn = NEAR_PLANE;
    }
    ground_zf = cam_far - 2;
    ground_lh = logOf(h);
    ground_ox = ((int24_t)((win_cx - WINDOW_HALF) * CHUNK_SIZE) << 7)
                - (*(const int24_t *)((const uint8_t *)&player_x + 1) >> 1) + SUB / 2;
    ground_oz = ((int24_t)((win_cz - WINDOW_HALF) * CHUNK_SIZE) << 7)
                - (*(const int24_t *)((const uint8_t *)&player_z + 1) >> 1) + SUB / 2;
    return 1;
}

// MAT_FOGGED if the ground cell (x, z) from the window's first is in the fog (as a box would be)
static uint8_t groundFog(uint8_t x, uint8_t z) {
    const int24_t fx = (win_cx - WINDOW_HALF) * CHUNK_SIZE + x - cam_cell_x;
    const int24_t fz = (win_cz - WINDOW_HALF) * CHUNK_SIZE + z - cam_cell_z;
    return fog_dist < render_dist && fx * fx + fz * fz >= (int24_t)fog_dist * fog_dist ? MAT_FOGGED : 0;
}

// ---- rectangles on the ground: ground level blocks, and shadows (light.h) ----

// After every box, so only in pixels nothing covers. Per rectangle no multiply or shift (each a
// library call in C). Every point is a grid point computed exactly as setupCamera does a box corner
// (camera.S): x = XC - ZS, z = XS + ZC, with XC = k cos - floor(fx cos / 256) by whole cells k from
// the camera's cell, so neighbours, boxes included, get identical vertices. ks, kc hold k sin and
// k cos, base the rest. The centre (culling) is only close: hs, hc by half sizes
extern uint8_t gridDist[256];
// the rectangles of list[] within dist cells (at most GRID_RANGE). patches: r[4] is the material
// byte, else a shadow level of the ground. split[i]: the points on its edges (light.h). 0: every row
// is covered
static uint8_t drawRects(const uint8_t (*list)[5], const uint8_t (*split)[4], uint8_t count, uint8_t dist,
                         uint8_t patches) {
    const int24_t *const ks = scratch.rect.ks, *const kc = scratch.rect.kc;
    const int24_t *const hs = scratch.rect.hs, *const hc = scratch.rect.hc;
    const int24_t s = cam_sin, c = cam_cos;
    const int24_t fx = ((const uint8_t *)&player_x)[1], fz = ((const uint8_t *)&player_z)[1];
    const int24_t base_x = ((fz * s) >> 8) - ((fx * c) >> 8);
    const int24_t base_z = -((fx * s) >> 8) - ((fz * c) >> 8);
    const uint8_t fog_on = fog_dist < render_dist;
    // the camera's cell from the window's first (the window is centred on its chunk)
    const uint8_t camx = (uint8_t)(cam_cell_x - (win_cx - WINDOW_HALF) * CHUNK_SIZE);
    const uint8_t camz = (uint8_t)(cam_cell_z - (win_cz - WINDOW_HALF) * CHUNK_SIZE);
    uint8_t n = 0;                      // projected[] used
    for (uint8_t i = 0; i < count; i++) {
        const uint8_t *r = list[i];
        const uint8_t x = r[0], z = r[1], nx = r[2], nz = r[3];
        // the rectangle's nearest cell, by bytes (window cells are under 64)
        const int8_t kx = (int8_t)(x - camx), kz = (int8_t)(z - camz);
        if (kx >= dist || (int8_t)(-kx - nx) >= dist - 1 ||
            kz >= dist || (int8_t)(-kz - nz) >= dist - 1) {
            continue;
        }
        const uint8_t ix = (uint8_t)(kx + RECT_K0), iz = (uint8_t)(kz + RECT_K0);
        // the most it reaches from its centre, 1/SUB units: half its sizes added (and the 1/32)
        const int24_t reach = ((int24_t)(uint8_t)(nx + nz + 1) << 6);
        const int24_t cz = ks[ix] + kc[iz] + hs[nx] + hc[nz] + base_z;
        if (cz + reach < ground_zn || cz - reach > ground_zf) {
            continue;
        }
        const int24_t cx = kc[ix] - ks[iz] + hc[nx] - hs[nz] + base_x;
        // wholly left or right of the view (a wider one: |x| <= 2 z)
        const int24_t side = 2 * (cz + reach) + reach;
        if (cx > side || cx < -side) {
            continue;
        }
        // its middle cell in the fog (radTab, engine.h, as a box there would be)
        uint8_t fog = 0;
        if (fog_on) {
            int8_t mx = (int8_t)(kx + (nx >> 1));
            const int8_t mz = (int8_t)(kz + (nz >> 1));
            if (mx < -GRID_RANGE) {
                mx = -GRID_RANGE;       // where radTab starts
            }
            if (gridDist[(uint8_t)(GRID_RANGE + mz)] >= radTab[RAD_FOG + GRID_RANGE + mx]) {
                fog = MAT_FOGGED;
            }
        }
        const uint8_t mat = patches ? r[4] : (uint8_t)(world->ground + r[4] * MAT_LIGHT);
        // clockwise from (x, z + nz): along each side the corner it starts at, then its points
        const uint8_t *sp = split[i];
        int24_t *p = ground_corners;
        uint8_t k, bit, m;
// the grid point (a, b) cells from the rectangle's first corner
#define POINT(a, b)  (p[0] = kc[(uint8_t)(ix + (a))] - ks[(uint8_t)(iz + (b))] + base_x, \
                      p[1] = ks[(uint8_t)(ix + (a))] + kc[(uint8_t)(iz + (b))] + base_z, p += 2)
        POINT(0, nz);
        for (m = sp[0], k = 1, bit = 1; m; k++, bit <<= 1) {
            if (m & bit) {
                m ^= bit;
                POINT(k, nz);
            }
        }
        POINT(nx, nz);
        for (m = sp[1], k = 7, bit = 0x40; m; k--, bit >>= 1) {
            if (m & bit) {
                m ^= bit;
                POINT(nx, k);
            }
        }
        POINT(nx, 0);
        for (m = sp[2], k = 7, bit = 0x40; m; k--, bit >>= 1) {
            if (m & bit) {
                m ^= bit;
                POINT(k, 0);
            }
        }
        POINT(0, 0);
        for (m = sp[3], k = 1, bit = 1; m; k++, bit <<= 1) {
            if (m & bit) {
                m ^= bit;
                POINT(0, k);
            }
        }
#undef POINT
        n += groundQuads(cx, cz, reach, &projected[n], (uint8_t)((p - ground_corners) >> 1),
                         (uint8_t)(mat + fog));
        if (n > PROJECT_BATCH - GROUND_QUADS) {
            num_projected += n;
            if (!fillLogged(n)) {
                return 0;               // every row covered
            }
            n = 0;
        }
    }
    num_projected += n;
    return fillLogged(n);
}

// After every box, so only in pixels nothing covers: the ground level blocks, then by day the
// shadows
static void groundRects(void) {
    const uint8_t shades = shadows_on && sky_light >= LIGHT_MAX ? ground_shade_count : 0;
    if ((!ground_patch_count && !shades) || !groundSetup()) {
        return;
    }
    int24_t *const ks = scratch.rect.ks, *const kc = scratch.rect.kc;
    int24_t *const hs = scratch.rect.hs, *const hc = scratch.rect.hc;
    const int24_t s = cam_sin, c = cam_cos;
    int24_t a = -RECT_K0 * s, b = -RECT_K0 * c;
    for (uint8_t i = 0; i < 2 * RECT_K0 + 1; i++) {
        ks[i] = a;
        kc[i] = b;
        a += s;
        b += c;
    }
    a = b = 0;
    for (uint8_t i = 0; i <= CHUNK_SIZE; i++) {
        hs[i] = a >> 1;
        hc[i] = b >> 1;
        a += s;
        b += c;
    }
    if (drawRects((const uint8_t (*)[5])ground_patches, (const uint8_t (*)[4])patch_split, ground_patch_count,
                  render_dist, 1)) {
        const uint8_t dist = render_dist < SHADE_DIST ? render_dist : SHADE_DIST;
        drawRects((const uint8_t (*)[5])ground_shades, (const uint8_t (*)[4])shade_split, shades, dist, 0);
    }
}

static void groundLight(void) {
    static int24_t half_c[LAMP_REACH + 1], half_s[LAMP_REACH + 1];
    static int24_t lamp_x[GROUND_LAMPS_MAX], lamp_z[GROUND_LAMPS_MAX];
    static uint8_t lamp_fog[GROUND_LAMPS_MAX];
    if (!ground_lamp_count || !groundSetup()) {
        return;
    }
    const int24_t s = cam_sin, c = cam_cos;
    // (R + 1/2) cos and sin for R = 0 .. LAMP_REACH, rounded down: by addition
    half_c[0] = c >> 1;
    half_s[0] = s >> 1;
    for (uint8_t r = 1; r <= LAMP_REACH; r++) {
        half_c[r] = half_c[r - 1] + c;
        half_s[r] = half_s[r - 1] + s;
    }
    // per lamp: its cell centre in camera space and whether it is in the fog (as a box would be)
    for (uint8_t i = 0; i < ground_lamp_count; i++) {
        const int8_t *l = ground_lamps[i];
        const int24_t dx = ground_ox + ((int24_t)l[0] << 7), dz = ground_oz + ((int24_t)l[1] << 7);
        lamp_x[i] = (dx * c - dz * s) >> 7;
        lamp_z[i] = (dx * s + dz * c) >> 7;
        lamp_fog[i] = groundFog((uint8_t)l[0], (uint8_t)l[1]);
    }
    uint8_t n = 0;                      // projected[] used
    for (uint8_t level = LIGHT_MAX; level > sky_light; level--) {
        for (uint8_t i = 0; i < ground_lamp_count; i++) {
            const int8_t r = (int8_t)(LAMP_REACH + 2 - 2 * level + ground_lamps[i][2]);
            if (r < 0) {
                continue;
            }
            // corners centre + u, + v, - u, - v: u = (-s, c), v = (c, s)
            const int24_t x = lamp_x[i], z = lamp_z[i], a = half_s[r], b = half_c[r];
            ground_corners[0] = x - a;
            ground_corners[1] = z + b;
            ground_corners[2] = x + b;
            ground_corners[3] = z + a;
            ground_corners[4] = x + a;
            ground_corners[5] = z - b;
            ground_corners[6] = x - b;
            ground_corners[7] = z - a;
            n += groundQuads(x, z, ((int24_t)r << 7) + 64, &projected[n], 4,
                             (uint8_t)(world->ground + level * MAT_LIGHT + lamp_fog[i]));
            if (n > PROJECT_BATCH - GROUND_QUADS) {
                num_projected += n;
                if (!fillLogged(n)) {
                    return;             // every row covered
                }
                n = 0;
            }
        }
    }
    num_projected += n;
    fillLogged(n);
}

// Chunks nearest first (visit_order), the boxes of each near to far (sortChunk), so the boxes reach
// fillBoxes near to far (chunks.h, painter's order). A box with no face both towards the camera and
// not covered by a neighbour is skipped before projecting. The per-box loop is in project.S.
// A chunk is projected into projected[] and filled at once, a batch at a time: so the coverage of
// the nearer chunks is known before farther ones are projected (once every row is covered, nothing
// more is), and projected[] only holds one batch
void projectScene(uint24_t base) {
    PROF(const uint24_t tc = CYCLES();)
    cullChunks();
    PROF(prof_cull_cycles += CYCLES() - tc;)
    fillBegin(base);
    num_projected = 0;
    // the eye height in 1/SUB units, rounded down (the 16.16 value >> 9 from its bytes)
    const int24_t eye = (int24_t)(*(const int24_t *)((const uint8_t *)&player_y + 1) >> 1);
#ifdef FILL_REFERENCE
    num_logged = 0;
#endif
    uint8_t k = 0;
    while (k < WINDOW_N) {
        const uint8_t w = visit_order[k++];
        chunk_t *ch = win[w];
        if (ch->n == 0) {
            continue;
        }
        if (!chunk_visible[w]) {
            continue;
        }
        {
            // beyond the render distance: its nearest cell is outside the circle (radTab, engine.h,
            // by cells from the camera's), so are all its boxes, at any yaw
            const uint8_t dx = nearestCell(ch->ox - 1 - cam_cell_x);
            const uint8_t dz = nearestCell(ch->oz - 1 - cam_cell_z);
            if (dz >= radTab[RAD_CULL + GRID_RANGE + dx]) {
                chunk_visible[w] = 0;
                continue;
            }
        }
        if (occlusion_enabled) {
            // its records' cells ymin - 1 .. ymax - 1 span y from ymin - 2 to ymax - 1 (y down),
            // widened by the rounding of eye
            const int24_t yt = ((int24_t)(ch->ymin - 2) << 7) - eye - 1;
            const int24_t yb = ((int24_t)(ch->ymax - 1) << 7) - eye + 1;
            PROF(const uint24_t to = CYCLES();)
            const uint8_t seen = chunkSeen(w, yt, yb);
            PROF(prof_occ_cycles += CYCLES() - to;)
            if (!seen) {
                PROF(prof_occluded++;)
                chunk_visible[w] = 0;
                continue;               // hidden behind what is filled so far
            }
        }
        sortChunk(ch);
        // without runs drawn only the voxels: the runs are after them (chunks.h)
        uint8_t n = ch->n;
        if (ch->mode == WORLD_RUNS_NONE) {
            n -= ch->nruns;
        }
        const int8_t (*rec)[5] = ch->rec;
        PROF(prof_records += n; prof_chunks++;)
        const uint8_t runs = run_faces[ch->mode];
        // every record's Y has a grid index inside the tables: projectRecords skips the check (ifs:
        // see the compiler bug in CLAUDE.md)
        _Static_assert(CHUNK_SIZE == 8, "project.S .Lgxz: chunk-local X and Z are 0 .. 7");
        uint8_t y_in = 0;
        if (ch->ymin + cam_bias_y >= 0) {
            if (ch->ymax + cam_bias_y < 2 * GRID_RANGE) {
                y_in = 1;
            }
        }
        // The block under the crosshair in its highlight colours (edit.h). If runs draw some of
        // its faces (in the plain colours), its chunk is drawn without them
        const uint8_t t = editTargetRecord(ch);
        if (t == 0xff) {
            if (!projectRange(ch->ox, ch->oz, rec, n, runs, y_in)) {
                goto done;
            }
        } else {
            int8_t *r = ch->rec[t];
            const uint8_t hide = runs && ((uint8_t)r[4] & FACE_RUN);
            if (hide) {
                hideRuns(ch, 1);
            }
            r[3] += MAT_HI;
            const uint8_t more = projectRange(ch->ox, ch->oz, rec, n, hide ? 0 : runs, y_in);
            r[3] -= MAT_HI;
            if (hide) {
                hideRuns(ch, 0);
            }
            if (!more) {
                goto done;
            }
        }
    }
done:
    chunks_done = k;
    // also at the box cap: MAX_PROJECTED limits voxels only. Every row covered hides the ground
    if (fillBoxes(projected, 0)) {
        highlightGround();
        groundRects();                  // before the lamp light: a patch has its own
        if (sky_light < LIGHT_MAX) {
            groundLight();
        }
    }
}
