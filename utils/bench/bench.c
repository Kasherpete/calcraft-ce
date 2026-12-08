// Benchmark and verification harness (utils/bench/run_bench.sh). Replaces src/main.c in a scratch
// copy of the sources, and is built with PROFILE for the cycle counters.
//
// Renders BENCH_VIEWS camera views from a fixed seed (positions in the BENCH_XMIN .. BENCH_ZMAX
// box of cells, 0.5 .. 2.5 units up, a quarter of them exactly N/E/S/W) and shows the total
// cycles of the window updates (chunk loads and exposure), projectScene (with the chunk sorts in
// it, also shown on their own; the filling in it shown as fill), drawSpans, the worst view, and the most boxes in a
// view. Checked on every view:
//   sort bad   the visible chunks are in order (keys near to far, as chunks.h defines them for
//              the chunk's mode: plain, or with runs) and hold the same records
//   expo bad   after each window update, computeExposure of the inner 5 x 5 chunks against the
//              faces stored in the world file (voxels; the chunks are restored afterwards)
//   deint bad  views where an LCD row pair differs after deinterlaceFrame
// The second column breaks projectScene down (cull, sorts, projectRecords) and adds the costs of
// a frame outside the scene: setupCamera and the de-interlace copy.
//   bad px     with -DFILL_REFERENCE each view is also drawn by fill_ref.c into BUFFER_2 and
//              compared byte for byte with BUFFER_1
//   occ px     with -DBENCH_OCCLUSION_CHECK each view is also drawn without the chunk occlusion
//              test (occlusion_enabled 0) into BUFFER_2 and compared with BUFFER_1: should be 0
//   run px     with -DBENCH_RUNS_CHECK each view is also drawn without runs (runs_enabled 0) into
//              BUFFER_2 and compared with BUFFER_1: runs should change only near-plane slivers
//              (and level of detail rectangles: use -DBENCH_LOD_RECT=255 to compare without them)
// -DBENCH_LOD_RECT=a overrides the level of detail distance, -DBENCH_RENDER=d the far plane
// (render_dist), -DBENCH_FOG=d fog_dist (at or beyond the far plane: no fog), -DBENCH_RUN_DIST=d
// run_dist (chunks.h), -DBENCH_NO_OCCLUSION turns the chunk occlusion test off.
// -DBENCH_HOTBAR leaves the hotbar rows closed (fill.h, hotbar_on) over frames zeroed once: a
// write into them shows as a mismatch with the reference or as a bad de-interlaced row pair.
// Without a comparison (FILL_REFERENCE ...) the hearts and hunger are drawn too, in "deint k".
// -DBENCH_SCENES renders the fixed close-up views of scenes[] instead (BENCH_VIEWS of them, cycling
// through the list with a quarter cell of sideways offset per round): walls, the house and the hill
// of the test world up close, the slow views.
// -DBENCH_WALK walks instead: from cell (BENCH_XMIN, BENCH_ZMIN + 0.5) along +x at eye height
// 1.5, looking along +x, a quarter cell per view (as walking at 60 FPS crosses about 1/15 cell
// per frame, the loads and sorts per view are about 4 times a frame's), so "max load k" and the
// per-view maxima show the hitch of a chunk crossing.
// -DBENCH_MOBS=n puts n zombies (scene.h, at most 8) on the ground ahead of the camera in every
// view (3 to 15 cells out, staggered sideways) and shows their costs: m vis (mobs visible, summed
// over views), m set k (mobSetup), m key k (keyInit and mobEvents), m drw k (mobRects and the
// rest of mobDraw), m fil k (their fill), m rect (rectangles drawn), p hit / p miss (split
// positions reused from the last view or searched). -DMOB_CHECK compares mob.S with the C it
// replaced: m pbad (mobProject), m rbad (mobRects), m bad (each event's key, position and order
// against a linear scan), m chk (events checked). -DMOB_KEY_TWICE does the key pass twice: the
// difference in "tot k" is what one pass costs (CEmu charges deferred LCD DMA to the next code
// running from RAM, so the counters split costs only roughly; the total is exact).
// -DBENCH_MOB_TYPES makes them zombies, creepers and chickens in turn.
// -DBENCH_SHOW shows the last view without the results.
#include <string.h>
#include <keypadc.h>

