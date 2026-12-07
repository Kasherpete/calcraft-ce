// The LCD (display.h): 4bpp setup, double buffering and the de-interlace copy.
#include <string.h>
#include <ti/screen.h>
#include <ti/getcsc.h>

#include "display.h"
#include "draw.h"
#include "colours.h"
#include "engine.h"
#include "fill.h"
#include "filler.h"

// Not per-box code: built for size (CLAUDE.md, "Memory"). Saves ~15 KB of RAM over -O3 inlining
#pragma clang attribute push (__attribute__((minsize)), apply_to = function)

_Static_assert(SPAN_LIST == DBL_BUF1 && SPAN_LIST_END == DBL_BUF2, "fill.h span list is not DBL_BUF1");
_Static_assert(SCREEN_OFFSET == VIEW_X0 && SCREEN_OFFSET + VIEWPORT_LENGTH == VIEW_X1, "engine.h viewport out of sync");
_Static_assert(GFX_LCD_HEIGHT == VIEW_H && GFX_WIDTH_HALF == CENTRE_X && GFX_HEIGHT_HALF == CENTRE_Y, "engine.h screen out of sync");
_Static_assert(TABLE_VIEW_HALF_WIDTH * 2 == VIEWPORT_LENGTH, "gen_tables.py culls for a different viewport width");

#define LCD_CONTROL_4BPP  0x13925
#define LCD_CONTROL_OS    0x92D     // the OS's 16 bpp mode

// PL111 "next base update" interrupt flag: set when the LCD loads lcd_UpBase at the start of a
// frame. swapBuffer clears it, so once it is set again the new frame is on screen and the old one
// is free to draw into (the flag gfx_SwapDraw/gfx_Wait use). Polling lcd_UpBaseCurr for "stopped
// changing" instead returned early whenever a frame took less than the LCD idle period (about
// 5 ms), giving two swaps per refresh and drawing into the frame on screen.
#define LCD_INT_LNBU      (1 << 2)

static uint8_t drawing_buffer_2 = 0;   // the frame being drawn: 0 = BUFFER_1, 1 = BUFFER_2


// ---- frame pacing (display.h). Times are timer 1 (clock(): the 32768 Hz crystal, counting up) in
// 1/8 ticks, 24 bits: wraps every 64 s, and every difference used is far shorter. A refresh is
// about 4369 (60 Hz). LNBU is set at every refresh, base changed or not (measured in CEmu)
#define TIMER1_COUNT  (*(volatile uint24_t *)0xF20000)
#define PACE_GUARD    (33 * 8)  // ~1 ms: a refresh this near might have passed already
#define PACE_DROP     32        // frames in a row with a refresh to spare before the pace drops
#define PACE_MAX      8

uint8_t pace_on = 0;     // always off: the Steady FPS setting was removed
uint8_t pace = 3;
static uint24_t refresh8;       // one LCD refresh
static uint24_t shown8;         // the refresh the last frame handed to the LCD appears (appeared) at
static uint24_t content8;       // the time the last frame's motion reached (paceDt)
static uint8_t pace_spare;      // frames in a row that would have made pace - 1 with time to spare
static uint8_t pace_missed;     // the last frames, a bit each (1 = late), newest in bit 0
static uint8_t pace_stale;      // pacing was off: shown8 is out of date

// the low 24 bits of timer 1 in 1/8 ticks. Read twice: a carry between reading its bytes would be
// 256 ticks off
static uint24_t now8(void) {
    uint24_t a, b;
    do {
        a = TIMER1_COUNT;
        b = TIMER1_COUNT;
    } while (a != b);
    return a << 3;
}

// the next refresh: returns its time, when the LCD loads the base
static uint24_t nextRefresh(void) {
    lcd_IntAcknowledge = LCD_INT_LNBU;
    while (!(lcd_IntStatus & LCD_INT_LNBU)) {
    }
    return now8();
}

