// The world file (world.h): opening and checking it, chunk lookup, and saving the last played date.
// Runs at startup, on chunk loads and at exit: plain C is fine here.
#include <string.h>
#include <fileioc.h>
#include <ti/vars.h>
#include <sys/rtc.h>
#include <sys/timers.h>

#include "chunks.h"
#include "colours.h"
#include "display.h"
#include "edit.h"
#include "engine.h"
#include "hud.h"
#include "scene.h"
#include "world.h"

// Not per-box code: built for size (CLAUDE.md, "Memory"). Saves ~15 KB of RAM over -O3 inlining
#pragma clang attribute push (__attribute__((minsize)), apply_to = function)

#define CRC_BLOCK  512    // bytes of CRC between progress bar updates
#define CRC_START  __builtin_offsetof(world_header_t, name)   // the checksum covers the rest

#ifndef __INTELLISENSE__
_Static_assert(sizeof(world_header_t) == 48, "world_header_t must match utils/make_world.py");
_Static_assert(__builtin_offsetof(world_header_t, crc) == 5, "world_header_t layout");
_Static_assert(CRC_START == 9, "the checksum must cover everything after it");
_Static_assert(__builtin_offsetof(world_header_t, size_x) == 32, "world_header_t layout");
_Static_assert(__builtin_offsetof(world_header_t, spawn_yaw) == 38, "world_header_t layout");
_Static_assert(__builtin_offsetof(world_header_t, ground) == 39, "world_header_t layout");
_Static_assert(__builtin_offsetof(world_header_t, saved) == 40, "world_header_t layout");
_Static_assert(__builtin_offsetof(world_header_t, saved_yaw) == 46, "world_header_t layout");
_Static_assert(sizeof(world_chunk_t) == 4 && sizeof(world_voxel_t) == 4, "world record layout");
#endif

const world_header_t *world = NULL;
static uint8_t  handle = 0;
static uint16_t world_size;            // bytes
static uint16_t world_base;            // the end of the chunk records: any padding and the edit log
                                       // follow (world.h)
// the voxels of the last run chunk worldChunk expanded; also the encoder's scratch (encodeRuns)
static union { world_voxel_t v[CHUNK_MAX]; uint8_t b[CHUNK_MAX]; } expand;
uint8_t world_chunk_runs;
static uint16_t world_n;               // chunks with an index entry (not counting the last one)
static uint16_t world_index;           // where the index ends: the mob block (or the records) follow

world_entry_t world_list[WORLD_LIST_MAX];
uint8_t world_count = 0;
uint8_t world_current = WORLD_NONE;
static char open_appvar[9];            // the open world's AppVar ("" if none)

// AppVars moved to RAM (renamed) or created while the game has the LCD: archived by worldArchivePending
// after displayEnd (archiving may need a garbage collection, which shows its own screen)
static char pending[WORLD_LIST_MAX][9];
static uint8_t pending_count = 0;


// ---- CRC-32 ----
// Two steps per byte through a 16 entry table (64 bytes), instead of a 256 entry one (1 KB in the
// program plus 1 KB of bss for the split copy). Slower, but it only runs in worldOpen and worldClose
static const uint32_t crc_nib[16] = {
    0x00000000UL, 0x1DB71064UL, 0x3B6E20C8UL, 0x26D930ACUL, 0x76DC4190UL, 0x6B6B51F4UL,
    0x4DB26158UL, 0x5005713CUL, 0xEDB88320UL, 0xF00F9344UL, 0xD6D6A3E8UL, 0xCB61B38CUL,
    0x9B64C2B0UL, 0x86D3D2D4UL, 0xA00AE278UL, 0xBDBDF21CUL,
};

uint32_t crc32(uint32_t crc, const void *data, size_t len) {
    const uint8_t *p = data;
    crc = ~crc;
    while (len--) {
        crc ^= *p++;
        crc = (crc >> 4) ^ crc_nib[crc & 15];
        crc = (crc >> 4) ^ crc_nib[crc & 15];
    }
    return ~crc;
}


// ---- mobs ----

typedef struct {
    char    magic[4];           // MOB_MAGIC
    uint8_t count;
    mob_t   mobs[MOB_MAX];
} world_mobs_t;
#ifndef __INTELLISENSE__
_Static_assert(sizeof(world_mobs_t) == 5 + 10 * MOB_MAX, "world_mobs_t must match utils/make_world.py");
#endif

// the mob block of a world file (world.h) after its index (which ends at at), NULL without one
static const world_mobs_t *mobBlock(const uint8_t *data, uint24_t at, uint24_t size) {
    if (at + sizeof(world_mobs_t) > size || memcmp(data + at, MOB_MAGIC, 4) != 0) {
        return NULL;
    }
    return (const world_mobs_t *)(data + at);
}

static void putMobs(world_mobs_t *b) {
    memset(b, 0, sizeof *b);
    memcpy(b->magic, MOB_MAGIC, 4);
    b->count = mob_count;
    memcpy(b->mobs, mobs, mob_count * sizeof(mob_t));
}

// every mob of a known type and inside the world
static uint8_t mobCheck(const world_header_t *h, const world_mobs_t *b) {
    if (b->count > MOB_MAX) {
        return WORLD_BAD_DATA;
    }
    const mob_t *m = b->mobs;
    for (uint8_t i = 0; i < b->count; i++, m++) {
        // ifs, not a combined test: see the compiler bug in CLAUDE.md. Negative x, z wrap to large
        if (m->type > MOB_CHICKEN) {
            return WORLD_BAD_DATA;
        }
        if ((uint24_t)m->x >= (uint24_t)h->size_x * (CHUNK_SIZE * 256)) {
            return WORLD_BAD_DATA;
        }
        if ((uint24_t)m->z >= (uint24_t)h->size_z * (CHUNK_SIZE * 256)) {
            return WORLD_BAD_DATA;
        }
        if (m->y < WORLD_Y_MIN * 256) {
            return WORLD_BAD_DATA;
        }
        if (m->y > WORLD_Y_MAX * 256) {
            return WORLD_BAD_DATA;
        }
    }
    return WORLD_OK;
}


