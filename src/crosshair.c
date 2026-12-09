// The crosshair (crosshair.h): the PL111 hardware cursor.
#include <string.h>
#include <sys/lcd.h>

#include "crosshair.h"
#include "colours.h"

// Not per-box code: built for size (CLAUDE.md, "Memory")
#pragma clang attribute push (__attribute__((minsize)), apply_to = function)

#ifndef SOFT_CROSSHAIR

// 2 bpp cursor pixels. Four to a byte, the leftmost in bits 7-6; rows of 8 bytes
#define PX_COLOUR   0       // lcd_CrsrPalette0: the material
#define PX_OUTLINE  1       // lcd_CrsrPalette1: black
#define PX_CLEAR    2       // transparent
#define PX_INVERT   3       // the picture under it, inverted
#define SIZE        32      // LCD pixels per side (LCD_CURSOR_SIZE_SMALL)
#define ROW_BYTES   (SIZE / 4)
// only cursor image 0 is used: the other three hold fill.S code (CURSOR_CODE, fill.h)
#define LEFT        (LCD_WIDTH / 2 - SIZE / 2)    // the centre is between LCD columns 159 and 160

static uint32_t timing2;    // lcd_Timing2 before crosshairInit (lcd_CrsrSetup changes it)
static uint8_t  initialized = 0;

static void setPixel(uint8_t *img, uint8_t x, uint8_t y, uint8_t v) {
    uint8_t *b = img + y * ROW_BYTES + (x >> 2);
    const uint8_t shift = (uint8_t)((3 - (x & 3)) * 2);
    *b = (uint8_t)((*b & ~(3 << shift)) | (v << shift));
}

static void fillRect(uint8_t *img, uint8_t x0, uint8_t y0, uint8_t w, uint8_t h, uint8_t v) {
    for (uint8_t y = y0; y < y0 + h; y++) {
        for (uint8_t x = x0; x < x0 + w; x++) {
            setPixel(img, x, y, v);
        }
    }
}

// the swatch at the lower right of the centre: a black outline around the material colour
static void drawSwatch(uint8_t *img) {
    fillRect(img, 21, 21, 8, 8, PX_OUTLINE);
    fillRect(img, 22, 22, 6, 6, PX_COLOUR);
}

// The cursor's registers and image RAM are only ever written, whole, never read back and changed:
// the first version drew the image in the cursor RAM pixel by pixel (read-modify-write), switched
// it on and off with |= / &= on lcd_CrsrCtrl every frame and wrote the Y byte alone, and showed
// nothing on hardware, while a test that builds the image in RAM, copies it and sets the
// registers outright (utils/test/cursor) shows it in the same 4 bpp mode on hardware. Which of
// these differences mattered is not known (CEmu reads them all back as written).
static uint8_t ctrl = 0;        // lcd_CrsrCtrl as last written: bit 0 on
static uint8_t shown_denied = 0;    // the image holds the X
static uint8_t swatch = 1;          // a block is selected
static uint8_t row = CROSSHAIR_CENTRE;
static uint8_t progress = 0;        // crosshairProgress

// The position written after the control: the PL111 appears to take cursor control changes only
// when its position is written (on hardware it showed, and the X went away, only once moved)
static void writeCtrl(void) {
    lcd_CrsrCtrl = ctrl;
    lcd_CrsrSetPosition(LEFT, row - SIZE / 2);      // X too, every time (as the test)
}

// The image: the plus, or the X of a refused edit, each with the swatch. Built in RAM, then copied
static void drawImage(uint8_t denied) {
    uint8_t img[SIZE * ROW_BYTES];
    memset(img, 0xaa, sizeof img);              // PX_CLEAR in all four pixels of each byte
    if (denied) {
        // the X: two diagonals, 2 pixels thick
        for (uint8_t i = 0; i < 14; i++) {
            fillRect(img, (uint8_t)(9 + i), (uint8_t)(9 + i), 2, 1, PX_INVERT);
            fillRect(img, (uint8_t)(21 - i), (uint8_t)(9 + i), 2, 1, PX_INVERT);
        }
    } else {
        // the plus: arms 8 LCD pixels long and 2 thick (one logical pixel), around the centre
        // point (16, 16) of the image, which lies between pixels
        fillRect(img, 8, 15, 16, 2, PX_INVERT);
        fillRect(img, 15, 8, 2, 7, PX_INVERT);
        fillRect(img, 15, 17, 2, 7, PX_INVERT);
    }
    if (swatch) {
        drawSwatch(img);
    }
    if (progress) {
        // left of the swatch, as low (the swatch's static assert in hud.c holds): black, the
        // done part inverting what is under it, 2 LCD pixels a step
        fillRect(img, 6, 24, 14, 4, PX_OUTLINE);
        fillRect(img, 7, 25, (uint8_t)(2 * progress), 2, PX_INVERT);
    }
    memcpy(lcd_CrsrImage, img, sizeof img);
}

