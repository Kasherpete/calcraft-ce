// The world file: an AppVar holding a header, a chunk index and the voxels of every chunk that has any.
// utils/make_world.py writes it and documents the byte layout; the structs below are the same.
//
// The world is split into chunk columns of CHUNK_SIZE x CHUNK_SIZE cells (x and z), of any height,
// with at most CHUNK_MAX voxels each. The engine keeps the 7 x 7 chunks around the camera in RAM
// (chunks.c) and reads the rest from the file as the camera moves. An archived AppVar is read in
// place, straight from flash.
//
// The ground plane: a world may say that everything at y >= 0 is solid ground of one material.
// The engine draws it as the background below the horizon, so it costs nothing. The file holds no
// voxels of the ground material at y >= 0; voxels of other materials at y = 0 (paths, patches)
// are drawn over it, top face only. Every voxel's exposed faces are stored in the file
// (make_world.py computes them, counting the ground as solid), so loading a chunk is a copy.
// A chunk is stored as runs of voxels when that is smaller (below), without their faces.
// Chunks without voxels have no index entry, so the world's size costs nothing: a block placed in
// one (up to WORLD_CHUNK_MAX, beyond the header's size too) is an edit log entry, and the merge
// adds the entry and grows the size.
//
#ifndef WORLD_H
#define WORLD_H

#include <stdint.h>
#include <stddef.h>

#define WORLD_MAGIC      "VXWD"    // the first bytes of a world AppVar (any name): worldScan
// A world may end with the edit log (edit.h): its entries (edit_t, 5 bytes each), their number
// (2 bytes), then EDIT_MAGIC. The chunk records end before it. A file without it has no edits
#define EDIT_MAGIC       "VXED"
#define EDIT_FOOTER      6         // the number and the magic
// Mobs: an optional block (world_mobs_t, world.c) between the chunk index and the records: the magic,
// their number (1 byte), then MOB_MAX mob_t (scene.h), the unused ones zero. A file without it has
// none; older builds of the game skip over it. (Its first byte is no valid record or log entry.)
#define MOB_MAGIC        "VXMB"
// The inventory: an optional block (world_inv_t, world.c) after the mob block, or in its place: the
// magic, then inventory_t (hud.h). A file without it has the default one; older builds skip it.
// "VXIV" is the block before the furnace (27 slots, 3 counts): read, and replaced when merged
#define INV_MAGIC        "VXI3"
#define INV_MAGIC_OLD    "VXIV"
#define WORLD_LIST_MAX   16        // worlds worldScan lists (the rest are left out)
#define WORLD_VERSION    5         // 5: a chunk may be stored as runs (below); 4 is still read
#define WORLD_VERSION_MIN 4
// A chunk's bytes start with RUN_MARK (no record starts with it: x + 8 z < 64) for a chunk of runs: 3
// bytes each {x + 8 z of its first voxel, y, material << 4 | axis << 3 | (length - 1)}, length 1 .. 8,
// axis 0 along y (+1 each), 1 along x. They hold no faces: the window computes them after loading
// (computeExposure, chunks.c). worldChunk expands them into a buffer valid until its next call
#define RUN_MARK         0xff
extern uint8_t world_chunk_runs;   // the last worldChunk chunk was runs (its faces are 0: compute them)
#define WORLD_NAME_LEN   16        // name bytes, NUL terminated
#define CHUNK_SIZE       8         // cells per chunk along x and z
#define CHUNK_MAX        255       // voxels per chunk
#define WORLD_CHUNK_MAX  254       // the highest chunk coordinate (x or z): a block can be placed in any chunk up to it,
                                   // inside the header's size or not (worldMerge grows the size)
#define WORLD_Y_MIN      -96       // y cells a voxel may occupy (y grows downward, ground at 0)
#define WORLD_Y_MAX      95
#define WORLD_NO_GROUND  0xff      // world_header_t.ground: no ground plane

// errors of worldOpen()
#define WORLD_OK         0
#define WORLD_MISSING    1         // no such AppVar
#define WORLD_BAD_HEADER 2         // not a world file, or another format version
#define WORLD_BAD_CRC    3         // the checksum does not match: the file is corrupted
#define WORLD_BAD_DATA   4         // the checksum matches, but the contents are out of range
#define WORLD_NO_MEMORY  5         // worldRename, worldCreate: not enough free RAM (or no free name)

