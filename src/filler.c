// Filler frames while turning (filler.h).
#include <string.h>
#include <sys/lcd.h>

#include "display.h"
#include "engine.h"
#include "fill.h"
#include "filler.h"
#include "filler_tables.h"
#include "hud.h"
#include "player.h"
#ifdef FILLER_CHECK
#include "draw.h"
static uint24_t check_count;
#endif

#pragma clang attribute push (__attribute__((minsize)), apply_to = function)

#define TIMER1_COUNT  (*(volatile uint24_t *)0xF20000)    // clock(): 32768 Hz, counting up
#define LCD_INT_LNBU  (1 << 2)
// no filler when the real frames are under FILLER_JUMP half steps apart (5: 4 logical px at the
// centre): a small jump does not need one
#define FILLER_JUMP  5
// the band the hotbar's hearts and slots lie in (hud.c HB_ICON_Y: 5 logical rows above HOTBAR_Y0)
#define BAND_Y0  (HOTBAR_Y0 - 5)
#define BAND_Y1  HOTBAR_Y1

uint8_t filler_on = 1;
uint8_t filler_pending = 0;
static uint8_t last_real = 0;     // the frame shown last was a game frame
static uint24_t yaw_shown;        // player_yaw of the frame shown last (drawn at its step)
static int24_t yaw_delta;         // player_yaw of the frame being drawn minus yaw_shown
static uint24_t delta_dt;         // ... over this many ticks
static uint24_t swap_time;        // when the frame shown last was handed over
static uint24_t interval = 0;     // ticks between the last two real frames handed over
static int24_t horizon_shown = 60;  // cam_horizon of the frame shown last
static uint24_t cost = 0;         // ticks the last filler took to build
static uint8_t hud_on, note_on;   // the frame being drawn shows the FPS text, a note

static uint24_t ticks(void) {
    uint24_t a, b;
    do {
        a = TIMER1_COUNT;
        b = TIMER1_COUNT;
    } while (a != b);
    return a;
}

uint24_t fillerBase(uint8_t on, uint24_t dt, uint8_t hud, uint8_t note) {
#ifdef NO_FILLER
    on = 0;
#endif
    on = on && filler_on;
    yaw_delta = (int24_t)(player_yaw - yaw_shown);
    delta_dt = dt;
    hud_on = hud;
    note_on = note;
    // the jump from the shown frame to this one, in 1/65536 steps (a half step is 32768)
    const uint24_t turn = (uint24_t)(yaw_delta < 0 ? -yaw_delta : yaw_delta);
    filler_pending = on && last_real && dt != 0 && turn >= (uint24_t)FILLER_JUMP * 32768;
    return filler_pending ? screen_buffer_ctrl : draw_buffer_ctrl;
}

void fillerPoll(void) {
    // handed over 3/8 of the way from the last real frame to the next, if it takes as long (so
    // started its build time earlier); and not before that frame is on screen (the other is free)
    if (filler_pending && ticks() - swap_time + cost >= (interval >> 1) - (interval >> 3) &&
        (lcd_IntStatus & LCD_INT_LNBU)) {
        fillerRun();
    }
}

// The turned frame (filler_tables.h, filler.S fillerRowAt). Row y shows source rows y + 2 sign J,
// J = floor((m h + 512) / 1024) (gen_filler.py) running j0 .. j1 along the row
static uint8_t inv_buf[256] __attribute__((aligned(256)));  // filler_inv of k, by ceil(threshold) + 128
static uint8_t prog_buf[3 + 2 * FILLER_OPS_MAX];             // a left turn: the right turn mirrored
filler_row_t filler_row;
uint8_t filler_lim[240];            // per row: {rows above, rows below it may read} / 2
static uint8_t lim_state = 0xff;

// The rows each row may read: below the HUD text none above it, below a note none above that, and
// above the hotbar band none of it, below it none of it (their rectangles are copied unturned, and
// the columns beside them repeat a clean one, so nothing of them may turn in from another row)
static void limits(void) {
    const uint8_t state = (uint8_t)(hud_on | (note_on << 1) | (hotbar_on << 7));
    if (state == lim_state) {
        return;
    }
    lim_state = state;
    for (uint8_t y = 0; y < 120; y++) {
        uint8_t t = 0, b = 119;
        if (hud_on && y >= HUD_ROWS) {
            t = HUD_ROWS;
        } else if (note_on && y >= NOTE_ROWS) {
            t = NOTE_ROWS;
        }
        if (hotbar_on) {
            if (y < BAND_Y0) {
                b = BAND_Y0 - 1;
            } else if (y >= BAND_Y1) {
                t = BAND_Y1;
            }
        }
        filler_lim[2 * y] = (uint8_t)(y - t) >> 1;
        filler_lim[2 * y + 1] = (uint8_t)(b - y) >> 1;
    }
}