void crosshairInit(void) {
    timing2 = lcd_Timing2;
    lcd_CrsrSetup();
    lcd_CrsrConfig = LCD_CURSOR_SIZE_SMALL;
    drawImage(0);
    shown_denied = 0;

    lcd_CrsrPalette1 = 0x000000;
    ctrl = 0;                                   // hidden
    crosshairSetRow(CROSSHAIR_CENTRE);
    crosshairSetMaterial(0);
    initialized = 1;
}

void crosshairShow(uint8_t on) {
    const uint8_t c = (uint8_t)((ctrl & ~1) | (on ? 1 : 0));
    if (c != ctrl) {
        ctrl = c;
        writeCtrl();
    }
}

void crosshairSetRow(uint8_t r) {
    row = r;
    writeCtrl();
}

// the average of the two colours of material m's top, from the daylight palette (1555: red in bits
// 14-10, green in 9-5 with its low bit in 15, blue in 4-0) as the cursor palette's 0x00BBGGRR
void crosshairSetMaterial(uint8_t m) {
    const uint8_t has = m < MAT_COUNT;
    if (has != swatch) {
        swatch = has;
        drawImage(shown_denied);
        writeCtrl();
    }
    if (!has) {
        return;
    }
    const uint8_t top = blocks[m][MAT_TOP];
    uint24_t r = 0, g = 0, b = 0;
    for (uint8_t i = 0; i < 2; i++) {
        const uint8_t c = i ? top >> 4 : top & 0x0f;
        const uint16_t w = (uint16_t)(palette[2 * c] | palette[2 * c + 1] << 8);
        const uint8_t r5 = (w >> 10) & 31, b5 = w & 31;
        const uint8_t g6 = (uint8_t)(((w >> 5) & 31) << 1 | w >> 15);
        r += (uint8_t)(r5 << 3 | r5 >> 2);
        g += (uint8_t)(g6 << 2 | g6 >> 4);
        b += (uint8_t)(b5 << 3 | b5 >> 2);
    }
    lcd_CrsrPalette0 = (b / 2) << 16 | (g / 2) << 8 | r / 2;
}

void crosshairDenied(uint8_t on) {
    if (on != shown_denied) {
        shown_denied = on;
        drawImage(on);
        writeCtrl();
    }
}

void crosshairProgress(uint8_t n) {
    if (n != progress) {
        progress = n;
        drawImage(shown_denied);
        writeCtrl();
    }
}

void crosshairEnd(void) {
    if (initialized) {
        ctrl = 0;
        writeCtrl();
        lcd_Timing2 = timing2;
        initialized = 0;
    }
}

#else   // SOFT_CROSSHAIR (make emu): drawn into the frame by crosshairDraw

#include "display.h"

static uint8_t shown = 0, denied = 0, row = CROSSHAIR_CENTRE, colour = 0;

void crosshairInit(void) {}
void crosshairEnd(void) {}
void crosshairShow(uint8_t on) { shown = on; }
void crosshairSetRow(uint8_t r) { row = r; }
static uint8_t swatch = 1;
void crosshairSetMaterial(uint8_t m) {
    swatch = m < MAT_COUNT;
    if (swatch) {
        colour = blocks[m][MAT_TOP];
    }
}
void crosshairDenied(uint8_t on) { denied = on; }
static uint8_t progress = 0;
void crosshairProgress(uint8_t n) { progress = n; }

// logical pixel (x, y) relative to the centre, both LCD rows; rows off screen are skipped
static void put(uint8_t *buf, int8_t x, int8_t y, uint8_t v, uint8_t invert) {
    const int24_t ly = ((row - 1) >> 1) + y;
    if (ly < 0 || ly >= GFX_LCD_HEIGHT) {
        return;
    }
    uint8_t *p = buf + ly * 2 * GFX_LCD_WIDTH + GFX_LCD_WIDTH / 2 + x;
    p[0] = invert ? p[0] ^ 0xff : v;
    p[GFX_LCD_WIDTH] = p[0];
}

void crosshairDraw(void) {
    if (!shown) {
        return;
    }
    uint8_t *buf = (uint8_t *)draw_buffer_ctrl;
    // as the hardware image, in logical pixels (2x2 LCD): arms 4 long, swatch 4x4 at the lower right
    for (int8_t i = -4; i < 4; i++) {
        if (denied) {
            put(buf, i, i, 0, 1);
            put(buf, (int8_t)(-1 - i), i, 0, 1);
        } else {
            put(buf, i, 0, 0, 1);
            if (i != 0 && i != -1) {
                put(buf, -1, i, 0, 1);
                put(buf, 0, i, 0, 1);
            }
        }
    }
    for (int8_t i = 0; progress && i < 6; i++) {
        put(buf, (int8_t)(i - 7), 5, 0, i < progress);     // the bar: inverted where done, else black
    }
    for (int8_t y = 2; swatch && y < 7; y++) {
        for (int8_t x = 2; x < 7; x++) {
            put(buf, x, y, (x == 2 || x == 6 || y == 2 || y == 6) ? 0x00 : colour, 0);
        }
    }
}

#endif

#pragma clang attribute pop
