// Voxel engine demo: a title screen (settings, a world list), then walk around the chosen world
// (world.h: any AppVar starting with WORLD_MAGIC), placing and breaking blocks (edit.h). [clear]
// opens the pause menu (title.h), which resumes or quits, with or without saving the position and
// the edits. With no world at startup the title says where to get one, over a black screen.
//
// A frame: move the player, set up the camera, load chunks that came into view, project and
// rasterize the scene (before the wait: none of it touches a frame buffer, so it overlaps the LCD
// showing the last frame), wait for the back buffer, draw the spans, de-interlace and swap.
#include <fileioc.h>
#include <intce.h>
#include <keypadc.h>
#include <time.h>
#include <sys/timers.h>
#include <ti/vars.h>

#include "camera.h"
#include "chunks.h"
#include "colours.h"
#include "crosshair.h"
#include "display.h"
#include "draw.h"
#include "edit.h"
#include "fill.h"
#include "flashcode.h"
#include "hud.h"
#include "player.h"
#include "scene.h"
#include "title.h"
#include "world.h"

// Not per-box code: built for size (CLAUDE.md, "Memory"). Saves ~15 KB of RAM over -O3 inlining
#pragma clang attribute push (__attribute__((minsize)), apply_to = function)

#define AUTOSAVE_TICKS  (5 * 60 * CLOCKS_PER_SEC)   // playing time between autosaves
_Static_assert(AUTOSAVE_TICKS < 0x1000000 - CLOCKS_PER_SEC, "the autosave clock is 24 bits");
#define NOTE_TICKS  (5 * CLOCKS_PER_SEC)            // how long a failed autosave's note shows
#define MAX_DT  (CLOCKS_PER_SEC / 8)  // clamp the frame time so a stall does not teleport the player

static uint8_t gc_wanted;       // the Running Slower notice chose Garbage Collect: main runs it after play