#include "camera.h"
#include "chunks.h"
#include "colours.h"
#include "display.h"
#include "draw.h"
#include "fill.h"
#include "flashcode.h"
#include "hud.h"
#include "player.h"
#include "scene.h"
#include "world.h"

#ifndef BENCH_VIEWS
#define BENCH_VIEWS 40
#endif
#ifndef BENCH_XMIN
#define BENCH_XMIN 4
#define BENCH_XMAX 44
#define BENCH_ZMIN 4
#define BENCH_ZMAX 44
#endif

static uint24_t sort_bad = 0, expo_bad = 0, deint_bad = 0;

// after deinterlaceFrame: every LCD row pair of the frame at buf holds the same bytes
static void checkDeinterlace(uint24_t buf) {
    for (uint8_t r = 0; r < VIEW_H; r++) {
        const uint8_t *row = (const uint8_t *)buf + (uint24_t)r * 320;
        for (uint8_t x = 0; x < 160; x++) {
            if (row[x] != row[x + 160]) {
                deint_bad++;
                return;
            }
        }
    }
}

// order-independent sum of the window's records
static uint24_t windowXor(void) {
    uint24_t x = 0;
    for (uint8_t w = 0; w < WINDOW_N; w++) {
        const chunk_t *ch = win[w];
        for (uint8_t i = 0; i < ch->n; i++) {
            uint24_t r = 0;
            for (uint8_t j = 0; j < 5; j++) r = r * 257 + (uint8_t)ch->rec[i][j];
            x += r * r + w;
        }
    }
    return x;
}

static int24_t iabs(int24_t v) { return v < 0 ? -v : v; }

// |v - c| minus its least value over v = lo .. hi
static int24_t axisKey(int24_t v, int24_t c, int24_t lo, int24_t hi) {
    int24_t least = 0;
    if (c < lo) least = lo - c;
    if (c > hi) least = c - hi;
    return iabs(v - c) - least;
}

// keys of each visible chunk near to far, from the camera cell (chunks.h): plain, or with its runs'
// axis first (one more than the other two can add up to, per cell) and its runs at the start of
// their slab
static void checkSort(void) {
    for (uint8_t k = 0; k < chunks_done; k++) {
        const uint8_t w = visit_order[k];
        const chunk_t *ch = win[w];
        if (ch->n == 0 || !chunk_visible[w]) continue;
        const int24_t x0 = ch->ox - 1, z0 = ch->oz - 1;
        int24_t last = 0, sx = 0, sy = 0, sz = 0;
        for (uint8_t i = 0; i < ch->n; i++) {
            const int8_t *r = ch->rec[i];
            const int24_t kx = axisKey(x0 + r[0], cam_cell_x, x0, x0 + CHUNK_SIZE - 1);
            const int24_t kz = axisKey(z0 + r[2], cam_cell_z, z0, z0 + CHUNK_SIZE - 1);
            const int24_t ky = axisKey(r[1] - 1, cam_cell_y, ch->ymin - 1, ch->ymax - 1);
            if (kx > sx) sx = kx;
            if (ky > sy) sy = ky;
            if (kz > sz) sz = kz;
        }
        const int24_t scale = ch->mode == WORLD_RUNS_X ? sy + sz + 1 : sy + sx + 1;
        for (uint8_t i = 0; i < ch->n; i++) {
            const int8_t *r = ch->rec[i];
            const int24_t kx = axisKey(x0 + r[0], cam_cell_x, x0, x0 + CHUNK_SIZE - 1);
            const int24_t kz = axisKey(z0 + r[2], cam_cell_z, z0, z0 + CHUNK_SIZE - 1);
            const int24_t ky = axisKey(r[1] - 1, cam_cell_y, ch->ymin - 1, ch->ymax - 1);
            int24_t key;
            if (ch->mode == WORLD_RUNS_X) {
                key = (r[4] & FACE_RUN_REC) ? scale * kx : scale * kx + ky + kz;
            } else if (ch->mode == WORLD_RUNS_Z) {
                key = (r[4] & FACE_RUN_REC) ? scale * kz : scale * kz + ky + kx;
            } else {
                if (r[4] & FACE_RUN_REC) continue;      // off: not drawn
                key = kx + ky + kz;
            }
            if (key < last) { sort_bad++; return; }
            last = key;
        }
    }
}

