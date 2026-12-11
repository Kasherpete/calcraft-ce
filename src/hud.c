// The HUD (hud.h).
#include <string.h>
#include <keypadc.h>
#include <time.h>

#include "colours.h"
#include "crosshair.h"
#include "display.h"
#include "draw.h"
#include "edit.h"
#include "engine.h"
#include "fill.h"
#include "hud.h"
#include "pico8_font.h"
#include "player.h"
#include "world.h"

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

const char *hud_note = NULL;
uint24_t hud_note_time = 0;

const char *const ach_name[ACH_IDS] = {
    "monster hunter", "defused", "fresh meat", "hot food", "charcoal burner", "glassmaker",
    "demolition",
    [ACH_TORCH] = "light it up", [ACH_EAT] = "well fed", [ACH_FUSE] = "fuse lit",
    [ACH_BLAST] = "still standing", [ACH_EXPLORE] = "explorer",
};
const char *const ach_how[ACH_IDS] = {
    "kill a zombie", "kill a creeper", "kill a chicken", "cook a chicken", "smelt a log",
    "smelt sand", "find gunpowder",
    [ACH_TORCH] = "place a torch", [ACH_EAT] = "eat cooked chicken", [ACH_FUSE] = "light tnt",
    [ACH_BLAST] = "live through a blast", [ACH_EXPLORE] = "go 128 blocks from spawn",
};

static const uint8_t bit8[8] = {1, 2, 4, 8, 16, 32, 64, 128};

uint8_t achieved(uint8_t a) {
    return inventory.achieved[a >> 3] & bit8[a & 7];
}