static int play(void) {

    // the loading screen, first: the world's CRC check takes a while (~2 s for 36 KB)
    displayLoading();
    uint8_t loading = 1;

    // wait until the keys that started the program are released
    while ((kb_Data[1] & kb_2nd) || (kb_Data[6] & kb_Enter)) {
        msleep(100);
        kb_Scan();
    }

    // the chunk memory (bss and VRAM; the bench adds a scratch AppVar, created before the world is
    // opened, as creating a variable may move it), then the world file. On an error displayError
    // gives the LCD back and reports it
    // the hottest routines run from flash if it can be done (before anything is opened); if not, a
    // notice says why
    displayStatus("preparing...");
    const uint8_t fast = flashCodeInit();
    if (!windowAlloc()) {
        return 0;
    }
    titleLoadSettings();
    displayStatus("checking world...");
    const uint8_t start_err = worldStart();
    if (start_err != WORLD_OK) {
        titleNoWorld(world_count ? worldError(start_err) : NULL);   // world stays NULL
    }
    if (fast != FAST_OK) {
        titleFastNotice(fast);
    }
    coloursInit();
    playerSpawn();              // the title screen first, from the spawn; [play] spawns again
#ifdef DEMO_MOBS
    {   // around the test world's spawn (24, 24), in the open field ahead, clear of its wall (x 21), pillar and tree
        static const struct { uint8_t type; uint8_t x2, z2; } demo[] = {   // cells in halves
            {MOB_ZOMBIE, 47, 57}, {MOB_CREEPER, 52, 56}, {MOB_CHICKEN, 49, 53}, {MOB_CHICKEN, 45, 54},
            {MOB_ZOMBIE, 54, 63}, {MOB_CREEPER, 50, 63},
        };
        for (uint8_t i = 0; i < sizeof demo / sizeof demo[0]; i++) {
            mobs[i].x = demo[i].x2 * 128;
            mobs[i].z = demo[i].z2 * 128;
            mobs[i].y = 0;
            mobs[i].type = demo[i].type;
        }
        mob_count = sizeof demo / sizeof demo[0];
    }
#endif
    uint8_t title = 1;
    uint8_t paused = 0;         // the pause menu over the frozen world
    uint8_t save = 0;           // Save & Quit: the date, the position and the edit log are saved at exit
    uint8_t clear_last = 0;     // [clear] was down last frame (a held one pauses once)
    uint24_t autosave_time = 0; // playing time since the last autosave (or the start)
    const char *note = NULL;    // why the last autosave failed, shown for note_time
    uint24_t note_time = 0;

    hudInit();
    displayStatus("starting...");
    displayInit();

    cameraInit();
    sceneInit();
    windowInit();
    if (world) {
        displayStatus("loading chunks...");
        setupCamera();
        windowFollow();
    }
    crosshairInit();            // hidden until the game starts
    displayProgress(LOADING_FULL);

    // FPS calculation
    uint8_t frame_count = 0;
    clock_t start_time = clock();
    uint8_t fps = 0;

    // profiling: the previous frame's work time, excluding the wait for the LCD (shown one frame late)
    uint24_t frame_cycles = 0;

    // the keypad rescans by itself, so kb_Data stays current without kb_Scan(). Restored on exit
    const uint8_t kb_mode = kb_GetMode();
    kb_SetMode(MODE_3_CONTINUOUS);

    for (;;) {

        const uint24_t frame_start = CYCLES();
        frame_count++;

        // the time this frame moves by: from the last frame's appearance on screen to its own
        // (display.h, frame pacing)
        const uint24_t dt = paceDt(MAX_DT);
        const clock_t now = clock();

        // FPS, once a second
        if (now - start_time >= CLOCKS_PER_SEC) {
            fps = frame_count;
            frame_count = 0;
            start_time = now;
        }

        if (title || paused) {
            const uint8_t choice = titleUpdate(dt);
            if (choice == TITLE_GC) {
                gc_wanted = 1;
                break;
            }
            if (choice == TITLE_QUIT) {
                break;
            }
            if (choice == TITLE_SAVE_QUIT) {
                save = 1;
                playerSave();
                break;
            }
            uint8_t start = choice == TITLE_START;      // after the low memory notice
            if (choice == TITLE_RESUME) {
                paused = 0;
                clear_last = kb_Data[6] & kb_Clear;     // [clear] resumed: not a pause again
                editResume();
            }
            if (choice == TITLE_PLAY) {
                // another world than the one behind the title: the loading screen while it is
                // checked (on an error the open one stays, and the title shows why)
                uint8_t err = WORLD_OK;
                const uint8_t w = titleWorld();
                if (w != world_current) {
                    displayReload();
                    displayStatus("checking world");
                    loading = 1;
                    err = worldSelect(w);
                    if (err == WORLD_OK) {
                        coloursInit();
                        windowInit();       // windowFollow below loads it all
                    } else {
                        titleError(worldError(err));
                    }
                }
                if (err == WORLD_OK) {
                    // the game takes most of the RAM: a large archived world may not fit to be
                    // saved. Say so first (from its spawn behind the notice), then play it anyway
                    uint24_t need, avail;
                    playerSpawn();
                    if (worldCanSave(&need, &avail, EDIT_MAX)) {
                        start = 1;
                    } else {
                        titleLowMemory(need, avail);
                    }
                }
            }
            if (start) {
                playerSpawn();
                title = 0;
                autosave_time = 0;
                clear_last = kb_Data[6] & kb_Clear;
                editResume();
            }
        } else {
            const uint8_t clear = kb_Data[6] & kb_Clear;
            if (clear && !clear_last) {
                paused = 1;
                titlePause(worldCanSave(NULL, NULL, edit_count));
            } else {
                playerUpdate(dt);
                editUpdate(dt);         // before projectScene: it may change chunks
                day_time += dt / 2;
                autosave_time += dt;
                // only with edits: each save leaves the old file as garbage in the archive
                if (autosave_time >= AUTOSAVE_TICKS && autosave_on && edit_count) {
                    playerSave();
                    note = worldAutosave();
                    note_time = NOTE_TICKS;
                    windowInit();       // windowFollow below loads it all again
                    hotbarRedraw();     // the merge used BUFFER_2
                }
                note_time = note_time > dt ? note_time - dt : 0;
                if (autosave_time >= AUTOSAVE_TICKS) {
                    autosave_time = 0;
                }
            }
            clear_last = clear;
        }
        // The OS archive calls (autosave, renaming a world) return with interrupts on, and the OS
        // handler then takes the keypad: mode 1, where a key reads in other groups too. Take it back
        if (kb_GetMode() != MODE_3_CONTINUOUS) {
            int_Disable();
            kb_SetMode(MODE_3_CONTINUOUS);
        }
        const uint8_t menu = title || paused;
        crosshairShow(!menu && edit_active);
        hotbarShow(!menu && !loading);  // before projectScene: fill.S leaves its rows alone
        coloursUpdate(menu);         // before the chunks are filled
        // [left]/[right] held: the far boxes are not looked at, drop some to keep the frame short
        max_projected = (!menu && (kb_Data[7] & (kb_Left | kb_Right))) ? MAX_PROJECTED_TURN : MAX_PROJECTED;
        if (world) {
            setupCamera();
            windowFollow();
        }
        if (loading) {
            displayProgress(LOADING_FULL);
        }

        // cull, project and rasterize before the wait (fill.h: unless the span list overflows)
        if (world) {
            projectScene(draw_buffer_ctrl);
        }
        if (menu) {
            titlePoll();
        } else {
            editPoll();
        }

        // idle time, so it is left out of the frame time
        uint24_t wait_cycles = CYCLES();
        waitForBufferScan();
        wait_cycles = CYCLES() - wait_cycles;
        if (menu) {
            titlePoll();
        } else {
            editPoll();
        }

        // copy the drawn rows to the rows below (all of them under the menu text), and show the frame
        if (!world) {
            // no world (only on the title): black, the even rows, then copied down
            drawFill(0, 0, GFX_LCD_WIDTH, GFX_LCD_HEIGHT, 0x00);
            titleDraw();
            deinterlaceRows((uint8_t *)draw_buffer_ctrl, GFX_LCD_WIDTH);
        } else if (menu) {
            // every viewport pixel of the field: the visible parts of the boxes and the background
            drawSpans();
            titleDraw();
            deinterlaceFrame(GFX_LCD_HEIGHT);
        } else {
            drawSpans();
            crosshairDraw();
            const uint8_t noted = note && note_time;
            if (hud_shown) {
                hudDraw(fps, num_projected, frame_cycles);
            }
            if (noted) {
                hudNote(note);
            }
            deinterlaceFrame(hud_shown || noted ? HUD_ROWS : 0);
            hotbarOverlay();
        }
        uint24_t present_start = CYCLES();
        presentFrame();
        wait_cycles += CYCLES() - present_start;    // its wait for the pace is idle too
        if (loading) {
            displayLoadingEnd();     // the first frame replaces the loading screen
            loading = 0;
        }
        coloursShow(menu);           // after the loading screen, which has the daylight palette

        frame_cycles = CYCLES() - frame_start - wait_cycles;
    }

    // The world's last played date, the player's position and the edit log last (only on Save & Quit): archiving
    // it may show the OS garbage collection screen, and it needs free RAM, so a scratch AppVar (the
    // bench's, or an older version's) goes first
    kb_SetMode(kb_mode);
    if (save) {
        worldMerge();           // before displayEnd: it builds the file in VRAM
    }
    crosshairEnd();
    displayEnd();
    windowFree();
    if (!worldClose(save) && save) {
        // not enough free RAM to move the archived world to RAM (worldCanSave)
        displayError("Not saved: not enough", "free RAM for this world.");
    }
    worldArchivePending();      // worlds renamed or created on the title
    titleSaveSettings();
    return 0;
}