// the engine's computeExposure against the faces make_world.py stored, for the inner 5 x 5 chunks
// (their 4 neighbours are all in the window). It turns runs off, so each chunk is restored after
static void checkExposure(void) {
    static int8_t saved[CHUNK_MAX][5];
    for (uint8_t w = 0; w < WINDOW_N; w++) {
        const uint8_t wx = w % WINDOW, wz = w / WINDOW;
        if (wx == 0 || wx == WINDOW - 1 || wz == 0 || wz == WINDOW - 1) continue;
        chunk_t *ch = win[w];
        memcpy(saved, ch->rec, (size_t)ch->n * 5);
        computeExposure(w);
        for (uint8_t i = 0; i < ch->n; i++) {
            if (saved[i][4] & FACE_RUN_REC) continue;
            if (saved[i][1] == 1 && !saved[i][4]) continue;     // a ground patch (light.h)
            if (((uint8_t)saved[i][4] & ~FACE_RUN) != (uint8_t)ch->rec[i][4]) expo_bad++;
        }
        memcpy(ch->rec, saved, (size_t)ch->n * 5);
    }
}

#ifdef BENCH_RUNS_CHECK
// every chunk sorted again on its next draw (after runs_enabled changed)
static void unsortAll(void) {
    for (uint8_t w = 0; w < WINDOW_N; w++) win[w]->sorted = 0;
}
#endif

#ifdef BENCH_SCENES
// x, z (in 1/4 cells), eye height (1/4 units), yaw (steps of 256 per turn)
static const int16_t scenes[][4] = {
    {66, 104, 6, 0},        // the house front wall and door, 4 units away
    {96, 148, 6, 0},        // the long wall at z = 40, 3 units ahead
    {88, 154, 6, 64},       // ... grazing, along it on the left
    {160, 2, 6, 0},         // the stepped hill from its -z side
    {96, 10, 6, 128},       // the border wall z = 0, 2 units ahead
    {44, 112, 6, 32},       // the house corner, diagonally
    {22, 38, 6, 0},         // the staircase
    {64, 128, 6, 160},      // inside the house
    {172, 30, 6, 192},      // the hill from its +x side
    {12, 100, 6, 208},      // the border wall x = 0, at an angle
};
#define SCENES (sizeof(scenes) / sizeof(scenes[0]))
#elif !defined(BENCH_WALK)
static uint32_t rng = 12345;
static uint24_t rnd24(void) { rng = rng * 1103515245u + 12345u; return (uint24_t)(rng >> 8); }
#endif

// black on a white box (draw.h) the width of a column, so a line written over another reads cleanly
__attribute__((unused)) static void line(uint8_t x, uint8_t y, const char *s, uint24_t v) {
    uint8_t n = 1;
    for (uint24_t t = v; t >= 10; t /= 10) n++;
    uint8_t w = (uint8_t)(PICO8_ADVANCE * (strlen(s) + n));
    if (w < 76) w = 76;
    drawFill(x, y, w, PICO8_HEIGHT, 0x77);
    pico8UInt(v, 1, pico8Draw(s, x, y, 0x00), y, 0x00);
}

