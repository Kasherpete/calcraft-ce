// The HUD (hud.h).
#include <string.h>
#include <keypadc.h>

#include "colours.h"
#include "crosshair.h"
#include "display.h"
#include "draw.h"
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
    timer_Set(2, 0);
    timer_Enable(2, TIMER_CPU, TIMER_NOINT, TIMER_UP);
}


// "<label>12.3ms" at logical (3, y). One divide, so ~2k cycles
static void drawMs(uint8_t y, const char *label, uint24_t cycles) {
    const uint24_t tenths = cycles / CYCLES_PER_TENTH_MS;
    int x = pico8Draw(label, 3, y, 0x00);
    x = pico8UInt(tenths / 10, 1, x, y, 0x00);
    x = pico8Draw(".", x, y, 0x00);
    x = pico8UInt(tenths % 10, 1, x, y, 0x00);
    pico8Draw("ms", x, y, 0x00);
}


void hudDraw(uint8_t fps, uint24_t voxels, uint24_t frame_cycles) {
    pico8UInt(fps, 2, 3, 3, 0x00);
    pico8UInt(voxels, 1, pico8Draw("v ", 3, 11, 0x00), 11, 0x00);
    drawMs(19, "f ", frame_cycles);
}

// s on a black box at the top right of the frame being drawn (rows within HUD_ROWS)
void hudNote(const char *s) {
    const uint24_t w = pico8Width(s);
    drawFill(GFX_LCD_WIDTH - 3 - w, 2, w + 1, PICO8_HEIGHT + 2, 0x00);
    pico8Draw(s, GFX_LCD_WIDTH - 2 - w, 3, 0x77);
}

