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
__attribute__((noinline)) static uint8_t projectRange(int24_t ox, int24_t oz, const int8_t (*rec)[5], uint8_t n, uint8_t runs) {
    for (;;) {
        PROF(const uint24_t tp = CYCLES();)
        uint8_t room = PROJECT_BATCH;
        if (MAX_PROJECTED - num_projected < PROJECT_BATCH) {
            room = (uint8_t)(MAX_PROJECTED - num_projected);
        }
        project_full = 0;
        const uint8_t kept = projectRecords(rec, n, projected, room,
                                            cam_bias_x + ox, cam_bias_z + oz, runs);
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

// projectRecords with no runs takes every record for a voxel (runs are normally left out by n:
// they come last in a plain sort). For the highlighted block's chunk, sorted with its runs among the
// voxels, they are hidden for the moment instead: exposed byte 0, "no face can show"
static uint8_t run_exposed[CHUNK_MAX];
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
    const int24_t *cell = editTargetGround();
    if (cell != NULL) {
        static int8_t rec[1][5] = {{0, 0, 0, 0, FACE_TOP}};
        const uint8_t g = world->ground != WORLD_NO_GROUND ? world->ground : GROUND_COLOUR & 0x0f;
        rec[0][1] = (int8_t)(cell[1] + 1);
        // lit by a lamp: highlight its lit colour
        const int8_t x = (int8_t)(cell[0] - (win_cx - WINDOW_HALF) * CHUNK_SIZE);
        const int8_t z = (int8_t)(cell[2] - (win_cz - WINDOW_HALF) * CHUNK_SIZE);
        rec[0][3] = (int8_t)(g + MAT_HI + groundLevel(x, z) * MAT_LIGHT);
        fillBoxes(projected, projectRecords((const int8_t (*)[5])rec, 1, projected, 1,
                                            cam_bias_x + cell[0] + 1, cam_bias_z + cell[2] + 1, 0));
    }
}

// ---- the ground lit by lamps (light.h) ----
// Each lamp lights a diamond of the ground per level L: the cells with |dx| + |dz| <= R, drawn as
// the square with corners R + 1/2 from the cell centre along x and z (its straight edges pass
// through the middle of the cells' steps). After every box, so only in pixels nothing covers, and
// brightest first, so where lamps overlap the brightest shows; levels no brighter than the sky
// would look like the background. In camera space (1/SUB units, not x3) a diamond is clipped to
// z >= half the eye height (the ground there is below the screen), z before the far plane and
// |x| <= 16 z, which keeps every projection inside expTable, then projected through the log tables
// and filled as quads (the top faces of GEN boxes): 1 to 3 per diamond instead of a face per cell.
#define POLY_MAX  8                     // a quad clipped by 4 planes
static int24_t clip_zn, clip_zf;

// how far (x, z) is inside clip plane k: >= 0 inside
static int24_t planeIn(uint8_t k, int24_t x, int24_t z) {
    if (k == 0) {
        return z - clip_zn;
    }
    if (k == 1) {
        return clip_zf - z;
    }
    z <<= 4;
    return k == 2 ? z + x : z - x;
}

// the clip planes (x, z) is outside of, as bits 1 << k
static uint8_t outside(int24_t x, int24_t z) {
    uint8_t o = 0;
    if (z < clip_zn) {
        o |= 1;
    }
    if (z > clip_zf) {
        o |= 2;
    }
    z <<= 4;
    if (z + x < 0) {
        o |= 4;
    }
    if (z - x < 0) {
        o |= 8;
    }
    return o;
}

// Sutherland-Hodgman: the n points (x, z) clipped by plane k into (ox, oz), their number returned,
// or CLIP_KEEP if all are inside (nothing copied). A crossing point is within its edge's x and z
// range, rounded towards its inside end (1/128 out of the plane at most: the planes have slack).
// The points all lie in the diamond, so an edge is at most 15 units (1920) and |fa - fb| at most
// 17 times that: no product overflows 24 bits
#define CLIP_KEEP  0xff
__attribute__((noinline)) static uint8_t clipPlane(uint8_t k, const int24_t *x, const int24_t *z, uint8_t n,
                                                   int24_t *ox, int24_t *oz) {
    if (n < 3) {
        return 0;
    }
    int24_t f[POLY_MAX];
    uint8_t out = 0;
    for (uint8_t i = 0; i < n; i++) {
        f[i] = planeIn(k, x[i], z[i]);
        if (f[i] < 0) {
            out = 1;
        }
    }
    if (!out) {
        return CLIP_KEEP;
    }
    uint8_t m = 0, p = n - 1;
    int24_t fp = f[p];
    for (uint8_t i = 0; i < n; i++) {
        const int24_t fi = f[i];
        uint8_t a = 0xff, b = 0;                // a crossing: a inside, b outside
        int24_t fa = 0, fb = 0;
        if (fi < 0) {
            if (fp >= 0) {
                a = p, b = i, fa = fp, fb = fi;
            }
        } else if (fp < 0) {
            a = i, b = p, fa = fi, fb = fp;
        }
        // m < POLY_MAX: rounding may leave the polygon a hair from convex, and more crossings
        if (a != 0xff && m < POLY_MAX) {
            // t = 128 fa / (fa - fb), 0 .. 127 (fa < fa - fb): 7 steps, not a library division
            const uint24_t den = (uint24_t)(fa - fb);
            uint24_t num = (uint24_t)fa;
            int24_t t = 0;
            for (uint8_t s = 0; s < 7; s++) {
                num += num;
                t += t;
                if (num >= den) {
                    num -= den;
                    t++;
                }
            }
            ox[m] = x[a] + (((x[b] - x[a]) * t) >> 7);
            oz[m] = z[a] + (((z[b] - z[a]) * t) >> 7);
            m++;
        }
        if (fi >= 0 && m < POLY_MAX) {
            ox[m] = x[i];
            oz[m] = z[i];
            m++;
        }
        p = i;
        fp = fi;
    }
    return m;
}

// logTable of a >= 0 (x3), past its end by halving (an octave is 3 TABLE_LOG_STEPS)
static int24_t logOf(int24_t a) {
    int24_t e = 0;
    while (a >= LOG_TABLE_LEN) {
        a >>= 1;
        e += 3 * TABLE_LOG_STEPS;
    }
    return *(const int24_t *)((const uint8_t *)logTable + a + a + a) + e;
}
// FOCAL_LENGTH a / z from d = logOf(a) - logOf(z)
#define EXP_OF(d)  (*(const int24_t *)((const uint8_t *)expTable - 3 * EXP_TABLE_MIN + (d)))

// per frame: (R + 1/2) cos and sin by R; per lamp its centre in camera space, fog, and clipping
static int24_t half_c[LAMP_REACH + 1], half_s[LAMP_REACH + 1];
static int24_t lamp_x[GROUND_LAMPS_MAX], lamp_z[GROUND_LAMPS_MAX];
static uint8_t lamp_fog[GROUND_LAMPS_MAX], lamp_clip[GROUND_LAMPS_MAX];
#define CLIP_NONE  0                    // its diamonds are inside every clip plane
#define CLIP_SOME  1                    // ... cross one
#define CLIP_OFF   2                    // ... are wholly outside one: not drawn

// The corners of lamp i's diamond of R = r into (x, z): +z, +x, -z, -x, the clockwise order of a
// top face (fill.S). With any: the planes some corner is outside of into *any, and the planes all
// are outside of returned (otherwise 0)
static uint8_t diamond(uint8_t i, uint8_t r, int24_t *x, int24_t *z, uint8_t *any) {
    const int24_t hc = half_c[r], hs = half_s[r], cx = lamp_x[i], cz = lamp_z[i];
    x[0] = cx - hs;
    z[0] = cz + hc;
    x[1] = cx + hc;
    z[1] = cz + hs;
    x[2] = cx + hs;
    z[2] = cz - hc;
    x[3] = cx - hc;
    z[3] = cz - hs;
    if (any == NULL) {
        return 0;
    }
    uint8_t all = 0x0f, some = 0;
    for (uint8_t j = 0; j < 4; j++) {
        const uint8_t o = outside(x[j], z[j]);
        all &= o;
        some |= o;
    }
    *any = some;
    return all;
}

static void groundLight(void) {
    if (!ground_lamp_count || sky_light >= LIGHT_MAX) {
        return;
    }
    // the eye height over the ground (y 0) and the window's first cell from the player, 1/SUB
    // units from bytes 1 .. 3 of the 16.16 values (as cullChunks)
    const int24_t h = -(*(const int24_t *)((const uint8_t *)&player_y + 1) >> 1);
    if (h <= 0) {
        return;
    }
    clip_zn = h >> 1;
    if (clip_zn < NEAR_PLANE) {
        clip_zn = NEAR_PLANE;
    }
    clip_zf = cam_far - 2;
    const int24_t lh = logOf(h);
    const int24_t ox = ((int24_t)((win_cx - WINDOW_HALF) * CHUNK_SIZE) << 7)
                       - (*(const int24_t *)((const uint8_t *)&player_x + 1) >> 1) + SUB / 2;
    const int24_t oz = ((int24_t)((win_cz - WINDOW_HALF) * CHUNK_SIZE) << 7)
                       - (*(const int24_t *)((const uint8_t *)&player_z + 1) >> 1) + SUB / 2;
    const int24_t s = cam_sin, c = cam_cos;
    // (R + 1/2) cos and sin for R = 0 .. LAMP_REACH, rounded down: by addition
    half_c[0] = c >> 1;
    half_s[0] = s >> 1;
    for (uint8_t r = 1; r <= LAMP_REACH; r++) {
        half_c[r] = half_c[r - 1] + c;
        half_s[r] = half_s[r - 1] + s;
    }
    // per lamp: its cell centre in camera space, whether it is in the fog (as a box would be), and
    // how its largest diamond is clipped: its smaller ones lie inside it, so they are clipped no more
    int24_t xa[POLY_MAX], za[POLY_MAX], xb[POLY_MAX], zb[POLY_MAX];
    for (uint8_t i = 0; i < ground_lamp_count; i++) {
        const int8_t *l = ground_lamps[i];
        const int24_t dx = ox + ((int24_t)l[0] << 7), dz = oz + ((int24_t)l[1] << 7);
        lamp_x[i] = (dx * c - dz * s) >> 7;
        lamp_z[i] = (dx * s + dz * c) >> 7;
        const int24_t fx = (win_cx - WINDOW_HALF) * CHUNK_SIZE + l[0] - cam_cell_x;
        const int24_t fz = (win_cz - WINDOW_HALF) * CHUNK_SIZE + l[1] - cam_cell_z;
        lamp_fog[i] = fog_dist < render_dist && fx * fx + fz * fz >= (int24_t)fog_dist * fog_dist
                      ? MAT_FOGGED : 0;
        lamp_clip[i] = CLIP_NONE;
        const int8_t r = (int8_t)(LAMP_REACH + 2 - 2 * (sky_light + 1) + l[2]);
        uint8_t any;
        if (r < 0 || diamond(i, (uint8_t)r, xa, za, &any)) {
            lamp_clip[i] = CLIP_OFF;
        } else if (any) {
            lamp_clip[i] = CLIP_SOME;
        }
    }
    uint8_t n = 0;                      // projected[] used
    for (uint8_t level = LIGHT_MAX; level > sky_light; level--) {
        for (uint8_t i = 0; i < ground_lamp_count; i++) {
            const int8_t r = (int8_t)(LAMP_REACH + 2 - 2 * level + ground_lamps[i][2]);
            if (r < 0 || lamp_clip[i] == CLIP_OFF) {
                continue;
            }
            uint8_t any = 0;
            if (diamond(i, (uint8_t)r, xa, za, lamp_clip[i] == CLIP_SOME ? &any : NULL)) {
                continue;
            }
            int24_t *px = xa, *pz = za, *qx = xb, *qz = zb;
            uint8_t m = 4;
            for (uint8_t p = 0; p < 4; p++, any >>= 1) {
                if (any & 1) {
                    const uint8_t k = clipPlane(p, px, pz, m, qx, qz);
                    if (k == CLIP_KEEP) {
                        continue;
                    }
                    m = k;
                    int24_t *t = px;
                    px = qx;
                    qx = t;
                    t = pz;
                    pz = qz;
                    qz = t;
                }
            }
            if (m < 3) {
                continue;
            }
            // the screen points: x into qx, y into qy. y only grows as z falls, and z rises and
            // falls once around the polygon (clipping keeps that: a crossing point is within its
            // edge's z range), so each side runs down from the top vertex as fill.S needs
            int24_t *const qy = qz;
            for (uint8_t j = 0; j < m; j++) {
                const int24_t lz = logOf(pz[j]);
                qx[j] = px[j] < 0 ? CENTRE_X - EXP_OF(logOf(-px[j]) - lz)
                                  : CENTRE_X + EXP_OF(logOf(px[j]) - lz);
                qy[j] = CENTRE_Y + EXP_OF(lh - lz);
            }
            const uint8_t mat = (uint8_t)(world->ground + level * MAT_LIGHT + lamp_fog[i]);
            // a fan of quads 0, j, j + 1, j + 2 (the last repeated for a triangle), as the top
            // face of a GEN box: corners 2, 3, 1, 0 in that order (only its top y is read)
            for (uint8_t j = 1; j + 1 < m; j += 2) {
                if (num_projected + n >= MAX_PROJECTED) {
                    goto done;              // the most boxes per frame, as projectRange
                }
                const uint8_t e = j + 2 < m ? j + 2 : j + 1;
                projected_box_t *b = &projected[n++];
                b->kind = BOX_GEN;
                b->faces = FACE_TOP;
                b->mat = mat;
                b->v[2] = qx[0];
                b->v[6] = qy[0];
                b->v[3] = qx[j];
                b->v[7] = qy[j];
                b->v[1] = qx[j + 1];
                b->v[5] = qy[j + 1];
                b->v[0] = qx[e];
                b->v[4] = qy[e];
                if (n == PROJECT_BATCH) {
                    num_projected += n;
                    if (!fillLogged(n)) {
                        return;             // every row covered
                    }
                    n = 0;
                }
            }
        }
    }
done:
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
        // The block under the crosshair in its highlight colours (edit.h). If runs draw some of
        // its faces (in the plain colours), its chunk is drawn without them
        const uint8_t t = editTargetRecord(ch);
        if (t == 0xff) {
            if (!projectRange(ch->ox, ch->oz, rec, n, runs)) {
                goto done;
            }
        } else {
            int8_t *r = ch->rec[t];
            const uint8_t hide = runs && ((uint8_t)r[4] & FACE_RUN);
            if (hide) {
                hideRuns(ch, 1);
            }
            r[3] += MAT_HI;
            const uint8_t more = projectRange(ch->ox, ch->oz, rec, n, hide ? 0 : runs);
            r[3] -= MAT_HI;
            if (hide) {
                hideRuns(ch, 0);
            }
            if (!more) {
                goto done;
            }
        }
    }
    highlightGround();           // (goto done skips them: every row covered hides the ground)
    groundLight();
done:
    chunks_done = k;
}