// the first destination column whose source column is at least x (program prog)
static uint8_t firstAt(const uint8_t *prog, uint8_t x) {
    uint8_t d = prog[0];
    if (x == 0) {
        return 0;
    }
    for (uint8_t i = 0; i < prog[1]; i++) {
        const uint8_t s = prog[3 + 2 * i], n = prog[4 + 2 * i];
        if (s + n > x) {
            return (uint8_t)(d + (s < x ? x - s : 0));
        }
        d += n;
    }
    return 160;
}

// Logical rows y0 .. y1 - 1, columns x0 .. x1 - 1 copied unturned (an overlay: text, slots). Beside
// it the columns that turned in from under it repeat the nearest column that did not (as at the
// screen edges): a right turn brings in from the right, a left one from the left
static void keepRect(uint8_t *dst, const uint8_t *src, int24_t k, const uint8_t *prog,
                     uint8_t x0, uint8_t x1, uint8_t y0, uint8_t y1) {
    uint8_t a = 0, b = 0, from = 0;     // columns [a, b) repeat column from
    if (k > 0) {
        a = firstAt(prog, x0);
        b = x0;
        from = a ? a - 1 : 0;
    } else if (k < 0) {
        a = x1;
        b = firstAt(prog, x1);
        from = b < 160 ? b : x1 - 1;
    }
    for (uint24_t o = 2 * y0 * 160; o < 2 * y1 * 160; o += 160) {
        memcpy(dst + o + x0, src + o + x0, x1 - x0);
        if (b > a) {
            memset(dst + o + a, dst[o + from], b - a);
        }
    }
}

uint24_t filler_row_off[120];       // r * 320 (fillerShown fills it once)

// rows in pairs from the horizon out: rows h - 1 - i and h + i have the same m = 2 i + 1
static void turnFrame(uint8_t *dst, const uint8_t *src, int24_t k) {
    const uint8_t ka = (uint8_t)(k < 0 ? -k : k);
    const uint8_t *prog = filler_ops + filler_index[ka];
    const filler_v_t *v = &filler_v[ka];
    int24_t hmin = v->hmin;
    int24_t hmax = v->hmax;
    if (k >= 0) {
        memcpy(inv_buf + hmin + 129, filler_inv + v->inv, (uint24_t)(hmax - hmin));
    } else {
        // column d -> 159 - d: ops reversed (an op (s, n) becomes (160 - s - n, n)), L and R
        // swapped; h(x) -> -h(159 - x), so the first column with h >= v is 160 - the right turn's
        // first column with h >= 1 - v
        const uint8_t n = prog[1];
        prog_buf[0] = prog[2];
        prog_buf[1] = n;
        prog_buf[2] = prog[0];
        const uint8_t *op = prog + 3 + 2 * n;
        for (uint8_t *o = prog_buf + 3; o < prog_buf + 3 + 2 * n; o += 2) {
            op -= 2;
            o[0] = (uint8_t)(160 - op[0] - op[1]);
            o[1] = op[1];
        }
        prog = prog_buf;
        const uint8_t *inv = filler_inv + v->inv - hmin - 1;    // by v
        const int24_t lo = -hmax;
        hmax = -hmin;
        hmin = lo;
        for (int24_t w = hmin + 1; w <= hmax; w++) {
            inv_buf[w + 128] = (uint8_t)(160 - inv[1 - w]);
        }
    }
    filler_row.prog = prog;
    filler_row.inv = inv_buf;
    filler_row.frame = src;
    const int8_t sk = k < 0 ? -1 : 1;
    limits();
    int24_t up = horizon_shown - 1;
    int24_t down = horizon_shown;
    uint8_t *dst_up = dst + filler_row_off[up];
    uint8_t *dst_down = dst + filler_row_off[down];
    // j0 = floor((m hmin + 512) / 1024), kept as j0 and the remainder r0 (0 .. 1023): m grows by 2
    // a pair, the remainder by 2 hmin (less than 1024 either way), so one step at most; likewise j1
    int24_t j0 = 0, r0 = hmin + 512, j1 = 0, r1 = hmax + 512;
    const uint16_t *q = filler_q;
    for (;;) {
        filler_row.j0 = (uint8_t)(j0 + 128);
        filler_row.j1 = (uint8_t)(j1 + 128);
        if (j1 > j0) {
            // threshold for J -> J + 1 in 1/256, + 128 * 256 (never negative), + 255 (ceil)
            filler_row.t0 = (uint24_t)((2 * j0 + 1) * (int24_t)*q + 32768 + 255);
            filler_row.step = (uint24_t)*q + *q;
        }
        if (up >= 0) {
            fillerRowAt(dst_up, (uint8_t)up, (int8_t)-sk);
        }
        if (down <= 119) {
            fillerRowAt(dst_down, (uint8_t)down, sk);
        }
        up--;
        down++;
        if (up < 0 && down > 119) {
            break;
        }
        dst_up -= 320;
        dst_down += 320;
        q++;
        r0 += 2 * hmin;
        if (r0 >= 1024) {
            r0 -= 1024;
            j0++;
        } else if (r0 < 0) {
            r0 += 1024;
            j0--;
        }
        r1 += 2 * hmax;
        if (r1 >= 1024) {
            r1 -= 1024;
            j1++;
        } else if (r1 < 0) {
            r1 += 1024;
            j1--;
        }
    }
}