// "saving" and a dot stepping along 3 places, top right, drawn into the frame on screen
#define SAVING_X  127
#define SAVING_W  31
void hudSaving(void) {
    static uint8_t step;
    const uint24_t draw = draw_buffer_ctrl;
    setDrawBuffer(screen_buffer_ctrl);
    drawFill(SAVING_X, 2, SAVING_W, PICO8_HEIGHT + 2, 0x00);
    pico8Draw("saving", SAVING_X + 1, 3, 0x77);
    drawFill(SAVING_X + 25 + 2 * step, 7, 1, 1, 0x77);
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
// the hotbar: grass, dirt, stone, cobblestone, oak log, oak planks, bricks, sand, lamp (colours.c,
// blocks[]); then the other blocks
#define E  INV_EMPTY
const inventory_t inventory_default = {
    {3, 2, 6, 5, 4, 9, 8, 15, MAT_LAMP,
     0, 1, 7, 11, 12, 13, 14, E, E,
     E, E, E, E, E, E, E, E, E},
    {0}
};
#undef E
inventory_t inventory;                  // worldOpen sets it
_Static_assert(INV_SLOTS >= MAT_COUNT + ITEM_KINDS, "a new item always finds an empty slot");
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
static uint8_t overlay[OVERLAY_MAX];   // bss: hotbarDraw builds it before hotbarOverlay first reads it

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

// the items (chicken is food[]): G grey, S dark grey, L leaf green
static const char flesh[8][10] = {
    "..KKK....",
    ".KRRRKK..",
    "KRDRLLRK.",
    "KRRLLDRRK",
    ".KDRRRLRK",
    ".KRLDRRK.",
    "..KRRKK..",
    "...KK....",
};
static const char gunpowder[8][10] = {
    ".........",
    "...KK....",
    "..KGSK...",
    "..KSGGK..",
    ".KGGSSGK.",
    ".KSGGGSSK",
    "KGGSSGGGK",
    "KKKKKKKKK",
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

// PICO-8 text in LCD pixels, each font pixel 1 x 2 (as the HUD's looks)
static void text(uint24_t x, uint24_t y, const char *s, uint8_t c) {
    for (; *s; s++, x += PICO8_ADVANCE) {
        const uint8_t *g = pico8Glyph((uint8_t)*s);
        for (uint8_t j = 0; j < PICO8_HEIGHT; j++) {
            for (uint8_t i = 0; i < 3; i++) {
                if (g[j] & (0x40 >> i)) {
                    rect(x + i, y + 2 * j, 1, 2, c);
                }
            }
        }
    }
}

// the outline of the slot at (x, y) and what it holds
static void slot(uint24_t x, uint24_t y, uint8_t item) {
    outline(x, y, HB_SLOT + 2, HB_SLOT + 2, 5);
    if (item < MAT_COUNT) {
        icon(x + 3, y + 3, item);
    }
    if (item < MAT_COUNT || item == INV_EMPTY) {
        return;
    }
    const uint8_t k = item - MAT_COUNT;     // in mob order
    const char (*spr)[10] = k == 0 ? flesh : k == 1 ? gunpowder : food;
    for (uint8_t j = 0; j < 8; j++) {
        for (uint8_t i = 0; i < 9; i++) {
            const char ch = spr[j][i];
            if (ch != '.') {
                rect(x + 2 + 2 * i, y + 3 + 2 * j, 2, 2,
                     ch == 'K' ? 0 : ch == 'R' ? 8 : ch == 'W' ? 7 : ch == 'T' ? 9 :
                     ch == 'D' ? 4 : ch == 'G' ? 6 : ch == 'S' ? 5 : 11);
            }
        }
    }
    const uint8_t n = inventory.count[k];
    const char digits[3] = {n < 10 ? (char)('0' + n) : (char)('0' + n / 10),
                            n < 10 ? '\0' : (char)('0' + n % 10), '\0'};
    const uint24_t tx = x + (n < 10 ? 17 : 13);
    text(tx + 1, y + 11, digits, 0);        // a shadow
    text(tx, y + 10, digits, 7);
}

// a 2 px frame around the slot at (x, y)
static void mark(uint24_t x, uint24_t y, uint8_t c) {
    outline(x - 1, y - 1, HB_SLOT + 4, HB_SLOT + 4, c);
    outline(x, y, HB_SLOT + 2, HB_SLOT + 2, c);
}

// into the frame being drawn, then copied to the one on screen. ~0.5M cycles: only on a change
static void hotbarDraw(void) {
    hb_frame = (uint8_t *)draw_buffer_ctrl;
    for (uint24_t y = 2 * HOTBAR_Y0; y < 2 * HOTBAR_Y1; y++) {
        memset(hb_frame + y * 160 + HOTBAR_XL, 0x00, HOTBAR_XR - HOTBAR_XL);
    }
    buildOverlay();
    for (uint8_t k = 0; k < HOTBAR_SLOTS; k++) {
        slot(HB_X + k * HB_SLOT, HB_Y, hotbar_items[k]);
    }
    mark(HB_X + hotbar_slot * HB_SLOT, HB_Y, 7);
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

// ---- the inventory ----

uint8_t inventoryValid(const inventory_t *v) {
    uint8_t seen[MAT_COUNT + ITEM_KINDS] = {0};
    for (uint8_t i = 0; i < INV_SLOTS; i++) {
        const uint8_t item = v->slot[i];
        if (item == INV_EMPTY) {
            continue;
        }
        if (item >= MAT_COUNT + ITEM_KINDS) {
            return 0;
        }
        if (seen[item]++) {
            return 0;
        }
    }
    for (uint8_t i = 0; i < MAT_COUNT; i++) {
        if (!seen[i]) {
            return 0;
        }
    }
    for (uint8_t k = 0; k < ITEM_KINDS; k++) {
        if (v->count[k] > ITEM_MAX) {
            return 0;
        }
        if (seen[MAT_COUNT + k] != (v->count[k] != 0)) {
            return 0;
        }
    }
    return 1;
}

uint8_t inventoryChanged(void) {
    return memcmp(&inventory, &inventory_default, sizeof inventory) != 0;
}

void inventoryAdd(uint8_t item) {
    uint8_t *n = &inventory.count[item - MAT_COUNT];
    if (*n == 0) {      // the first: the first empty slot (there is one: INV_SLOTS)
        uint8_t i = 0;
        while (inventory.slot[i] != INV_EMPTY) {
            i++;
        }
        inventory.slot[i] = item;
    }
    if (*n < ITEM_MAX) {
        (*n)++;
    }
    hotbar_dirty = 1;
}

// The panel, in LCD pixels: the name of what is under the cursor, two rows of storage, the hotbar.
// Positions 0 .. INV_SLOTS - 1 left to right, top to bottom: slot (position + HOTBAR_SLOTS) % INV_SLOTS
#define INV_X      62                   // even: whole bytes
#define INV_W      196
#define INV_Y      72
#define INV_H      94
#define INV_SLOT_X (INV_X + 7)
_Static_assert(INV_Y + INV_H < HB_ICON_Y, "the panel stays above the hotbar");
_Static_assert(INV_SLOT_X == HB_X && INV_X + INV_W >= INV_SLOT_X + HOTBAR_SLOTS * HB_SLOT + 7, "centred");

static uint24_t slotY(uint8_t pos) {
    const uint8_t row = pos / HOTBAR_SLOTS;
    return INV_Y + 18 + row * HB_SLOT + (row == 2 ? 6 : 0);
}

static uint8_t slotAt(uint8_t pos) {
    return (uint8_t)((pos + HOTBAR_SLOTS) % INV_SLOTS);
}

// cur: the cursor's position; from: the one picked up, INV_SLOTS if none
static void inventoryDraw(uint8_t cur, uint8_t from) {
    static const char *const names[MAT_COUNT + ITEM_KINDS] = {
        "coal block", "obsidian", "dirt", "grass", "oak log", "cobblestone", "stone", "snow",
        "bricks", "oak planks", "torch", "oak leaves", "water", "gravel", "mossy cobble", "sand",
        "rotten flesh", "gunpowder", "raw chicken",
    };
    hotbarDraw();       // the one at the bottom keeps up (it sets hb_frame to the draw buffer)
    for (uint24_t y = INV_Y; y < INV_Y + INV_H; y++) {
        memset(hb_frame + y * 160 + INV_X / 2, 0x00, INV_W / 2);
    }
    outline(INV_X, INV_Y, INV_W, INV_H, 13);
    const uint8_t item = inventory.slot[slotAt(cur)];
    if (item != INV_EMPTY) {
        text(160 - strlen(names[item]) * (PICO8_ADVANCE / 2), INV_Y + 5, names[item], 7);
    }
    for (uint8_t pos = 0; pos < INV_SLOTS; pos++) {
        slot(INV_SLOT_X + pos % HOTBAR_SLOTS * HB_SLOT, slotY(pos), inventory.slot[slotAt(pos)]);
    }
    if (from != INV_SLOTS) {
        mark(INV_SLOT_X + from % HOTBAR_SLOTS * HB_SLOT, slotY(from), 10);
    }
    mark(INV_SLOT_X + cur % HOTBAR_SLOTS * HB_SLOT, slotY(cur), 7);
}

// the arrows (kb_Data[7]: down 1, left 2, right 4, up 8), and:
#define INV_CHOOSE  0x10
#define INV_CLOSE   0x20
static uint8_t inventoryKeys(void) {
    uint8_t k = kb_Data[7] & (kb_Down | kb_Left | kb_Right | kb_Up);
    if ((kb_Data[1] & kb_2nd) || (kb_Data[6] & kb_Enter)) {
        k |= INV_CHOOSE;
    }
    if ((kb_Data[4] & kb_Prgm) || (kb_Data[6] & kb_Clear)) {
        k |= INV_CLOSE;
    }
    return k;
}

void inventoryOpen(void) {
    // both frames show the world as it was; each change is drawn into the back one and swapped
    waitForBufferScan();
    memcpy((void *)draw_buffer_ctrl, (const void *)screen_buffer_ctrl, BUFFER_2 - BUFFER_1);
    uint8_t cur = 2 * HOTBAR_SLOTS + hotbar_slot, from = INV_SLOTS;
    uint8_t last = inventoryKeys(), draw = 1;
    for (;;) {
        if (draw) {
            draw = 0;
            inventoryDraw(cur, from);
            swapBuffer();
            waitForBufferScan();
        }
        const uint8_t keys = inventoryKeys();
        const uint8_t pressed = keys & ~last;
        last = keys;
        if (pressed & INV_CLOSE) {
            break;
        }
        if (!pressed) {
            continue;
        }
        draw = 1;
        if (pressed & kb_Left) {
            cur = cur % HOTBAR_SLOTS ? cur - 1 : cur + HOTBAR_SLOTS - 1;
        }
        if (pressed & kb_Right) {
            cur = cur % HOTBAR_SLOTS == HOTBAR_SLOTS - 1 ? cur - (HOTBAR_SLOTS - 1) : cur + 1;
        }
        if (pressed & kb_Up) {
            cur = (uint8_t)((cur + INV_SLOTS - HOTBAR_SLOTS) % INV_SLOTS);
        }
        if (pressed & kb_Down) {
            cur = (uint8_t)((cur + HOTBAR_SLOTS) % INV_SLOTS);
        }
        if (pressed & INV_CHOOSE) {
            if (from == INV_SLOTS) {
                if (inventory.slot[slotAt(cur)] != INV_EMPTY) {
                    from = cur;
                }
            } else {
                const uint8_t a = slotAt(from), b = slotAt(cur), t = inventory.slot[a];
                inventory.slot[a] = inventory.slot[b];
                inventory.slot[b] = t;
                from = INV_SLOTS;
            }
        }
    }
    while (kb_Data[6] & kb_Clear) {     // or the game would take it and pause
    }
    hotbarRedraw();
}

#pragma clang attribute pop