typedef struct {
    uint16_t year;                 // 0: never played
    uint8_t  month, day, hour, minute, second;
} world_date_t;

typedef struct {
    char         magic[4];         // "VXWD"
    uint8_t      version;          // WORLD_VERSION
    uint32_t     crc;              // CRC-32 (zlib's) of every byte after this field
    char         name[WORLD_NAME_LEN];
    world_date_t last_played;
    uint8_t      size_x, size_z;   // in chunks: the box around every chunk the file lists (worldMerge grows it);
                                   // chunk (cx, cz) covers cells 8 cx .. 8 cx + 7
    int16_t      spawn_x, spawn_z; // spawn cell
    uint8_t      spawn_yaw;        // 256 steps per turn, 0 looks along +z
    uint8_t      ground;           // material of the ground plane (y >= 0), or WORLD_NO_GROUND
    // where the player was at the last "Save & Quit" (reserved bytes in older files: 0, none)
    uint8_t      saved;            // 1: the fields below hold a position
    int16_t      saved_x, saved_z; // cell
    int8_t       saved_feet;       // the cell of the feet (y grows downward)
    uint8_t      saved_yaw;        // 256 steps per turn
    uint8_t      time;             // time of day, day_time >> 16 (colours.h); 0 in older files
} world_header_t;

// The chunk index: one entry for each chunk that has an entry (the others are empty), sorted by key,
// then a last entry with key WORLD_KEY_END whose offset is the end of the records. A chunk's
// records follow each other in this order, so its count is the next offset less its own, over 4
#define WORLD_KEY_END    0xffff
typedef struct {
    uint16_t key;                  // cz << 8 | cx (also edit_t.chunk)
    uint16_t offset;               // of the chunk's records, from the start of the file
} world_chunk_t;

typedef struct {
    uint8_t xz;                    // x + 8 z, x and z within the chunk (0 .. CHUNK_SIZE - 1)
    int8_t  y;                     // cell, WORLD_Y_MIN .. WORLD_Y_MAX
    uint8_t mat;                   // index into materials[]
    uint8_t faces;                 // exposed FACE_* (engine.h)
} world_voxel_t;

// the open world's header (in the AppVar: read only while it is archived). NULL until worldOpen()
extern const world_header_t *world;

// a world AppVar found by worldScan: from its header, unchecked (worldOpen checks it)
typedef struct {
    char         appvar[9];        // the AppVar name, NUL terminated
    char         name[WORLD_NAME_LEN];   // the world name, NUL terminated (any bytes: sanitize)
    world_date_t last_played;
} world_entry_t;

extern world_entry_t world_list[WORLD_LIST_MAX];
extern uint8_t world_count;        // entries in world_list
extern uint8_t world_current;      // world_list index of the open world, WORLD_NONE if none
#define WORLD_NONE       0xff

