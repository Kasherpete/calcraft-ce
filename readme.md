# CALCRAFT

A fast Minecraft-style voxel game for the **TI-84 Plus CE**!


![Walking through the test world](docs/screen43254.png)
![The random boxes world](docs/screen3258943285.png)

## How to Install

1. Get `CALCRAFT.8xp` and `world.8xv` from the [releases](https://github.com/Kasherpete/calcraft-ce/releases) page.
2. Send them to your calculator, along with the
   [CE C libraries](https://github.com/CE-Programming/libraries/releases) (`clibs.8xg`). Make sure they go into archive, not RAM.
3. Run `CALCRAFT`. On TI-OS 5.8 and later you need [arTIfiCE](https://yvantt.github.io/arTIfiCE/)
   to run it.

> [!IMPORTANT]
> Make sure you have nothing in RAM! As hard as I try to optimize Calcraft, unfortunately it uses over 100kb of memory. If you try to load Calcraft anyways, it may run but you won't be able to save your progress until there's enough memory.

If the calculator asks to garbage collect when the game starts, choose Yes: it makes room for
autosave. If you're having trouble installing everything, there's a more detailed guide on [my website](https://kasher.dev/calcraft).

## Features

### Day/night cycle

Day lasts about 9 minutes, and night lasts roughly 5. The sky's color pallete is also dynamically adjusted along with each block's shading, so you can see the transition between dusk/night/dawn.

![](docs/5xafdasdf.png)

### Lighting

Torches help light up about a 6 block radius from the center, and per-block lighting values are computed every time a torch is placed or destroyed. Torches can also be placed against blocks!

![lighiting](docs/fdgslkdfjgsdgf.png)

## Controls

| Key | Action |
|---|---|
| [up] / [down] | walk forwards / backwards |
| [left] / [right] | turn |
| [alpha] / [stat] | strafe left / right |
| [mode] / [apps] | look up / down |
| [2nd] | jump |
| [math] | crouch |
| [del] | break a block |
| [x,t,θ,n] | place a block |
| [graph] | select block in hotbar |
| [clear] | pause menu |

You can also check the controls in-game, under **Settings > How to Play**.

## Building and breaking

![The crosshair, its material swatch and the highlighted block](docs/editing.png)

- You can't look up or down: move the crosshair instead. It shows while you are editing, and
  hides after 15 seconds unused (**Settings > Hide aim**: 5-60 seconds, or never).
- The block you are aiming at is highlighted, and the square beside the crosshair is the material
  you will place.
- Blocks can be placed and broken up to 5 cells away. Holding the key repeats.
- An X in place of the crosshair means the edit was refused: nothing in reach, you are in the way,
  or there is no room for more changes there.
- The ground itself can't be dug.

## Worlds

![World list](docs/worlds.png)

**Play** lists the worlds on your calculator (up to 16). You can also make a **New** empty world or
**Rename** one.

## Saving and settings

| ![Pause menu](docs/pause.png) | ![Settings](docs/settings.png) |
|:-:|:-:|

- **Save & Quit** keeps your changes and your position. **Quit Without Saving** discards changes
  since the last save, without asking.
- **Autosave** (on by default) saves every 5 minutes.
- Saving needs free RAM and storage. The game tells you if there isn't enough.
- **Render distance** (8-24) and **fog** trade view for speed. **FPS info** shows a performance
  readout.

---

The rest of this page is for developers. [CLAUDE.md](CLAUDE.md) has the full technical description.

## How it works

A real-time voxel renderer in C and eZ80 assembly, for a 48 MHz CPU with no FPU and no hardware
divide.

- **Display:** 160 x 120 logical pixels in 16 colours (4bpp mode), double buffered.
- **World:** 8 x 8 chunk columns in an AppVar; the 7 x 7 around the player are kept in RAM.
- **Projection** (`src/project.S`): culling, then perspective from log/exp tables.
- **Rasterizer** (`src/fill.S`): front to back with per-row coverage, so hidden pixels are never
  written.
- **Extras:** distance fog, level of detail, merged wall faces, near-plane clipping, and the LCD's
  hardware cursor as the crosshair.

## Building

You need the [CE C toolchain](https://ce-programming.github.io/toolchain/) (CEdev v15) with
**ez80-clang v22 or newer** (take `ez80-clang` and `ez80-link` from the
[nightly release](https://github.com/CE-Programming/llvm-project/releases/nightly) into
`CEdev/bin`), and Python 3.

```sh
make          # bin/CALCRAFT.8xp and the worlds (WORLD, TUTORIAL, ISLANDS, PLAINS .8xv)
make debug    # -O0 with dbg_printf
make emu      # draws the crosshair in software, for CEmu 2.0 (no hardware cursor)
```

Custom worlds: `utils/make_world.py` (its docstring documents the options and file format).

For VS Code IntelliSense, set the compiler path in `.vscode/c_cpp_properties.json` to
`CEdev/bin/ez80-clang` and the include path to `CEdev/include`.

## Testing

These run in [CEmu](https://ce-programming.github.io/CEmu/) and need a ROM image, `clibs.8xg` and
`arTIfiCE_v2.1.8xp` (paths at the top of `utils/run_cemu.sh`).

```sh
utils/run_cemu.sh                                  # run the build, screenshots in /tmp/cemu_run
utils/bench/run_bench.sh /tmp/b -DBENCH_VIEWS=100  # cycle counts per phase
utils/bench/run_bench.sh /tmp/b -DFILL_REFERENCE   # compare frames with the C rasterizer
utils/test/run_collide_test.sh /tmp/c              # scripted collision test
```

## TODO

- [x] Merge coplanar faces of big flat objects (walls, steps): side faces in runs of up to 8, one
      orientation per chunk (tops and vertical merging not yet)
- [x] Clip boxes at the near plane instead of stretching them
- [x] Write runtime world changes back to the file (an edit log appended to the AppVar)
- [x] Distance fog (on in every build)
- [x] Use a scratch AppVar for more memory (bss is nearly full)
- [x] Add main menu (ideally with a world rendering in the background) with "Play", "Settings", and "Quit"
- [x] Add world menu, and let users select world to load
- [x] Add settings menu with render distance and FPS toggle
- [x] Remove draw time from HUD, add voxel count
- [x] Add pause menu
- [x] Update title edition text
- [x] Make the world editable (place and break blocks)
- ~~[ ] Every other turning frame, shift the whole frame (ripoff DLSS)~~
- [x] Add other screens in settings (update, changelog, credits)
- [x] Add wireframe around the voxel the cursor's facing
- ~~[ ] Fix steady FPS (it seems to lower FPS below the 60/n snap)~~ just remove steady FPS bro
- [x] Toggling "show FPS on world load decreases render dist, toggling it back doesn't have any effect
- [x] Show cursor again when an edit is made, not just when the cursor is moved
- [x] Add game tutorial
- [x] Make crosshair X for only a second, even while button is being held
- [x] Make zoom/trace buttons increment the length of entire selected voxel, rather than just by pixel
- [x] Prompt user to save when 1024 edits are made (when autosave is off)
- [x] Implement autosave
- [x] Better handle the garbage collector
- [x] Add lighting/shadows
- [x] Add HD and/or inventory
- [x] Make settings menu scroll, add auto-hide crosshair toggle
- [x] autosave makes keys act up even in CEmu
- [x] Fix lighting glitch
- ~~[ ] Make leaves have a bit of day lighting~~
- [x] Add shadows
- [x] Fix minor shadow glitches
- [x] Resize MAX_PROJECTED when turning (more FPS)
- [x] Add torch instead of lamp
- [ ] Add entities and items
- [ ] add weather
- [ ] Add animations for breaking blocks
- [ ] Add game modes with inventory

## Changelog

**v1.6.1** - Added torches

**v1.6.0** - Moved self-modifying assembly into cursor RAM where reads are 25% faster, moved most of projectRecord, fillScene, and sortRecords into flash cache (hardware revision M+) where reads are up to 50% faster, updated ground plane optimization techniques, updated garbage collection handler, dynamically resize MAX_PROJECTED for certain graphics-intensive scenes

**v1.5.6** - Replaced neighboring voxels on ground plane with panels, up to 40% FPS improvement in views with water, shadows, or lamp lighting

**v1.5.5** - Added shadows

**v1.5.4** - Fixed bug with wrong keys being registered after world rename or autosave. When an OS call is made, TI-OS enables interrupts, messing up the MODE_3_CONTINUOUS keypad mode. Also set compiler optimizations to -Oz instead of -O3

**v1.5.3** - Performance optimizations for lighting, updated menu colors

**v1.5.2** - Added lamp to light up nearby blocks at night

**v1.5.1** - Added day/night cycle with rotating color palette, added much smoother dithering technique (only 0.7% performance overhead), updated color palette and material/block types

**v1.5.0** - Updated cursor behavior, removed steady FPS from settings, added autosave, block highlighting, various minor changes

***v1.4.0*** - Added world editing (crosshair with vertical movement), blocks can be placed and deleted

***v1.3.1*** - Added steady FPS option

***v1.3.0*** - Calculates fog and render distance based off radius instead of depth, skip projecting rectangle LODs the renderer knows will be hidden (6% FPS improvement), optimized LOD calculations (4% FPS improvement), Added icon, many other minor changes

***v1.2.1*** - Memory and performance optimizations

***v1.2.0*** - Merged faces: walls and the sides of steps are drawn as runs of up to 8 faces
(world format 3). About 4-6% faster up close and walking, the same at a distance.

***v1.1.0*** - Render distance 16 -> 24 (7 x 7 chunk window, chunks in bss, spare VRAM and a scratch
AppVar), near-plane clipping (walls no longer vanish when you stand against them), a distance fog
build (`make fog`), and the 2 x 2 pixel level of detail removed.

***v1.0.0*** - Filled voxel rendering with hidden surface removal, chunked worlds in an AppVar,
level of detail, a ground plane, crouching and jumping, collision with the world (walls, floors,
ceilings, jumping onto voxels). Code split into modules; faster chunk culling and camera setup.

***v0.2.7*** - Added DrawBasePlane, multiple bug fixes, small optimizations, and code changes

***v0.2.6*** - Fully implement planes, optimize existing algorithms, updated trapezoid routine, other small changes

***v0.2.5*** - Fix clipping algorithm, improve `powAZx50.py` script, fix render algorithm, add coordinate view, add basic `drawPlane()` function - only able to lay flat.

 - Note: v0.2.4 was skipped...I did a funny and accidentally labelled it as v0.2.5.

***v0.2.3*** - Add fully functioning `sortCoordinateList()` method, optimize filling algorithm, add functionality for drawing only visible parts of an object.

***v0.2.2*** - Code cleanup, remove excess code, optimizations, removed vertex cache, currently the fastest version.

***v0.2.1*** - Added cache for common vertices. May be slower? We'll see, for now the cache is set to 1.

***v0.2.0*** - **Massive** speed boost, over 6x speed

***v0.1.0*** - First demo
