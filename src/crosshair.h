// The crosshair: the LCD controller's hardware cursor (sys/lcd.h). The PL111 overlays a 32x32
// 2 bpp image on the picture as it scans out, so nothing is drawn into the frame: no cost per frame,
// no de-interlacing, and it is in LCD pixels (320x240, twice the logical resolution).
//
// The image: a plus that inverts what is under it (visible on any colour), with a swatch of the
// material to place at its lower right; a second image has an X instead (an edit refused). The
// cursor palette's first colour is the material's (its top face), the second black (the outline).
//
// CEmu v2.0 does not draw the cursor (its emulation came later, in CEmu master in May 2025), so it
// is missing from CEmu screenshots; it shows on hardware.
#ifndef CROSSHAIR_H
#define CROSSHAIR_H

#include <stdint.h>

// LCD rows the crosshair's centre may be at (the image is 32 rows, centred): CROSSHAIR_CENTRE is
// the horizon, where a ray from the eye is level
#define CROSSHAIR_CENTRE  120
#define CROSSHAIR_MIN     16
#define CROSSHAIR_MAX     188    // its swatch (to +12) stays above the hotbar (fill.h: LCD row 2 HOTBAR_Y0)

// the images and the palette, hidden. After displayInit
void crosshairInit(void);
// shows or hides it (main: only while playing)
void crosshairShow(uint8_t on);
// its centre at LCD row row (CROSSHAIR_MIN .. CROSSHAIR_MAX; the game keeps it at CROSSHAIR_CENTRE: the view pitches instead), between the LCD columns 159 and 160
void crosshairSetRow(uint8_t row);
// the swatch: material m, none if m >= MAT_COUNT (an item or an empty slot selected)
void crosshairSetMaterial(uint8_t m);
// the X instead of the plus (an edit refused), or the plus again
void crosshairDenied(uint8_t on);
// the breaking bar below the plus: n of 6 steps filled, none if 0
void crosshairProgress(uint8_t n);
// hidden, and the LCD timing as it was. Before displayEnd
void crosshairEnd(void);

// SOFT_CROSSHAIR (make emu, for CEmu 2.0): drawn into the back buffer instead, after drawSpans
#ifdef SOFT_CROSSHAIR
void crosshairDraw(void);
#else
static inline void crosshairDraw(void) {}
#endif

#endif
