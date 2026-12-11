// The scene: which chunks are in view, and projecting their voxels for the rasterizer (fill.h).
#ifndef SCENE_H
#define SCENE_H

#include <stdint.h>
#include "engine.h"
#include "chunks.h"

#define PROJECT_BATCH 64             // boxes projected before they are filled (6 .. 255: a run fits)
#ifdef FILL_REFERENCE
#define MAX_PROJECTED 193            // the bench reference: projected_log must hold a frame (bss)
#else
#define MAX_PROJECTED 200            // voxel boxes per frame (the farthest are dropped)
#endif
#define MAX_PROJECTED_TURN 175       // the cap while turning (max_projected)
extern uint8_t max_projected;        // this frame cap, at most MAX_PROJECTED: main sets it

// the batch of projected boxes projectScene passes to fillBoxes, and how many boxes it projected
// this frame in all
extern projected_box_t projected[PROJECT_BATCH];
extern uint24_t num_projected;
#ifdef FILL_REFERENCE
// the bench: every box of the frame, for fillSceneRef
// shortcut: room for 48 ground quads (patches, shadows, lamp light) past the cap, more are not logged
// (several hundred possible). 56 no longer fit the bss
#define PROJECTED_LOG (MAX_PROJECTED + 6)   // shear: 12 fewer for cyT_ and cyB_; mobs: 24 fewer; inventory: 4; particles: the cap 7 lower; later growth and flash modules: 2 (bss)
extern projected_box_t projected_log[PROJECTED_LOG];
extern uint24_t num_logged;
#endif

// per window position: whether the chunk can be in view (cullChunks; projectScene clears it for a
// chunk it found hidden behind nearer ones). And how many visit_order entries projectScene went
// through (the bench checks the order of those chunks still marked visible)
extern uint8_t chunk_visible[WINDOW_N];
extern uint8_t chunks_done;
// non-zero (default): skip chunks whose screen bounds are covered by nearer ones (the bench
// compares with 0)
extern uint8_t occlusion_enabled;

// the level of detail colour table (lod_slot, fill.h): once at startup
void sceneInit(void);

// Culls and projects every visible chunk and lists the spans of the frame drawn at base
// (fillBegin, fillBoxes), without drawing. After setupCamera and windowFollow. Touches no frame
// buffer (unless the span list fills up, fill.h), so main() runs it before waitForBufferScan
void projectScene(uint24_t base);

// mobs (scene.c, mob.S; CLAUDE.md, Mobs): x, z, y in 1/256 world units (y the feet, down positive:
// the ground is 0). mob_count of them are drawn and saved in the world file (world.h); mobSpawn (edit.h) adds and removes them, mobMove walks them; [del] hits and knocks them back (edit.c)
#define MOB_MAX 8
#define MOB_ZOMBIE  0
#define MOB_CREEPER 1
#define MOB_CHICKEN 2       // one cell tall: only its feet cell is drawn and sorted
typedef struct {
    int24_t x, z, y;
    uint8_t type;           // MOB_*
} mob_t;
extern mob_t mobs[MOB_MAX];
// a mob's cell from its x or z (>> 8 is a ~250 cycle library call): globals only (player.h, CELL_OF)
#define MOB_CELL(v) (*(const int16_t *)((const uint8_t *)&(v) + 1))
extern uint8_t mob_count;
// attacking (not in the world file): hits taken, and the one flashing while mob_flash_time (clock
// ticks, counted down by editUpdate) is not 0
extern uint8_t mob_hurt[MOB_MAX];
// walking (mobMove, edit.c; not in the world file): a step of rem 1/256 units left along dir
// (bit 1: z, bit 0: negative), ny the y it has once in the next cell; left: a chicken's steps to go
typedef struct {
    uint24_t rem, wait;
    int24_t ny;
    uint8_t dir, left;
    uint24_t fuse;      // a creeper's: clock ticks since it lit, 0 if not (mobMove)
} mob_walk_t;
extern mob_walk_t mob_walk[MOB_MAX];
extern uint8_t mob_vis[MOB_MAX];        // on screen in the last frame (mobProject)
extern uint8_t mob_flash;
extern uint24_t mob_flash_time;
uint8_t mobAt(int24_t x, int24_t y, int24_t z);     // the mob in that cell, MOB_MAX if none
uint8_t mobHit(uint8_t i);                          // 1: it died (removed: the last mob takes its index)
// particles (scene.c): one burst at a time, a new one replaces it
void particleCrumbs(int24_t x, int24_t y, int24_t z, uint8_t mat, uint8_t n);  // n crumbs off a block of mat in that cell
void particleBlast(int24_t x, int24_t y, int24_t z);                     // an explosion in that cell
void particleSmoke(const mob_t *m);                                  // a mob died
void particleUpdate(uint24_t dt);
void mobRemove(uint8_t i);                          // the same, at once
extern uint24_t prof_mob_pbad, prof_mob_rbad;
extern uint32_t prof_mob_cycles, prof_mob_setup, prof_mob_key, prof_mob_fill;
extern uint24_t prof_mob_drawn, prof_mob_vis, prof_mob_bad, prof_mob_checked;

#endif