void achieve(uint8_t a) {
    static char text[13 + 16];
    if (!achieved(a)) {
        inventory.achieved[a >> 3] |= bit8[a & 7];
        strcpy(text, "achievement: ");
        strcpy(text + 13, ach_name[a]);
        hud_note = text;
        hud_note_time = NOTE_TICKS;
    }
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
// and part-transparent bytes (overlayDraw, deinterlace.S), rebuilt when their values change

uint8_t hotbar_on = 0;
uint8_t hotbar_slot = 0;
uint8_t hud_health = HEALTH_MAX;
uint8_t hud_hunger = 20;
// the hotbar: grass, dirt, stone, cobblestone, oak log, oak planks, bricks, sand, lamp (colours.c,
// blocks[]); then the other blocks
#define E  INV_EMPTY
const inventory_t inventory_default = {
    {3, 2, 6, 5, 4, 9, 8, 15, MAT_LAMP,
     1, 7, 11, 12, 14, E, E, E, E,
     E, E, E, E, E, E, E, E, E,
     E, E, E},
    {0}, 0, 0, 0, FUR_NONE, {0}
};
#undef E
inventory_t inventory;                  // worldOpen sets it
_Static_assert(INV_SLOTS >= MAT_COUNT + ITEM_KINDS, "a new item always finds an empty slot");
static uint8_t hotbar_dirty = 1;
static uint24_t name_time;              // ticks left of the selected item's name over the hotbar

static const char *const names[MAT_COUNT + ITEM_KINDS] = {
    "tnt", "obsidian", "dirt", "grass", "oak log", "cobblestone", "stone", "snow",
    "bricks", "oak planks", "torch", "oak leaves", "water", "glass", "furnace", "sand",
    "rotten flesh", "gunpowder", "raw chicken", "cooked chicken", "charcoal",
};

#define HB_SLOT    20                                       // slot pitch, LCD pixels
#define HB_X       ((320 - HOTBAR_SLOTS * HB_SLOT - 2) / 2) // left edge of the slots
#define HB_Y       213
#define HB_ICON_Y  (HB_Y - 11)                              // hearts and hunger: 8 rows
#define HB_ICON_W  8
#define HB_FOOD_X  (HB_X + HOTBAR_SLOTS * HB_SLOT + 2 - 10 * HB_ICON_W)
_Static_assert(HB_X - 1 >= 2 * HOTBAR_XL && HB_X + HOTBAR_SLOTS * HB_SLOT + 3 <= 2 * HOTBAR_XR &&
               HB_Y - 1 >= 2 * HOTBAR_Y0 && HB_Y + HB_SLOT + 3 <= 2 * HOTBAR_Y1,
               "the slots must lie in the rows fill.S leaves alone");
_Static_assert(HB_X % 2 == 1, "block icons start on a whole byte (slot x + 3)");
_Static_assert(HB_ICON_Y + 8 <= 2 * HOTBAR_Y0 && HB_X >= 2 && HB_FOOD_X + 10 * HB_ICON_W < 320,
               "the hearts and hunger lie over the world above the slots, in the frame");
_Static_assert(CROSSHAIR_MAX + 12 < HB_ICON_Y, "the crosshair and its breaking bar stay above the hotbar");

// the overlay list (overlayDraw): ~1.2 KB for this layout (the same for any value: only colours
// change). buildOverlay stops short rather than overrun it
#define OVERLAY_MAX  1280
static uint8_t overlay[OVERLAY_MAX];   // bss: hotbarOverlay builds it

// 0 outside, 1 top, 2 x side, 3 z side
static const char cube[16][17] = {
    "0000001111000000",
    "0000111111110000",
    "0011111111111100",
    "1111111111111111",
    "1111111111111111",
    "2211111111111133",
    "2222111111113333",
    "2222221111333333",
    "2222222233333333",
    "2222222233333333",
    "2222222233333333",
    "2222222233333333",
    "0222222233333330",
    "0002222233333000",
    "0000022233300000",
    "0000000230000000",
};
// the cube again, 4 TNT's letters (white), 5 the furnace's vent and door (black)
static const char tnt_cube[16][17] = {
    "0000001111000000",
    "0000111111110000",
    "0011111111111100",
    "1111111111111111",
    "1111111111111111",
    "2211111111111133",
    "2222111111113333",
    "2222221111333333",
    "2244424234344433",
    "2224224434334333",
    "2224224244334333",
    "2224224234334333",
    "0224224234334330",
    "0002222233333000",
    "0000022233300000",
    "0000000230000000",
};
static const char furnace_cube[16][17] = {
    "0000001111000000",
    "0000111111110000",
    "0011111111111100",
    "1111111111111111",
    "1111111111111111",
    "2211111111111133",
    "2222111111113333",
    "2222221111555533",
    "2222222233555533",
    "2222222233333333",
    "2222222233555533",
    "2222222233555533",
    "0222222233555530",
    "0002222233333000",
    "0000022233300000",
    "0000000230000000",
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

// the items (cooked chicken is food[]): G grey, S dark grey, L leaf green, P pale (sand)
static const char charcoal[8][10] = {
    ".........",
    "...KKK...",
    "..KSSSK..",
    ".KSKSSSK.",
    ".KSSSKSK.",
    ".KSSKSSK.",
    "..KSSSK..",
    "...KKK...",
};
static const char chicken[8][10] = {
    "....KKK..",
    "...KPPPK.",
    "..KPPPPRK",
    "..KPPPRRK",
    "..KRRRRK.",
    ".KWKKKK..",
    "KWWK.....",
    ".KK......",
};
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

// the lamp block's icon (it is drawn as a torch): A amber
static const char torch[8][10] = {
    "...KAK...",
    "..KAWAK..",
    "..KAWAK..",
    "...KDK...",
    "...KDK...",
    "...KDK...",
    "...KDK...",
    "...KKK...",
};

static uint8_t *hb_frame;

// a w x h box of colour c in LCD pixels (w < 256): the left pixel of a byte is its low nibble
static void rect(uint24_t x, uint24_t y, uint8_t w, uint8_t h, uint8_t c) {
    if (!w) {
        return;         // at an odd x, n-- below would wrap to 255
    }
    uint8_t *row = hb_frame + y * 160 + (x >> 1);
    const uint8_t odd = x & 1, both = (uint8_t)(c * 0x11);
    for (; h != 0; h--, row += 160) {
        uint8_t *p = row, n = w;
        if (odd) {
            *p = (uint8_t)((*p & 0x0f) | (both & 0xf0));
            p++;
            n--;
        }
        memset(p, both, n >> 1);
        if (n & 1) {
            p += n >> 1;
            *p = (uint8_t)((*p & 0xf0) | c);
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

// a sprite letter's palette colour: K black, R brick red, W white, T tan, D brown, G, S greys, else
// (L) entry 11
static uint8_t spriteColour(char ch) {
    static const char letters[] = "KRWTDGSAP";
    static const uint8_t colours[] = {0, 8, 7, 9, 4, 6, 5, 10, 15};
    for (uint8_t i = 0; i < sizeof colours; i++) {
        if (letters[i] == ch) {
            return colours[i];
        }
    }
    return 11;
}

// the opaque pixels of the 10 icons of a value in half icons (0 .. 20), from row spr of the sprite
// into px, a byte a pixel. Icons are 9 wide every 8: a later one covers the last column before it
static void meterRow(uint8_t *px, const char *spr, uint8_t value) {
    for (uint8_t k = 0; k < 10; k++, px += HB_ICON_W) {
        // the columns in colour: all of a full icon, the left of a half one
        const uint8_t lit = value >= 2 * k + 2 ? 9 : value == 2 * k + 1 ? 5 : 0;
        for (uint8_t x = 0; x < 9; x++) {
            const char ch = spr[x];
            if (ch != '.') {
                px[x] = ch == 'K' ? 0 : x >= lit ? 5 : spriteColour(ch);
            }
        }
    }
}

// the same for the hunger, which drains from the left: the icons fill from the right, a half one
// keeps its right side
static void foodRow(uint8_t *px, const char *spr, uint8_t value) {
    for (uint8_t k = 9; k != 255; k--, px += HB_ICON_W) {
        const uint8_t lit = value >= 2 * k + 2 ? 0 : value == 2 * k + 1 ? 4 : 9;
        for (uint8_t x = 0; x < 9; x++) {
            const char ch = spr[x];
            if (ch != '.') {
                px[x] = ch == 'K' ? 0 : x < lit ? 5 : spriteColour(ch);
            }
        }
    }
}

// the overlay list for the hearts and the hunger (see overlayDraw), from the first byte of LCD
// row HB_ICON_Y. Opaque bytes go in runs; a byte with one transparent pixel is masked. All 8 rows
// take ~28 ms, so after a change of value one is rebuilt per call, in place: only colours differ, so
// the list stays whole meanwhile. The first call builds all of it
static void buildOverlay(void) {
    static uint8_t built_health = 0xff, built_hunger, j, *o;
    static uint24_t skip;
    uint8_t rows = 1;
    if (hud_health != built_health || hud_hunger != built_hunger) {
        if (built_health == 0xff) {
            rows = 8;
        }
        built_health = hud_health;
        built_hunger = hud_hunger;
        j = 0;
        o = overlay;
        skip = 0;
    } else if (j == 8) {
        return;
    }
    for (; j < 8 && rows != 0; j++, rows--) {
        uint8_t *run = NULL;        // the length byte of the run being added to
        static uint8_t line[320];   // the LCD row's pixels, 0xff: none
        memset(line, 0xff, sizeof line);
        meterRow(line + HB_X, heart[j], hud_health);
        foodRow(line + HB_FOOD_X, food[j], hud_hunger);
        const uint8_t *px = line;
        for (uint8_t b = 0; b < 160; b++, px += 2) {
            if (px[0] == 0xff && px[1] == 0xff) {
                run = NULL;
                skip++;
                continue;
            }
            // shortcut: skip only holds a byte, so a gap of 256 or more ends the list early (this
            // layout has at most ~70); a full list ends early too: icons missing, nothing overrun
            if (skip > 255 || o > overlay + OVERLAY_MAX - 7) {     // room for an entry and the end
                j = 8;          // no more rows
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
    if (j == 8) {           // else the rows still to rebuild follow
        o[0] = 0;
        o[1] = 0x80;
    }
}

// a block of material m: its top, x side and z side bytes, checkerboarded as fill.S draws them. x
// is even and the slot under it black, so whole bytes are written
static void icon(uint24_t x, uint24_t y, uint8_t m) {
    uint8_t *p = hb_frame + y * 160 + (x >> 1);
    for (uint8_t j = 0; j < 16; j++, p += 160) {
        uint8_t col[6] = {0, blocks[m][MAT_TOP], blocks[m][MAT_XSIDE],
                          m == MAT_FURNACE ? 0x66 : blocks[m][MAT_ZSIDE], 0x77, 0x00};  // a plain front: the holes show
        if ((uint8_t)(y + j) & 2) {     // every other pair of rows: the nibbles swapped
            for (uint8_t k = 1; k < 6; k++) {
                col[k] = (uint8_t)(col[k] << 4 | col[k] >> 4);
            }
        }
        const char *c = (m == MAT_TNT ? tnt_cube : m == MAT_FURNACE ? furnace_cube : cube)[j];
        for (uint8_t i = 0; i < 8; i++, c += 2) {
            p[i] = (uint8_t)((col[c[0] - '0'] & 0x0f) | (col[c[1] - '0'] & 0xf0));
        }
    }
}

// text and fills drawn at logical (x, y) with draw.h are in the even LCD rows only: copy them to
// the odd ones (w x PICO8_HEIGHT)
static void doubleRows(uint8_t x, uint8_t y, uint8_t w) {
    uint8_t *p = hb_frame + (uint24_t)y * 320 + x;
    for (uint8_t j = 0; j < PICO8_HEIGHT; j++, p += 320) {
        memcpy(p + 160, p, w);
    }
}

// PICO-8 text in LCD pixels, each font pixel 1 x 2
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
    if (item < MAT_COUNT && item != MAT_LAMP) {
        icon(x + 3, y + 3, item);
        return;
    }
    if (item == INV_EMPTY) {
        return;
    }
    const uint8_t k = item - MAT_COUNT;     // in mob order
    const char (*spr)[10] = item == MAT_LAMP ? torch : k == 0 ? flesh : k == 1 ? gunpowder : k == 2 ? chicken : k == 3 ? food : charcoal;
    // each sprite pixel 2 x 2, the 18 wide sprite centred in the 22 wide slot
    for (uint8_t j = 0; j < 8; j++) {
        for (uint8_t i = 0; i < 9; i++) {
            const char ch = spr[j][i];
            if (ch != '.') {
                rect(x + 2 + 2 * i, y + 3 + 2 * j, 2, 2, spriteColour(ch));
            }
        }
    }
    if (item == MAT_LAMP) {
        return;
    }
    // the count at the lower right, half the HUD's width so the item stays visible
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

// into the frame being drawn, then copied to the one on screen. ~25 ms: only on a change
static void hotbarDraw(void) {
    hb_frame = (uint8_t *)draw_buffer_ctrl;
    for (uint24_t y = 2 * HOTBAR_Y0; y < 2 * HOTBAR_Y1; y++) {
        memset(hb_frame + y * 160 + HOTBAR_XL, 0x00, HOTBAR_XR - HOTBAR_XL);
    }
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

#define NAME_Y  (HB_ICON_Y / 2 - 6)     // logical: its box ends where the hearts start

void hotbarOverlay(void) {
    if (hotbar_on) {
        buildOverlay();         // returns at once unless health or hunger changed
        overlayDraw((uint8_t *)draw_buffer_ctrl + HB_ICON_Y * 160, overlay);
        const uint8_t item = hotbar_items[hotbar_slot];
        if (name_time && item != INV_EMPTY) {
            const uint8_t w = (uint8_t)pico8Width(names[item]);
            const uint8_t x = (uint8_t)(GFX_WIDTH_HALF - w / 2);
            hb_frame = (uint8_t *)draw_buffer_ctrl;
            rect(2 * x - 1, 2 * NAME_Y - 4, (uint8_t)(2 * w + 4), 2 * PICO8_HEIGHT + 4, 0);
            pico8Draw(names[item], x, NAME_Y - 1, 0x77);
            doubleRows(x, NAME_Y-1, w);
        }
    }
}

void hotbarRedraw(void) {
    hotbar_dirty = 1;
}

void hotbarSelect(uint8_t slot) {
    hotbar_slot = slot;
    hotbar_dirty = 1;
    name_time = CLOCKS_PER_SEC;
}

// ---- the inventory ----

uint8_t inventoryValid(const inventory_t *v) {
    uint8_t seen[MAT_COUNT + ITEM_KINDS] = {0};
    if (v->fuel > 7) {
        return 0;
    }
    for (uint8_t i = 0; i < INV_SLOTS + 3; i++) {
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
        if (!seen[i] && i != MAT_TNT && i != MAT_GLASS) {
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

// Health and hunger ride in the achievement bytes 2 and 3 (bits 16+ are unused) as how far each is
// below full, so a file without them (0) loads full. Stamped before every save and comparison.
void inventoryStamp(void) {
    inventory.achieved[2] = HEALTH_MAX - hud_health;
    inventory.achieved[3] = 20 - hud_hunger;
}

void inventoryUnstamp(void) {
    const uint8_t hl = inventory.achieved[2], hn = inventory.achieved[3];
    hud_health = hl < HEALTH_MAX ? HEALTH_MAX - hl : HEALTH_MAX;     // never 0 (dead): full
    hud_hunger = hn <= 20 ? 20 - hn : 20;
}

uint8_t inventoryChanged(void) {
    inventoryStamp();
    return memcmp(&inventory, &inventory_default, sizeof inventory) != 0;
}

// a slot for something new: the first empty one (there is one: INV_SLOTS); smelted (out), the
// furnace's output if empty
static uint8_t freeSlot(uint8_t out) {
    uint8_t i = out && inventory.slot[FURNACE_OUT] == INV_EMPTY ? FURNACE_OUT : 0;
    while (inventory.slot[i] != INV_EMPTY) {
        i++;
    }
    return i;
}

static uint8_t has(uint8_t block) {
    return memchr(inventory.slot, block, INV_SLOTS + 3) != NULL;
}

// a locked block (MAT_TNT, MAT_GLASS) into the inventory, if not there yet
static void unlock(uint8_t block, uint8_t out) {
    if (!has(block)) {
        inventory.slot[freeSlot(out)] = block;
        hotbar_dirty = 1;
        achieve(block == MAT_TNT ? ACH_TNT : ACH_GLASS);
    }
}

void inventoryAdd(uint8_t item) {
    _Static_assert(ACH_ZOMBIE == 0 && ACH_CHARCOAL == ITEM_KINDS - 1 && ITEM_CHARCOAL == MAT_COUNT + 4,
                   "an item's achievement is its number");
    achieve(item - MAT_COUNT);
    uint8_t *n = &inventory.count[item - MAT_COUNT];
    if (item == ITEM_GUNPOWDER) {
        unlock(MAT_TNT, 0);
    }
    if (*n == 0) {      // the first; smelted ones (cooked chicken, charcoal) into the output
        inventory.slot[freeSlot(item >= ITEM_COOKED)] = item;
    }
    if (*n < ITEM_MAX) {
        (*n)++;
    }
    hotbar_dirty = 1;
}

// The panel, in LCD pixels: the name of what is under the cursor, two rows of storage, the hotbar.
// Positions 0 .. INV_SLOTS - 1 left to right, top to bottom: slot (position + HOTBAR_SLOTS) % INV_SLOTS;
// then the furnace's slots, their own position
#define INV_X      62                   // even: whole bytes
#define INV_W      196
#define INV_Y      72
#define INV_H      94
#define INV_SLOT_X (INV_X + 7)
_Static_assert(INV_Y + INV_H < HB_ICON_Y, "the panel stays above the hotbar");
_Static_assert(INV_SLOT_X == HB_X && INV_X + INV_W >= INV_SLOT_X + HOTBAR_SLOTS * HB_SLOT + 7, "centred");

#define FUR_Y   4                       // the furnace's panel
#define FUR_SX  135                     // its input and fuel slots
_Static_assert(FUR_Y + 64 < INV_Y, "above the inventory");
static const uint8_t fur_x[3] = {FUR_SX, FUR_SX, FUR_SX + 62}, fur_y[3] = {FUR_Y + 4, FUR_Y + 38, FUR_Y + 22};

static uint24_t slotX(uint8_t pos) {
    return pos >= INV_SLOTS ? fur_x[pos - INV_SLOTS] : INV_SLOT_X + pos % HOTBAR_SLOTS * HB_SLOT;
}

static uint24_t slotY(uint8_t pos) {
    if (pos >= INV_SLOTS) {
        return fur_y[pos - INV_SLOTS];
    }
    const uint8_t row = pos / HOTBAR_SLOTS;
    return INV_Y + 18 + row * HB_SLOT + (row == 2 ? 6 : 0);
}

static uint8_t slotAt(uint8_t pos) {
    return pos >= INV_SLOTS ? pos : (uint8_t)((pos + HOTBAR_SLOTS) % INV_SLOTS);
}

// a black panel with a light grey frame, the inventory's width
static void panel(uint24_t y, uint24_t h) {
    for (uint24_t j = y; j < y + h; j++) {
        memset(hb_frame + j * 160 + INV_X / 2, 0x00, INV_W / 2);
    }
    outline(INV_X, y, INV_W, h, 13);
}

// the furnace's panel above the inventory: input over a flame (lit while fuel lasts) over fuel, an
// arrow filling as the chicken cooks (stage 0 .. 3), the output
// shortcut: one set of furnace slots for every furnace, and it only smelts while its menu shows;
// keep per-furnace state if players expect more
static uint8_t inv_furnace;

static void furnacePanel(uint8_t stage) {
    panel(FUR_Y, 64);
    pico8Draw("furnace", INV_X / 2 + 3, FUR_Y / 2 + 2, 0x77);
    doubleRows(INV_X / 2 + 3, FUR_Y / 2 + 2, (uint8_t)pico8Width("furnace"));
    rect(FUR_SX + 8, FUR_Y + 28, 6, 8, inventory.fuel ? 10 : 5);     // the flame
    rect(FUR_SX + 30, FUR_Y + 32, 18, 3, 13);               // the arrow
    rect(FUR_SX + 30, FUR_Y + 32, (uint8_t)(stage * 6), 3, 7);
    for (uint8_t i = 0; i < 4; i++) {
        rect(FUR_SX + 48 + 2 * i, FUR_Y + 29 + i, 2, (uint8_t)(9 - 2 * i), 13);
    }
    for (uint8_t i = 0; i < 3; i++) {
        slot(fur_x[i], fur_y[i], inventory.slot[INV_SLOTS + i]);
    }
}

// one fewer of the item in slot s (an item, not a block): the slot empties at 0
static void itemTake(uint8_t s) {
    if (!--inventory.count[inventory.slot[s] - MAT_COUNT]) {
        inventory.slot[s] = INV_EMPTY;
    }
}

// what the input smelts into: an item, a block it unlocks, or INV_EMPTY
__attribute__((noinline)) static uint8_t smeltResult(void) {
    const uint8_t in = inventory.slot[FURNACE_IN];
    if (in == ITEM_CHICKEN) {
        return ITEM_COOKED;
    }
    if (in == MAT_LOG) {
        return ITEM_CHARCOAL;
    }
    return in == MAT_SAND && !has(MAT_GLASS) ? MAT_GLASS : INV_EMPTY;
}

// something to smelt, fuel burning or to burn, room for one more
__attribute__((noinline)) static uint8_t canSmelt(void) {
    const uint8_t r = smeltResult(), f = inventory.slot[FURNACE_FUEL];
    return r != INV_EMPTY && (inventory.fuel || f == ITEM_GUNPOWDER || f == ITEM_CHARCOAL) &&
           (r < MAT_COUNT || inventory.count[r - MAT_COUNT] < ITEM_MAX);
}

static void smelt(void) {
    if (!inventory.fuel) {
        inventory.fuel = inventory.slot[FURNACE_FUEL] == ITEM_CHARCOAL ? 8 : 4;
        itemTake(FURNACE_FUEL);
    }
    inventory.fuel--;
    const uint8_t r = smeltResult();
    if (r < MAT_COUNT) {
        unlock(r, 1);                   // the sand stays: blocks never run out
        return;
    }
    if (r == ITEM_COOKED) {
        itemTake(FURNACE_IN);           // logs never run out either
    }
    inventoryAdd(r);
}

uint8_t furnace_cooking;
static uint24_t cook;                   // clock ticks into the chicken cooking now

static void furnaceTick(uint24_t dt) {
    furnace_cooking = canSmelt();
    if (!furnace_cooking) {
        cook = 0;
    } else if ((cook += dt) >= CLOCKS_PER_SEC) {
        cook = 0;
        smelt();
    }
}

void furnaceAt(int24_t x, int24_t y, int24_t z) {
    inventory.fur_x = (uint8_t)x;
    inventory.fur_z = (uint8_t)z;
    inventory.fur_y = (int8_t)y;
}

#define FOOD_COOKED   6                         // half drumsticks a cooked chicken gives
#define FOOD_RAW      1                         // raw chicken: half a drumstick
#define HUNGER_TICKS  (30 * CLOCKS_PER_SEC)     // a half drumstick lost: a full bar lasts 10 min
#define REGEN_HUNGER  18                        // at least this hungry (9 drumsticks) ...
#define REGEN_TICKS   (4 * CLOCKS_PER_SEC)      // ... a half heart back this often
static uint24_t hunger_time, regen_time;

uint8_t hudEat(uint8_t s) {
    if (hud_hunger >= 20) {
        return 0;
    }
    const uint8_t food = inventory.slot[s] == ITEM_CHICKEN ? FOOD_RAW : FOOD_COOKED;
    itemTake(s);
    achieve(ACH_EAT);
    hud_hunger = hud_hunger + food > 20 ? 20 : hud_hunger + food;
    hotbar_dirty = 1;
    return 1;
}

void hudUpdate(uint24_t dt) {
    furnaceTick(dt);
    name_time = name_time > dt ? name_time - dt : 0;
    const int24_t dx = CELL_OF(player_x) - world->spawn_x, dz = CELL_OF(player_z) - world->spawn_z;
    if ((dx < 0 ? -dx : dx) + (dz < 0 ? -dz : dz) >= ACH_EXPLORE_DIST) {
        achieve(ACH_EXPLORE);
    }
    if ((hunger_time += dt) >= HUNGER_TICKS) {
        hunger_time = 0;
        if (hud_hunger) {
            hud_hunger--;
        }
    }
    if (!hud_hunger) {          // starving: a half heart every REGEN_TICKS (the regen's clock)
        if ((regen_time += dt) >= REGEN_TICKS) {
            regen_time = 0;
            hurtPlayer(1);
        }
    } else if (hud_hunger < REGEN_HUNGER || hud_health >= HEALTH_MAX) {
        regen_time = 0;
    } else if ((regen_time += dt) >= REGEN_TICKS) {
        regen_time = 0;
        hud_health++;
    }
}

// cur: the cursor's position; from: the one picked up, INV_EMPTY if none; stage: the furnace's arrow
static void inventoryDraw(uint8_t cur, uint8_t from, uint8_t stage) {
    hotbarDraw();       // the one at the bottom keeps up (it sets hb_frame to the draw buffer)
    panel(INV_Y, INV_H);
    if (inv_furnace) {
        furnacePanel(stage);
    }
    const uint8_t item = inventory.slot[slotAt(cur)];
    if (item != INV_EMPTY) {
        const uint8_t w = (uint8_t)pico8Width(names[item]);
        const uint8_t x = (uint8_t)(GFX_WIDTH_HALF - w / 2);
        pico8Draw(names[item], x, INV_Y / 2 + 2, 0x77);
        doubleRows(x, INV_Y / 2 + 2, w);
    }
    for (uint8_t pos = 0; pos < INV_SLOTS; pos++) {
        slot(INV_SLOT_X + pos % HOTBAR_SLOTS * HB_SLOT, slotY(pos), inventory.slot[slotAt(pos)]);
    }
    if (from != INV_EMPTY) {
        mark(slotX(from), slotY(from), 10);
    }
    mark(slotX(cur), slotY(cur), 7);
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

void inventoryOpen(uint8_t furnace) {
    inv_furnace = furnace;
    // both frames show the world as it was; each change is drawn into the back one and swapped
    waitForBufferScan();
    memcpy((void *)draw_buffer_ctrl, (const void *)screen_buffer_ctrl, BUFFER_2 - BUFFER_1);
    uint8_t cur = 2 * HOTBAR_SLOTS + hotbar_slot, from = INV_EMPTY;
    uint8_t last = inventoryKeys(), draw = 1, stage = 0;
    uint24_t then = (uint24_t)clock();
    for (;;) {
        if (draw) {
            draw = 0;
            inventoryDraw(cur, from, stage);
            swapBuffer();
            waitForBufferScan();
        }
        if (furnace) {
            const uint24_t now = (uint24_t)clock();
            furnaceTick((uint24_t)(now - then));
            then = now;
            const uint8_t s = (uint8_t)(cook >> 13);    // 0 .. 3: a quarter second each
            if (s != stage) {
                stage = s;
                draw = 1;
            }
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
        if (cur >= INV_SLOTS) {
            // the furnace, a column above the storage: input over fuel, the output to their right
            if (pressed & (kb_Left | kb_Right)) {
                cur = cur == FURNACE_OUT ? FURNACE_IN : FURNACE_OUT;
            }
            if (pressed & kb_Up) {
                cur = cur == FURNACE_FUEL ? FURNACE_IN : 2 * HOTBAR_SLOTS + HOTBAR_SLOTS / 2;
            }
            if (pressed & kb_Down) {
                cur = cur == FURNACE_IN ? FURNACE_FUEL : HOTBAR_SLOTS / 2;
            }
        } else {
            if (pressed & kb_Left) {
                cur = cur % HOTBAR_SLOTS ? cur - 1 : cur + HOTBAR_SLOTS - 1;
            }
            if (pressed & kb_Right) {
                cur = cur % HOTBAR_SLOTS == HOTBAR_SLOTS - 1 ? cur - (HOTBAR_SLOTS - 1) : cur + 1;
            }
            if (pressed & kb_Up) {
                cur = furnace && cur < HOTBAR_SLOTS ? FURNACE_FUEL
                                                    : (uint8_t)((cur + INV_SLOTS - HOTBAR_SLOTS) % INV_SLOTS);
            }
            if (pressed & kb_Down) {
                cur = furnace && cur >= 2 * HOTBAR_SLOTS ? FURNACE_IN : (uint8_t)((cur + HOTBAR_SLOTS) % INV_SLOTS);
            }
        }
        if (pressed & INV_CHOOSE) {
            if (from == INV_EMPTY) {
                if (inventory.slot[slotAt(cur)] != INV_EMPTY) {
                    from = cur;
                }
            } else {
                const uint8_t a = slotAt(from), b = slotAt(cur), t = inventory.slot[a];
                inventory.slot[a] = inventory.slot[b];
                inventory.slot[b] = t;
                from = INV_EMPTY;
            }
        }
    }
    while (kb_Data[6] & kb_Clear) {     // or the game would take it and pause
    }
    hotbarRedraw();
}

#pragma clang attribute pop