#ifdef BENCH_FRAME_SUM
static uint24_t frame_sum;   // a hash of every finished frame: the same scene, whatever produced it
#endif
int main(void) {
#ifdef BENCH_LOD_RECT
    lod_rect_dist = BENCH_LOD_RECT;
#endif
#ifdef BENCH_RENDER
    render_dist = BENCH_RENDER;
#endif
#ifdef BENCH_FOG
    fog_dist = BENCH_FOG;
#endif
#ifdef BENCH_NO_OCCLUSION
    occlusion_enabled = 0;
#endif
#ifdef BENCH_RUN_DIST
    run_dist = BENCH_RUN_DIST;
#endif
    flashCodeInit();
    if (!windowAlloc()) return 0;
    if (worldStart() != WORLD_OK) {
        displayError("No usable world", NULL);
        windowFree();
        return 0;
    }
    mob_count = 0;          // the test world's own mobs: left out, so timings compare (BENCH_MOBS adds some)
    coloursInit();
    playerSpawn();
    hudInit();
    displayInit();
    cameraInit();
    sceneInit();
    windowInit();
    setupCamera();
    windowFollow();
#ifdef BENCH_NIGHT       // (after windowInit: it relights the window)
// the shaded materials and the lit ground (with a world of lamps)
    day_time = (uint24_t)100 << 17;
    coloursUpdate(0);
#endif

#ifdef BENCH_HOTBAR
    hotbarShow(1);      // builds the hearts list; the frames are zeroed again below
    memset((void *)BUFFER_1, 0, 2 * (BUFFER_2 - BUFFER_1));
#endif

    uint32_t t_load = 0, t_proj = 0, t_fill = 0, t_draw = 0, t_max = 0, nboxes = 0, t_setup = 0, t_deint = 0;
    uint24_t max_boxes = 0, full = 0, max_load = 0;
#if defined(FILL_REFERENCE) || defined(BENCH_RUNS_CHECK) || defined(BENCH_OCCLUSION_CHECK) || defined(BENCH_SHEAR_CHECK)
    uint24_t mismatch = 0, badviews = 0, first_bad = 0;
#endif
    prof_sorts = 0;
    prof_sort_cycles = 0;
    prof_loads = 0;
    prof_cull_cycles = prof_proj_cycles = prof_fill_cycles = prof_occ_cycles = 0;
    prof_chunks = prof_records = prof_occluded = 0;
#ifdef BENCH_CACHE_CHECK
    uint24_t cache_out = 0, cache_max = 0, cache_views = 0;
#endif
    for (uint24_t v = 0; v < BENCH_VIEWS; v++) {
#if defined(BENCH_SCENES)
        const int16_t *sc = scenes[v % SCENES];
        const int24_t round = (int24_t)(v / SCENES);
        player_x = ((int32_t)sc[0] << 14) + ((int32_t)(round & 3) << 14) / 4;
        player_z = ((int32_t)sc[1] << 14) + ((int32_t)(round >> 2) << 14) / 4;
        player_y = -((int32_t)sc[2] << 14);
        player_yaw = (uint24_t)sc[3] << 16;
#elif defined(BENCH_WALK)
        player_x = ((int32_t)BENCH_XMIN << 16) + ((int32_t)v << 14);
        player_z = ((int32_t)BENCH_ZMIN << 16) + (1L << 15);
        player_y = -STAND_HEIGHT;
        player_yaw = 64L << 16;
#else
        const int24_t rx = (int24_t)(rnd24() % (uint24_t)((BENCH_XMAX - BENCH_XMIN) * 256));
        const int24_t rz = (int24_t)(rnd24() % (uint24_t)((BENCH_ZMAX - BENCH_ZMIN) * 256));
        player_x = ((int32_t)rx << 8) + ((int32_t)BENCH_XMIN << 16);
        player_z = ((int32_t)rz << 8) + ((int32_t)BENCH_ZMIN << 16);
        player_y = -((int32_t)(rnd24() % 512u) << 8) - (1L << 15);   // 0.5 .. 2.5 up
        player_yaw = rnd24();
        if ((v & 3) == 0) {
            player_yaw &= 0xc00000;
        }
#endif
#if defined(BENCH_SHEAR_RANDOM)
        cam_shear = (int8_t)(rnd24() % 65u) - 32;
#elif defined(BENCH_SHEAR)
        cam_shear = BENCH_SHEAR;
#endif
        uint24_t ts = CYCLES();
        setupCamera();
        t_setup += CYCLES() - ts;
#ifdef BENCH_MOBS
        {
            // zombies on the ground ahead: distance and sideways offset in quarter cells
            static const int8_t at[8][2] = {{12, 0}, {20, -6}, {32, 8}, {48, -12}, {16, 10}, {28, -10}, {40, 4}, {60, 14}};
            const int24_t px = (int24_t)(player_x >> 8), pz = (int24_t)(player_z >> 8);
            mob_count = BENCH_MOBS;
            for (uint8_t i = 0; i < BENCH_MOBS; i++) {
                mobs[i].x = px + ((at[i][0] * cam_sin + at[i][1] * cam_cos) >> 1);
                mobs[i].z = pz + ((at[i][0] * cam_cos - at[i][1] * cam_sin) >> 1);
                mobs[i].y = 0;
#ifdef BENCH_MOB_TYPES
                mobs[i].type = i % 3;      // zombie, creeper, chicken in turn
#endif
            }
        }
#endif
        const uint24_t loads = prof_loads;
        uint24_t t0 = CYCLES();
        windowFollow();
        t0 = CYCLES() - t0;
        t_load += t0;
        if (t0 > max_load) max_load = t0;
        if (prof_loads != loads) {
            checkExposure();
        }
#ifdef BENCH_CACHE_CHECK
        __asm__("di");
        flashLines();       // every line in the cache now: those out after the frame were evicted by it
        cache_views += flashLines();    // a second pass right after: what the check itself calls a miss
#endif
        const uint24_t before = windowXor();
        setDrawBuffer(BUFFER_1);
        const uint32_t fill0 = prof_fill_cycles;
        t0 = CYCLES();
        projectScene(BUFFER_1);
        uint24_t t2 = CYCLES();
        const uint24_t t1 = t2 - (uint24_t)(prof_fill_cycles - fill0);   // projectScene less the filling
        drawSpans();
        uint24_t t3 = CYCLES();
        deinterlaceFrame(0);
        t_deint += CYCLES() - t3;
        checkDeinterlace(BUFFER_1);
#if defined(BENCH_HOTBAR) && !defined(FILL_REFERENCE) && !defined(BENCH_RUNS_CHECK) && !defined(BENCH_OCCLUSION_CHECK) && !defined(BENCH_SHEAR_CHECK)
        {
            const uint24_t t4 = CYCLES();
            hotbarOverlay();
            t_deint += CYCLES() - t4;
        }
#endif
#ifdef BENCH_CACHE_CHECK
        {
            const unsigned out = flashLines();
            cache_out += out;
            if (out > cache_max) cache_max = out;
        }
#endif
#ifdef BENCH_FRAME_SUM
        for (const uint8_t *f = (const uint8_t *)BUFFER_1, *e = f + 38400; f != e; f++) {
            frame_sum = (frame_sum << 5) - frame_sum + *f;
        }
#endif
        t_proj += t1 - t0;
        t_fill += t2 - t1;
        t_draw += t3 - t2;
        if (t3 - t0 > t_max) t_max = t3 - t0;
        nboxes += num_projected;
        if (num_projected > max_boxes) max_boxes = num_projected;
        if (chunks_done < WINDOW_N) full++;       // stopped early: every row covered
        if (windowXor() != before) sort_bad++;
        checkSort();
#ifdef BENCH_RUNS_CHECK
        runs_enabled = 0;
        unsortAll();
        projectScene(BUFFER_2);
        drawSpans();
        runs_enabled = 1;
        unsortAll();
#endif
#ifdef BENCH_OCCLUSION_CHECK
        occlusion_enabled = 0;
        projectScene(BUFFER_2);
        drawSpans();
        occlusion_enabled = 1;
#endif
#ifdef BENCH_SHEAR_CHECK
        {
            extern uint8_t shear_wide;
            shear_wide = 1;
            setupCamera();
            projectScene(BUFFER_2);
            drawSpans();
            shear_wide = 0;
            setupCamera();
        }
#endif
#if defined(FILL_REFERENCE) || defined(BENCH_RUNS_CHECK) || defined(BENCH_OCCLUSION_CHECK) || defined(BENCH_SHEAR_CHECK)
#ifdef FILL_REFERENCE
        fillSceneRef(projected_log, num_logged, BUFFER_2);
        drawSpansRef();
#endif
        uint24_t bad = 0;
        for (uint24_t r = 0; r < 120; r++) {
            const uint8_t *a = (const uint8_t *)BUFFER_1 + r * 320, *b = (const uint8_t *)BUFFER_2 + r * 320;
            for (uint8_t x = 0; x < 160; x++) {
                if (a[x] != b[x]) bad++;
            }
        }
        mismatch += bad;
        if (bad) {
            badviews++;
            if (!first_bad) first_bad = v + 1;
        }
#endif
    }

    setDrawBuffer(BUFFER_1);
    setScreenBuffer(BUFFER_1);
#ifndef BENCH_SHOW
    line(3, 3,  "views ", BENCH_VIEWS);
#ifdef BENCH_FRAME_SUM
    line(3, 67, "s ", frame_sum);
#endif
    line(64, 3, "fl ", flash_code);
    line(3, 11, "boxes ", (uint24_t)nboxes);
#ifdef BENCH_CACHE_CHECK
    line(84, 83, "cout ", cache_out);        // lines a frame evicted, summed over the views
    line(84, 91, "cmax ", cache_max);
    line(84, 99, "idle ", cache_views);
#endif
    line(3, 19, "proj k ", (uint24_t)(t_proj / 1000));
    line(3, 27, "fill k ", (uint24_t)(t_fill / 1000));
    line(3, 35, "draw k ", (uint24_t)(t_draw / 1000));
    line(3, 43, "tot k ", (uint24_t)((t_proj + t_fill + t_draw) / 1000));
    line(3, 51, "max k ", (uint24_t)(t_max / 1000));
    line(3, 59, "most ", max_boxes);
#ifndef BENCH_FRAME_SUM
    line(3, 67, "full ", full);
#endif
#ifdef FILL_REFERENCE
    line(3, 75, "bad px ", mismatch);
    line(3, 83, "bad views ", badviews);
#endif
#ifdef BENCH_RUNS_CHECK
    line(3, 75, "run px ", mismatch);
    line(3, 83, "run views ", badviews);
#endif
#ifdef BENCH_OCCLUSION_CHECK
    line(3, 75, "occ px ", mismatch);
    line(3, 83, "occ views ", badviews);
#endif
#ifdef BENCH_SHEAR_CHECK
    line(3, 75, "shr px ", mismatch);
    line(3, 83, "shr views ", badviews);
#endif
#if defined(FILL_REFERENCE) || defined(BENCH_RUNS_CHECK) || defined(BENCH_OCCLUSION_CHECK) || defined(BENCH_SHEAR_CHECK)
    line(3, 91, "1st bad ", first_bad);    // view number + 1, 0: none
#endif
    line(84, 3,  "sorts ", prof_sorts);
    line(84, 11, "sort k ", (uint24_t)(prof_sort_cycles / 1000));
    line(84, 19, "loads ", prof_loads);
    line(84, 27, "load k ", (uint24_t)(t_load / 1000));
    line(84, 35, "sort bad ", sort_bad);
    line(84, 43, "expo bad ", expo_bad);
    line(84, 51, "max load k ", max_load / 1000);
    line(84, 59, "cull k ", (uint24_t)(prof_cull_cycles / 1000));
    line(84, 67, "prec k ", (uint24_t)(prof_proj_cycles / 1000));
    line(84, 75, "chunks ", prof_chunks);
#ifdef BENCH_MOBS
    {
        extern uint24_t mob_pos_hit, mob_pos_miss;
        line(3, 99, "p hit ", mob_pos_hit);
        line(3, 107, "p miss ", mob_pos_miss);
    }
#else
    line(3, 99, "occluded ", prof_occluded);
    line(3, 107, "occ k ", (uint24_t)(prof_occ_cycles / 1000));
#endif
#ifndef BENCH_CACHE_CHECK
    line(84, 83, "rec/v ", prof_records / BENCH_VIEWS);
#endif
#ifndef BENCH_CACHE_CHECK
    line(84, 91, "setup k ", (uint24_t)(t_setup / 1000));
#endif
#ifndef BENCH_CACHE_CHECK
    line(84, 99, "deint k ", (uint24_t)(t_deint / 1000));
#endif
    line(84, 83 + 8 * 3, "deint bad ", deint_bad);
#if defined(BENCH_MOBS) && !defined(FILL_REFERENCE)
    line(3, 75, "m vis ", prof_mob_vis);
#ifdef MOB_CHECK
    line(84, 43, "m bad ", prof_mob_bad);
    line(84, 35, "m chk ", prof_mob_checked);
    line(84, 27, "m pbad ", prof_mob_pbad);
    line(84, 19, "m rbad ", prof_mob_rbad);
#endif
    line(3, 83, "m set k ", (uint24_t)(prof_mob_setup / 1000));
    line(3, 91, "m key k ", (uint24_t)(prof_mob_key / 1000));
    line(3, 114, "m drw k ", (uint24_t)((prof_mob_cycles - prof_mob_fill) / 1000));
    line(84, 114, "m fil k ", (uint24_t)(prof_mob_fill / 1000));
    line(84, 51, "m rect ", prof_mob_drawn);
#endif
#else
    // -DBENCH_SHOW: the last view alone, for a look at it
    (void)t_load, (void)t_proj, (void)t_fill, (void)t_draw, (void)nboxes, (void)t_setup, (void)t_deint, (void)full;
#endif
    deInterlaceFullBuffer(BUFFER_1);
    while (!(kb_Data[6] & kb_Clear)) {
        kb_Scan();
    }
    displayEnd();
    windowFree();
    return 0;
}
