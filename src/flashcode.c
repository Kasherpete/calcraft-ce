// The bodies of projectRecords (project.S), fillBoxes (fill.S) and sortRecords (sort.S) run from one
// archived variable, CCFAST: an opcode fetch from flash in the cache costs 2 cycles, against 4 from
// RAM, and these three are mostly fetching (CLAUDE.md, "Fetch cost by memory region"). The variable
// holds the bodies as linked in RAM with every absolute address of themselves (obj/relocs.h,
// utils/gen_relocs.py) moved to where the variable lies, so it can only be written once that
// address is known: the next variable lands after the last one, so a probe pair finds the gap
// between variables and the real one is written for the address it should get. The variable is
// kept between runs while it still matches the bodies (it does not after a new build, or when a
// garbage collection moved it).
// Hardware revisions without the flash cache read flash at ~10 cycles a byte: flash code would be
// much slower than RAM code, so it is only used after a timing test says there is a cache.
// Anything that goes wrong leaves the bodies running from RAM (the *_entry pointers), the same code.
#include <fileioc.h>
#include <stdint.h>
#include <string.h>
#include <sys/timers.h>

#include "fill.h"
#include "flashcode.h"
#include "hud.h"
#include "../obj/relocs.h"

#pragma clang attribute push (__attribute__((minsize)), apply_to = function)

#define VAR_NAME    "CCFAST"
#define OLD_NAME    "CCPROJ"       // an earlier version's variable, deleted
#define PROBE_A     "CCPRBA"
#define PROBE_B     "CCPRBB"
#define TRIES       4

extern const uint8_t projectBody[], projectBodyEnd[], fillBody[], fillBodyEnd[],
                     sortBody[], sortBodyEnd[];

void *project_entry = (void *)projectBody;
void *fill_entry = (void *)fillBody;
void *sort_entry = (void *)sortBody;
uint8_t flash_code;
static uint24_t fill_delta;         // where fillBoxes is in flash less where it is in RAM

typedef struct {
    const uint8_t *start, *end;     // as linked in RAM
    const uint16_t *relocs;         // the words that hold addresses of the body itself
    uint16_t count;
    void **entry;
} module_t;

static const module_t modules[] = {
    {projectBody, projectBodyEnd, project_relocs, PROJECT_RELOCS, &project_entry},
    {fillBody, fillBodyEnd, fill_relocs, FILL_RELOCS, &fill_entry},
    {sortBody, sortBodyEnd, sort_relocs, SORT_RELOCS, &sort_entry},
};
#define MODULES (sizeof modules / sizeof modules[0])

static uint24_t word_at(const uint8_t *p) {
    return p[0] | (uint24_t)p[1] << 8 | (uint24_t)p[2] << 16;
}

static void word_to(uint8_t *p, uint24_t v) {
    p[0] = v;
    p[1] = v >> 8;
    p[2] = v >> 16;
}

static unsigned total_len(void) {
    unsigned len = 0;
    for (uint8_t m = 0; m < MODULES; m++) {
        len += modules[m].end - modules[m].start;
    }
    return len;
}

// The bodies, each rebased to lie at base + the bodies before it: written to the variable h, or
// (h 0) compared with the flash at flash
static uint8_t stream(uint8_t h, const uint8_t *flash, uint24_t base) {
    uint24_t off = 0;
    uint8_t word[3];
    for (uint8_t m = 0; m < MODULES; m++) {
        const module_t *const mod = &modules[m];
        const uint24_t delta = base + off - (uint24_t)mod->start;
        const uint8_t *src = mod->start;
        for (unsigned i = 0; i <= mod->count; i++) {
            const uint8_t *const stop = i < mod->count ? mod->start + mod->relocs[i] : mod->end;
            const unsigned n = stop - src;
            if (h ? n && ti_Write(src, n, 1, h) != 1 : memcmp(src, flash + off + (src - mod->start), n)) {
                return 0;
            }
            if (i == mod->count) {
                break;
            }
            word_to(word, word_at(stop) + delta);
            if (h ? ti_Write(word, 3, 1, h) != 1 : memcmp(word, flash + off + (stop - mod->start), 3)) {
                return 0;
            }
            src = stop + 3;
        }
        off += mod->end - mod->start;
    }
    return 1;
}

static void use(const uint8_t *at) {
    uint24_t off = 0;
    for (uint8_t m = 0; m < MODULES; m++) {
        *modules[m].entry = (void *)(at + off);
        off += modules[m].end - modules[m].start;
    }
    fill_delta = (uint24_t)*modules[1].entry - (uint24_t)fillBody;
    flash_code = 1;
}

