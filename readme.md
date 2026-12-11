# CALCRAFT

A fast Minecraft-style voxel game for the **TI-84 Plus CE**!


![Walking through the test world](docs/demo.png)

## How to Install

1. Get `CALCRAFT.8xp` and `world.8xv` from the [releases](https://github.com/Kasherpete/calcraft-ce/releases) page.
2. Send them to your calculator, along with the
   [CE C libraries](https://github.com/CE-Programming/libraries/releases) (`clibs.8xg`). Make sure they go into archive, not RAM.
3. Run `CALCRAFT`. On TI-OS 5.8 and later you need [arTIfiCE](https://yvantt.github.io/arTIfiCE/)
   to run it.

> [!IMPORTANT]
> Make sure you have nothing in RAM! As hard as I try to optimize Calcraft, unfortunately it uses over 100kb of memory. If you try to load Calcraft anyways, it may run but you won't be able to save your progress until there's enough memory.
>
> If the calculator asks to garbage collect when the game starts, choose Yes: it makes room for
autosave. If you're having trouble installing everything, there's a more detailed guide on [my website](https://kasher.dev/calcraft).

> [!NOTE]
> **AI usage disclosure:** A lot of the *newer* code included in this project was created with the assistance of AI. This being said, I still take the time to rigorously audit and review any code I didn't write myself.

## Features

Calcraft comes with most of the basic features you'd expect, such as:

- Moving around the world (including jumping and crouching)
- Placing/breaking blocks
- Looking up/down using the Y-shear technique

The render distance is also set to 24 by default, and it's typically able to hold 25 FPS (though it can drop to 15 in views with over 300 blocks).

### Day/night cycle

Day lasts about 4.5 minutes, and night lasts roughly 2.5. The sky's color pallete is also dynamically adjusted along with each block's shading, so you can see the transition between dusk/night/dawn.

![](docs/5xafdasdf.png)

### Lighting

Torches help light up about a 6 block radius from the center, and per-block lighting values are computed every time a torch is placed or destroyed. Torches can also be placed against blocks!

![lighiting](docs/fdgslkdfjgsdgf.png)

### Monsters

Calcraft has two monster types: zombies and creepers. Each take two hits to kill, and follow you around the map.

![monsters](docs/monsters.png)

### Food

Chickens will regularly spawn around the world during the day, which will give you raw chicken. Raw chicken only gives 1 hunger point back, but you can cook it in a furnace using gunpowder or charcoal to make cooked chicken - which gives 6 hunger points back.

![food](docs/food.png)

### Worlds

![World list](docs/selectworld.png)

**Play** lists the worlds on your calculator (up to 16). You can also make a **New** empty world or
**Rename** one.

### Saving and settings

![Pause menu](docs/paused.png)
![Settings](docs/settings.png)

Saving needs free RAM and storage. The game tells you if there isn't enough.

- **Autosave** (on by default) saves every 5 minutes.
- **Render distance** (8-24) and **fog** trade view quality for speed.
- **FPS info** shows a performance
  readout.
- **Hide aim** hides the crosshair after a certain amount of time
- **Shadows** toggles the shadows. (crazy ikr?)

## Controls

| Key | Action |
|---|---|
| [up] / [down] | walk forwards / backwards |
| [left] / [right] | turn |
| [alpha] / [stat] | strafe left / right |
| [mode] / [apps] | look up / down |
| [2nd] | jump |
| [math] | crouch |
| [del] | destroy / attack |
| [x,t,θ,n] | place a block |
| [y=] / [graph] | previous / next hotbar slot |
| [prgm] | inventory: arrows move, [2nd] / [enter] pick up and swap, [prgm] / [clear] close |
| [clear] | pause menu |

You can also check the controls in-game, under **Settings > How to Play**.

## Building

You need the [CE C toolchain](https://ce-programming.github.io/toolchain/) (CEdev v15) with
**ez80-clang v22 or newer** (take `ez80-clang` and `ez80-link` from the
[nightly release](https://github.com/CE-Programming/llvm-project/releases/nightly) into
`CEdev/bin`), and Python 3.

```sh
make        # standard
make debug  # adds -O0 and dbg_printf()
```

Custom worlds: `utils/make_world.py` (its docstring documents the options and file format).

For VS Code IntelliSense, set the compiler path in `.vscode/c_cpp_properties.json` to
`CEdev/bin/ez80-clang` and the include path to `CEdev/include`.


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
- [x] Trim PICO-8 capital letters
- [x] Fix characters cut off in load world menu
- ~~[ ] Insert filler frames while turning~~ When I implemented this, turning actually made me dizzy and nauesous. To this day I have no clue why, so I deleted it.
- ~~[ ] https://github.com/ZERICO2005/ez80_optimizer~~
- [x] Add game modes with inventory
- [x] Add items
- [x] Optimize or rewrite hotbar
- [x] Add mobs (chicken, creeper, zombie)
- [x] Add animations for breaking blocks
- [x] Make turning accelerate faster
- [x] Make day/night cycles shorter. No one (including me) has the attention span to deal with 10 minute cycles.
- [x] add red to screen when hit
- ~~[ ] add weather (rain, maybe thunderstorm)~~
- ~~[ ] Use furnace as light source (optional)~~
- ~~[ ] Find a method to save worlds larger than the currently available RAM~~
- [x] Add TNT, make creeper actually explode blocks
- [x] Add achievements (12, per world: a note when you get one, the list in the pause menu)
- [x] Unlock blocks through smelting - sand to glass, logs to charcoal
- [x] Make chickens 2 hits, monsters 3
- [x] Add particles after explosion
- [x] Add texture for TNT
- [x] Make explosions bigger
- [x] Raw chicken does 1/2 hunger
- [x] Player can die from hunger
- [x] Redo achievements
- [x] Reverse hunger bar orientation
- [x] Save health and hunger in worlds file
- [x] Remove `make emu` and software cusor after installing nightly CEmu
- [x] Possibly remove runs, for: binary size, cache size, game complexity, and placing/breaking block in a run deletes it anyways.
- [x] Remove color swatch from crosshair
- [x] Make item name show above crosshair when selected
- [x] Slightly widen LODs
- [x] Add controls for hotbar
- [x] Look into keeping day/night cycle during pause menu
- [x] Make gravity kick in when mob is attacked
- [x] Added fall damage
- [x] Currently worlds are fixed-size and the user can't place blocks outside of that limit, remove that restriction and automatically add chunks to the world when the user places a block
- [x] Look into zx0 compression for worlds, or at least some type of compression
- [x] Find hot code to put in cache
- [x] Fix setting change bug with render dist
- [x] Add inventory item texture for furnace and TNT
- [ ] Possibly add ability to look straight down (maybe change crosshair to 'down' symbol when jumping while at minimum pitch, or when crouching and looking at the block they're crouching on?)
- [ ] Add crumbs when player eats food
- **NOTE:** If RAM becomes an issue with saving worlds, convert projection tables to 16-bit. It'll save 7kb of memory but decreases performance by 1%.

## Changelog

**v1.9.0** - Added furnace and TNT item textures, updated achievements, fixed hunger bar visual bugs, saved health and hunger in world file, removed yaw snapping, removed crosshair swatch color, adjusted particles, added fall damage, dynamically resize world file's chunk count, added world file compression (TUTORIAL at 5kb down from 19kb), multiple various bug fixes, minor improvements, optimizations, etc

**v1.8.0** - Added particles for breaking blocks, killing mobs, and explosions, added block breaking animation, updated textures, added furnace, TNT, glass, cooked chicken, and charcoal, added hunger bar, added achievements

**v1.7.0** - Added creeper, zombie, and chicken. They all move and attack the player, and drop an item when killed. Inventory and hotbar drawing is much more optimized, adjusted turn sensitivity for pitch and yaw, made day/night cycle shorter.

**v1.6.2** - Added hotbar (no items, inventory, or health variables yet), added ability to look up/down using Y-shear (YAY), removed dependency on graphx to reduce memory usage, MANY size optimizations including trimming fonts, added mobs. no AI yet but you can hit them.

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