// Lists the AppVars (RAM or archive) whose data starts with WORLD_MAGIC, most recently played
// first, and finds the open world among them again (world_current)
void worldScan(void);
// Before displayLoading: whether the archive has room, without a garbage collection, for an
// autosave of the largest world (worldScan) with a full edit log
uint8_t worldArchiveRoom(void);
// the world_list index of the AppVar, WORLD_NONE if it is not listed
uint8_t worldFind(const char *appvar);
// Opens the AppVar, checks the header and the checksum, and checks that every chunk lies inside
// the file and every voxel and edit log entry is in range (so the engine needs no checks later).
// Then it replaces the open world (closed unsaved) and its edit log (editLoad). On an error the
// open world stays as it was. WORLD_OK or an error
uint8_t worldOpen(const char *appvar);
// worldOpen of world_list[i], setting world_current
uint8_t worldSelect(uint8_t i);
// a short message for a worldOpen() error
const char *worldError(uint8_t err);
// Before displayLoading: worldScan, then opens the most recently played world that passes the
// checks. WORLD_OK, or the first world's error (WORLD_MISSING if there is none: world_count 0);
// then no world is open (world NULL) and the title says so
uint8_t worldStart(void);
// the voxel records of chunk (cx, cz) and their number in *count. NULL and 0 if it has none
const world_voxel_t *worldChunk(int24_t cx, int24_t cz, uint8_t *count);
// Saving (worldClose(1)) and renaming move an archived world to RAM, which needs its size in free
// RAM (plus WORLD_RAM_MARGIN for the OS). The game itself takes most of the RAM while it runs, so
// a large world may not fit: then they do nothing rather than let the OS stop the program with
// ERR:MEMORY. worldCanSave: whether the open world can be saved with an edit log of edits entries
// (edit_count: now; EDIT_MAX: whatever is done before saving); *need gets the free RAM that takes
// and *avail the free RAM (either may be NULL). With edits, worldMerge writes a new file in RAM
// (up to 8 bytes larger per entry: a record, and the index entry of a new chunk); without, an archived world is moved to RAM (0 if it is in
// RAM already). The file must stay within WORLD_SIZE_MAX, the most an AppVar holds
#define WORLD_RAM_MARGIN 256
#define WORLD_SIZE_MAX   65505
uint8_t worldCanSave(uint24_t *need, uint24_t *avail, uint24_t edits);
// Save & Quit, after the last frame and before displayEnd (it builds the new file in VRAM; the last
// frame stays on screen): the edit log merged into the chunk records. Every chunk with entries,
// or next to one, gets its records with the log applied and its exposed faces computed again; the rest are copied. The new file replaces the AppVar (archived again by
// worldArchivePending if it was) and the log is emptied, so worldClose(1) then saves no log.
// Without a log it only runs to add the mob or inventory block to a file without it.
// 1 if merged; 0 (nothing changed, the log saved by worldClose as before) with nothing to merge, or
// without the RAM or room for the new file. The chunk window is unusable after it
uint8_t worldMerge(void);
// autosave (the setting): worldMerge's file, with the date, the position (worldSetPlayer) and its
// CRC, archived at once; while the game has the LCD, with the hudSaving icon. Nothing changes if there is
// not the RAM, or archiving would need a garbage collection. Either way the chunk window is gone:
// windowInit after it. NULL if saved, else why not (a static string, for hudNote)
const char *worldAutosave(void);
// "Save & Quit": the position worldClose(1) stores in the header (playerSave in player.c)
void worldSetPlayer(int16_t x, int16_t z, int8_t feet, uint8_t yaw);
// Closes the world. With save, first stores the current date and time as last played (and the
// position of worldSetPlayer, if it was called) and the edit log (in place of the file's: the
// AppVar is resized), and updates the checksum (only for a world that was played, not one only seen behind the title). An archived world is moved to RAM for that and archived again, which needs free RAM the size of
// the world (otherwise nothing is saved and it returns 0). Call it after displayEnd(): archiving may run a
// garbage collection, which shows its own screen. Returns 0 if the date could not be saved
uint8_t worldClose(uint8_t save);

// While the game has the LCD (title screen): renames world_list[i] (name cut to WORLD_NAME_LEN - 1
// characters) and updates its checksum. An archived world is moved to RAM for it (needs free RAM
// the size of the world) and archived again by worldArchivePending. Then the list is scanned again
// (indices may change: worldFind). WORLD_OK, WORLD_NO_MEMORY or WORLD_BAD_HEADER
uint8_t worldRename(uint8_t i, const char *name);
// Creates an empty world (255 x 255 chunks on a green ground plane, spawn in the middle chunk, 127) in a new RAM
// AppVar WORLDn (the first free name, into appvar, 9 bytes), archived by worldArchivePending; then
// scans the list again. WORLD_OK or WORLD_NO_MEMORY
uint8_t worldCreate(const char *name, char *appvar);
// After displayEnd and worldClose: archives the AppVars worldRename and worldCreate left in RAM (may
// show the OS garbage collection screen; one that does not fit stays in RAM)
void worldArchivePending(void);

// CRC-32 as zlib computes it, continuing from crc (0 to start)
uint32_t crc32(uint32_t crc, const void *data, size_t len);

#endif