// measures the refresh over 16 of them (~0.27 s, under the loading screen; 1/16 tick each)
static void paceInit(void) {
    const uint24_t t0 = nextRefresh();
    uint24_t t = t0;
    for (uint8_t i = 0; i < 16; i++) {
        t = nextRefresh();
    }
    refresh8 = (t - t0) >> 4;
    shown8 = content8 = t;
}


uint24_t paceDt(uint24_t max_dt) {
    // when this frame appears if on time; without pacing, now (as clock() at the frame start did)
    const uint24_t target = pace_on ? shown8 + pace * refresh8 : now8();
    const uint24_t d = target - content8;
    const uint24_t dt = d >> 3;
    if ((int24_t)d <= 0 || dt > max_dt) {
        content8 = target;      // a stall: its time is dropped, not caught up over the next frames
        return (int24_t)d <= 0 ? 0 : max_dt;
    }
    content8 += dt << 3;        // the remainder (< 1 tick) goes to the next frame
    return dt;
}


// hands the frame over now, the refreshes since the last one unknown (after a stall, or pacing
// off). waitForBufferScan finds the refresh it appears at
static void paceRestart(uint24_t t) {
    swapBuffer();
    shown8 = t + refresh8;
    pace_spare = pace_missed = pace_stale = 0;
}


void presentFrame(void) {
    if (!pace_on) {
        swapBuffer();
        pace_stale = 1;
        return;
    }
    // the refreshes since the last frame appeared (shown8)
    uint24_t t = now8();
    if (pace_stale) {
        paceRestart(t);
        return;
    }
    uint24_t next = shown8 + refresh8;      // the refresh this frame would appear at if handed now
    uint8_t passed = 0;
    int24_t until;
    for (;;) {
        until = (int24_t)(next - t);
        if (until >= PACE_GUARD) {
            break;
        }
        if (until > -PACE_GUARD) {
            // too near to tell whether the LCD took the old base already: wait until it surely did
            while ((int24_t)(now8() - next) < PACE_GUARD) {
            }
            t = now8();
        }
        next += refresh8;
        if (++passed > 2 * PACE_MAX) {
            paceRestart(t);     // a stall (loading, renaming a world)
            return;
        }
    }

    // the pace: up after a second late frame within 4, down after PACE_DROP frames in a row that
    // would have made one refresh fewer, with a quarter refresh to spare
    const uint8_t need = passed + 1;
    const uint8_t late = need > pace;
    pace_missed = (uint8_t)((pace_missed << 1) | late);
    if (late && (pace_missed & 0x0e) && pace < PACE_MAX) {
        pace++;
        pace_missed = 0;
    }
    if (need + 1 < pace || (need + 1 == pace && until >= (int24_t)(refresh8 >> 2))) {
        if (++pace_spare >= PACE_DROP && pace > 1) {
            pace--;
            pace_spare = 0;
        }
    } else {
        pace_spare = 0;
    }

    if (need >= pace) {
        // on time (or late): appears at the next refresh
        swapBuffer();
        shown8 = next;
        return;
    }
    // early: hand it over just after refresh pace - 1, seen on the LNBU flag (exact)
    for (uint8_t i = need + 1; i < pace; i++) {
        next += refresh8;
    }
    while ((int24_t)(next - now8()) >= PACE_GUARD) {
    }
    const uint24_t r = nextRefresh();
    swapBuffer();
    shown8 = r + refresh8;
}


void waitForBufferScan(void) {
    if (filler_pending) {
        fillerRun();        // the frame being drawn is still on screen
    }
    if (lcd_IntStatus & LCD_INT_LNBU) {
        return;
    }
    while (!(lcd_IntStatus & LCD_INT_LNBU)) {
    }
    shown8 = now8();    // seen as it happened: the refresh the last frame appeared at
}


void setDrawBuffer(uint24_t buffer) {
    draw_buffer_ctrl = buffer;
}


void setScreenBuffer(uint24_t buffer) {
    screen_buffer_ctrl = buffer;
}