// ---- the inventory ----

typedef struct {
    char        magic[4];       // INV_MAGIC
    inventory_t inv;
} world_inv_t;
#ifndef __INTELLISENSE__
_Static_assert(sizeof(world_inv_t) == 47, "world_inv_t must match utils/make_world.py");
#endif

// an inventory block of a world file (world.h) with this magic and length, NULL without one
static const uint8_t *invFind(const uint8_t *data, uint24_t at, uint24_t size, const char *magic, uint8_t len) {
    if (mobBlock(data, at, size)) {
        at += sizeof(world_mobs_t);
    }
    if (at + len > size || memcmp(data + at, magic, 4) != 0) {
        return NULL;
    }
    return data + at;
}

static const world_inv_t *invBlock(const uint8_t *data, uint24_t at, uint24_t size) {
    return (const world_inv_t *)invFind(data, at, size, INV_MAGIC, sizeof(world_inv_t));
}

static void putInv(world_inv_t *b) {
    memcpy(b->magic, INV_MAGIC, 4);
    inventoryStamp();
    b->inv = inventory;
}


// ---- opening ----

// where the chunk index of a file ends, after its last entry (WORLD_KEY_END): 0 if it has none
// within size
static uint24_t indexEnd(const uint8_t *data, uint24_t size) {
    const world_chunk_t *c = (const world_chunk_t *)(data + sizeof(world_header_t));
    for (uint24_t at = sizeof(world_header_t) + sizeof *c; at <= size; at += sizeof *c, c++) {
        if (c->key == WORLD_KEY_END) {
            return at;
        }
    }
    return 0;
}

// the open world: where its index ends, and how many chunks it lists (worldChunk's binary search)
static void setWorld(const world_header_t *h) {
    world = h;
    if (h) {
        world_index = indexEnd((const uint8_t *)h, world_size);
        world_n = (world_index - sizeof(world_header_t)) / sizeof(world_chunk_t) - 1;
    }
}

// The voxels of the runs at p (bytes of them: after RUN_MARK) into expand.v, without faces: how many,
// or -1 if a run is out of range or they are more than CHUNK_MAX. Checks as it goes (worldCheck), so
// worldChunk can trust a file that passed
__attribute__((noinline)) static int16_t expandRuns(const uint8_t *p, uint24_t bytes) {
    world_voxel_t *o = expand.v;
    uint8_t n = 0;
    for (; bytes >= 3; bytes -= 3, p += 3) {
        uint8_t xz = p[0];
        int8_t y = (int8_t)p[1];
        const uint8_t mat = p[2] >> 4, along_x = p[2] & 8;
        for (uint8_t k = (p[2] & 7) + 1; k != 0; k--, o++) {
            // ifs, not a combined test: see the compiler bug in CLAUDE.md. A run along x that goes
            // past the end of its row is legal (the next row): every voxel is in the chunk
            if (n++ == CHUNK_MAX) {
                return -1;
            }
            if (xz >= CHUNK_SIZE * CHUNK_SIZE) {
                return -1;
            }
            if (y < WORLD_Y_MIN) {
                return -1;
            }
            if (y > WORLD_Y_MAX) {
                return -1;
            }
            o->xz = xz;
            o->y = y;
            o->mat = mat;
            o->faces = 0;
            if (along_x) {
                xz++;
            } else {
                y++;
            }
        }
    }
    return bytes == 0 ? n : -1;
}

// the index in order and inside the size, every chunk inside the file after the index, and every
// record or run in range. The engine relies on it: chunk-local x and z keep the painter order and the
// grid indices valid, y bounds the sort keys
static uint8_t worldCheck(const uint8_t *data, uint24_t size, uint24_t *end) {
    const world_header_t *h = (const world_header_t *)data;
    if (h->size_x == 0 || h->size_z == 0) {
        return WORLD_BAD_DATA;
    }
    if (h->ground != WORLD_NO_GROUND && h->ground >= MAT_COUNT) {
        return WORLD_BAD_DATA;
    }
    const uint24_t index_end = indexEnd(data, size);
    if (index_end == 0) {
        return WORLD_BAD_DATA;
    }
    const world_chunk_t *c = (const world_chunk_t *)(data + sizeof(world_header_t));
    uint24_t start = index_end;         // of the records
    const world_mobs_t *b = mobBlock(data, index_end, size);
    if (b) {
        if (mobCheck(h, b) != WORLD_OK) {
            return WORLD_BAD_DATA;
        }
        start += sizeof *b;
    }
    const world_inv_t *ib = invBlock(data, index_end, size);
    if (ib) {
        if (!inventoryValid(&ib->inv)) {
            return WORLD_BAD_DATA;
        }
        start += sizeof *ib;
    }
    uint24_t from = start, next_key = 0;
    for (;; c++) {
        // the records of a chunk run to the next entry's offset (the last entry's: their end)
        const uint24_t off = c->offset;
        if (off < from || off > size) {
            return WORLD_BAD_DATA;
        }
        from = off;
        if (c->key == WORLD_KEY_END) {
            break;
        }
        // ifs, not a combined test: see the compiler bug in CLAUDE.md
        if (c->key < next_key) {
            return WORLD_BAD_DATA;
        }
        if ((uint8_t)c->key >= h->size_x) {
            return WORLD_BAD_DATA;
        }
        if ((c->key >> 8) >= h->size_z) {
            return WORLD_BAD_DATA;
        }
        next_key = c->key + 1;
        const uint24_t to = c[1].offset;
        if (to < off || to > size) {
            return WORLD_BAD_DATA;
        }
        const uint24_t bytes = to - off;
        if (bytes != 0 && data[off] == RUN_MARK) {
            if (expandRuns(data + off + 1, bytes - 1) < 0) {
                return WORLD_BAD_DATA;
            }
            continue;
        }
        if ((bytes & 3) != 0 || bytes > CHUNK_MAX * sizeof(world_voxel_t)) {
            return WORLD_BAD_DATA;
        }
        const world_voxel_t *v = (const world_voxel_t *)(data + off);
        for (uint8_t k = bytes >> 2; k != 0; k--, v++) {
            if (v->xz >= CHUNK_SIZE * CHUNK_SIZE) {
                return WORLD_BAD_DATA;
            }
            if (v->y < WORLD_Y_MIN) {
                return WORLD_BAD_DATA;
            }
            if (v->y > WORLD_Y_MAX) {
                return WORLD_BAD_DATA;
            }
            if (v->faces > (FACE_XP | FACE_XN | FACE_ZP | FACE_ZN | FACE_TOP | FACE_BOT)) {
                return WORLD_BAD_DATA;
            }
            if (v->mat >= MAT_COUNT) {
                return WORLD_BAD_DATA;
            }
        }
    }
    *end = from;
    return WORLD_OK;
}

