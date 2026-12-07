// Filler frames while turning: between two rendered frames, the last one rotated by the yaw the
// player has turned since, at most FILLER_K half steps (a yaw turn has no parallax: a column remap
// and a vertical scale per column, utils/gen_filler.py), so the screen updates about twice as often
// while turning. Only when the real frames are FILLER_JUMP half steps apart or more (filler.c).
// The HUD text and note boxes and the hotbar's hearts and slots are copied unturned, and nothing else is turned
// in from under them.
//
// Buffers: the last real frame S is shown, B is free. fillerBase gives projectScene S to draw
// into; when the filler is due (fillerPoll, between chunks), or at the latest at waitForBufferScan
// (fillerRun from there, also via fill.S on a span list overflow), S rotated is written into B and
// handed to the LCD (swapBuffer); the wait then returns once it shows, and S is drawn as usual.
#ifndef FILLER_H
#define FILLER_H

#include <stdint.h>

extern uint8_t filler_on;          // Settings > Filler (title.c): off, no filler frames at all
extern uint8_t filler_pending;     // this frame draws into the shown frame: a filler must come first

// before projectScene: the frame to draw into (draw_buffer_ctrl, or with a filler due, the shown
// one). on: playing (not a menu, loading or a frame after an autosave); dt as playerUpdate's; hud:
// the HUD shows, note: a note shows (their rectangles are copied unturned)
uint24_t fillerBase(uint8_t on, uint24_t dt, uint8_t hud, uint8_t note);

// between chunks (projectScene): the filler, if it is time
void fillerPoll(void);

// the filler now (waitForBufferScan, when one is pending)
void fillerRun(void);

// after presentFrame: real = the frame was a game frame (fillers may follow it)
void fillerShown(uint8_t real);

// fillerRowAt (filler.S) reads its row from here: offsets fixed there (R_*)
typedef struct {
    uint8_t pad[3];
    uint8_t *dst;               // 3: the destination row
    const uint8_t *src;         // 6: the source row
    const uint8_t *prog;        // 9: the row program (filler_tables.h)
    const uint8_t *inv;         // 12: the step columns, 256-aligned
    uint24_t t;                 // 15
    uint24_t step;              // 18
    uint8_t n, x, rest;         // 21
    int24_t delta;              // 24
    uint8_t j0, j0_pad[2];      // 27: + 128
    uint8_t j1, j1_pad[2];      // 30: + 128
    uint24_t t0;                // 33
    const uint8_t *frame;       // 36: the source frame
} filler_row_t;
_Static_assert(__builtin_offsetof(filler_row_t, frame) == 36 && __builtin_offsetof(filler_row_t, j0) == 27,
               "filler.S R_* offsets");
extern filler_row_t filler_row;
extern uint24_t filler_row_off[120];
extern uint8_t filler_lim[240];

// filler.S: one row of the turned frame (its header comment)
void fillerRowAt(uint8_t *dst, uint8_t y, int8_t sign);

#endif