// A tiny archived variable: its data address, 0 if it could not be made
static uint24_t probe(const char *name, unsigned size) {
    uint8_t h = ti_Open(name, "w");
    if (!h) {
        return 0;
    }
    uint24_t at = 0;
    if (ti_Write(projectBody, size, 1, h) == 1 && ti_SetArchiveStatus(true, h)) {
        ti_Rewind(h);
        at = (uint24_t)ti_GetDataPtr(h);
    }
    ti_Close(h);
    return at;
}

// Is there a flash cache? Copying 512 bytes of the OS from flash (twice: the first fills the
// cache) is faster than copying the same from RAM with a cache (7.1 cycles a byte against 9.4),
// and much slower without one (flash reads cost ~10 a byte then)
static uint8_t has_cache(void) {
    uint8_t buf[512];
    const uint8_t *const rom = (const uint8_t *)0x001000;
    timer_Set(2, 0);
    timer_Enable(2, TIMER_CPU, TIMER_NOINT, TIMER_UP);      // free running, as hudInit leaves it
    __asm__("di");
    memcpy(buf, rom, sizeof buf);
    __asm__ volatile("" : : "l"(buf) : "memory");
    uint24_t t = CYCLES();
    memcpy(buf, rom, sizeof buf);
    const uint24_t flash = CYCLES() - t;
    __asm__ volatile("" : : "l"(buf) : "memory");
    t = CYCLES();
    memcpy(buf, projectBody, sizeof buf);
    const uint24_t ram = CYCLES() - t;
    __asm__ volatile("" : : "l"(buf) : "memory");
    __asm__("ei");
    return flash < ram;
}

uint8_t flashCodeInit(void) {
    ti_Delete(OLD_NAME);
#ifdef FORCE_FAST
    return FORCE_FAST;      // test hook: -DFORCE_FAST=1, 2 or 3 shows that notice (the code runs from RAM)
#endif
    if (!has_cache()) {
        return FAST_NO_CACHE;
    }
    const unsigned len = total_len();
    uint8_t h = ti_Open(VAR_NAME, "r");
    if (h) {
        const uint8_t *const at = ti_GetDataPtr(h);
        const uint8_t ok = ti_GetSize(h) == len && ti_IsArchived(h) &&
                           stream(0, at, (uint24_t)at);
        ti_Close(h);
        if (ok) {
            use(at);
            return FAST_OK;
        }
        ti_Delete(VAR_NAME);
    }
    // where the next variable will start: after the last one (its data and the gap between)
    const unsigned psize = 16 + len % 16;       // the same alignment as the real one, if any
    if (!ti_ArchiveHasRoom(2 * (psize + 64) + (TRIES + 1) * (len + 64))) {
        return FAST_NO_ROOM;
    }
    const uint24_t a = probe(PROBE_A, psize), b = probe(PROBE_B, psize);
    ti_Delete(PROBE_A);
    ti_Delete(PROBE_B);
    if (!a || !b) {
        return FAST_FAILED;
    }
    // Normally the next variable lands after the last one (its data, then a gap): the probes give
    // the gap. Deleted variables stay where they were (the next one goes after them, holes are
    // not reused), so with older garbage the probes can land anywhere (b <= a): then aim at a,
    // and after each miss at the end of the variable that missed, by the gap seen between
    // two of ours (16 until then)
    uint24_t gap = b > a ? b - a - psize : 16, want = b > a ? b + psize + gap : a;
    uint24_t last = 0;
    for (uint8_t tries = 0; tries < TRIES; tries++) {
        h = ti_Open(VAR_NAME, "w");
        if (!h) {
            return FAST_FAILED;
        }
        const uint8_t written = stream(h, NULL, want);
        uint24_t at = 0;
        if (written && ti_SetArchiveStatus(true, h)) {
            ti_Rewind(h);
            at = (uint24_t)ti_GetDataPtr(h);
        }
        ti_Close(h);
        if (at == want) {
            use((const uint8_t *)at);
            return FAST_OK;
        }
        ti_Delete(VAR_NAME);
        if (!at) {
            return FAST_FAILED;
        }
        if (last && at > last + len) {
            gap = at - last - len;
        }
        last = at;
        want = at + len + gap;
    }
    return FAST_FAILED;
}

// fillInit has copied the cursor block: its jumps into fillBoxes go to the flash copy
void flashFillPatch(void) {
    if (!flash_code) {
        return;
    }
    for (unsigned i = 0; i < FILLCUR_RELOCS; i++) {
        uint8_t *const p = (uint8_t *)CURSOR_CODE + fillcur_relocs[i];
        word_to(p, word_at(p) + fill_delta);
    }
}

#pragma clang attribute pop