// The edit log at the end of the file, if any (world.h): *base gets where its entries start (size
// without one), *n their number
static uint8_t editFind(const uint8_t *data, uint24_t size, uint24_t *base, uint24_t *n) {
    *base = size;
    *n = 0;
    if (size < sizeof(world_header_t) + EDIT_FOOTER || memcmp(data + size - 4, EDIT_MAGIC, 4) != 0) {
        return WORLD_OK;
    }
    const uint24_t count = data[size - EDIT_FOOTER] | (uint24_t)data[size - EDIT_FOOTER + 1] << 8;
    if (count > EDIT_MAX) {
        return WORLD_BAD_DATA;
    }
    const uint24_t bytes = count * sizeof(edit_t) + EDIT_FOOTER;
    if (bytes > size - sizeof(world_header_t)) {
        return WORLD_BAD_DATA;
    }
    *base = size - bytes;
    *n = count;
    return WORLD_OK;
}

// every entry in range and in order (editApplyChunk and editSet rely on it)
static uint8_t editCheck(const edit_t *e, uint24_t n) {
    uint32_t last = 0;
    for (uint24_t i = 0; i < n; i++, e++) {
        // ifs, not a combined test: see the compiler bug in CLAUDE.md. Any chunk up to
        // WORLD_CHUNK_MAX, also outside the header's size (a block placed beyond it)
        if ((uint8_t)e->chunk > WORLD_CHUNK_MAX) {
            return WORLD_BAD_DATA;
        }
        if ((e->chunk >> 8) > WORLD_CHUNK_MAX) {
            return WORLD_BAD_DATA;
        }
        if (e->xz >= CHUNK_SIZE * CHUNK_SIZE) {
            return WORLD_BAD_DATA;
        }
        if (e->y < WORLD_Y_MIN) {
            return WORLD_BAD_DATA;
        }
        if (e->y > WORLD_Y_MAX) {
            return WORLD_BAD_DATA;
        }
        if (e->mat >= MAT_COUNT && e->mat != EDIT_AIR) {
            return WORLD_BAD_DATA;
        }
        const uint32_t key = editKey(e);
        if (i > 0 && key <= last) {
            return WORLD_BAD_DATA;
        }
        last = key;
    }
    return WORLD_OK;
}

// The file's size once the current edit log is saved. It never shrinks: a shorter log than the
// room after the chunk records leaves padding before it (ti_Resize would cut bytes off the start
// of the data, not the end: measured in CEmu with fileioc of CEdev v15)
static uint24_t editBytes(void) {
    return edit_count ? edit_count * sizeof(edit_t) + EDIT_FOOTER : 0;
}
static uint24_t savedSize(void) {
    const uint24_t size = world_base + editBytes();
    return size > world_size ? size : world_size;
}

// a before b: played later (never played, year 0, sorts last)
static uint8_t playedLater(const world_date_t *a, const world_date_t *b) {
    if (a->year != b->year) {
        return a->year > b->year;
    }
    const uint8_t *x = &a->month, *y = &b->month;     // month, day, hour, minute, second
    for (uint8_t i = 0; i < 5; i++) {
        if (x[i] != y[i]) {
            return x[i] > y[i];
        }
    }
    return 0;
}

static uint24_t world_largest;     // the largest world AppVar worldScan found

void worldScan(void) {
    world_count = 0;
    world_largest = 0;
    world_current = WORLD_NONE;     // found again below, by its AppVar
    void *vat = NULL;
    const char *var;
    while (world_count < WORLD_LIST_MAX && (var = ti_Detect(&vat, WORLD_MAGIC)) != NULL) {
        world_entry_t e;
        memset(&e, 0, sizeof e);
        strncpy(e.appvar, var, sizeof e.appvar - 1);
        const uint8_t h = ti_Open(e.appvar, "r");
        if (!h) {
            continue;
        }
        if (ti_GetSize(h) >= sizeof(world_header_t)) {
            const world_header_t *hd = ti_GetDataPtr(h);
            memcpy(e.name, hd->name, WORLD_NAME_LEN - 1);
            e.last_played = hd->last_played;
        }
        if (ti_GetSize(h) > world_largest) {
            world_largest = ti_GetSize(h);
        }
        ti_Close(h);
        // insertion, most recently played first
        uint8_t i = world_count++;
        while (i > 0 && playedLater(&e.last_played, &world_list[i - 1].last_played)) {
            world_list[i] = world_list[i - 1];
            i--;
        }
        world_list[i] = e;
    }
    if (handle) {
        world_current = worldFind(open_appvar);
    }
}

