// The crosshair (crosshair.h): the PL111 hardware cursor.
#include <string.h>
#include <sys/lcd.h>

#include "crosshair.h"

// Not per-box code: built for size (CLAUDE.md, "Memory")
#pragma clang attribute push (__attribute__((minsize)), apply_to = function)

// 2 bpp cursor pixels. Four to a byte, the leftmost in bits 7-6; rows of 8 bytes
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

// The cursor's registers and image RAM are only ever written, whole, never read back and changed:
// the first version drew the image in the cursor RAM pixel by pixel (read-modify-write), switched
// it on and off with |= / &= on lcd_CrsrCtrl every frame and wrote the Y byte alone, and showed
// nothing on hardware, while a test that builds the image in RAM, copies it and sets the
// registers outright (utils/test/cursor) shows it in the same 4 bpp mode on hardware. Which of
// these differences mattered is not known (CEmu reads them all back as written).
static uint8_t ctrl = 0;        // lcd_CrsrCtrl as last written: bit 0 on
static uint8_t shown_denied = 0;    // the image holds the X
static uint8_t row = CROSSHAIR_CENTRE;
static uint8_t progress = 0;        // crosshairProgress

// The position written after the control: the PL111 appears to take cursor control changes only
// when its position is written (on hardware it showed, and the X went away, only once moved)
static void writeCtrl(void) {
    lcd_CrsrCtrl = ctrl;
    lcd_CrsrSetPosition(LEFT, row - SIZE / 2);      // X too, every time (as the test)
}

// The image: the plus, or the X of a refused edit. Built in RAM, then copied
static void drawImage(uint8_t denied) {
    uint8_t img[SIZE * ROW_BYTES];
    memset(img, PX_CLEAR * 0x55, sizeof img);   // PX_CLEAR in all four pixels of each byte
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
    if (progress) {
        // below the plus, to row +12 (the static assert in hud.c): black, the
        // done part inverting what is under it, 2 LCD pixels a step
        fillRect(img, 9, 24, 14, 4, PX_OUTLINE);
        fillRect(img, 10, 25, (uint8_t)(2 * progress), 2, PX_INVERT);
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

#pragma clang attribute pop
