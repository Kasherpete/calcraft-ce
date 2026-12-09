// Placing and breaking blocks, and the edit log that keeps the changes.
//
// The log: one entry per cell whose content differs from the world file (a material, or
// EDIT_AIR for a voxel removed), sorted by editKey, at most EDIT_MAX. Saved with the world (world.c
// merges it into the chunk records on Save & Quit: worldMerge, so it starts empty) and read back
// by worldOpen (a file saved without the merge, or by an older build, holds it). A chunk loaded into the window gets its entries applied (editApplyChunk), so
// edits outlive the chunk leaving the window. A chunk with edits loses its runs (it is drawn voxel
// by voxel) and has its exposed faces computed at runtime (computeExposure).
//
// Keys (in game; editKeys gathers them from kb_Data[1] and [3] into one byte):
//   [del]      break the block under the crosshair
//   [x,t,θ,n]  place a block of the selected material against the face the crosshair points at
//   [mode]     look up           [apps]   look down        (speeds up while held)
//   [graph]    next hotbar slot
//   [prgm]     the inventory (hud.h)
// After a break the crosshair moves to the middle of the voxel then under it; after a place, to
// the middle of the new voxel's side face towards the player (by yaw). Up and down only.
// Place acts on the press and repeats while held; break hits a mob on the press and breaks a
// block held on for 3/4 s (a bar under the crosshair, crumbs). A refused edit (nothing in reach, in the
// player's way, the chunk full, the log full) shows an X for a moment.
#ifndef EDIT_H
#define EDIT_H

#include <stdint.h>

#include "chunks.h"

#define EDIT_MAX     1024        // log entries: 5 KB of bss
#define EDIT_AIR     0xff        // edit_t.mat: no voxel
#define EDIT_REACH   5           // cells, horizontally

// one cell. The same 5 bytes in the file (world.c, make_world.py)
typedef struct {
    uint16_t chunk;              // cz * size_x + cx
    uint8_t  xz;                 // x + 8 z within the chunk
    int8_t   y;                  // cell
    uint8_t  mat;                // material, or EDIT_AIR
} edit_t;

extern edit_t   edits[EDIT_MAX];
extern uint24_t edit_count;

// the order of the log (strictly increasing, no two entries for a cell)
static inline uint32_t editKey(const edit_t *e) {
    return (uint32_t)e->chunk << 16 | (uint24_t)e->xz << 8 | (uint8_t)(e->y ^ 0x80);
}

// worldOpen: the log of the world just opened (n entries the file holds, checked), or none
void editLoad(const edit_t *e, uint24_t n);

// whether the log has entries in chunk (cx, cz) (0 outside the world)
uint8_t editChunkHas(int24_t cx, int24_t cz);

// loadChunk: applies the log to chunk ch, just copied from the file (sets ch->edited). Its
// exposed faces are left to the caller (computeExposure, once its neighbours are loaded)
void editApplyChunk(chunk_t *ch);

// before playing (and when the game resumes): keys held now do not count as pressed, the
// crosshair is at the horizon
void editResume(void);

// in game, after playerUpdate and before projectScene: the keys, the crosshair, and the edits.
// Not 0 if a menu is wanted: EDIT_INVENTORY ([prgm]), EDIT_FURNACE (place pressed on a furnace)
#define EDIT_INVENTORY  1
#define EDIT_FURNACE    2
uint8_t editUpdate(uint24_t dt);
// in game, after mobMove: lit TNT flashes, then explodes
void tntUpdate(uint24_t dt);
uint8_t hurtPlayer(uint8_t damage);    // half hearts; 0: it was fatal (respawned)
// in game, a few times a frame (as titlePoll): a key tapped for less than a frame still counts
void editPoll(void);
// The highlight of the block the crosshair points at (while it shows): projectScene draws it in
// materials[MAT_HI + m]. editTargetRecord: the record of the target in chunk ch (sorted), or 0xff.
// editTargetGround: the target's cell {x, y, z} if it is drawn on the ground (the ground itself,
// or a ground level block: light.h), else NULL. *mat: the block's material byte, or EDIT_AIR for
// the ground itself
uint8_t editTargetRecord(const chunk_t *ch);
// whether ground level cell (x, z) is water: a water block there, or a ground plane of water
uint8_t editWaterAt(int24_t x, int24_t z);
const int24_t *editTargetGround(uint8_t *mat);
// in game, every frame: now and then removes mobs left behind and adds one near the player,
// a chicken in full daylight, a zombie or creeper in the dark
void mobSpawn(uint24_t dt);
void mobMove(uint24_t dt);      // chickens wander, monsters on screen walk to the player
// the crosshair is wanted: aimed, an edit tried or the material changed in the last
// crosshair_hide seconds (a setting, title.c; 0: it never hides)
extern uint8_t crosshair_hide;
extern uint8_t edit_active;

#endif