// Base first, then the acknowledge: the other way round, a refresh in between would set the flag
// for the old base and waitForBufferScan would return while that frame is still on screen. This
// way round the worst case is waiting one refresh too many
void swapBuffer(void) {
    setScreenBuffer(drawing_buffer_2 ? BUFFER_2 : BUFFER_1);
    lcd_IntAcknowledge = LCD_INT_LNBU;
    drawing_buffer_2 = !drawing_buffer_2;
    setDrawBuffer(drawing_buffer_2 ? BUFFER_2 : BUFFER_1);
}


void deInterlaceFullBuffer(uint24_t buffer) {
    deinterlaceRows((uint8_t *)buffer, GFX_LCD_WIDTH);
}


// the bars beside the viewport. None while the viewport is full width
static void fillSideBars(void) {
#if SCREEN_OFFSET > 0
    drawFill(0, 0, SCREEN_OFFSET, GFX_LCD_HEIGHT, SKY_COLOUR);
    drawFill(SCREEN_OFFSET + VIEWPORT_LENGTH, 0, SCREEN_OFFSET, GFX_LCD_HEIGHT, SKY_COLOUR);
#endif
}


// The loading screen: brick red, with a white progress bar in the middle, in BUFFER_1 from
// displayLoading until the first frame. Palette entry 7 is pure white meanwhile.
#define LOADING_BG    0x88      // brick red
#define LOADING_FG    0x77      // white
#define LOADING_RED   0x7c09    // gfx_palette entry 8 while loading: rgb(255, 0, 74)
#define LOADING_WHITE 0xffff    // gfx_palette entry 7 while loading (1555: bit 15 is the low green bit)

// the bar, in logical pixels (each 2x2 LCD pixels): a 1 px outline, a 1 px gap, then the fill
#define BAR_W      100
#define BAR_H      8
#define BAR_X      (GFX_WIDTH_HALF - BAR_W / 2)
#define BAR_Y      (GFX_HEIGHT_HALF - BAR_H / 2)
#define BAR_FILL_X     (BAR_X + 2)
#define BAR_FILL_Y     (BAR_Y + 2)
#define BAR_FILL_W     (BAR_W - 4)
#define BAR_FILL_H     (BAR_H - 4)
_Static_assert(BAR_FILL_W * LOADING_FULL / 256 == 3 * LOADING_FULL / 8, "displayProgress scales by 3/8");
_Static_assert(BAR_X >= 0 && BAR_X + BAR_W <= GFX_LCD_WIDTH && BAR_Y >= 0 && BAR_Y + BAR_H <= GFX_LCD_HEIGHT,
               "the bar must lie on the screen");

static uint8_t started = 0;     // the LCD is ours (displayLoading), so errors must give it back first
static uint8_t loading = 0;     // the loading screen is up (BUFFER_1 shown, the white palette)
static uint8_t bar_px = 0;      // fill drawn so far, in pixels

// fills logical pixels [x, x + w) x [y, y + h) of the frame at BUFFER_1, both LCD rows of each (so
// no de-interlace). Only with constant, on-screen rectangles (the asserts above)
static void loadingRect(uint8_t x, uint8_t y, uint8_t w, uint8_t h, uint8_t colour) {
    uint8_t *row = (uint8_t *)BUFFER_1 + (uint24_t)y * (2 * GFX_LCD_WIDTH) + x;
    for (; h != 0; h--, row += 2 * GFX_LCD_WIDTH) {
        memset(row, colour, w);
        memset(row + GFX_LCD_WIDTH, colour, w);
    }
}


// the loading screen into BUFFER_1, shown, with palette entry 7 white
static void loadingShow(void) {
    memcpy(gfx_palette, palette, sizeof palette);    // daylight, whatever the time
    gfx_palette[LOADING_FG & 0x0f] = LOADING_WHITE;
    gfx_palette[LOADING_BG & 0x0f] = LOADING_RED;
    memset((void *)BUFFER_1, LOADING_BG, BUFFER_2 - BUFFER_1);
    loadingRect(BAR_X, BAR_Y, BAR_W, BAR_H, LOADING_FG);
    loadingRect(BAR_X + 1, BAR_Y + 1, BAR_W - 2, BAR_H - 2, LOADING_BG);
    setScreenBuffer(BUFFER_1);
    loading = 1;
    bar_px = 0;
}


