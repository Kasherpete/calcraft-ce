// 2D drawing (draw.h).
#include "display.h"
#include "draw.h"
#include "default_font.h"

// Not per-box code: built for size (CLAUDE.md, "Memory")
#pragma clang attribute push (__attribute__((minsize)), apply_to = function)

#define ROW_BYTES  (2 * GFX_LCD_WIDTH)      // a logical row is two LCD rows

const font8_t default_font = {default_glyphs, default_spacing, DEFAULT_FIRST, DEFAULT_COUNT};

// logical row y of the draw buffer
static uint8_t *rowAt(unsigned y) {   // y < GFX_LCD_HEIGHT
    const uint24_t o = (uint24_t)y << 6;
    return (uint8_t *)draw_buffer_ctrl + o + (o << 2);
}

void drawFill(int x, int y, int w, int h, uint8_t colour) {
    int x1 = x + w, y1 = y + h;
    if (x < 0) {
        x = 0;
    }
    if (y < 0) {
        y = 0;
    }
    if (x1 > GFX_LCD_WIDTH) {
        x1 = GFX_LCD_WIDTH;
    }
    if (y1 > GFX_LCD_HEIGHT) {
        y1 = GFX_LCD_HEIGHT;
    }
    if (x >= x1 || y >= y1) {
        return;
    }
    uint8_t *row = rowAt(y) + x;
    for (; y < y1; y++, row += ROW_BYTES) {
        memset(row, colour, x1 - x);
    }
}

void drawFrame(int x, int y, int w, int h, uint8_t colour) {
    drawFill(x, y, w, 1, colour);
    drawFill(x, y + h - 1, w, 1, colour);
    drawFill(x, y + 1, 1, h - 2, colour);
    drawFill(x + w - 1, y + 1, 1, h - 2, colour);
}

// h row bytes of bits (MSB left), each set bit scale x scale pixels at (x, y) on, clipped pixel by
// pixel: the slow path, for text partly off the screen
static void bitsClipped(const uint8_t *bits, uint8_t h, int x, int y, uint8_t scale, uint8_t colour) {
    for (; h != 0; h--, bits++) {
        for (uint8_t sy = 0; sy < scale; sy++, y++) {
            if ((unsigned)y >= GFX_LCD_HEIGHT) {
                continue;
            }
            uint8_t *const row = rowAt(y);
            int px = x;
            for (uint8_t b = *bits; b; b <<= 1, px += scale) {
                if (b & 0x80) {
                    for (uint8_t sx = 0; sx < scale; sx++) {
                        if ((unsigned)(px + sx) < GFX_LCD_WIDTH) {
                            row[px + sx] = colour;
                        }
                    }
                }
            }
        }
    }
}

// a glyph of 8 rows on the screen at dst, scale 2: each row byte widened to two and doubled, then
// drawn as two scale 1 halves
static void bits2(uint8_t *dst, const uint8_t *bits, uint8_t colour) {
    static const uint8_t wide[16] = {
        0x00, 0x03, 0x0c, 0x0f, 0x30, 0x33, 0x3c, 0x3f, 0xc0, 0xc3, 0xcc, 0xcf, 0xf0, 0xf3, 0xfc, 0xff
    };
    uint8_t left[16], right[16];
    for (uint8_t i = 0; i < 16; i += 2, bits++) {
        left[i] = left[i + 1] = wide[*bits >> 4];
        right[i] = right[i + 1] = wide[*bits & 0x0f];
    }
    glyphBits(dst, left, 16, colour);
    glyphBits(dst + 8, right, 16, colour);
}

// scale is 1 or 2. A glyph never draws past its advance, so the string is on the screen when its
// width is: then each glyph is one glyphBits call
void drawText(const font8_t *f, const char *s, int x, int y, uint8_t scale, uint8_t colour) {
    if (x >= 0 && y >= 0 && y + 8 * scale <= GFX_LCD_HEIGHT && x + textWidth(f, s, scale) <= GFX_LCD_WIDTH) {
        uint8_t *dst = rowAt(y) + x;
        for (; *s; s++) {
            const uint8_t c = (uint8_t)*s - f->first;
            if (c >= f->count) {
                continue;
            }
            const uint8_t *const g = f->glyphs + 8 * c;
            uint8_t w = f->spacing[c];
            if (scale == 1) {
                glyphBits(dst, g, 8, colour);
            } else {
                bits2(dst, g, colour);
                w += w;
            }
            dst += w;
        }
        return;
    }
    for (; *s; s++) {
        const uint8_t c = (uint8_t)*s - f->first;
        if (c >= f->count) {
            continue;
        }
        bitsClipped(f->glyphs + 8 * c, 8, x, y, scale, colour);
        x += f->spacing[c] * scale;
    }
}

uint24_t textWidth(const font8_t *f, const char *s, uint8_t scale) {
    uint24_t w = 0;
    for (; *s; s++) {
        const uint8_t c = (uint8_t)*s - f->first;
        if (c < f->count) {
            w += f->spacing[c];
        }
    }
    return w * scale;
}

int pico8Draw(const char *s, int x, int y, uint8_t colour) {
    const uint24_t n = strlen(s);
    const uint8_t inside = x >= 0 && y >= 0 && y + PICO8_HEIGHT <= GFX_LCD_HEIGHT &&
                           x + PICO8_ADVANCE * n <= GFX_LCD_WIDTH;
    uint8_t *dst = inside ? rowAt(y) + x : NULL;
    for (; *s; s++, x += PICO8_ADVANCE) {
        uint8_t c = (uint8_t)*s;
        if (c < ' ' || c > 127) {
            c = '?';
        }
        if (inside) {
            glyphBits(dst, pico8Glyph(c), PICO8_HEIGHT, colour);
            dst += PICO8_ADVANCE;
        } else {
            bitsClipped(pico8Glyph(c), PICO8_HEIGHT, x, y, 1, colour);
        }
    }
    return x;
}

int pico8UInt(uint24_t v, uint8_t digits, int x, int y, uint8_t colour) {
    char text[9];
    char *p = text + sizeof text - 1;
    *p = '\0';
    do {
        *--p = (char)('0' + v % 10);
        v /= 10;
    } while ((v || text + sizeof text - 1 - p < digits) && p > text);
    return pico8Draw(p, x, y, colour);
}

void drawSprite(const gfx_sprite_t *sprite, int x, int y, uint8_t key) {
    // the columns on the screen, once
    const int u0 = x < 0 ? -x : 0;
    const int u1 = x + sprite->width > GFX_LCD_WIDTH ? GFX_LCD_WIDTH - x : sprite->width;
    if (u0 >= u1) {
        return;
    }
    const uint8_t *src = sprite->data;
    for (uint8_t v = 0; v < sprite->height; v++, y++, src += sprite->width) {
        if ((unsigned)y >= GFX_LCD_HEIGHT) {
            continue;
        }
        uint8_t *const row = rowAt(y) + x;
        for (int u = u0; u < u1; u++) {
            const uint8_t p = src[u];
            if (p != key) {
                row[u] = p;
            }
        }
    }
}

#pragma clang attribute pop
