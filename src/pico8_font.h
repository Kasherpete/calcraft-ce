// The PICO-8 font (from font/myfont.inc), shared by the HUD and the title screen. PICO-8 draws
// its normal capitals at the lowercase codes; its smaller set at the uppercase codes is left out,
// so both cases draw as capitals.
#ifndef PICO8_FONT_H
#define PICO8_FONT_H

#include <stdint.h>

#define PICO8_HEIGHT   5
#define PICO8_ADVANCE  4    // every glyph: 3 px, then a blank column

// the 5 row bytes of glyph c (32-127; A-Z as a-z), pixels in bits 6-4 (bit 7 is the blank left column)
const uint8_t *pico8Glyph(uint8_t c);

#endif
