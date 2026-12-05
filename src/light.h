// Lamp light. A voxel's light level from the lamps near it is in bits 6-7 of its material byte
// (MAT_LIGHT: colours.c shades by it), 0 in the world file. The ground plane is background, so its
// lit cells are listed apart and drawn as top faces after the boxes.
// shortcut: light goes through walls; a flood fill through empty cells if that looks wrong
#ifndef LIGHT_H
#define LIGHT_H

#include <stdint.h>

#include "chunks.h"

// chunk_t.light
#define CHUNK_LAMPS      1      // has lamp voxels
#define CHUNK_LIT        2      // has lit voxels

// shortcut: lit ground cells drawn (5 bytes each), the nearest lamps first; raise if far ones matter
#define GROUND_LIT_MAX   192

// loadChunk: sets CHUNK_LAMPS for the records just copied (none lit yet)
void lightScan(chunk_t *ch);
// after loading chunks: lights those near a chunk just loaded (fresh[], by window position), and
// lists the lit ground cells
void lightWindow(const uint8_t *fresh);
// after an edit in the chunk at window position w. lamp: it added or removed a lamp
void lightEdit(uint8_t w, uint8_t lamp);

// The lit ground cells as records for projectRecords, x and z from the window's first cell, the
// brightest first: the first ground_lit_count[s] are brighter than sky level s
extern int8_t ground_lit[GROUND_LIT_MAX][5];
extern uint8_t ground_lit_count[LIGHT_MAX];

#endif
