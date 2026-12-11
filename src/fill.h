// The fill rasterizer: fill.S (and its C reference, fill_ref.c). Defines only outside the
// __ASSEMBLER__ guard: fill.S includes this file.
#ifndef FILL_H
#define FILL_H

#include "engine.h"

#define GAP_MAX         11          // open x intervals per row (more: see fill.S, "Overflow")
#define GAP_BLOCK       32          // bytes of per-row state in fill.S

// The span list lives in the spare VRAM frame DBL_BUF1 (display.c checks they agree): 6-byte
// records pushed downwards from the end, 6399 of them. A face only starts when its worst case fits
// (GAP_MAX + 1 spans per row); otherwise the list is drawn early (see fillBoxes)
#define SPAN_LIST       0xD52C00
#define SPAN_LIST_END   0xD5C200
#define SPAN_SIZE       6
// spans of at least LONG_MIN pixels are drawn with push (fewer cycles per pixel, more per span):
// 9-byte records (see fill.S, "Spans"). Measured, not derived: CLAUDE.md, "LONG_MIN"
#define LONG_MIN        52

// fill.S runs its hottest loops (the cursor block) from flash (flashcode.c) or, if that does not
// work, from the LCD cursor image RAM (opcode fetches there are faster than from RAM): images 1 to 3,
// past the crosshair's image 0 (crosshair.c). fillInit copies them there
#define CURSOR_CODE     0xE30900
#define CURSOR_CODE_MAX 768

// The hotbar's slots (hud.c): while hotbar_on, viewport columns [HOTBAR_XL, HOTBAR_XR) of rows
// [HOTBAR_Y0, HOTBAR_Y1) start closed (fillBegin), so nothing is drawn there; drawSpans gives those
// rows background on the sides only and deinterlaceFrame copies only the sides. The slots, drawn
// into both frames at full resolution (both LCD rows), stay. HOTBAR_XL and VIEW_W - HOTBAR_XR are
// multiples of 3 (drawSpans pushes 3 bytes at a time); rows above and below stay open
#define HOTBAR_Y0       106
#define HOTBAR_Y1       118
#define HOTBAR_XL       34
#define HOTBAR_XR       126

#ifndef __ASSEMBLER__
#include <stdint.h>

extern uint8_t hotbar_on;

// Before the wait: fillBegin starts a frame drawn at base (draw_buffer_ctrl): every row open, the
// span list empty. Then fillBoxes, any number of times, front to back over boxes[] (near to far,
// and every call farther than the last): lists a span for every visible part of every box.
// Returns the rows still open: 0 when every row is covered (then the rest is hidden, and later
// calls return at once). Touches no frame buffer, unless the span list fills up: then it waits for
// the back buffer (waitForBufferScan) and draws the spans so far. Runs with interrupts disabled.
void fillBegin(uint24_t base);
// Once, before any of these and after flashCodeInit (flashcode.c): sets up the cursor block where it runs
void fillInit(void);
uint8_t fillBoxes(const projected_box_t *boxes, uint24_t n);
// Between fillBoxes calls: non-zero if a row y0 .. y0 + rows - 1 (rows >= 1, inside the viewport)
// still has an open interval overlapping viewport columns [xl, xr)
uint8_t fillSees(uint8_t xl, uint8_t xr, uint8_t y0, uint8_t rows);

// After waitForBufferScan: fills the background (sky above the horizon, ground below) unless
// boxes cover every column, then draws the spans fillBoxes listed, and empties the list.
// Runs with interrupts disabled.
void drawSpans(void);

// After drawSpans: copies each drawn row to the LCD row below it (the 2 x 2 pixels), skipping the
// rows nothing was drawn in (drawSpans filled both of their LCD rows). The first force rows are
// copied anyway: for text drawn after drawSpans (the HUD)
void deinterlaceFrame(uint8_t force);

// The colour of a BOX_RECT box: lod_slot[faces] is the MAT_* entry of its material to use, by
// the FACE_* bits projectScene kept (for a BOX_RECT, at most one side). sceneInit (scene.c) fills it
extern uint8_t lod_slot[64];

// display.c
void waitForBufferScan(void);
// colours.c: the colour byte of the ground below the horizon, 3 times (the world's ground plane),
// and the ground half fogged
extern uint24_t ground_colour3[2], bg_dither3[2];
// The background rows, top to bottom: sky colour (the sky, then the ground beyond the far plane
// when fogged), bg_dither3, ground_colour3. They add up to VIEW_H; the first is at least cam_horizon (CENTRE_Y - SHEAR_MAX or more, never 0).
// setupCamera (camera.c) sets them per frame; {cam_horizon, 0, VIEW_H - cam_horizon} when fog_dist is at
// or beyond the far plane
extern uint8_t bg_rows[3];

#ifdef FILL_REFERENCE
// fill_ref.c: the C reference. Draws the same frame as fillBegin, fillBoxes + drawSpans
void fillSceneRef(const projected_box_t *boxes, uint24_t n, uint24_t base);
void drawSpansRef(void);
#endif
#endif

#endif
