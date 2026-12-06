// 2D drawing on the logical 160 x 120 screen (display.h), into the draw buffer: what the menus,
// the HUD and the loading screen need, in place of graphx and fontlibc. LibLoad copies a library
// to RAM for as long as the program runs (graphx 10.5 KB, fontlibc 2 KB, measured), so each is RAM
// a world would need to be saved. Everything is clipped to the screen; text and sprites only draw
// their set (non-key) pixels.
#ifndef DRAW_H
#define DRAW_H

#include <stdint.h>
#include <string.h>
#include <graphx.h>     // gfx_sprite_t only: no graphx routine is called

#include "pico8_font.h"

// an 8x8 font for characters first...first + count - 1: 8 row bytes each (MSB left) and the advance
// of each; other characters draw nothing and take no room
typedef struct {
    const uint8_t *glyphs;
    const uint8_t *spacing;
    uint8_t first, count;
} font8_t;
extern const font8_t default_font;  // graphx's default font, 'A'-'T' only (the title's logo)

void drawFill(int x, int y, int w, int h, uint8_t colour);
// a 1 px outline of [x, x + w) x [y, y + h)
void drawFrame(int x, int y, int w, int h, uint8_t colour);
// each font pixel scale x scale screen pixels, scale 1 or 2
void drawText(const font8_t *f, const char *s, int x, int y, uint8_t scale, uint8_t colour);
uint24_t textWidth(const font8_t *f, const char *s, uint8_t scale);
// the PICO-8 font (pico8_font.h); both return the x after the text
int pico8Draw(const char *s, int x, int y, uint8_t colour);
int pico8UInt(uint24_t v, uint8_t digits, int x, int y, uint8_t colour);   // at least digits, zero padded
#define pico8Width(s)  (PICO8_ADVANCE * strlen(s))
// a sprite, leaving its pixels of colour key out
void drawSprite(const gfx_sprite_t *sprite, int x, int y, uint8_t key);

#endif
