// The HUD (hud.h).
#include <fontlibc.h>
#include <graphx.h>

#include <string.h>

#include "colours.h"
#include "crosshair.h"
#include "display.h"
#include "engine.h"
#include "fill.h"
#include "hud.h"
#include "pico8_font.h"

// Not per-box code: built for size (CLAUDE.md, "Memory"). Saves ~15 KB of RAM over -O3 inlining
#pragma clang attribute push (__attribute__((minsize)), apply_to = function)

uint8_t hud_shown = 0;

#ifdef PROFILE
uint24_t prof_sorts, prof_loads, prof_chunks, prof_records, prof_occluded;
uint32_t prof_sort_cycles, prof_load_cycles, prof_cull_cycles, prof_proj_cycles, prof_fill_cycles, prof_occ_cycles;
#endif


#define CYCLES_PER_TENTH_MS 4800

void hudInit(void) {
    fontlib_SetFont(PICO8_FONT, 0);
    fontlib_SetTransparency(true);
    fontlib_SetWindowFullScreen();
    fontlib_SetColors(0x00, 0xff);

    timer_Set(2, 0);
    timer_Enable(2, TIMER_CPU, TIMER_NOINT, TIMER_UP);
}


// "<label>12.3ms" at logical (3, y). One divide, so ~2k cycles
static void drawMs(uint8_t y, const char *label, uint24_t cycles) {
    const uint24_t tenths = cycles / CYCLES_PER_TENTH_MS;
    fontlib_SetCursorPosition(3, y);
    fontlib_DrawString(label);
    fontlib_DrawUInt(tenths / 10, 1);
    fontlib_DrawGlyph('.');
    fontlib_DrawUInt(tenths % 10, 1);
    fontlib_DrawString("ms");
}


void hudDraw(uint8_t fps, uint24_t voxels, uint24_t frame_cycles) {
    fontlib_SetColors(0x00, 0xff);      // the title screen draws in other colours
    fontlib_SetCursorPosition(3, 3);
    fontlib_DrawUInt(fps, 2);
    fontlib_SetCursorPosition(3, 11);
    fontlib_DrawString("v ");
    fontlib_DrawUInt(voxels, 1);
    drawMs(19, "f ", frame_cycles);
}

// s on a black box at the top right of the frame being drawn (rows within HUD_ROWS)
void hudNote(const char *s) {
    const uint24_t w = fontlib_GetStringWidth(s);
    gfx_SetColor(0x00);
    gfx_FillRectangle(GFX_LCD_WIDTH - 3 - w, 2, w + 1, PICO8_HEIGHT + 2);
    fontlib_SetColors(0x77, 0x00);
    fontlib_SetCursorPosition(GFX_LCD_WIDTH - 2 - w, 3);
    fontlib_DrawString(s);
}

// "saving" and a dot stepping along 3 places, top right, drawn into the frame on screen
#define SAVING_X  127
#define SAVING_W  31
void hudSaving(void) {
    static uint8_t step;
    const uint24_t draw = draw_buffer_ctrl;
    setDrawBuffer(screen_buffer_ctrl);
    gfx_SetColor(0x00);
    gfx_FillRectangle(SAVING_X, 2, SAVING_W, PICO8_HEIGHT + 2);
    fontlib_SetColors(0x77, 0x00);
    fontlib_SetCursorPosition(SAVING_X + 1, 3);
    fontlib_DrawString("saving");
    gfx_SetColor(0x77);
    gfx_FillRectangle(SAVING_X + 25 + 2 * step, 7, 1, 1);
    step = step == 2 ? 0 : step + 1;
    deinterlaceRows((uint8_t *)screen_buffer_ctrl + SAVING_X, SAVING_W);
    setDrawBuffer(draw);
}

// ---- the hotbar (hud.h, fill.h) ----
// In LCD pixels (4bpp: 160 bytes a row, two pixels a byte). The slots are drawn into both frames
// only when they change: fill.S never writes over them while hotbar_on. The hearts and hunger lie
// over the world, so they are copied into every frame (hotbarOverlay) from a list of opaque runs
// and part-transparent bytes (overlayDraw, deinterlace.S) built with the slots

uint8_t hotbar_on = 0;
uint8_t hotbar_slot = 0;
uint8_t hud_health = 20;
uint8_t hud_hunger = 20;
// grass, dirt, stone, cobblestone, oak log, oak planks, bricks, sand, lamp (colours.c, blocks[])
const uint8_t hotbar_items[HOTBAR_SLOTS] = {3, 2, 6, 5, 4, 9, 8, 15, MAT_LAMP};
static uint8_t hotbar_dirty = 1;

