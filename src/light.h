// Lamp light. A voxel's light level from the lamps near it is in bits 6-7 of its material byte
// (MAT_LIGHT: colours.c shades by it), 0 in the world file. The ground plane is background, so the
// lamps that light it are listed apart, and scene.c draws their light on it after the boxes.
// shortcut: light goes through walls; a flood fill through empty cells if that looks wrong
//
// By day (sky_light == LIGHT_MAX) lamp light alone does not show, and the same bits hold shadows
// instead, cast straight down: SHADE_FULL or SHADE_HALF darkens the open top face of a block with a
// block higher in its column (colours.c), and the ground under a block is drawn dark (scene.c).
// Lamps brighten a shadow: half within their reach, none where their light is LIGHT_MAX
#ifndef LIGHT_H
#define LIGHT_H

#include <stdint.h>

#include "chunks.h"

// chunk_t.light
#define CHUNK_LAMPS      1      // has lamp voxels
#define CHUNK_LIT        2      // has lit voxels
#define CHUNK_SHADED     4      // has shadows

#define SHADE_FULL       1      // by day, the light levels that mean "shadowed": a full step darker,
#define SHADE_HALF       2      // half a step (near a lamp)
// shortcut: ground shadow rectangles, the nearest chunks first; raise if far ones go missing
#define GROUND_SHADES_MAX 64

// With a ground plane a block at ground level (cell y 0: water, paths) only ever shows its top, so
// it is not a box: these are merged into rectangles and drawn on the ground like the shadows
// shortcut: the nearest chunks first; blocks past the list stay boxes
#define GROUND_PATCHES_MAX 128
#define PATCH_STALE        0xff     // chunk_t.patch_n: set when the records or their light change

// shortcut: lamps lighting the ground, the nearest chunks first; raise if far ones go missing
#define GROUND_LAMPS_MAX 32

// loadChunk: sets CHUNK_LAMPS for the records just copied (none lit yet)
void lightScan(chunk_t *ch);
// after loading chunks: lights those near a chunk just loaded (fresh[], by window position), and
// lists the lamps lighting the ground
void lightWindow(const uint8_t *fresh);
// after an edit in the chunk at window position w. lamp: it added or removed a lamp
void lightEdit(uint8_t w, uint8_t lamp);
// when the sky changes between full light and less: shadows and lamp light swap
void lightRefresh(void);

// by day, the shadowed ground: rectangles {x, z, nx, nz} in cells from the window's first, and
// SHADE_FULL or SHADE_HALF
extern uint8_t ground_shades[GROUND_SHADES_MAX][5];
extern uint8_t ground_shade_count;

// Where each rectangle of ground_patches and ground_shades needs points on its edges: those another
// rectangle or an unmerged ground block has a corner at, so neighbours share every vertex (no
// T-junctions, which showed as stray pixels). Per side {z + nz, x + nx, z, x}, bit k - 1: the point
// k cells along it (by increasing x or z)
extern uint8_t patch_split[GROUND_PATCHES_MAX][4], shade_split[GROUND_SHADES_MAX][4];

// the ground level blocks: rectangles {x, z, nx, nz} as above, and their material byte
extern uint8_t (*ground_patches)[5];
extern uint8_t ground_patch_count;

// The lamps lighting the ground plane: {x, z, y}, x and z the cell from the window's first, y its
// cell (-LAMP_REACH .. 0). Ground cell (x, z) has level >= L when |dx| + |dz| <= 9 - 2 L + y
extern int8_t ground_lamps[GROUND_LAMPS_MAX][3];
extern uint8_t ground_lamp_count;
// the light level of ground cell (x, z) (from the window's first cell), 0 .. LIGHT_MAX. By day
// SHADE_FULL or SHADE_HALF if shadowed, else 0
uint8_t groundLevel(int8_t x, int8_t z);

#endif
