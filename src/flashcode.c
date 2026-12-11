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
                     sortBody[], sortBodyEnd[], cursorBody[], cursorBodyEnd[],
                     spansBody[], spansBodyEnd[], seenBody[], seenBodyEnd[],
                     cullBody[], cullBodyEnd[], groundBody[], groundBodyEnd[],
                     beginBody[], beginBodyEnd[], seesBody[], seesBodyEnd[];

void *project_entry = (void *)projectBody;
void *fill_entry = (void *)fillBody;
void *sort_entry = (void *)sortBody;
void *spans_entry = (void *)spansBody;
void *seen_entry = (void *)seenBody;
void *cull_entry = (void *)cullBody;
void *ground_entry = (void *)groundBody;
void *begin_entry = (void *)beginBody;
void *sees_entry = (void *)seesBody;
uint8_t flash_code;
static const uint8_t *region;       // the modules in flash
static unsigned region_len;

// The words of a module that hold addresses of a module (maybe itself) that run from elsewhere
typedef struct {
    const uint16_t *offs;           // offsets from the module's start
    uint16_t count;
    uint8_t target;                 // the module the words point into
} group_t;

typedef struct {
    const uint8_t *start, *end;     // as linked in RAM
    const group_t *groups;
    uint8_t ngroups;
    void **entry;                   // set to the flash copy, if the module has one
} module_t;

// In the order they lie in the variable: the cursor block first, where the variable's padding
// puts it on a 256-byte boundary. Together they must stay within the 8 KB cache (2 ways of 128
// 32-byte lines, probed with utils/test/cache): lying contiguous from a line boundary, no set then
// holds more than 2 of their lines (utils/gen_relocs.py warns at build time). Other orders
// measured 0.1-0.9% slower
enum { M_CUR, M_PROJECT, M_FILL, M_SORT, M_SPANS, M_SEEN, M_CULL, M_GROUND, M_BEGIN, M_SEES, MODULES };

static const group_t cur_groups[] = {{cur_relocs, CUR_RELOCS, M_CUR},
                                     {fillcur_relocs, FILLCUR_RELOCS, M_FILL},
                                     {curspans_relocs, CURSPANS_RELOCS, M_SPANS}};
static const group_t project_groups[] = {{project_relocs, PROJECT_RELOCS, M_PROJECT}};
static const group_t fill_groups[] = {{fill_relocs, FILL_RELOCS, M_FILL},
                                      {fillin_relocs, FILLIN_RELOCS, M_CUR}};
static const group_t sort_groups[] = {{sort_relocs, SORT_RELOCS, M_SORT}};
static const group_t spans_groups[] = {{spansself_relocs, SPANSSELF_RELOCS, M_SPANS},
                                       {spans_relocs, SPANS_RELOCS, M_CUR}};
static const group_t seen_groups[] = {{seen_relocs, SEEN_RELOCS, M_SEEN}};
static const group_t cull_groups[] = {{cull_relocs, CULL_RELOCS, M_CULL}};
static const group_t ground_groups[] = {{ground_relocs, GROUND_RELOCS, M_GROUND}};
static const group_t begin_groups[] = {{begin_relocs, BEGIN_RELOCS, M_BEGIN}};
static const group_t sees_groups[] = {{sees_relocs, SEES_RELOCS, M_SEES}};

static const module_t modules[MODULES] = {
    {cursorBody, cursorBodyEnd, cur_groups, 3, NULL},
    {projectBody, projectBodyEnd, project_groups, 1, &project_entry},
    {fillBody, fillBodyEnd, fill_groups, 2, &fill_entry},
    {sortBody, sortBodyEnd, sort_groups, 1, &sort_entry},
    {spansBody, spansBodyEnd, spans_groups, 2, &spans_entry},
    {seenBody, seenBodyEnd, seen_groups, 1, &seen_entry},
    {cullBody, cullBodyEnd, cull_groups, 1, &cull_entry},
    {groundBody, groundBodyEnd, ground_groups, 1, &ground_entry},
    {beginBody, beginBodyEnd, begin_groups, 1, &begin_entry},
    {seesBody, seesBodyEnd, sees_groups, 1, &sees_entry},
};
static uint24_t delta[MODULES];     // where each lies in flash less where it is in RAM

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

// The modules lie one after the other from base
static void layout(uint24_t base) {
    for (uint8_t m = 0; m < MODULES; m++) {
        delta[m] = base - (uint24_t)modules[m].start;
        base += modules[m].end - modules[m].start;
    }
}