#define HB_SLOT    20                                       // slot pitch, LCD pixels
#define HB_X       ((320 - HOTBAR_SLOTS * HB_SLOT - 2) / 2) // left edge of the slots
#define HB_Y       213
#define HB_ICON_Y  (HB_Y - 11)                              // hearts and hunger: 8 rows
#define HB_ICON_W  8
#define HB_FOOD_X  (HB_X + HOTBAR_SLOTS * HB_SLOT + 2 - 10 * HB_ICON_W)
_Static_assert(HB_X - 1 >= 2 * HOTBAR_XL && HB_X + HOTBAR_SLOTS * HB_SLOT + 3 <= 2 * HOTBAR_XR &&
               HB_Y - 1 >= 2 * HOTBAR_Y0 && HB_Y + HB_SLOT + 3 <= 2 * HOTBAR_Y1,
               "the slots must lie in the rows fill.S leaves alone");
_Static_assert(HB_ICON_Y + 8 <= 2 * HOTBAR_Y0 && HB_X >= 2 && HB_FOOD_X + 10 * HB_ICON_W < 320,
               "the hearts and hunger lie over the world above the slots, in the frame");
_Static_assert(CROSSHAIR_MAX + 12 < HB_ICON_Y, "the crosshair and its swatch stay above the hotbar");

// the overlay list (overlayDraw): ~1.2 KB for this layout (the same for any value: only colours
// change). buildOverlay stops short rather than overrun it
#define OVERLAY_MAX  1280
static uint8_t overlay[OVERLAY_MAX] = {0, 0x80};

static const char cube[16][17] = {
    "......TTTT......",
    "....TTTTTTTT....",
    "..TTTTTTTTTTTT..",
    "TTTTTTTTTTTTTTTT",
    "TTTTTTTTTTTTTTTT",
    "XXTTTTTTTTTTTTZZ",
    "XXXXTTTTTTTTZZZZ",
    "XXXXXXTTTTZZZZZZ",
    "XXXXXXXXZZZZZZZZ",
    "XXXXXXXXZZZZZZZZ",
    "XXXXXXXXZZZZZZZZ",
    "XXXXXXXXZZZZZZZZ",
    ".XXXXXXXZZZZZZZ.",
    "...XXXXXZZZZZ...",
    ".....XXXZZZ.....",
    ".......XZ.......",
};
// K black, R red, W white, T tan, D brown; empty: all but K dark grey
static const char heart[8][10] = {
    "..KK.KK..",
    ".KRWKRRK.",
    "KRWRRRRRK",
    "KRRRRRRRK",
    ".KRRRRRK.",
    "..KRRRK..",
    "...KRK...",
    "....K....",
};
static const char food[8][10] = {
    "....KKK..",
    "...KTTTK.",
    "..KTTTTDK",
    "..KTTTDDK",
    "..KDDDDK.",
    ".KWKKKK..",
    "KWWK.....",
    ".KK......",
};

static uint8_t *hb_frame;

// LCD pixel (x, y): the left pixel of a byte is its low nibble
static void put(uint24_t x, uint24_t y, uint8_t c) {
    uint8_t *p = hb_frame + y * 160 + (x >> 1);
    *p = (x & 1) ? (uint8_t)((*p & 0x0f) | c << 4) : (uint8_t)((*p & 0xf0) | c);
}

static void rect(uint24_t x, uint24_t y, uint24_t w, uint24_t h, uint8_t c) {
    for (uint24_t j = y; j < y + h; j++) {
        for (uint24_t i = x; i < x + w; i++) {
            put(i, j, c);
        }
    }
}

// a frame of thickness 1 around the w x h box at (x, y)
static void outline(uint24_t x, uint24_t y, uint24_t w, uint24_t h, uint8_t c) {
    rect(x, y, w, 1, c);
    rect(x, y + h - 1, w, 1, c);
    rect(x, y + 1, 1, h - 2, c);
    rect(x + w - 1, y + 1, 1, h - 2, c);
}

// the colour of pixel i (0 .. 80) of row j of the 10 icons of a value in half icons (0 .. 20),
// 0xff: none. Icons are 9 wide every 8: a later one is drawn over the last column of the one before
static uint8_t meterPixel(const char (*spr)[10], uint8_t value, uint8_t j, uint24_t i) {
    uint8_t k = (uint8_t)(i / HB_ICON_W), x = (uint8_t)(i % HB_ICON_W);
    if (k == 10 || spr[j][x] == '.') {
        if (x != 0 || k == 0 || spr[j][8] == '.') {
            return 0xff;
        }
        k--;
        x = 8;
    }
    const char ch = spr[j][x];
    // full, or the left half of a half one
    const uint8_t full = value >= 2 * k + 2 || (value == 2 * k + 1 && x < 5);
    return ch == 'K' ? 0 : !full ? 5 : ch == 'R' ? 8 : ch == 'W' ? 7 : ch == 'T' ? 9 : 4;
}

