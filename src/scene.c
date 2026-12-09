// The scene (scene.h): chunk culling and projection.
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "scene.h"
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
        // torches, mobs and ground quads add to num_projected without checking the cap: past it
        // room would wrap to 249 (or 0, which project.S counts down from 255) and projectRecords
        // would write past projected[PROJECT_BATCH]
        if (num_projected >= max_projected) {
            return 0;
        }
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
// voxels, they are hidden for the moment instead: exposed byte 0, "no face can show".
// The restore is called unconditionally and does nothing unless they were hidden: ez80-clang
// 22.1.8 compiled `if (hide) hideRuns(ch, 0)` as `bit / or a,a / sbc hl,hl / call z`, the zero
// argument clobbering the flag, so it always restored, writing groundRects's tables (which share
// run_exposed) into the exposed bytes (bugreports/call-z-flag-clobber.md)
static void hideRuns(chunk_t *ch, uint8_t hide) {
    static uint8_t hidden;
    if (!hide && !hidden) {
        return;
    }
    hidden = hide;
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
#define MAT_STICK    9      // the stick's colour: the planks top (tan)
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

// ---- particles: a burst of small BOX_RECTs where a block broke (crumbs that fall) or a mob died
// (smoke that rises). One burst at a time; one anchor (the bottom centre of the cell or the mob's
// feet) projected per frame, each particle an offset from it in the screen plane at the anchor's
// depth. Drawn first in projectScene, as if nearest.
// shortcut: drawn over anything between them and the camera. Nothing usually is (the ray just
// reached the cell, the mob stood there) and they stay inside it; place them with the mob events
// (mobEvents) if one ever shows through a block
#define PART_N      24          // the blast; crumbs and smoke use the first 8 (part_n)
#define PART_CRUMBS 1
#define PART_SMOKE  2
#define PART_BLAST  3           // an explosion: white and grey puffs outwards, no floor (particle.S)
#define PART_LIFE   24576       // clock ticks: 3/4 s, 3 stages of 1/4 s (age >> 13)
#define PART_FAR    4096        // anchors further than 32 units on x or z are not drawn
#define MAT_SNOW    7           // smoke: snow top (white), snow side (light grey), stone top (grey)
#define MAT_STONE   6

// Positions in 1/256 of 1/SUB units, so the 1/SUB part is bytes 1 .. 2 (particle.S reads them);
// speeds in 1/SUB units per 1/8 s (1/256 of 1/SUB per 16 clock ticks), so a step is v * (dt >> 4)
typedef struct {
    int24_t x, y;               // offset from the anchor: right, down (particle.S P_X, P_Y)
    int8_t  vx, vy;             // P_VX, P_VY
    uint8_t face;               // crumbs: the side of the block it shows (P_FACE)
    uint8_t pad[7];             // 16 bytes (P_SIZE): indexing is shifts
} particle_t;
_Static_assert(sizeof(particle_t) == 16, "particle.S P_SIZE");

// particle.S: the rects (particleDraw) and the steps (particleUpdate), from these
uint8_t particleRects(projected_box_t *out, const particle_t *p, uint8_t n);
void particleStep(particle_t *p, uint8_t n);
int24_t pr_sx, pr_sy, pr_w, pr_half, pr_top;
uint8_t pr_s, pr_face, pr_mat, pr_t, pr_fall, pr_kind;

static particle_t part[PART_N];
static uint8_t  part_kind, part_mat, part_n;
static uint24_t part_age;
static int24_t  part_ax, part_ay, part_az, part_top;   // anchor (world 1/SUB units, y down); highest y

__attribute__((noinline)) static int24_t partRand(int24_t lo, int24_t span) {
    return lo + (int24_t)((unsigned)rand() % (unsigned)span);
}

// the particles at random: x in [x0, x0 + xn), y in [y0, y0 + yn) (1/SUB units), speeds (1/SUB
// units per 1/8 s) x >> vs outwards plus [-vj, vj], y in [v0, v0 + vn); crumbs show the 3 sides
__attribute__((noinline)) static void partInit(int24_t x0, int24_t xn, int24_t y0, int24_t yn, uint8_t vs, int8_t vj, int8_t v0, int8_t vn) {
    static const uint8_t faces[3] = {FACE_TOP, FACE_XP, FACE_ZP};
    part_age = 0;
    uint8_t f = 0;
    for (uint8_t i = 0; i < part_n; i++) {
        particle_t *p = &part[i];
        const int24_t x = partRand(x0, xn);
        p->x = x << 8;
        p->y = partRand(y0, yn) << 8;
        p->vx = (int8_t)((x >> vs) + partRand(-vj, 2 * vj + 1));
        p->vy = (int8_t)partRand(v0, vn);
        p->face = faces[f];
        f = f == 2 ? 0 : f + 1;
    }
}

void particleCrumbs(int24_t x, int24_t y, int24_t z, uint8_t mat) {
    part_kind = PART_CRUMBS;
    part_n = 8;
    part_mat = mat;
    part_ax = (x << 7) + SUB / 2;
    part_ay = (y + 1) << 7;     // the cell's bottom (y down)
    part_az = (z << 7) + SUB / 2;
    partInit(-48, 97, -112, 97, 4, 3, -40, 24);     // outwards up to ~1 unit/s, popping up 1-2.5
}

void particleSmoke(const mob_t *m) {
    const int24_t h = m->type == MOB_CHICKEN ? SUB : 2 * SUB;
    part_kind = PART_SMOKE;
    part_n = 8;
    part_ax = m->x >> 1;        // 1/256 -> 1/SUB
    part_ay = m->y >> 1;
    part_az = m->z >> 1;
    part_top = (24 - h) << 8;   // the top of its cells, less a puff
    partInit(-40, 81, 16 - h, h - 32, 5, 2, -14, 9);  // spreading slowly, rising 0.4-0.9 units/s
}

void particleBlast(int24_t x, int24_t y, int24_t z) {
    part_kind = PART_BLAST;
    part_n = PART_N;
    part_ax = (x << 7) + SUB / 2;
    part_ay = (y << 7) + SUB / 2;       // the cell's middle
    part_az = (z << 7) + SUB / 2;
    partInit(-16, 33, -16, 33, 1, 80, -64, 127);    // up to ~5 units/s sideways, ~4 up or down
}

void particleUpdate(uint24_t dt) {
    if (!part_kind) {
        return;
    }
    const uint24_t age = part_age;
    part_age += dt;
    if (part_age >= PART_LIFE) {
        part_kind = 0;
        return;
    }
    // differences of the whole age: no rounding drift at any frame rate
    const uint24_t t = (part_age >> 4) - (age >> 4);           // at most 256 (paceDt)
    pr_t = t > 255 ? 255 : (uint8_t)t;
    pr_fall = (uint8_t)(((part_age * 5) >> 9) - ((age * 5) >> 9));     // crumbs: 20 units/s^2
    pr_kind = part_kind;
    pr_top = part_top;
    particleStep(part, part_n);
}

// the burst into projected[] and filled; nothing without one
static void particleDraw(void) {
    if (!part_kind) {
        return;
    }
    const int24_t dx = part_ax - (*(const int24_t *)((const uint8_t *)&player_x + 1) >> 1);
    const int24_t dz = part_az - (*(const int24_t *)((const uint8_t *)&player_z + 1) >> 1);
    if (dx < -PART_FAR || dx > PART_FAR || dz < -PART_FAR || dz > PART_FAR) {
        return;
    }
    const int24_t s = cam_sin, c = cam_cos;
    const int24_t bx = (dx * c - dz * s) >> 7, bz = (dx * s + dz * c) >> 7;
    if (bz < NEAR_PLANE || bz >= cam_far) {
        return;
    }
    const int24_t by = part_ay - (*(const int24_t *)((const uint8_t *)&player_y + 1) >> 1);
    const int24_t lz = logOf(bz);
    const uint8_t stage = ((const uint8_t *)&part_age)[1] >> 5;     // 0 .. 2
    static const uint8_t smoke_size[3] = {36, 26, 16};
    static const uint8_t blast_size[3] = {56, 40, 24};
    static const uint8_t smoke_mat[3] = {MAT_SNOW, MAT_SNOW, MAT_STONE};
    static const uint8_t smoke_face[3] = {FACE_TOP, FACE_XP, FACE_TOP};
    const int24_t sc = torchProject(256, lz);           // pixels per 2 units at this depth
    pr_s = sc > 255 ? 255 : (uint8_t)sc;                // nearer than ~0.6 units: a little small
    uint8_t size;
    if (part_kind == PART_SMOKE) {
        pr_mat = smoke_mat[stage];
        pr_face = smoke_face[stage];
        size = smoke_size[stage];
    } else if (part_kind == PART_BLAST) {
        pr_mat = MAT_SNOW;                              // top white, sides greys: each its own face
        pr_face = 0;
        size = blast_size[stage];
    } else {
        pr_mat = part_mat;
        pr_face = 0;                                    // each its own (particle_t face)
        size = stage == 2 ? 10 : 16;                    // 1/8 unit, smaller as they go
    }
    const uint24_t ws = (uint24_t)pr_s * size;         // its width: size pr_s / 256, at least 1
    uint8_t w = ((const uint8_t *)&ws)[1];
    if (!w) {
        w = 1;
    }
    pr_w = w;
    pr_half = w >> 1;
    pr_sx = CENTRE_X + torchProject(bx, lz);
    pr_sy = cam_horizon + torchProject(by, lz);
    const uint8_t k = particleRects(projected, part, part_n);
    num_projected += k;
    fillLogged(k);
}

// ---- furnaces (MAT_FURNACE): a box with two squares on its front, from the box's own projected
// corners (no projection of their own): its face's two vertical edges mixed in eighths, in screen
// space. The front is the first exposed side of +x, -x, +z, -z (no bit is free to store one).
// The squares go before the box in projected[], so the box does not cover them.
// shortcut: affine, not perspective; on a face this small it does not show. None on a LOD
// rectangle, nor when a run draws the front (make_world.py leaves furnaces out of runs)

// the vertical edges of corners 0 .. 3 of a BOX_AXIS or BOX_GEN box: {x, top, bottom}
static void boxEdges(const projected_box_t *box, int24_t e[4][3]) {
    for (uint8_t i = 0; i < 4; i++) {
        if (box->kind == BOX_GEN) {
            e[i][0] = box->v[i];
            e[i][1] = box->v[4 + i];
            e[i][2] = box->v[8 + i];
        } else {                    // near left, near right, far left, far right
            const int24_t *a = &box->v[i & 2 ? 4 : 0];
            int24_t *c = e[cam_axis_corner[i]];
            c[0] = a[i & 1];
            c[1] = a[2];
            c[2] = a[3];
        }
    }
}

// a in eighths towards b
__attribute__((noinline)) static int24_t mix8(int24_t a, int24_t b, uint8_t k) {
    return a + (((b - a) * k) >> 3);
}

// the square u [2/8, 6/8], v [v0/8, v1/8] of the face between edges a and b ({x, top, bottom}),
// drawn as face f of a GEN box (FACE_ZN: corners 0 left, 1 right; FACE_XP: 1 left, 3 right)
__attribute__((noinline)) static void furnaceSquare(projected_box_t *p, uint8_t f, uint8_t mat, const int24_t *a,
                                                    const int24_t *b, uint8_t v0, uint8_t v1) {
    p->kind = BOX_GEN;
    p->faces = f;
    p->mat = mat;
    for (uint8_t k = 0; k < 4; k++) {
        const uint8_t u = (f == FACE_ZN ? (k & 1) : (k & 2)) ? 6 : 2;
        const int24_t t = mix8(a[1], b[1], u), d = mix8(a[2], b[2], u);
        p->v[k] = mix8(a[0], b[0], u);
        p->v[4 + k] = mix8(t, d, v0);
        p->v[8 + k] = mix8(t, d, v1);
    }
}

// The furnace record r of chunk ch: into projected[] and filled. 0 when the frame is done
static uint8_t furnaceDraw(const chunk_t *ch, const int8_t (*r)[5], uint8_t runs, uint8_t y_in) {
    if (num_projected >= max_projected) {
        return 0;
    }
    projected_box_t *box = projected;
    if (!projectRecords(r, 1, box, 1, cam_bias_x + ch->ox, cam_bias_z + ch->oz, runs, y_in)) {
        return 1;
    }
    uint8_t f = (uint8_t)r[0][4] & (FACE_XP | FACE_XN | FACE_ZP | FACE_ZN);
    f &= (uint8_t)-f;                   // the lowest: the front
    uint8_t k = 1;
    if ((f & box->faces) && (box->kind == BOX_AXIS || box->kind == BOX_GEN)) {
        int24_t e[4][3];
        boxEdges(box, e);
        // the front's corners (FACE_* corner pairs, engine.h), left one first on screen
        static const uint8_t pair[9] = {0, 0x13, 0x02, 0, 0x23, 0, 0, 0, 0x01};
        const int24_t *a = e[pair[f] >> 4], *b = e[pair[f] & 15];
        if (a[0] > b[0]) {
            const int24_t *t = a;
            a = b;
            b = t;
        }
        projected[2] = *box;
        // obsidian's sides: the vent its z side (black and deep blue), the fire door its x side
        // (black); the furnace cooking (hud.h): the door the lamp's x side (amber, never shaded)
        const uint8_t dark = (uint8_t)((box->mat & ~(MAT_COUNT - 1)) | MAT_OBSIDIAN);
        const uint8_t lit = furnace_cooking && (uint8_t)(ch->ox - 1 + r[0][0]) == inventory.fur_x &&
                            (uint8_t)(ch->oz - 1 + r[0][2]) == inventory.fur_z && r[0][1] - 1 == inventory.fur_y;
        furnaceSquare(&projected[0], FACE_ZN, dark, a, b, 1, 3);
        furnaceSquare(&projected[1], FACE_XP, (uint8_t)(lit ? dark - MAT_OBSIDIAN + MAT_LAMP : dark), a, b, 4, 7);
        k = 3;
    }
    num_projected += k;
    return fillLogged(k);
}

// ---- TNT (MAT_TNT): a white band (3/8 to 5/8 of the height) round every visible side and a dark
// square (3/8 to 5/8 each way) on the top, from the box's own projected corners, as the furnace's
// squares. Each is a quad drawn as the TOP face of a BOX_GEN box (the face table only takes its 4
// vertices, clockwise on screen: slots 2, 3, 1, 0), in the top colour of snow (white) or obsidian
// (dark). Before the box in projected[], so the box does not cover them. No lamp light or shade of
// its own: the material keeps the box's light, fog and highlight bits. A TNT that flashes is a
// snow record then (edit.c tntUpdate), so it is a plain white box for the moment.
// shortcut: affine, not perspective; at most TNT_DETAIL_MAX a frame (the nearest: chunks and records
// go near to far), the rest plain boxes; none on a LOD rectangle, nor where a run draws the sides
#ifndef TNT_DETAIL_MAX
#define TNT_DETAIL_MAX 6
#endif
static uint8_t tnt_left;

// the quad left x a[0], right x b[0], rows mix8 of 3/8 and 5/8 between top and bottom of each edge
__attribute__((noinline)) static void tntBand(projected_box_t *p, uint8_t mat, const int24_t *a, const int24_t *b) {
    p->kind = BOX_GEN;
    p->faces = FACE_TOP;
    p->mat = mat;
    p->v[0] = p->v[2] = a[0];               // slots: 0 bottom left, 1 bottom right, 2 top left, 3 top right
    p->v[1] = p->v[3] = b[0];
    p->v[4] = mix8(a[1], a[2], 5);
    p->v[5] = mix8(b[1], b[2], 5);
    p->v[6] = mix8(a[1], a[2], 3);
    p->v[7] = mix8(b[1], b[2], 3);
}

// the square about the middle of the top face, 1/4 of its width: the centre (mean of the 4 corners)
// plus or minus an eighth of a diagonal. Exact for a parallelogram
__attribute__((noinline)) static void tntFuse(projected_box_t *p, uint8_t mat, int24_t e[4][3]) {
    p->kind = BOX_GEN;
    p->faces = FACE_TOP;
    p->mat = mat;
    for (uint8_t j = 0; j < 2; j++) {       // x, then the top y
        const int24_t c = (e[0][j + 0] + e[1][j + 0] + e[2][j + 0] + e[3][j + 0]) >> 2;
        const int24_t q = (e[3][j] - e[0][j]) >> 3, r = (e[1][j] - e[2][j]) >> 3;
        int24_t *v = &p->v[4 * j];
        v[0] = c - q;
        v[1] = c + r;
        v[2] = c - r;
        v[3] = c + q;
    }
}

// The TNT record r of chunk ch: into projected[] and filled. 0 when the frame is done
static uint8_t tntDraw(const chunk_t *ch, const int8_t (*r)[5], uint8_t runs, uint8_t y_in) {
    if (num_projected >= max_projected) {
        return 0;
    }
    projected_box_t *box = projected;
    if (!projectRecords(r, 1, box, 1, cam_bias_x + ch->ox, cam_bias_z + ch->oz, runs, y_in)) {
        return 1;
    }
    uint8_t k = 1;
    if (box->kind == BOX_AXIS || box->kind == BOX_GEN) {
        uint8_t sides = box->faces & (FACE_XP | FACE_XN | FACE_ZP | FACE_ZN);
        const uint8_t top = box->faces & FACE_TOP;
        k = (uint8_t)(top ? 2 : 1);
        for (uint8_t s = sides; s; s &= (uint8_t)(s - 1)) {
            k++;
        }
        int24_t e[4][3];
        boxEdges(box, e);
        projected[k - 1] = *box;
        const uint8_t base = (uint8_t)(box->mat & ~(MAT_COUNT - 1));
        projected_box_t *p = projected;
        // the corner pairs of the sides (FACE_* corner pairs, engine.h), as furnaceDraw
        static const uint8_t pair[9] = {0, 0x13, 0x02, 0, 0x23, 0, 0, 0, 0x01};
        for (uint8_t f = 1; sides; f <<= 1) {
            if (!(sides & f)) {
                continue;
            }
            sides &= (uint8_t)~f;
            const int24_t *a = e[pair[f] >> 4], *b = e[pair[f] & 15];
            if (a[0] > b[0]) {
                const int24_t *t = a;
                a = b;
                b = t;
            }
            tntBand(p++, (uint8_t)(base | MAT_SNOW), a, b);
        }
        if (top) {
            tntFuse(p, (uint8_t)(base | MAT_OBSIDIAN), e);
        }
        tnt_left--;
    }
    num_projected += k;
    return fillLogged(k);
}

// projectRange over a chunk's records, with its torches, furnaces and TNT drawn where they sort
static uint8_t projectChunk(const chunk_t *ch, const int8_t (*rec)[5], uint8_t n, uint8_t runs, uint8_t y_in) {
    if (!(ch->light & (CHUNK_LAMPS | CHUNK_FURNACE | CHUNK_TNT))) {
        return projectRange(ch->ox, ch->oz, rec, n, runs, y_in);
    }
    uint8_t start = 0;
    for (uint8_t i = 0; i < n; i++) {
        const int8_t *r = rec[i];
        const uint8_t m = (uint8_t)r[3] & (MAT_COUNT - 1);
        // y cell 0 (Y 1): a lamp in the ground's surface stays a block
        if ((m != MAT_LAMP && m != MAT_FURNACE && (m != MAT_TNT || !tnt_left)) || ((uint8_t)r[4] & FACE_RUN_REC) || r[1] == 1) {
            continue;
        }
        if (i > start && !projectRange(ch->ox, ch->oz, rec + start, (uint8_t)(i - start), runs, y_in)) {
            return 0;
        }
        start = (uint8_t)(i + 1);
        if (!(m == MAT_LAMP ? torchDraw(ch, r) : m == MAT_TNT ? tntDraw(ch, &rec[i], runs, y_in) : furnaceDraw(ch, &rec[i], runs, y_in))) {
            return 0;
        }
    }
    return start < n ? projectRange(ch->ox, ch->oz, rec + start, (uint8_t)(n - start), runs, y_in) : 1;
}

// ---- mobs (a zombie as BOX_RECT billboards; CLAUDE.md, Mobs) ----
// Two halves, each inside one cell (feet cell and the one above), each drawn where that cell
// sorts among the chunk's records, so the painter's order stays exact while the mob is in one
// column of cells. Rects, nearest first within a half: upper = arms, head, torso top; lower =
// torso bottom, legs. One depth (its centre): the heights are multiples of the projected 1/4
// unit u, so only 3 projections. The per-mob work is mob.S: mobProject (setup), mobRects (the
// rectangles), mobEvents (where each half goes among the records); C keeps the bookkeeping.
// MOB_CHECK compares each with the C it replaced (the *Ref functions)
mob_t mobs[MOB_MAX];
uint8_t mob_count;
uint8_t mob_hurt[MOB_MAX];
mob_walk_t mob_walk[MOB_MAX];
uint8_t mob_flash;
uint24_t mob_flash_time;
uint24_t prof_mob_drawn, prof_mob_vis, prof_mob_bad, prof_mob_checked;
uint32_t prof_mob_cycles, prof_mob_setup, prof_mob_key, prof_mob_fill;

extern uint8_t gridDist[256];

#define Z_SKIN   11     // leaves: green (mob.S has the same)
#define Z_SHIRT  12     // water: blue
#define Z_PANTS  1      // obsidian: dark blue (also the zombie's eyes)
#define MAT_COAL    0   // creeper face: drawn with its x side, solid black
#define MAT_SNOW    7   // chicken
#define MAT_BRICKS  8   // chicken wattle
#define MAT_PLANKS  9   // chicken legs
#define MAT_SAND    15  // creeper

// per mob per frame, written by mobProject (mob.S: F_* offsets). 16 bytes, so indexing is shifts
typedef struct {
    int24_t sx, u, sy;      // centre column, the projected 1/4 unit, the feet row
    uint8_t mat;            // fog addend
    uint8_t w;              // window position
    uint8_t rx, rz;         // chunk-local x, z as a record holds them
    int8_t  ry;             // the feet cell's record Y (cell + 1)
    uint8_t type;           // MOB_*
    uint8_t body;           // a creeper's material: white while its fuse flashes
} mob_frame_t;
_Static_assert(sizeof(mob_frame_t) == 16, "mob.S F_* offsets, shifts for indexing");
mob_frame_t mob_f[MOB_MAX];        // mob.S reads these
uint8_t mob_vis[MOB_MAX];
static uint8_t mob_in[WINDOW_N];
static int8_t  mob_ylo[WINDOW_N], mob_yhi[WINDOW_N];  // record Y range of the mobs in it

extern int24_t mc_ex, mc_ey, mc_ez, mc_lu;
extern uint8_t mc_wx0, mc_wz0, mc_ccx, mc_ccz;
uint8_t mobProject(const mob_t *m, mob_frame_t *f);
uint8_t mobRects(const mob_frame_t *f, uint8_t upper, projected_box_t *out);

#ifdef MOB_CHECK
uint24_t prof_mob_pbad, prof_mob_rbad;
static int24_t hi16c(int24_t v) { return *(const int16_t *)((const uint8_t *)&v + 1); }
// the C version mobProject replaced: 1 when visible, *f filled
static uint8_t mobProjectRef(const mob_t *m, mob_frame_t *f) {
    const uint8_t cx = ((const uint8_t *)&m->x)[1], cz = ((const uint8_t *)&m->z)[1];
    const uint8_t lx = (uint8_t)(cx - mc_wx0), lz = (uint8_t)(cz - mc_wz0);
    if (lx >= WINDOW * CHUNK_SIZE || lz >= WINDOW * CHUNK_SIZE) return 0;
    const int8_t dcx = (int8_t)(cx - mc_ccx), dcz = (int8_t)(cz - mc_ccz);
    if (dcx < -GRID_RANGE || dcx > GRID_RANGE || dcz < -GRID_RANGE || dcz > GRID_RANGE) return 0;
    const uint8_t gi = (uint8_t)(GRID_RANGE + dcx);
    const uint8_t adz = (uint8_t)(dcz < 0 ? -dcz : dcz);
    if (adz >= radTab[RAD_CULL + gi]) return 0;
    const int24_t s = cam_sin, c = cam_cos;
    const int24_t dx = m->x - mc_ex, dz = m->z - mc_ez;
    const int24_t bx = hi16c(dx * c - dz * s), bz = hi16c(dx * s + dz * c);
    if (bz < NEAR_PLANE || bz >= cam_far) return 0;
    const int24_t lzv = logOf(bz);
    const int24_t u16 = torchProject(512, lzv), u = (u16 + 8) >> 4;
    const int24_t sx = CENTRE_X + torchProject(bx, lzv);
    if (sx + u + u < VIEW_X0 || sx - u - u >= VIEW_X1) return 0;
    f->sy = cam_horizon + torchProject(m->y - mc_ey, lzv + 3 * TABLE_LOG_STEPS);
    f->sx = sx;
    f->u = u16;
    f->mat = adz >= radTab[RAD_FOG + gi] ? MAT_FOGGED : 0;
    f->w = (uint8_t)((lz >> 3) * WINDOW + (lx >> 3));
    f->rx = cx & 7;
    f->rz = cz & 7;
    f->ry = (int8_t)(hi16c(m->y - 1) + 1);
    f->type = m->type;
    return 1;
}
static uint8_t mobRectRef(projected_box_t *p, uint8_t mat, int24_t sx, int24_t hw, int24_t t, int24_t b) {
    const uint8_t k = torchRect(p, mat, sx - hw, hw ? sx + hw : sx + 1, t, b > t ? b : t + 1);
    if (k && !(mat & (MAT_COUNT - 1))) {
        p->faces = FACE_XP;
    }
    return k;
}
// the same geometry as mobRects: Y(k) is k u above the feet, a band is uh = u / 2 tall; f->u is 16 u,
// and every size is rounded from it (so a mob grows a pixel at a time, not 8 rows at once)
static uint8_t mobRectsRef(const mob_frame_t *f, uint8_t upper, projected_box_t *p) {
    const int24_t sx = f->sx, u16 = f->u, u = (u16 + 8) >> 4, u2 = (u16 + 4) >> 3, uh = (u16 + 16) >> 5, y0 = f->sy;
    const uint8_t m = f->mat;
    uint8_t k = 0;
#define Y(n) (y0 - (((n) * u16 + 8) >> 4))
#define R(mat, w, t, b) if (mobRectRef(p, (mat) + m, sx, (w), (t), (b))) { p++; k++; }
#define BAND(mat, w, top, off) R(mat, w, (top) + (off), (top) + (off) + uh)
    if (f->type == MOB_ZOMBIE) {
        if (upper) {
            BAND(Z_PANTS, u, Y(8), u)                  // eyes
            R(Z_SKIN, u2, Y(6), Y(5))               // arms
            R(Z_SKIN, u, Y(8), Y(6))                   // head
            R(Z_SHIRT, u, Y(6), Y(4))                  // torso, upper part
        } else {
            R(Z_SHIRT, u, Y(4), Y(3))
            R(Z_PANTS, u, Y(3), Y(0))
        }
    } else if (f->type == MOB_CREEPER) {
        if (upper) {
            BAND(MAT_COAL, u, Y(6), uh)                // eyes
            BAND(MAT_COAL, uh, Y(6), u)                // mouth
            R(f->body, u, Y(6), Y(4))                // head
        } else {
            R(f->body, u, Y(4), Y(0))                // body and legs
        }
    } else if (!upper) {
        BAND(MAT_BRICKS, uh, Y(3), uh)                 // wattle
        R(MAT_SNOW, uh, Y(3), Y(2))                    // head
        R(MAT_SNOW, u, Y(2), Y(1))                     // body
        R(MAT_PLANKS, uh, Y(1), Y(0))                  // legs
    }
#undef BAND
#undef R
#undef Y
    return k;
}
#endif

// a fuse's flashes, in 1/32 s since it lit: white up to the first, then on and off, ever shorter
static const uint8_t fuse_flip[] = {12, 22, 31, 39, 46, 52, 57, 62, 66, 70, 73, 76};

static uint8_t fuseWhite(uint24_t fuse) {
    const uint8_t t = (uint8_t)(fuse >> 10);
    uint8_t white = 1;
    for (uint8_t k = 0; k < sizeof fuse_flip && t >= fuse_flip[k]; k++) {
        white ^= 1;
    }
    return white;
}

// per frame: each mob's chunk, culling, fog and its projection (mobProject)
static uint8_t mob_any;          // some mob_in[] set: cleared next frame
static void mobSetup(void) {
    if (mob_any) {
        memset(mob_in, 0, sizeof(mob_in));
        mob_any = 0;
    }
    if (!mob_count) {
        return;
    }
    // the eye in 1/256 units: bytes 1 .. 3 of the 16.16 values
    mc_ex = *(const int24_t *)((const uint8_t *)&player_x + 1);
    mc_ey = *(const int24_t *)((const uint8_t *)&player_y + 1);
    mc_ez = *(const int24_t *)((const uint8_t *)&player_z + 1);
    mc_wx0 = (uint8_t)((win_cx - WINDOW_HALF) * CHUNK_SIZE);
    mc_wz0 = (uint8_t)((win_cz - WINDOW_HALF) * CHUNK_SIZE);
    mc_ccx = (uint8_t)cam_cell_x;
    mc_ccz = (uint8_t)cam_cell_z;
    mc_lu = logTable[512];      // 16 u: the mob's size keeps 4 fractional bits
    const mob_t *m = mobs;
    mob_frame_t *f = mob_f;
    for (uint8_t i = 0; i < mob_count; i++, m++, f++) {
        const uint8_t v = mobProject(m, f);
        mob_vis[i] = v;
#ifdef MOB_CHECK
        {
            mob_frame_t r;
            const uint8_t rv = mobProjectRef(m, &r);
            if (rv != v || (v && (r.sx != f->sx || r.u != f->u || r.sy != f->sy || r.mat != f->mat || r.w != f->w ||
                                   r.rx != f->rx || r.rz != f->rz || r.ry != f->ry || r.type != f->type))) {
                prof_mob_pbad++;
            }
        }
#endif
        f->body = MAT_SAND;
        if (mob_walk[i].fuse) {
            if (fuseWhite(mob_walk[i].fuse)) {
                f->body = MAT_SNOW;
                f->mat |= LIGHT_MAX * MAT_LIGHT;    // lit up at night too
            }
        }
        if (!v) {
            continue;
        }
        const uint8_t w = f->w;
        const int8_t ry = f->ry;
        if (!mob_in[w]) {
            mob_ylo[w] = (int8_t)(ry - 1);
            mob_yhi[w] = ry;
        } else {
            if (ry - 1 < mob_ylo[w]) mob_ylo[w] = (int8_t)(ry - 1);
            if (ry > mob_yhi[w]) mob_yhi[w] = ry;
        }
        mob_in[w] = 1;
        mob_any = 1;
        PROF(prof_mob_vis++;)
    }
    // after mobProject, which writes mat (a culled mob's is not read)
    if (mob_flash_time) {
        mob_f[mob_flash].mat |= MAT_HI;
    }
}

#pragma clang attribute push (__attribute__((minsize)), apply_to = function)   // on key presses only

// a mob takes up its feet cell and, unless a chicken, the one above
uint8_t mobAt(int24_t x, int24_t y, int24_t z) {
    const mob_t *m = mobs;
    const int24_t y8 = y * 256 + 1;
    for (uint8_t i = 0; i < mob_count; i++, m++) {
        if (MOB_CELL(m->x) == x && MOB_CELL(m->z) == z) {
            const uint24_t d = (uint24_t)(m->y - y8);     // under 256: y is the feet cell
            if (d < 256 || (d < 512 && m->type != MOB_CHICKEN)) {
                return i;
            }
        }
    }
    return MOB_MAX;
}

uint8_t mobHit(uint8_t i) {
    if (++mob_hurt[i] < (mobs[i].type == MOB_CHICKEN ? 2 : 3)) {
        mob_flash = i;
        mob_flash_time = CLOCKS_PER_SEC / 4;
        return 0;
    }
    mobRemove(i);
    return 1;
}

void mobRemove(uint8_t i) {
    mob_count--;
    mobs[i] = mobs[mob_count];
    mob_hurt[i] = mob_hurt[mob_count];
    mob_walk[i] = mob_walk[mob_count];
    mob_flash_time = 0;     // the flashing one may have moved
}

#pragma clang attribute pop

static uint8_t mobDraw(uint8_t i, uint8_t upper) {
    PROF(const uint24_t t0 = CYCLES();)
    projected_box_t *out = projected;
    const uint8_t k = mobRects(&mob_f[i], upper, out);
#ifdef MOB_CHECK
    {
        static projected_box_t ref[4];
        const uint8_t rk = mobRectsRef(&mob_f[i], upper, ref);
        if (rk != k) {
            prof_mob_rbad++;
        } else {
            for (uint8_t j = 0; j < k; j++) {
                if (memcmp(&ref[j], &out[j], PB_V + 12)) {     // what a BOX_RECT writes
                    prof_mob_rbad++;
                }
            }
        }
    }
#endif
    num_projected += k;
    PROF(const uint24_t tf = CYCLES();)
    const uint8_t open = fillLogged(k);
    PROF(prof_mob_fill += CYCLES() - tf;)
    PROF(prof_mob_cycles += CYCLES() - t0; prof_mob_drawn += k;)
    return open;
}

// The sort keys (chunks.h) of the chunk as sortChunk ordered it: gridDist and the grid biases
// (plain), or the same key tables sortChunk builds (with runs; sortTab is shared, so a copy).
// mobEvents (mob.S) reads these
uint8_t sortAxisKeys(uint8_t *t, int8_t d, uint8_t len);
void sortScaleKeys(uint8_t *t, uint8_t s);
static uint8_t mob_tab[256] __attribute__((aligned(256)));
const uint8_t *key_tab;
uint8_t key_bx, key_by, key_bz, key_run, key_ly;
int8_t key_ymin, key_ymax;
uint8_t mobEvents(const int8_t (*rec)[5], uint8_t n, uint8_t w);
extern uint8_t mob_ev_pos[2 * MOB_MAX], mob_ev_id[2 * MOB_MAX];
extern int24_t mob_ev_key[2 * MOB_MAX];

static uint8_t gdY(int8_t y) { return gridDist[(uint8_t)(y + cam_bias_y)]; }

static void keyInit(const chunk_t *ch) {
    if (ch->mode == WORLD_RUNS_NONE) {
        key_tab = gridDist;
        key_bx = (uint8_t)(cam_bias_x + ch->ox);
        key_by = (uint8_t)cam_bias_y;
        key_bz = (uint8_t)(cam_bias_z + ch->oz);
        key_run = 3;
        return;
    }
    const uint8_t sx = sortAxisKeys(mob_tab, (int8_t)(ch->ox - 1 - cam_cell_x), CHUNK_SIZE);
    const uint8_t sz = sortAxisKeys(mob_tab + CHUNK_SIZE, (int8_t)(ch->oz - 1 - cam_cell_z), CHUNK_SIZE);
    const uint8_t sy = sortAxisKeys(mob_tab + 2 * CHUNK_SIZE, (int8_t)(ch->ymin - 1 - cam_cell_y),
                                    (uint8_t)(ch->ymax - ch->ymin + 1));
    if (ch->mode == WORLD_RUNS_X) {
        sortScaleKeys(mob_tab, (uint8_t)(sy + sz + 1));
    } else {
        sortScaleKeys(mob_tab + CHUNK_SIZE, (uint8_t)(sy + sx + 1));
    }
    key_tab = mob_tab;
    key_bx = 0;
    key_by = (uint8_t)(2 * CHUNK_SIZE - ch->ymin);
    key_bz = CHUNK_SIZE;
    key_run = ch->mode;
    key_ymin = ch->ymin;
    key_ymax = ch->ymax;
    key_ly = 0;
    if (cam_cell_y < ch->ymin - 1 || cam_cell_y > ch->ymax - 1) {
        const uint8_t a = gdY(ch->ymin), b = gdY(ch->ymax);
        key_ly = a < b ? a : b;
    }
}

#ifdef MOB_CHECK
// the C mobEvents replaced, and a linear scan for the position: every event must match, in order
static int24_t keyRef(uint8_t x, int8_t y, uint8_t z) {
    if (key_run == 3) {
        return (uint8_t)(key_tab[(uint8_t)(x + key_bx)] + key_tab[(uint8_t)(y + key_by)] + key_tab[(uint8_t)(z + key_bz)]);
    }
    const int24_t ky = y >= key_ymin && y <= key_ymax ? key_tab[(uint8_t)(y + key_by)] : (int24_t)gdY(y) - key_ly;
    return (int24_t)key_tab[x] + ky + key_tab[(uint8_t)(z + CHUNK_SIZE)];
}
static uint8_t posRef(const int8_t (*rec)[5], uint8_t n, int24_t k) {
    if (k < 0) return 0;
    if (k >= 255) return n;
    uint8_t pos = 0;
    for (uint8_t i = 0; i < n; i++) {
        const int8_t *r = rec[i];
        uint8_t ki;
        if (((uint8_t)r[4] & FACE_RUN_REC) && key_run != 3) {
            ki = key_run == 1 ? key_tab[(uint8_t)(r[0] + key_bx)] : key_tab[(uint8_t)(r[2] + key_bz)];
        } else {
            ki = (uint8_t)(key_tab[(uint8_t)(r[0] + key_bx)] + key_tab[(uint8_t)(r[1] + key_by)] + key_tab[(uint8_t)(r[2] + key_bz)]);
        }
        if (ki <= k) pos = (uint8_t)(i + 1);     // sorted: the last one keyed at most k
    }
    return pos;
}
static void eventsCheck(const int8_t (*rec)[5], uint8_t n, uint8_t ne) {
    for (uint8_t e = 0; e < ne; e++) {
        const mob_frame_t *f = &mob_f[mob_ev_id[e] >> 1];
        const int24_t k = n ? keyRef(f->rx, (int8_t)(f->ry - (mob_ev_id[e] & 1)), f->rz) : 0;
        const uint8_t pos = n ? posRef(rec, n, k) : 0;
        if (k != mob_ev_key[e] || pos != mob_ev_pos[e]) {
            prof_mob_bad++;
        }
        if (e && (mob_ev_pos[e - 1] > mob_ev_pos[e] ||
                  (mob_ev_pos[e - 1] == mob_ev_pos[e] && mob_ev_key[e - 1] > mob_ev_key[e]))) {
            prof_mob_bad++;
        }
        prof_mob_checked++;
    }
}
#endif

// projectChunk with the chunk's mobs drawn where their cells sort (mobEvents). Only for a chunk
// with a visible mob (mob_in[w])
__attribute__((noinline)) static uint8_t projectChunkMobs(const chunk_t *ch, const int8_t (*rec)[5], uint8_t n,
                                                          uint8_t runs, uint8_t y_in, uint8_t w) {
    PROF(const uint24_t tk = CYCLES();)
#ifdef MOB_KEY_TWICE
    if (n) {
        keyInit(ch);
    }
    mobEvents(rec, n, w);
#endif
    if (n) {
        keyInit(ch);
    }
    const uint8_t ne = mobEvents(rec, n, w);
#ifdef MOB_CHECK
    eventsCheck(rec, n, ne);
#endif
    PROF(prof_mob_key += CYCLES() - tk;)
    uint8_t start = 0;
    for (uint8_t e = 0; e < ne; e++) {
        const uint8_t pos = mob_ev_pos[e];
        if (pos > start) {
            if (!projectChunk(ch, rec + start, (uint8_t)(pos - start), runs, y_in)) {
                return 0;
            }
            start = pos;
        }
        if (!mobDraw((uint8_t)(mob_ev_id[e] >> 1), mob_ev_id[e] & 1)) {
            return 0;
        }
    }
    return start < n ? projectChunk(ch, rec + start, (uint8_t)(n - start), runs, y_in) : 1;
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
    tnt_left = TNT_DETAIL_MAX;
    PROF(const uint24_t tm = CYCLES();)
    mobSetup();
    PROF(prof_mob_setup += CYCLES() - tm;)
    particleDraw();             // first: as if nearest (particles)
    // the eye height in 1/SUB units, rounded down (the 16.16 value >> 9 from its bytes)
    const int24_t eye = (int24_t)(*(const int24_t *)((const uint8_t *)&player_y + 1) >> 1);
#ifdef FILL_REFERENCE
    num_logged = 0;
#endif
    uint8_t k = 0;
    while (k < WINDOW_N) {
        const uint8_t w = visit_order[k++];
        chunk_t *ch = win[w];
        if (ch->n == 0 && !mob_in[w]) {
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
            // widened by the rounding of eye; and by its mobs' cells
            int8_t y0 = ch->ymin, y1 = ch->ymax;
            if (mob_in[w]) {
                if (!ch->n || mob_ylo[w] < y0) y0 = mob_ylo[w];
                if (!ch->n || mob_yhi[w] > y1) y1 = mob_yhi[w];
            }
            const int24_t yt = ((int24_t)(y0 - 2) << 7) - eye - 1;
            const int24_t yb = ((int24_t)(y1 - 1) << 7) - eye + 1;
            PROF(const uint24_t to = CYCLES();)
            const uint8_t seen = chunkSeen(w, yt, yb);
            PROF(prof_occ_cycles += CYCLES() - to;)
            if (!seen) {
                PROF(prof_occluded++;)
                chunk_visible[w] = 0;
                continue;               // hidden behind what is filled so far
            }
        }
        if (ch->n) {
            sortChunk(ch);
        }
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
            // the test here, not in projectChunkMobs: without mobs no extra call per chunk
            if (!(mob_in[w] ? projectChunkMobs(ch, rec, n, runs, y_in, w) : projectChunk(ch, rec, n, runs, y_in))) {
                goto done;
            }
        } else {
            int8_t *r = ch->rec[t];
            const uint8_t hide = runs && ((uint8_t)r[4] & FACE_RUN);
            if (hide) {
                hideRuns(ch, 1);
            }
            r[3] += MAT_HI;
            const uint8_t more = mob_in[w] ? projectChunkMobs(ch, rec, n, hide ? 0 : runs, y_in, w)
                                           : projectChunk(ch, rec, n, hide ? 0 : runs, y_in);
            r[3] -= MAT_HI;
            hideRuns(ch, 0);            // no-op unless hidden (see hideRuns: not under an if)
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
