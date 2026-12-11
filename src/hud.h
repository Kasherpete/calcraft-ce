// The on-screen HUD (FPS, voxels on screen, frame time), shown while hud_shown is set (the title's
// settings toggle it), and the cycle counter behind it. The per-phase profiling counters (PROF())
// are only in builds with -DPROFILE (the bench); otherwise PROF() is empty and compiles away. The
// text costs about 60k cycles, 1.2 ms, per frame while shown.
#ifndef HUD_H
#define HUD_H

#include <stdint.h>
#include <sys/timers.h>

#include "engine.h"

// Timer 2 counts CPU cycles (48 MHz) and is left free-running (hudInit). Read the low 24 bits
// directly: timer_Get() hangs with TIMER_CPU. A difference of two reads is right across the 24-bit
// wrap as long as the interval is under 2^24 cycles (349 ms)
#define CYCLES()   (*(volatile uint24_t *)TIMER_COUNT_ADDR(2))

// the rows the HUD draws into: deinterlaceFrame copies them while it is shown
#define HUD_ROWS   28

extern uint8_t hud_shown;

// the font and the cycle counter
void hudInit(void);
// FPS, V = boxes projected this frame (voxels that passed culling and the facing test),
// F = the previous frame's total excluding the wait for the LCD
void hudDraw(uint8_t fps, uint24_t voxels, uint24_t frame_cycles);

#ifdef PROFILE
#define PROF(...)  __VA_ARGS__

// per-phase totals since startup (the bench reads and resets them)
extern uint24_t prof_sorts, prof_loads, prof_chunks, prof_records, prof_occluded;
extern uint32_t prof_sort_cycles, prof_load_cycles, prof_cull_cycles, prof_proj_cycles, prof_fill_cycles, prof_occ_cycles;
#else
#define PROF(...)
#endif

// autosave (worldAutosave): the icon, drawn into the frame on screen; each call moves its dot on
void hudSaving(void);
// The hotbar: 9 slots, the hearts and the hunger, at full resolution at the bottom centre (fill.h:
// the slots are in rows fill.S leaves alone while hotbar_on; the hearts and hunger lie over the world). hotbarShow (each frame, before
// projectScene) turns it on or off and draws it into both frames when it is new or changed
#define HOTBAR_SLOTS  9
// The inventory: INV_SLOTS slots, the first HOTBAR_SLOTS of them the hotbar. A slot holds a block
// (0 .. MAT_COUNT - 1), an item or INV_EMPTY. Every block is in exactly one slot and never runs out,
// but TNT (the first gunpowder) and glass (smelting sand) only once unlocked; an item has a slot
// once its count is above 0. Moving swaps two slots, so nothing is ever lost
#define INV_SLOTS    27
// then the furnace's input, fuel and output slots (one furnace's worth, shared by every furnace)
#define FURNACE_IN   INV_SLOTS
#define FURNACE_FUEL (INV_SLOTS + 1)
#define FURNACE_OUT  (INV_SLOTS + 2)
#define ITEM_KINDS   5                  // item MAT_COUNT + MOB_*: what that mob drops; then smelted ones
#define ITEM_GUNPOWDER (MAT_COUNT + 1)
#define ITEM_CHICKEN   (MAT_COUNT + 2)
#define ITEM_COOKED    (MAT_COUNT + 3)
#define ITEM_CHARCOAL  (MAT_COUNT + 4)
#define ITEM_MAX     99                 // of one item
#define INV_EMPTY    0xff
typedef struct {
    uint8_t slot[INV_SLOTS + 3];
    uint8_t count[ITEM_KINDS];
    uint8_t fuel;                       // smelts the fuel last burnt still gives (0 .. 7)
    uint8_t fur_x, fur_z;               // the furnace last opened: its cell's low bytes (the window
    int8_t  fur_y;                      // is narrower than 256), FUR_NONE in fur_y if none
    uint8_t achieved[4];                // achievement bits
} inventory_t;                          // as saved in the world file (world.c)
#define FUR_NONE     127                          // as saved in the world file (world.c)
extern inventory_t inventory;
extern const inventory_t inventory_default;
#define hotbar_items  (inventory.slot)
uint8_t inventoryValid(const inventory_t *v);    // a file's: the rules above hold
void inventoryStamp(void);                       // health and hunger into inventory.achieved
void inventoryUnstamp(void);                     // and back out (worldOpen)
uint8_t inventoryChanged(void);                  // not the default
void inventoryAdd(uint8_t item);                 // one more of item
// [prgm] in game: the inventory over the last frame, until [prgm] or [clear]. The game waits.
// furnace: a furnace's panel above it (input, fuel, output)
void inventoryOpen(uint8_t furnace);
// the furnace at cell (x, y, z) is the one whose slots the menu shows and that glows while cooking
void furnaceAt(int24_t x, int24_t y, int24_t z);
// the furnace smelts one a second (hudUpdate, and the menu while it shows): raw chicken into cooked,
// logs into charcoal, sand unlocks glass; gunpowder burns for 4, charcoal for 8. Set while it
// smelts (scene.c: the door glows)
extern uint8_t furnace_cooking;
// eat the cooked chicken in hotbar slot s: 1, or 0 if not hungry
uint8_t hudEat(uint8_t s);
// while playing, per frame: the furnace, hunger falling, health coming back while nearly full
void hudUpdate(uint24_t dt);
extern uint8_t hotbar_slot;                         // the one selected (hotbarSelect)
// health and hunger in half icons, 0 .. 20 (monsters take health, time takes hunger, cooked chicken
// gives it back; neither is saved): hotbarOverlay picks up a change
#define HEALTH_MAX 20
extern uint8_t hud_health, hud_hunger;
void hotbarShow(uint8_t on);
// the hearts and hunger over the world: into the frame being drawn, after deinterlaceFrame
void hotbarOverlay(void);
void hotbarSelect(uint8_t slot);
// draw it again: something wrote over it (worldAutosave builds the file in BUFFER_2)
void hotbarRedraw(void);

// a note (autosave failed, an achievement) at the top right of the frame being drawn:
// deinterlaceFrame(HUD_ROWS). main shows hud_note while hud_note_time (clock ticks) lasts
void hudNote(const char *s);
#define NOTE_TICKS   (5 * CLOCKS_PER_SEC)
extern const char *hud_note;
extern uint24_t hud_note_time;

// Achievements, per world (bits in inventory.achieved, saved with the inventory). The first five
// are the items MAT_COUNT + 0 .. 4 coming into the inventory (inventoryAdd)
#define ACH_ZOMBIE    0
#define ACH_CREEPER   1
#define ACH_CHICKEN   2
#define ACH_COOK      3
#define ACH_CHARCOAL  4
#define ACH_GLASS     5
#define ACH_TNT       6
#define ACH_TORCH     9
#define ACH_EAT       10
#define ACH_FUSE      11
#define ACH_BLAST     12
#define ACH_EXPLORE   14
#define ACH_COUNT     12                    // how many there are
// IDs are the saved bits, so they are never renumbered: 7, 8 and 13 were removed ones
#define ACH_IDS       (ACH_EXPLORE + 1)
#define ACH_EXPLORE_DIST 128                // cells (x + z) from the spawn
// by ID, NULL for a removed one
extern const char *const ach_name[ACH_IDS], *const ach_how[ACH_IDS];
// the first time: the bit and a note ("achievement: " and its name)
void achieve(uint8_t a);
uint8_t achieved(uint8_t a);

#endif
