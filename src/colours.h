// The palette and the face colours of each material.
#ifndef COLOURS_H
#define COLOURS_H

#include <stdint.h>
#include "engine.h"

// 16 colours, 2 bytes each in the LCD's 1555 format: gfx_SetPalette loads it. The
// first is daylight, the rest the other times of day (day_palettes.h, utils/gen_palette.py)
extern const uint8_t day_palettes[][32];
#define palette (day_palettes[0])

// the time of day, 2^24 per day (so wrapping is free), 0 the start of full daylight. Advances by
// the frame time while playing: a day is 8.5 minutes
extern uint24_t day_time;
// copies a palette to the LCD: the time of day's, or daylight with a menu up (at night its text and
// the selected button are too dark to read)
extern uint8_t screen_flash;     // frames in game still to show all white (an explosion)
extern uint8_t hurt_flash;       // then frames to show tinted red (the player was hit)
void coloursShow(uint8_t menu);

// the blocks in full light: {top, x side, z side, bottom} colour bytes per material
extern const uint8_t blocks[MAT_COUNT][4];

// materials[] (engine.h) is blocks[] shaded, fogged and highlighted for the sky's light level,
// 0 (night) .. LIGHT_MAX (day)
extern uint8_t sky_light;

// the Shadows setting (title.c): daytime shadows (light.h) drawn
extern uint8_t shadows_on;

// The colour byte of the ground below the horizon, 3 times (fill.S reads it), for even and for odd
// rows: the top colour of the world's ground material, or GROUND_COLOUR without a ground plane,
// shaded. And the same half fogged. The background rows: fill.h
extern uint24_t ground_colour3[2], bg_dither3[2];

// after worldOpen: the time of day of the open world, and the colours in daylight
void coloursInit(void);
// before projectScene: the colours for the time of day (daylight with a menu up)
void coloursUpdate(uint8_t menu);

#endif