// The modules, each rebased by delta[]: written to the variable h, or (h 0) compared with the
// flash at flash
static uint8_t stream(uint8_t h, const uint8_t *flash) {
    uint24_t off = 0;
    uint8_t word[3];
    for (uint8_t m = 0; m < MODULES; m++) {
        const module_t *const mod = &modules[m];
        const uint8_t *src = mod->start;
        uint16_t next[3] = {0, 0, 0};
        for (;;) {
            // the first word not done yet, of whichever group
            int8_t g = -1;
            uint16_t at = 0xFFFF;
            for (uint8_t k = 0; k < mod->ngroups; k++) {
                if (next[k] < mod->groups[k].count && mod->groups[k].offs[next[k]] < at) {
                    at = mod->groups[k].offs[next[k]];
                    g = k;
                }
            }
            const uint8_t *const stop = g < 0 ? mod->end : mod->start + at;
            const unsigned n = stop - src;
            if (h ? n && ti_Write(src, n, 1, h) != 1 : memcmp(src, flash + off + (src - mod->start), n)) {
                return 0;
            }
            if (g < 0) {
                break;
            }
            next[g]++;
            word_to(word, word_at(stop) + delta[mod->groups[g].target]);
            if (h ? ti_Write(word, 3, 1, h) != 1 : memcmp(word, flash + off + (stop - mod->start), 3)) {
                return 0;
            }
            src = stop + 3;
        }
        off += mod->end - mod->start;
    }
    return 1;
}

static void use(const uint8_t *base) {
    uint24_t off = 0;
    region = base;
    region_len = total_len();
    for (uint8_t m = 0; m < MODULES; m++) {
        if (modules[m].entry) {
            *modules[m].entry = (void *)(base + off);
        }
        off += modules[m].end - modules[m].start;
    }
    flash_code = 1;
}

// Test (bench): reads a byte of every 32-byte line of the modules in flash and returns how many
// took over 100 cycles (a miss is ~197, a hit a few): the lines that were not in the cache. Reading
// loads them. Interrupts off and timer 2 running, as the bench leaves them
unsigned flashLines(void) {
    unsigned miss = 0;
    if (!region) {
        return 0;
    }
    for (const uint8_t *p = (const uint8_t *)((uint24_t)region & ~31u); p < region + region_len; p += 32) {
        const uint24_t t = CYCLES();
        (void)*(volatile const uint8_t *)p;
        miss += CYCLES() - t > 100;
    }
    return miss;
}

// The padding the variable needs before its modules: data at address at, the cursor block on a
// 256-byte boundary
static unsigned pad_for(uint24_t at) {
    return (256 - (at & 255)) & 255;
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
        const unsigned pad = pad_for((uint24_t)at);
        layout((uint24_t)at + pad);
        const uint8_t ok = ti_GetSize(h) == pad + len && ti_IsArchived(h) &&
                           stream(0, at + pad);
        ti_Close(h);
        if (ok) {
            use(at + pad);
            return FAST_OK;
        }
        ti_Delete(VAR_NAME);
    }
    // where the next variable will start: after the last one (its data and the gap between)
    const unsigned psize = 16 + len % 16;       // the same alignment as the real one, if any
    if (!ti_ArchiveHasRoom(2 * (psize + 64) + (TRIES + 1) * (len + 64 + 256))) {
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
    unsigned lastpad = 0;
    for (uint8_t tries = 0; tries < TRIES; tries++) {
        h = ti_Open(VAR_NAME, "w");
        if (!h) {
            return FAST_FAILED;
        }
        const unsigned pad = pad_for(want);
        layout(want + pad);
        const uint8_t written = (!pad || ti_Write(projectBody, pad, 1, h) == 1) && stream(h, NULL);
        uint24_t at = 0;
        if (written && ti_SetArchiveStatus(true, h)) {
            ti_Rewind(h);
            at = (uint24_t)ti_GetDataPtr(h);
        }
        ti_Close(h);
        if (at == want) {
            use((const uint8_t *)at + pad);
            return FAST_OK;
        }
        ti_Delete(VAR_NAME);
        if (!at) {
            return FAST_FAILED;
        }
        if (last && at > last + len + lastpad) {
            gap = at - last - len - lastpad;
        }
        last = at;
        lastpad = pad;
        want = at + len + pad + gap;
    }
    return FAST_FAILED;
}

// Where the words of RAM code that point into the cursor block point now
static uint24_t patched;

static void patch(const uint8_t *code, const uint16_t *offs, unsigned count, uint24_t by) {
    for (unsigned i = 0; i < count; i++) {
        uint8_t *const p = (uint8_t *)code + offs[i];
        word_to(p, word_at(p) + by);
    }
}

// Once, before the first frame: in flash the modules point at each other already. Otherwise the
// cursor block is copied to the LCD cursor image RAM (CURSOR_CODE), rebased there, and the words of
// the RAM bodies that jump into it are moved to where it runs
void fillInit(void) {
    if (flash_code) {
        return;
    }
    const uint24_t start = (uint24_t)cursorBody;
    if (!patched) {
        patched = start;
    }
    memcpy((void *)CURSOR_CODE, cursorBody, cursorBodyEnd - cursorBody);
    patch((const uint8_t *)CURSOR_CODE, cur_relocs, CUR_RELOCS, CURSOR_CODE - start);
    patch(spansBody, spans_relocs, SPANS_RELOCS, CURSOR_CODE - patched);
    patch(fillBody, fillin_relocs, FILLIN_RELOCS, CURSOR_CODE - patched);
    patched = CURSOR_CODE;
}

#pragma clang attribute pop