// the overlay list for the hearts and the hunger (see overlayDraw), from the first byte of LCD
// row HB_ICON_Y. Opaque bytes go in runs; a byte with one transparent pixel is masked
static void buildOverlay(void) {
    uint8_t *o = overlay;
    uint24_t skip = 0;
    for (uint8_t j = 0; j < 8; j++) {
        uint8_t *run = NULL;        // the length byte of the run being added to
        for (uint8_t b = 0; b < 160; b++) {
            uint8_t px[2];
            for (uint8_t h = 0; h < 2; h++) {
                const uint24_t x = 2 * b + h;
                px[h] = x >= HB_X && x < HB_X + 10 * HB_ICON_W + 1 ? meterPixel(heart, hud_health, j, x - HB_X)
                      : x >= HB_FOOD_X && x < HB_FOOD_X + 10 * HB_ICON_W + 1 ? meterPixel(food, hud_hunger, j, x - HB_FOOD_X)
                      : 0xff;
            }
            if (px[0] == 0xff && px[1] == 0xff) {
                run = NULL;
                skip++;
                continue;
            }
            // shortcut: skip only holds a byte, so a gap of 256 or more ends the list early (this
            // layout has at most ~70); a full list ends early too: icons missing, nothing overrun
            if (skip > 255 || o > overlay + OVERLAY_MAX - 7) {     // room for an entry and the end
                goto end;
            }
            if (px[0] != 0xff && px[1] != 0xff) {
                if (run && *run < 127) {
                    (*run)++;
                } else {
                    *o++ = (uint8_t)skip;
                    run = o;
                    *o++ = 1;
                    skip = 0;
                }
                *o++ = (uint8_t)(px[0] | px[1] << 4);   // the left pixel is the low nibble
            } else {
                run = NULL;
                *o++ = (uint8_t)skip;
                *o++ = 0;
                *o++ = px[0] == 0xff ? 0x0f : 0xf0;     // keep the transparent pixel
                *o++ = px[0] == 0xff ? (uint8_t)(px[1] << 4) : px[0];
                skip = 0;
            }
        }
    }
end:
    *o++ = 0;
    *o = 0x80;
}

// a block of material m: its top, x side and z side bytes, checkerboarded as fill.S draws them
static void icon(uint24_t x, uint24_t y, uint8_t m) {
    for (uint8_t j = 0; j < 16; j++) {
        for (uint8_t i = 0; i < 16; i++) {
            const char ch = cube[j][i];
            if (ch == '.') {
                continue;
            }
            const uint8_t b = blocks[m][ch == 'T' ? MAT_TOP : ch == 'X' ? MAT_XSIDE : MAT_ZSIDE];
            put(x + i, y + j, ((x + i + ((y + j) >> 1)) & 1) ? b >> 4 : b & 0x0f);
        }
    }
}

// into the frame being drawn, then copied to the one on screen. ~0.5M cycles: only on a change
static void hotbarDraw(void) {
    hb_frame = (uint8_t *)draw_buffer_ctrl;
    for (uint24_t y = 2 * HOTBAR_Y0; y < 2 * HOTBAR_Y1; y++) {
        memset(hb_frame + y * 160 + HOTBAR_XL, 0x00, HOTBAR_XR - HOTBAR_XL);
    }
    buildOverlay();
    for (uint8_t k = 0; k < HOTBAR_SLOTS; k++) {
        outline(HB_X + k * HB_SLOT, HB_Y, HB_SLOT + 2, HB_SLOT + 2, 5);
        icon(HB_X + k * HB_SLOT + 3, HB_Y + 3, hotbar_items[k]);
    }
    const uint24_t sx = HB_X + hotbar_slot * HB_SLOT;
    outline(sx - 1, HB_Y - 1, HB_SLOT + 4, HB_SLOT + 4, 7);
    outline(sx, HB_Y, HB_SLOT + 2, HB_SLOT + 2, 7);
    uint8_t *screen = (uint8_t *)screen_buffer_ctrl;
    for (uint24_t o = 2 * HOTBAR_Y0 * 160 + HOTBAR_XL; o < 2 * HOTBAR_Y1 * 160; o += 160) {
        memcpy(screen + o, hb_frame + o, HOTBAR_XR - HOTBAR_XL);
    }
}

void hotbarShow(uint8_t on) {
    if (on != hotbar_on) {
        hotbar_on = on;
        hotbar_dirty = 1;
    }
    if (on && hotbar_dirty) {
        hotbar_dirty = 0;
        hotbarDraw();
    }
}

void hotbarOverlay(void) {
    if (hotbar_on) {
        overlayDraw((uint8_t *)draw_buffer_ctrl + HB_ICON_Y * 160, overlay);
    }
}

void hotbarRedraw(void) {
    hotbar_dirty = 1;
}

void hotbarSelect(uint8_t slot) {
    hotbar_slot = slot;
    hotbar_dirty = 1;
}

#pragma clang attribute pop