void displayLoading(void) {
    // the background and the empty bar, then shown
    loadingShow();
    setDrawBuffer(BUFFER_1);
    lcd_Control = LCD_CONTROL_4BPP;
    started = 1;
}


void displayReload(void) {
    loadingShow();
    // as swapBuffer: BUFFER_1 handed to the LCD, so the next frame waits for it and goes to BUFFER_2
    lcd_IntAcknowledge = LCD_INT_LNBU;
    drawing_buffer_2 = 1;
    setDrawBuffer(BUFFER_2);
}


void displayProgress(uint24_t done) {
    if (!loading) {
        return;
    }
    if (done > LOADING_FULL) {
        done = LOADING_FULL;
    }
    const uint8_t px = (uint8_t)((done * 3) >> 3);     // BAR_FILL_W / LOADING_FULL
    if (px > bar_px) {
        loadingRect(BAR_FILL_X + bar_px, BAR_FILL_Y, px - bar_px, BAR_FILL_H, LOADING_FG);
        bar_px = px;
    }
}


// what is happening, centred under the bar (PICO-8 font, 5 px tall in an 8 row band: at most 40 characters)
void displayStatus(const char *text) {
    if (!loading) {
        return;
    }
    const uint8_t y = BAR_Y + BAR_H + 6;
    loadingRect(0, y, GFX_LCD_WIDTH, 8, LOADING_BG);
    const uint24_t draw = draw_buffer_ctrl;
    setDrawBuffer(BUFFER_1);
    pico8Draw(text, (int)(GFX_LCD_WIDTH - pico8Width(text)) / 2, y + 1, LOADING_FG);
    // the even LCD rows only: copied to the odd ones
    uint8_t *row = (uint8_t *)BUFFER_1 + (uint24_t)y * (2 * GFX_LCD_WIDTH);
    for (uint8_t i = 0; i < 8; i++, row += 2 * GFX_LCD_WIDTH) {
        memcpy(row + GFX_LCD_WIDTH, row, GFX_LCD_WIDTH);
    }
    setDrawBuffer(draw);
}


void displayLoadingEnd(void) {
    if (!loading) {
        return;
    }
    // once the LCD has taken the first frame's base (swapBuffer), at the start of a refresh: the
    // whole refresh then has the game palette, and the loading screen never shows it
    waitForBufferScan();
    memcpy(gfx_palette, palette, sizeof palette);
    loading = 0;
    content8 = shown8;  // the loading time is not caught up
}


void displayInit(void) {
    if (!started) {
        displayLoading();
    }
    displayProgress(LOADING_INIT);

    // the first frame is drawn into BUFFER_2, so the loading screen stays up until it is done.
    // Every frame rewrites every viewport pixel (fill.S): the side bars are all there is to prepare
    memset((void *)BUFFER_2, SKY_COLOUR, BUFFER_2 - BUFFER_1);
    setDrawBuffer(BUFFER_2);
    fillSideBars();
    deInterlaceFullBuffer(BUFFER_2);
    drawing_buffer_2 = 1;
    paceInit();
}


void displayError(const char *line1, const char *line2) {
    if (started) {
        displayEnd();
    }
    os_ClrHome();
    os_PutStrFull(line1);
    if (line2) {
        os_NewLine();
        os_PutStrFull(line2);
    }
    while (!os_GetCSC()) {
    }
}

void displayEnd(void) {
    // white, so nothing of the game shows before the OS redraws: the palette first, or the fill
    // shows in the game's colours while the LCD is still in 4 bpp mode
    memset(gfx_palette, 0xff, 32);
    memset(lcd_Ram, 0xff, LCD_SIZE);
    lcd_UpBase = lcd_LpBase = BUFFER_1;
    lcd_Control = LCD_CONTROL_OS;
    started = loading = 0;
}

#pragma clang attribute pop