// Garbage collection at startup, if an autosave would need one (worldArchiveRoom): it runs while
// the OS has the screen, not over the game. There is no OS call for it, so a BASIC program of the
// GarbageCollect command (the OS asks first) runs, and the game starts from afterGc
#define GC_PRGM  "CCGC"

static int afterGc(void *data, int retval) {
    (void)data;
    (void)retval;
    ti_DeleteVar(GC_PRGM, OS_TYPE_PRGM);
    return play();
}

// runs the collection, then the game from afterGc; returns only if it could not run it
static void runGc(void) {
    static const uint8_t prgm[] = {0xBB, 0xCE};     // the GarbageCollect token
    const uint8_t h = ti_OpenVar(GC_PRGM, "w", OS_TYPE_PRGM);
    if (h) {
        const uint8_t ok = ti_Write(prgm, sizeof prgm, 1, h) == 1;
        ti_Close(h);
        if (ok) {
            os_RunPrgm(GC_PRGM, NULL, 0, afterGc);
        }
        ti_DeleteVar(GC_PRGM, OS_TYPE_PRGM);
    }
}

int main(void) {
    if (!worldArchiveRoom()) {
        runGc();
    }
    const int r = play();
    if (gc_wanted) {
        runGc();
    }
    return r;
}

#pragma clang attribute pop
