// The scene (scene.h): chunk culling and projection.
#include "scene.h"
#include "filler.h"
#include "camera.h"
#include "colours.h"
#include "fill.h"
#include "flashcode.h"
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
uint8_t max_projected = MAX_PROJECTED;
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
        if (max_projected - num_projected < PROJECT_BATCH) {
            room = (uint8_t)(max_projected - num_projected);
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
        if (num_projected >= max_projected || !kept) {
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
#define RECT_K0      (GRID_RANGE - 1 + CHUNK_SIZE)    // ks[k + RECT_K0]: the least k kept
static union {
    uint8_t run_exposed[CHUNK_MAX];
    struct {
        int24_t ks[RECT_K0 + GRID_RANGE], kc[RECT_K0 + GRID_RANGE];     // k sin, k cos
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
// the parallelogram with corners centre + u, + v, - u, - v (clockwise as a top face)
uint8_t groundQuads(int24_t cx, int24_t cz, int24_t ux, int24_t uz, int24_t vx, int24_t vz,
                    projected_box_t *out, uint8_t mat);
extern int24_t ground_zn, ground_zf, ground_lh;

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
// library call in C): its centre and half sizes in camera space are sums of per-frame tables, by
// whole cells from the camera's cell (ks, kc), by half its size (hs, hc), and the eye's place in
// its cell (base_x, base_z). Rounding apart from the exact rotation by a subunit or two, which the
// 1/32 cell overlap covers
extern uint8_t gridDist[256];
// the rectangles of list[] within dist cells (at most GRID_RANGE). patches: r[4] is the material
// byte, else a shadow level of the ground. 0: every row is covered
static uint8_t drawRects(const uint8_t (*list)[5], uint8_t count, uint8_t dist, uint8_t patches) {
    const int24_t *const ks = scratch.rect.ks, *const kc = scratch.rect.kc;
    const int24_t *const hs = scratch.rect.hs, *const hc = scratch.rect.hc;
    const int24_t s = cam_sin, c = cam_cos;
    // the eye in its cell, 1/SUB units (as groundSetup: byte 1 of the 16.16 value, halved)
    const int24_t fx = ((const uint8_t *)&player_x)[1] >> 1, fz = ((const uint8_t *)&player_z)[1] >> 1;
    const int24_t base_x = -((fx * c - fz * s) >> 7), base_z = -((fx * s + fz * c) >> 7);
    // 1/32 cell over each size: rectangles that share an edge round apart and showed seams
    const int24_t grow_c = c >> 4, grow_s = s >> 4;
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
        // half sizes: u = -(nx c + nz s) / 2, v = (nx c - nz s) / 2 (by world x and z), grown
        const int24_t hcx = hc[nx] + grow_c, hsx = hs[nx] + grow_s, hcz = hc[nz] + grow_c, hsz = hs[nz] + grow_s;
        n += groundQuads(cx, cz, -(hcx + hsz), hcz - hsx, hcx - hsz, hsx + hcz,
                         &projected[n], (uint8_t)(mat + fog));
        if (n > PROJECT_BATCH - 3) {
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
    for (uint8_t i = 0; i < RECT_K0 + GRID_RANGE; i++) {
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
    if (drawRects((const uint8_t (*)[5])ground_patches, ground_patch_count, render_dist, 1)) {
        const uint8_t dist = render_dist < SHADE_DIST ? render_dist : SHADE_DIST;
        drawRects((const uint8_t (*)[5])ground_shades, shades, dist, 0);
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
            n += groundQuads(lamp_x[i], lamp_z[i], -half_s[r], half_c[r], half_c[r], half_s[r], &projected[n],
                             (uint8_t)(world->ground + level * MAT_LIGHT + lamp_fog[i]));
            if (n > PROJECT_BATCH - 3) {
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

// ---- torches (the lamp block, MAT_LAMP) ----
// A lamp is drawn as a torch: a stick of gravel top colour (grey and brown) and a flame of the lamp's top colour,
// projected from two points, its base and its tip, through the log tables (in C: project.S has no
// room left in the flash cache). Standing (nothing exposed below it, or no wall beside it): the
// stick is upright in the cell centre, two rectangles. Against a wall (the first of +x, -x, +z, -z
// not exposed, so the lamp's exposed byte is the orientation: no bit is free to store one): its base
// near the wall, its tip leaning out, so the stick is a parallelogram (the top face of a GEN box,
// as groundQuads writes). Its width and the flame's height come from 1/z: always facing the camera.
// It lies inside its cell, so drawing it where its record sorts keeps the painter's order exact.
// It covers nothing (occMark, make_world.py), is not solid (collideMark) and casts no shadow.
// shortcut: a torch with its base or tip nearer than the near plane is not drawn (it vanishes when
// the eye is about inside its cell). Clip it in camera space if it shows. Breaking the cell a
// torch hangs on breaks the torch (breakBlock, edit.c)
#define MAT_STICK    13     // the stick's colour: the gravel top (light grey and brown dither)
#define TORCH_W      16     // the stick's width (1/SUB units): 1/8
#define TORCH_H      80     // its length: 5/8
#define TORCH_FLAME  16     // the flame: the top 1/8 of the stick
#define WALL_BASE    56     // a wall torch: its base 1/16 from the wall (from the cell centre) ...
#define WALL_TIP     24     // ... its tip 5/16 from it ...
#define WALL_UP      24     // ... and its base 3/16 above the cell bottom
#define COORD_MIN    (CENTRE_X - SCREEN_COORD_MAX)
#define COORD_MAX    (CENTRE_X + SCREEN_COORD_MAX)

// per frame, made by the first torch drawn (torchSetup): the eye in its cell, the wall offsets
// rotated to camera space
static uint8_t torch_ready;
static int24_t torch_fx, torch_fz, torch_eye, torch_bc, torch_bs, torch_tc, torch_ts;

static void torchSetup(void) {
    const int24_t s = cam_sin, c = cam_cos;
    torch_fx = ((const uint8_t *)&player_x)[1] >> 1;
    torch_fz = ((const uint8_t *)&player_z)[1] >> 1;
    torch_eye = *(const int24_t *)((const uint8_t *)&player_y + 1) >> 1;
    torch_bc = (WALL_BASE * c) >> 7;
    torch_bs = (WALL_BASE * s) >> 7;
    torch_tc = (WALL_TIP * c) >> 7;
    torch_ts = (WALL_TIP * s) >> 7;
    torch_ready = 1;
}

// 64 a / z, lz = logOf(z), z at least NEAR_PLANE. The expTable index is clamped, so any a is safe
// (the result is then at most SCREEN_COORD_MAX, off the screen)
static int24_t torchProject(int24_t a, int24_t lz) {
    uint8_t neg = 0;
    if (a < 0) {
        a = -a;
        neg = 1;
    }
    int24_t i = logOf(a) - lz - 3 * EXP_TABLE_MIN;
    if (i < 0) {
        i = 0;
    } else if (i > 3 * (EXP_TABLE_LEN - 1)) {
        i = 3 * (EXP_TABLE_LEN - 1);
    }
    const int24_t v = *(const int24_t *)((const uint8_t *)expTable + i);
    return neg ? -v : v;
}

// a BOX_RECT of [l, r) x [t, b), clipped to the viewport (fill.S .Lrect assumes a column in it).
// 0: nothing of it on screen
static uint8_t torchRect(projected_box_t *p, uint8_t mat, int24_t l, int24_t r, int24_t t, int24_t b) {
    if (l < VIEW_X0) {
        l = VIEW_X0;
    }
    if (r > VIEW_X1) {
        r = VIEW_X1;
    }
    if (t < 0) {
        t = 0;
    }
    if (b > VIEW_H) {
        b = VIEW_H;
    }
    if (l >= r || t >= b) {
        return 0;
    }
    p->kind = BOX_RECT;
    p->faces = FACE_TOP;
    p->mat = mat;
    p->v[0] = l;
    p->v[1] = r;
    p->v[2] = t;
    p->v[3] = b;
    return 1;
}

static int24_t clampCoord(int24_t x) {
    return x < COORD_MIN ? COORD_MIN : x > COORD_MAX ? COORD_MAX : x;
}

// The torch of lamp record r of chunk ch: into projected[] and filled. 0 when every row is covered
static uint8_t torchDraw(const chunk_t *ch, const int8_t *r) {
    const uint8_t e = (uint8_t)r[4];
    if (!e) {
        return 1;                       // enclosed: nothing can see it
    }
    // its cell from the camera's: the render circle and the fog (radTab, engine.h)
    const int24_t cx = ch->ox - 1 + r[0] - cam_cell_x, cz = ch->oz - 1 + r[2] - cam_cell_z;
    if (cx < -GRID_RANGE || cx > GRID_RANGE || cz < -GRID_RANGE || cz > GRID_RANGE) {
        return 1;
    }
    const uint8_t gi = (uint8_t)(GRID_RANGE + cx);
    const uint8_t adz = (uint8_t)(cz < 0 ? -cz : cz);
    if (adz >= radTab[RAD_CULL + gi]) {
        return 1;
    }
    const uint8_t mat = (uint8_t)((uint8_t)r[3] + (adz >= radTab[RAD_FOG + gi] ? MAT_FOGGED : 0));
    if (!torch_ready) {
        torchSetup();
    }
    // the cell centre from the eye, then in camera space (as groundLight)
    const int24_t s = cam_sin, c = cam_cos;
    const int24_t dx = (cx << 7) + SUB / 2 - torch_fx, dz = (cz << 7) + SUB / 2 - torch_fz;
    int24_t bx = (dx * c - dz * s) >> 7, bz = (dx * s + dz * c) >> 7;
    int24_t tx = bx, tz = bz;
    int24_t by = ((int24_t)r[1] << 7) - torch_eye;      // the cell bottom (Y = y cell + 1)
    // against a wall: there is something below it to stand on unless FACE_BOT is exposed
    if (e & FACE_BOT) {
        int24_t ux = 0, uz = 0, vx = 0, vz = 0;         // base and tip offsets, camera space
        if (!(e & FACE_XP)) {
            ux = torch_bc, uz = torch_bs, vx = torch_tc, vz = torch_ts;
        } else if (!(e & FACE_XN)) {
            ux = -torch_bc, uz = -torch_bs, vx = -torch_tc, vz = -torch_ts;
        } else if (!(e & FACE_ZP)) {
            ux = -torch_bs, uz = torch_bc, vx = -torch_ts, vz = torch_tc;
        } else if (!(e & FACE_ZN)) {
            ux = torch_bs, uz = -torch_bc, vx = torch_ts, vz = -torch_tc;
        }
        if (ux || uz) {
            bx += ux;
            bz += uz;
            tx += vx;
            tz += vz;
            by -= WALL_UP;
        }
    }
    const int24_t ty = by - TORCH_H;
    if (bz < NEAR_PLANE || tz < NEAR_PLANE || bz >= cam_far || tz >= cam_far) {
        return 1;
    }
    const int24_t lb = logOf(bz), lt = logOf(tz);
    const int24_t sbx = CENTRE_X + torchProject(bx, lb), sby = cam_horizon + torchProject(by, lb);
    const int24_t stx = CENTRE_X + torchProject(tx, lt), sty = cam_horizon + torchProject(ty, lt);
    int24_t w = torchProject(TORCH_W, lb), fh = torchProject(TORCH_FLAME, lt);
    if (w < 1) {
        w = 1;
    }
    if (fh < 1) {
        fh = 1;
    }
    const int24_t half = w >> 1;
    projected_box_t *p = projected;
    p += torchRect(p, mat, stx - half, stx - half + w, sty, sty + fh);     // the flame: nearer first
    const uint8_t stick = (uint8_t)((mat & ~(MAT_COUNT - 1)) | MAT_STICK);
    if (sbx == stx) {
        p += torchRect(p, stick, sbx - half, sbx - half + w, sty, sby > sty ? sby : sty + 1);
    } else {
        // the parallelogram as the top face of a GEN box: corners 2, 3, 1, 0 clockwise from top left
        const int24_t bl = clampCoord(sbx - half), br = clampCoord(sbx - half + w);
        const int24_t tl = clampCoord(stx - half), tr = clampCoord(stx - half + w);
        const int24_t xmin = bl < tl ? bl : tl, xmax = br > tr ? br : tr;
        if (xmax > VIEW_X0 && xmin < VIEW_X1 && sby > 0 && sty < VIEW_H) {
            p->kind = BOX_GEN;
            p->faces = FACE_TOP;
            p->mat = stick;
            p->v[0] = bl;
            p->v[1] = br;
            p->v[2] = tl;
            p->v[3] = tr;
            p->v[4] = p->v[5] = p->v[8] = p->v[9] = clampCoord(sby);
            p->v[6] = p->v[7] = p->v[10] = p->v[11] = clampCoord(sty);
            p++;
        }
    }
    const uint8_t k = (uint8_t)(p - projected);
    num_projected += k;
    return fillLogged(k);
}

// projectRange over a chunk's records, with its torches drawn where they sort
static uint8_t projectChunk(const chunk_t *ch, const int8_t (*rec)[5], uint8_t n, uint8_t runs, uint8_t y_in) {
    if (!(ch->light & CHUNK_LAMPS)) {
        return projectRange(ch->ox, ch->oz, rec, n, runs, y_in);
    }
    uint8_t start = 0;
    for (uint8_t i = 0; i < n; i++) {
        const int8_t *r = rec[i];
        // y cell 0 (Y 1): a lamp in the ground's surface stays a block
        if (((uint8_t)r[3] & (MAT_COUNT - 1)) != MAT_LAMP || ((uint8_t)r[4] & FACE_RUN_REC) || r[1] == 1) {
            continue;
        }
        if (i > start && !projectRange(ch->ox, ch->oz, rec + start, (uint8_t)(i - start), runs, y_in)) {
            return 0;
        }
        start = (uint8_t)(i + 1);
        if (!torchDraw(ch, r)) {
            return 0;
        }
    }
    return start < n ? projectRange(ch->ox, ch->oz, rec + start, (uint8_t)(n - start), runs, y_in) : 1;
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
    torch_ready = 0;
    // the eye height in 1/SUB units, rounded down (the 16.16 value >> 9 from its bytes)
    const int24_t eye = (int24_t)(*(const int24_t *)((const uint8_t *)&player_y + 1) >> 1);
#ifdef FILL_REFERENCE
    num_logged = 0;
#endif
    uint8_t k = 0;
    while (k < WINDOW_N) {
        if (filler_pending) {      // tested here: a call costs ~250 cycles a chunk slot, off or not
            fillerPoll();
        }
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
            if (!projectChunk(ch, rec, n, runs, y_in)) {
                goto done;
            }
        } else {
            int8_t *r = ch->rec[t];
            const uint8_t hide = runs && ((uint8_t)r[4] & FACE_RUN);
            if (hide) {
                hideRuns(ch, 1);
            }
            r[3] += MAT_HI;
            const uint8_t more = projectChunk(ch, rec, n, hide ? 0 : runs, y_in);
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