uint8_t worldArchiveRoom(void) {
    worldScan();
    if (!world_count) {
        return 1;
    }
    // an autosave archives the merged file: at most a record and an index entry more per edit (mergedSize)
    return ti_ArchiveHasRoom(world_largest + sizeof(world_mobs_t) + sizeof(world_inv_t) + EDIT_MAX * (sizeof(world_voxel_t) + sizeof(world_chunk_t)));
}

uint8_t worldFind(const char *appvar) {
    for (uint8_t i = 0; i < world_count; i++) {
        if (strcmp(world_list[i].appvar, appvar) == 0) {
            return i;
        }
    }
    return WORLD_NONE;
}

uint8_t worldOpen(const char *appvar) {
    const uint8_t h_new = ti_Open(appvar, "r");
    if (!h_new) {
        return WORLD_MISSING;
    }
    const uint24_t size = ti_GetSize(h_new);
    const uint8_t *data = ti_GetDataPtr(h_new);
    const world_header_t *h = (const world_header_t *)data;
    uint8_t err = WORLD_OK;
    uint24_t base = size, edits_n = 0, records_end = size;
    if (size < sizeof(world_header_t)) {
        err = WORLD_BAD_HEADER;
    } else if (memcmp(h->magic, WORLD_MAGIC, 4) != 0) {
        err = WORLD_BAD_HEADER;
    } else if (h->version < WORLD_VERSION_MIN || h->version > WORLD_VERSION) {
        err = WORLD_BAD_HEADER;
    } else {
        // in blocks, for the progress bar (crc32 chains: it inverts on entry and exit)
        const uint24_t len = size - CRC_START;
        uint32_t crc = 0;
        for (uint24_t done = 0; done < len; ) {
            const uint24_t n = len - done < CRC_BLOCK ? len - done : CRC_BLOCK;
            crc = crc32(crc, data + CRC_START + done, n);
            done += n;
            displayProgress(done * LOADING_CRC / len);      // < 2^24: len < 2^16
        }
        if (crc != h->crc) {
            err = WORLD_BAD_CRC;
        } else {
            // the chunks end before the edit log
            err = editFind(data, size, &base, &edits_n);
            if (err == WORLD_OK) {
                err = worldCheck(data, base, &records_end);
            }
            if (err == WORLD_OK) {
                err = editCheck((const edit_t *)(data + base), edits_n);
            }
            displayProgress(LOADING_CHECK);
        }
    }
    if (err != WORLD_OK) {
        ti_Close(h_new);            // the open world stays
        return err;
    }
    worldClose(0);
    strncpy(open_appvar, appvar, sizeof open_appvar - 1);
    handle = h_new;
    world_size = size;
    world_base = records_end;
    setWorld(h);
    const world_mobs_t *b = mobBlock(data, world_index, records_end);
    mob_count = b ? b->count : 0;
    memset(mob_hurt, 0, sizeof mob_hurt);
    memset(mob_walk, 0, sizeof mob_walk);
    mob_flash_time = 0;
    if (b) {
        memcpy(mobs, b->mobs, sizeof mobs);
    }
    const world_inv_t *ib = invBlock(data, world_index, records_end);
    inventory = ib ? ib->inv : inventory_default;
    // an old block (INV_MAGIC_OLD): its 27 slots and 3 counts, the furnace empty. worldCheck
    // skipped it (the records start after it), so it is checked here
    const uint8_t *old = ib ? NULL : invFind(data, world_index, records_end, INV_MAGIC_OLD, 4 + INV_SLOTS + 3);
    if (old) {
        memcpy(inventory.slot, old + 4, INV_SLOTS);
        memcpy(inventory.count, old + 4 + INV_SLOTS, 3);
        if (!inventoryValid(&inventory)) {
            inventory = inventory_default;
        }
    }
    inventoryUnstamp();
    editLoad((const edit_t *)(data + base), edits_n);
    return WORLD_OK;
}

uint8_t worldSelect(uint8_t i) {
    const uint8_t err = worldOpen(world_list[i].appvar);
    if (err == WORLD_OK) {
        world_current = i;
    }
    return err;
}

const char *worldError(uint8_t err) {
    switch (err) {
        // at most 26 characters: one line of the home screen
        case WORLD_MISSING:    return "World AppVar not found";
        case WORLD_BAD_HEADER: return "Not a world, or other ver.";
        case WORLD_BAD_CRC:    return "World corrupted (checksum)";
        case WORLD_BAD_DATA:   return "World has bad data";
        case WORLD_NO_MEMORY:  return "Not enough free RAM";
        default:               return "World OK";
    }
}

uint8_t worldStart(void) {
    worldScan();
    uint8_t first_err = WORLD_MISSING;
    for (uint8_t i = 0; i < world_count; i++) {
        const uint8_t err = worldSelect(i);
        if (err == WORLD_OK) {
            return WORLD_OK;
        }
        if (i == 0) {
            first_err = err;
        }
    }
    return first_err;
}

