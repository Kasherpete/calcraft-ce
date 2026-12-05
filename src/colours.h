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
// half the frame time while playing: a day is 17 minutes
extern uint24_t day_time;
// copies a palette to the LCD: the time of day's, or daylight with a menu up (at night its text and
// the selected button are too dark to read)
void coloursShow(uint8_t menu);

// {top, x side, z side, bottom} colour bytes per material, then the same fogged: declared in
// engine.h (fill.S reads it)
// extern const uint8_t materials[4 * MAT_COUNT][4];

// The colour byte of the ground below the horizon, 3 times (fill.S reads it): the top colour of
// the world's ground material, or GROUND_COLOUR without a ground plane. And the same half fogged
// Set by coloursInit. The background rows: fill.h
extern uint24_t ground_colour3, bg_dither3;

// after worldOpen: the ground colour and the time of day of the open world
void coloursInit(void);

#endif