void fillerRun(void) {
    filler_pending = 0;
    while (!(lcd_IntStatus & LCD_INT_LNBU)) {
    }
    // the yaw at the filler's time, interpolated between the two real frames, from the step the
    // shown one was drawn at, in half steps (1/32768 of the 1/65536 step units), rounded
    const uint24_t start = ticks();
    uint24_t e = start - swap_time + cost;     // its time: when it is handed over
    if (e > delta_dt) {
        e = delta_dt;
    }
    const int32_t turned = (int32_t)(yaw_shown & 0xffff) +
                           ((int32_t)(yaw_delta >> 4) * (int32_t)e / (int32_t)delta_dt * 16);
    int24_t k = (int24_t)((turned + 0x4000) >> 15);
    if (k > FILLER_K) {
        k = FILLER_K;
    } else if (k < -FILLER_K) {
        k = -FILLER_K;
    }
    const uint8_t *src = (const uint8_t *)screen_buffer_ctrl;
    uint8_t *dst = (uint8_t *)draw_buffer_ctrl;
#ifdef FILLER_CHECK
    uint24_t t = CYCLES();
#endif
    turnFrame(dst, src, k);
#ifdef FILLER_CHECK
    // against a per-pixel brute force of the same formula; frozen on the 12th filler
    t = CYCLES() - t;
    const uint8_t *prog = filler_row.prog;
    const uint8_t ka = (uint8_t)(k < 0 ? -k : k);
    const int8_t *hk = filler_h + 160 * ka;
    uint8_t col[160];
    uint24_t d = 0;
    for (uint8_t i = 0; i < prog[0]; i++) {
        col[d++] = 0;
    }
    for (uint8_t i = 0; i < prog[1]; i++) {
        for (uint8_t j = 0; j < prog[4 + 2 * i]; j++) {
            col[d++] = (uint8_t)(prog[3 + 2 * i] + j);
        }
    }
    const uint8_t x0 = prog[0], x1 = 159 - prog[2];
    uint24_t bad = d != 160 - prog[2];
    for (int24_t y = 0; y < 120; y++) {
        int24_t d2 = 2 * (y - horizon_shown) + 1;
        int24_t sign = k < 0 ? -1 : 1;
        if (d2 < 0) {
            d2 = -d2;
            sign = -sign;
        }
        const int24_t above = filler_lim[2 * y], below = filler_lim[2 * y + 1];
        const int24_t lo = sign > 0 ? -above : -below;
        const int24_t hi = sign > 0 ? below : above;
        for (uint8_t x = 0; x < 160; x++) {
            const uint8_t hx = x < x0 ? x0 : x > x1 ? x1 : x;
            int24_t hv = k >= 0 ? hk[hx] : -hk[159 - hx];
            int24_t j = d2 * hv + 512;
            j = j >= 0 ? j / 1024 : -((-j + 1023) / 1024);
            j = j < lo ? lo : j > hi ? hi : j;
            const int24_t r = y + 2 * sign * j;
            const uint8_t v = x > x1 ? dst[y * 320 + x1] : src[r * 320 + (x < x0 ? 0 : col[x])];
            bad += dst[y * 320 + x] != v;
            bad += dst[y * 320 + 160 + x] != v;
        }
    }
    drawFill(0, 0, 70, 20, 0x00);
    pico8UInt((uint24_t)(k + 100), 3, 2, 2, 0x77);
    pico8UInt(bad, 5, 20, 2, 0x77);
    pico8UInt(t, 7, 2, 10, 0x77);
    pico8UInt(check_count, 3, 40, 10, 0x77);
#endif
    // the HUD text, a note, the hotbar's slots and the hearts and hunger above them, unturned
    const uint8_t *kprog = filler_row.prog;
    if (hud_on) {
        keepRect(dst, src, k, kprog, 0, HUD_COLS, 0, HUD_ROWS);
    }
    if (note_on) {
        keepRect(dst, src, k, kprog, hud_note_x, 160, 0, NOTE_ROWS);
    }
    if (hotbar_on) {
        keepRect(dst, src, k, kprog, HOTBAR_XL, HOTBAR_XR, BAND_Y0, BAND_Y1);
    }
#ifdef FILLER_CHECK
    if (++check_count == 12) {
        swapBuffer();
        for (;;) {
        }
    }
#endif
    cost = ticks() - start;
    swapBuffer();
}

void fillerShown(uint8_t real) {
    const uint24_t now = ticks();
    interval = now - swap_time;
    swap_time = now;
    yaw_shown = player_yaw;
    horizon_shown = cam_horizon;
    if (!filler_row_off[1]) {
        for (uint8_t r = 1; r < 120; r++) {
            filler_row_off[r] = filler_row_off[r - 1] + 320;
        }
    }
    last_real = real;
}

#pragma clang attribute pop
