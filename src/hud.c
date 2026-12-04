// The HUD (hud.h).
#include <fontlibc.h>
#include <graphx.h>

#include "display.h"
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

#pragma clang attribute pop