// the bytes of chunk (cx, cz) in the file and their number, NULL and 0 if it has no entry
static const uint8_t *chunkBytes(int24_t cx, int24_t cz, uint24_t *bytes) {
    // ifs: see the compiler bug in CLAUDE.md. Negative coordinates are large unsigned
    *bytes = 0;
    if ((uint24_t)cx > WORLD_CHUNK_MAX) {
        return NULL;
    }
    if ((uint24_t)cz > WORLD_CHUNK_MAX) {
        return NULL;
    }
    const uint8_t *data = (const uint8_t *)world;
    const world_chunk_t *t = (const world_chunk_t *)(data + sizeof(world_header_t));
    const uint24_t key = (uint24_t)cz << 8 | cx;
    uint24_t lo = 0, hi = world_n;
    while (lo < hi) {
        const uint24_t mid = (lo + hi) >> 1;
        if (t[mid].key < key) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    if (lo == world_n) {
        return NULL;
    }
    if (t[lo].key != key) {
        return NULL;
    }
    *bytes = t[lo + 1].offset - t[lo].offset;
    return data + t[lo].offset;
}

const world_voxel_t *worldChunk(int24_t cx, int24_t cz, uint8_t *count) {
    uint24_t bytes;
    const uint8_t *p = chunkBytes(cx, cz, &bytes);
    world_chunk_runs = 0;
    *count = 0;
    if (bytes == 0) {
        return NULL;
    }
    if (p[0] != RUN_MARK) {
        *count = bytes >> 2;
        return (const world_voxel_t *)p;
    }
    world_chunk_runs = 1;
    *count = (uint8_t)expandRuns(p + 1, bytes - 1);
    return expand.v;
}


// ---- closing ----

static uint24_t freeRam(void) {
    void *start;
    return os_MemChk(&start);
}

// room to move bytes of an archived variable to RAM
static uint8_t roomFor(uint24_t bytes) {
    return freeRam() >= bytes + WORLD_RAM_MARGIN;
}

// the free RAM saving needs: an archived world is moved to RAM, and the edit log may make it larger
static uint24_t saveNeeds(uint8_t archived) {
    const uint24_t size = savedSize();
    if (archived) {
        return (size > world_size ? size : world_size) + WORLD_RAM_MARGIN;
    }
    return size > world_size ? size - world_size + WORLD_RAM_MARGIN : 0;
}

// The most the file can be after worldMerge with a log of edits entries: each adds at most one
// record and one index entry (a chunk new to the file), and the mob and inventory blocks may be new
static uint24_t mergedSize(uint24_t edits) {
    return world_base + sizeof(world_mobs_t) + sizeof(world_inv_t) + edits * (sizeof(world_voxel_t) + sizeof(world_chunk_t));
}

// whether the open world lacks a block it needs: only worldMerge can add one
static uint8_t blockMissing(void) {
    const uint8_t *data = (const uint8_t *)world;
    if (mob_count) {
        if (!mobBlock(data, world_index, world_base)) {
            return 1;
        }
    }
    if (inventoryChanged()) {
        if (!invBlock(data, world_index, world_base)) {
            return 1;
        }
    }
    return 0;
}

uint8_t worldCanSave(uint24_t *need, uint24_t *avail, uint24_t edits) {
    uint24_t n = 0, size = 0;
    if (handle) {
        if (edits || blockMissing()) {
            size = mergedSize(edits);       // worldMerge: the new file in RAM
            n = size + WORLD_RAM_MARGIN;
        } else {
            size = savedSize();
            n = saveNeeds(ti_IsArchived(handle));
        }
    }
    const uint24_t f = freeRam();
    if (need) {
        *need = n;
    }
    if (avail) {
        *avail = f;
    }
    return f >= n && size <= WORLD_SIZE_MAX;
}

static uint8_t player_set = 0;
static int16_t player_cx, player_cz;
static int8_t  player_feet;
static uint8_t player_step;

void worldSetPlayer(int16_t x, int16_t z, int8_t feet, uint8_t yaw) {
    player_cx = x;
    player_cz = z;
    player_feet = feet;
    player_step = yaw;
    player_set = 1;
}

static void addPending(const char *appvar);
static void detach(void);
static void reattach(void);

// the date as last played, and the position worldSetPlayer was given
static void stampHeader(world_header_t *h) {
    uint8_t day, month, seconds, minutes, hours;
    uint16_t year;
    boot_GetDate(&day, &month, &year);
    boot_GetTime(&seconds, &minutes, &hours);
    h->last_played.year = year;
    h->last_played.month = month;
    h->last_played.day = day;
    h->last_played.hour = hours;
    h->last_played.minute = minutes;
    h->last_played.second = seconds;
    h->time = (uint8_t)(day_time >> 16);
    if (player_set) {
        h->saved = 1;
        h->saved_x = player_cx;
        h->saved_z = player_cz;
        h->saved_feet = player_feet;
        h->saved_yaw = player_step;
    }
}

uint8_t worldClose(uint8_t save) {
    if (!handle) {
        return 0;
    }
    uint8_t saved = 0;
    const int archived = ti_IsArchived(handle);
    const uint24_t new_size = savedSize();
    world = NULL;   // the AppVar may move from here on
    world_current = WORLD_NONE;
    if (save && (freeRam() < saveNeeds(archived) || new_size > WORLD_SIZE_MAX)) {
        save = 0;           // ti_SetArchiveStatus would end the program with ERR:MEMORY
    }
    if (save && archived && !ti_SetArchiveStatus(false, handle)) {
        save = 0;
    }
    if (save) {
        // writable now (in RAM): the handle again, in read/write mode
        ti_Close(handle);
        handle = ti_Open(open_appvar, "r+");
        save = handle != 0;
        if (!save && archived) {
            addPending(open_appvar);    // archived again by worldArchivePending
        }
    }
    if (save) {
        // The edit log replaces the one the file had, at the end: written over it, or (longer)
        // from the end of the chunk records with ti_Write, which grows the file at its end. A
        // shorter one leaves zeros before it. If a write fails, the file has no log
        const uint24_t room = world_size - world_base, bytes = editBytes();
        uint8_t footer[EDIT_FOOTER] = {(uint8_t)edit_count, (uint8_t)(edit_count >> 8)};
        memcpy(footer + 2, EDIT_MAGIC, 4);
        uint8_t ok = 1;
        if (bytes > room) {
            ti_Seek(world_base, SEEK_SET, handle);
            ok = ti_Write(edits, sizeof(edit_t), edit_count, handle) == edit_count &&
                 ti_Write(footer, EDIT_FOOTER, 1, handle) == 1;
        } else if (room >= EDIT_FOOTER) {
            // over the old log (and its padding): edit_count entries, maybe none, at the end
            ti_Rewind(handle);
            uint8_t *p = (uint8_t *)ti_GetDataPtr(handle) + world_base;
            const uint24_t pad = room - EDIT_FOOTER - edit_count * sizeof(edit_t);
            memset(p, 0, pad);
            memcpy(p + pad, edits, edit_count * sizeof(edit_t));
            memcpy(p + room - EDIT_FOOTER, footer, EDIT_FOOTER);
        }
        ti_Rewind(handle);  // ti_GetDataPtr points at the current offset
        uint8_t *data = ti_GetDataPtr(handle);
        // in place; a file without a block got one from worldMerge if there are mobs
        world_mobs_t *b = (world_mobs_t *)mobBlock(data, world_index, world_base);
        if (b) {
            putMobs(b);
        }
        world_inv_t *ib = (world_inv_t *)invBlock(data, world_index, world_base);
        if (ib) {
            putInv(ib);
        }
        const uint24_t size = ti_GetSize(handle);
        world_header_t *h = (world_header_t *)data;
        stampHeader(h);
        h->crc = crc32(0, data + CRC_START, size - CRC_START);
        saved = ok && (ib || !inventoryChanged());     // no block: worldMerge had no room
        if (archived) {
            ti_SetArchiveStatus(true, handle);
        }
    }
    ti_Close(handle);
    handle = 0;
    open_appvar[0] = '\0';
    return saved;
}


// ---- merging the edit log (Save & Quit) ----
// The new file is built in VRAM from BUFFER_2 on (the last frame is moved to BUFFER_1 and stays on
// screen), then written to a new AppVar, which replaces the world's. The old file is only read
// until then, so a failure at any step leaves it as it was (and worldClose saves the log instead)

#define MERGE_TMP  "VXMERGE"
#define MERGE_OUT  ((uint8_t *)BUFFER_2)
_Static_assert(BUFFER_2 + WORLD_SIZE_MAX <= DBL_BUF2, "the merged file must end before DBL_BUF2 (chunkMergeBegin)");

// chunk.S: the index of the record of chunk-local cell (x, Y, z), or 0xff (edit.c)
uint8_t findRecord(const int8_t (*rec)[5], uint8_t n, uint8_t x, int8_t Y, uint8_t z);

// How many voxels from record i on, at most 8, form a line of one material along x (or y) that is
// in no run yet (expand.b[j]: record j is). With mark, they are put in a run
static uint8_t lineOf(const chunk_t *ch, uint8_t i, uint8_t along_x, uint8_t mark) {
    const uint8_t *r = (const uint8_t *)ch->rec + i + (i << 2);     // (a multiply by 5 is a library call)
    uint8_t x = r[0], len = 1;
    int8_t Y = (int8_t)r[1];
    expand.b[i] |= mark;
    for (; len < 8; len++) {
        if (along_x) {
            x++;
        } else {
            Y++;
        }
        const uint8_t j = findRecord(ch->rec, ch->n, x, Y, r[2]);
        if (j == 0xff) {
            break;
        }
        const uint8_t *q = (const uint8_t *)ch->rec + j + (j << 2);
        if (expand.b[j] || ((q[3] ^ r[3]) & (MAT_COUNT - 1))) {
            break;
        }
        expand.b[j] |= mark;
    }
    return len;
}

// The chunk's voxels as runs (world.h) at out: its size in bytes, 0 for no voxel. Never more than
// the plain records (3 bytes a voxel and one more). Greedy in record order: at each voxel not in a
// run, the longer of the line along x and the line along y (y on a tie). The file order (x, y, z)
// starts every line at its first voxel
static uint24_t encodeRuns(const chunk_t *ch, uint8_t *out) {
    uint8_t *o = out;
    if (ch->n == 0) {
        return 0;
    }
    memset(expand.b, 0, ch->n);
    *o++ = RUN_MARK;
    const uint8_t *r = (const uint8_t *)ch->rec;
    for (uint8_t i = 0; i < ch->n; i++, r += 5) {
        if (expand.b[i]) {
            continue;
        }
        const uint8_t along_x = lineOf(ch, i, 1, 0) > lineOf(ch, i, 0, 0);
        const uint8_t len = lineOf(ch, i, along_x, 1);
        *o++ = (uint8_t)(r[0] + (r[2] << 3));
        *o++ = (uint8_t)(r[1] - 1);
        *o++ = (uint8_t)((r[3] & (MAT_COUNT - 1)) << 4 | along_x << 3 | (len - 1));
    }
    return (uint24_t)(o - out);
}

// The next chunk of the merged file in key order (*fi, *li: where in the file's index and in the
// edit log): the chunks the file lists and those the log has entries for. 0 at the end
static uint8_t nextKey(uint24_t *fi, uint24_t *li, uint16_t *key) {
    const world_chunk_t *t = (const world_chunk_t *)((const uint8_t *)world + sizeof(world_header_t));
    uint16_t f = WORLD_KEY_END, l = WORLD_KEY_END;
    if (*fi < world_n) {
        f = t[*fi].key;
    }
    if (*li < edit_count) {
        l = edits[*li].chunk;
    }
    const uint16_t k = l < f ? l : f;
    if (k == WORLD_KEY_END) {
        return 0;
    }
    if (f == k) {
        ++*fi;
    }
    while (*li < edit_count && edits[*li].chunk == k) {
        ++*li;
    }
    *key = k;
    return 1;
}

// the merged file in MERGE_OUT: its size, or 0 if it would not fit an AppVar. A chunk emptied by
// the log keeps its index entry (shortcut: 4 bytes, until the world is made again). The size in
// the header grows to hold every chunk listed
static uint24_t mergeBuild(void) {
    uint8_t *const out = MERGE_OUT;
    world_header_t *const oh = (world_header_t *)out;
    memcpy(out, world, sizeof(world_header_t));
    oh->version = WORLD_VERSION;
    uint24_t entries = 0, fi = 0, li = 0;
    uint16_t key;
    while (nextKey(&fi, &li, &key)) {
        entries++;
    }
    world_chunk_t *c = (world_chunk_t *)(out + sizeof(world_header_t));
    uint24_t size = sizeof(world_header_t) + (entries + 1) * sizeof(world_chunk_t);
    if (size > WORLD_SIZE_MAX) {
        return 0;
    }
    if (mob_count) {
        putMobs((world_mobs_t *)(out + size));
        size += sizeof(world_mobs_t);
    }
    if (inventoryChanged()) {
        putInv((world_inv_t *)(out + size));
        size += sizeof(world_inv_t);
    }
    fi = li = 0;
    while (nextKey(&fi, &li, &key)) {
        const int24_t cx = key & 0xff, cz = key >> 8;
        if (cx >= oh->size_x) {
            oh->size_x = (uint8_t)(cx + 1);
        }
        if (cz >= oh->size_z) {
            oh->size_z = (uint8_t)(cz + 1);
        }
        // a chunk's faces depend on its 4 neighbours: those of an edited one are recomputed
        uint8_t dirty = editChunkHas(cx, cz);
        if (!dirty) {
            dirty = editChunkHas(cx - 1, cz);
        }
        if (!dirty) {
            dirty = editChunkHas(cx + 1, cz);
        }
        if (!dirty) {
            dirty = editChunkHas(cx, cz - 1);
        }
        if (!dirty) {
            dirty = editChunkHas(cx, cz + 1);
        }
        uint24_t bytes;
        if (!dirty) {
            const uint8_t *raw = chunkBytes(cx, cz, &bytes);     // as it is (runs stay runs)
            if (size + bytes > WORLD_SIZE_MAX) {
                return 0;
            }
            memcpy(out + size, raw, bytes);
        } else {
            const chunk_t *ch = chunkMerged(cx, cz);
            if (size + ch->n * sizeof(world_voxel_t) > WORLD_SIZE_MAX) {
                return 0;
            }
            bytes = encodeRuns(ch, out + size);
        }
        c->key = key;
        c->offset = (uint16_t)size;
        c++;
        size += bytes;
    }
    c->key = WORLD_KEY_END;
    c->offset = (uint16_t)size;
    return size;
}

// the last frame on screen from BUFFER_1, so BUFFER_2 is free; the occupancy grid out of the way
static void mergeBegin(void) {
    waitForBufferScan();
    if (screen_buffer_ctrl != BUFFER_1) {
        memcpy((void *)BUFFER_1, (const void *)BUFFER_2, BUFFER_2 - BUFFER_1);
        swapBuffer();
        waitForBufferScan();
    }
    chunkMergeBegin();
}

enum { WRITE_RAM, WRITE_PENDING, WRITE_ARCHIVE };

// the merged file (MERGE_OUT, size bytes) to MERGE_TMP, which then replaces the world's AppVar: left
// in RAM, archived by worldArchivePending (WRITE_PENDING), or archived now if that needs no garbage
// collection (WRITE_ARCHIVE). Returns NULL, or why not (nothing changed). The world is detached:
// the caller opens it again
static const char *mergeWrite(uint24_t size, uint8_t how) {
    detach();       // creating a variable may move the world's
    const char *err = "autosave failed: write error";
    const uint8_t t = ti_Open(MERGE_TMP, "w");
    if (t) {
        if (ti_Write(MERGE_OUT, size, 1, t) == 1) {
            err = how != WRITE_ARCHIVE || ti_ArchiveHasRoomVar(t) ? NULL : "autosave failed: low storage";
        }
        ti_Close(t);
    }
    if (err) {
        ti_Delete(MERGE_TMP);
        return err;
    }
    ti_Delete(open_appvar);
    if (ti_Rename(MERGE_TMP, open_appvar) != 0) {
        strcpy(open_appvar, MERGE_TMP);     // kept under the temporary name: still a world
    }
    if (how == WRITE_ARCHIVE) {
        const uint8_t a = ti_Open(open_appvar, "r");
        if (a) {
            ti_SetArchiveStatus(true, a);
            ti_Close(a);
        }
    } else if (how == WRITE_PENDING) {
        addPending(open_appvar);            // archived again by worldArchivePending
    }
    world_size = world_base = size;
    edit_count = 0;
    return NULL;
}

uint8_t worldMerge(void) {
    if (!handle || strcmp(open_appvar, MERGE_TMP) == 0) {
        return 0;
    }
    // without edits, only to add a block: worldClose writes into those the file has
    // shortcut: if that fails (no RAM) the mobs are dropped silently: they spawn again. A lost
    // inventory makes worldClose report that it did not save
    if (edit_count == 0 && !blockMissing()) {
        return 0;
    }
    mergeBegin();
    const uint24_t size = mergeBuild();
    if (size == 0 || !roomFor(size)) {
        return 0;
    }

    const uint8_t ok = mergeWrite(size, ti_IsArchived(handle) ? WRITE_PENDING : WRITE_RAM) == NULL;
    handle = ti_Open(open_appvar, "r");
    setWorld(handle ? ti_GetDataPtr(handle) : NULL);
    return ok;
}

// Autosave, while the game has the LCD: the merged file, with the date, the position and its CRC, goes to
// a new AppVar, archived at once, and replaces the world's. Only if archiving needs no garbage
// collection (the OS would ask over the game); else nothing changes (the log stays)
const char *worldAutosave(void) {
    if (!handle || strcmp(open_appvar, MERGE_TMP) == 0) {
        return "autosave failed";
    }
    mergeBegin();
    hudSaving();
    const uint24_t size = mergeBuild();
    if (size == 0) {
        return "autosave failed: world too big";
    }
    if (!roomFor(size)) {
        return "autosave failed: low memory";
    }
    world_header_t *h = (world_header_t *)MERGE_OUT;
    stampHeader(h);
    uint32_t crc = 0;
    for (uint24_t done = CRC_START; done < size; done += CRC_BLOCK) {
        crc = crc32(crc, MERGE_OUT + done, size - done < CRC_BLOCK ? size - done : CRC_BLOCK);
        hudSaving();
    }
    h->crc = crc;

    const char *err = mergeWrite(size, WRITE_ARCHIVE);
    reattach();
    return err;
}


// ---- renaming and creating ----
// Creating, deleting or unarchiving a variable may move the others in RAM, the open world among
// them, so its handle is closed around that and the world opened again (no checks: it is the same
// file), and the list scanned again. The chunk window holds copies, so nothing else points into it

static void detach(void) {
    if (handle) {
        ti_Close(handle);
        handle = 0;
        world = NULL;
    }
}

static void reattach(void) {
    if (open_appvar[0]) {
        handle = ti_Open(open_appvar, "r");
        setWorld(handle ? ti_GetDataPtr(handle) : NULL);
    }
    worldScan();
}

static void addPending(const char *appvar) {
    for (uint8_t i = 0; i < pending_count; i++) {
        if (strcmp(pending[i], appvar) == 0) {
            return;
        }
    }
    if (pending_count < WORLD_LIST_MAX) {
        strncpy(pending[pending_count], appvar, 8);
        pending[pending_count][8] = '\0';
        pending_count++;
    }
}

// the header's name from name (cut to WORLD_NAME_LEN - 1, zero filled), and the checksum
static void setName(uint8_t *data, uint24_t size, const char *name) {
    world_header_t *h = (world_header_t *)data;
    memset(h->name, 0, WORLD_NAME_LEN);
    strncpy(h->name, name, WORLD_NAME_LEN - 1);
    h->crc = crc32(0, data + CRC_START, size - CRC_START);
}

uint8_t worldRename(uint8_t i, const char *name) {
    char appvar[9];
    strcpy(appvar, world_list[i].appvar);
    detach();
    uint8_t err = WORLD_MISSING;
    const uint8_t h = ti_Open(appvar, "r");
    if (h) {
        const world_header_t *hd = ti_GetDataPtr(h);
        const uint24_t size = ti_GetSize(h);
        const uint8_t archived = ti_IsArchived(h);
        if (size < sizeof(world_header_t) || hd->version < WORLD_VERSION_MIN || hd->version > WORLD_VERSION) {
            err = WORLD_BAD_HEADER;     // the name may be elsewhere in another version
        } else if (archived && !roomFor(size)) {
            err = WORLD_NO_MEMORY;      // ti_SetArchiveStatus would end the program (ERR:MEMORY)
        } else if (archived && !ti_SetArchiveStatus(false, h)) {
            err = WORLD_NO_MEMORY;
        } else {
            if (archived) {
                addPending(appvar);     // archived again at exit
            }
            setName(ti_GetDataPtr(h), size, name);
            err = WORLD_OK;
        }
        ti_Close(h);
    }
    reattach();
    return err;
}

#define NEW_SIZE     (WORLD_CHUNK_MAX + 1) // chunks per side of a new world: every chunk, spawn in the middle one
#define NEW_GROUND   3          // green
#define NEW_BYTES    (sizeof(world_header_t) + sizeof(world_chunk_t))

uint8_t worldCreate(const char *name, char *appvar) {
    // the first free AppVar name of WORLD1 .. WORLD99
    uint8_t n;
    for (n = 1; n < 100; n++) {
        char *p = appvar;
        memcpy(p, "WORLD", 5);
        p += 5;
        if (n >= 10) {
            *p++ = (char)('0' + n / 10);
        }
        *p++ = (char)('0' + n % 10);
        *p = '\0';
        const uint8_t h = ti_Open(appvar, "r");
        if (!h) {
            break;
        }
        ti_Close(h);
    }
    if (n == 100 || !roomFor(NEW_BYTES)) {
        return WORLD_NO_MEMORY;
    }

    detach();
    uint8_t err = WORLD_NO_MEMORY;
    const uint8_t h = ti_Open(appvar, "w");
    if (h) {
        world_header_t hd;
        memset(&hd, 0, sizeof hd);
        memcpy(hd.magic, WORLD_MAGIC, 4);
        hd.version = WORLD_VERSION;
        hd.size_x = hd.size_z = NEW_SIZE;
        hd.spawn_x = hd.spawn_z = WORLD_CHUNK_MAX / 2 * CHUNK_SIZE + CHUNK_SIZE / 2;   // chunk 127: ~1,000 cells of room each way
        hd.ground = NEW_GROUND;
        // no chunk has voxels: the index is its last entry, whose offset is the end of the records
        const world_chunk_t c = {WORLD_KEY_END, NEW_BYTES};
        const uint8_t ok = ti_Write(&hd, sizeof hd, 1, h) == 1 && ti_Write(&c, sizeof c, 1, h) == 1;
        if (ok) {
            ti_Rewind(h);               // ti_GetDataPtr points at the current offset
            setName(ti_GetDataPtr(h), NEW_BYTES, name);
            addPending(appvar);
            err = WORLD_OK;
        }
        ti_Close(h);
        if (!ok) {
            ti_Delete(appvar);
        }
    }
    reattach();
    return err;
}

void worldArchivePending(void) {
    for (uint8_t i = 0; i < pending_count; i++) {
        const uint8_t h = ti_Open(pending[i], "r");
        if (h) {
            if (!ti_IsArchived(h)) {
                ti_SetArchiveStatus(true, h);
            }
            ti_Close(h);
        }
    }
    pending_count = 0;
}

#pragma clang attribute pop
