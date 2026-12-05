// Lamp light. A voxel's light level from the lamps near it is in bits 6-7 of its material byte
// (MAT_LIGHT: colours.c shades by it), 0 in the world file. The ground plane is background, so the
// lamps that light it are listed apart, and scene.c draws their light on it after the boxes.
// shortcut: light goes through walls; a flood fill through empty cells if that looks wrong
#ifndef LIGHT_H
#define LIGHT_H

#include <stdint.h>

#include "chunks.h"

// chunk_t.light
#define CHUNK_LAMPS      1      // has lamp voxels
#define CHUNK_LIT        2      // has lit voxels

// shortcut: lamps lighting the ground, the nearest chunks first; raise if far ones go missing
#define GROUND_LAMPS_MAX 32

// loadChunk: sets CHUNK_LAMPS for the records just copied (none lit yet)
void lightScan(chunk_t *ch);
// after loading chunks: lights those near a chunk just loaded (fresh[], by window position), and
// lists the lamps lighting the ground
void lightWindow(const uint8_t *fresh);
// after an edit in the chunk at window position w. lamp: it added or removed a lamp
void lightEdit(uint8_t w, uint8_t lamp);

// The lamps lighting the ground plane: {x, z, y}, x and z the cell from the window's first, y its
// cell (-LAMP_REACH .. 0). Ground cell (x, z) has level >= L when |dx| + |dz| <= 9 - 2 L + y
extern int8_t ground_lamps[GROUND_LAMPS_MAX][3];
extern uint8_t ground_lamp_count;
// the light level of ground cell (x, z) (from the window's first cell), 0 .. LIGHT_MAX
uint8_t groundLevel(int8_t x, int8_t z);

#endif
