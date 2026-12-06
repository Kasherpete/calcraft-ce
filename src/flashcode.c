// The body of projectRecords (project.S) runs from an archived variable, CCPROJ: an opcode fetch from
// flash in the cache costs 2 cycles, against 4 from RAM, and projection is mostly fetching
// (CLAUDE.md, "Fetch cost by memory region"). The variable holds the body as linked in RAM with
// every absolute address of itself (obj/project_relocs.h, utils/gen_relocs.py) moved to where the
// variable lies, so it can only be written once that address is known: the next variable lands
// after the last one, so a probe pair finds the gap between variables and the real one is
// written for the address it should get, and the variable is kept between runs while it still
// matches the body (it does not after a new build or when a garbage collection moved it).
// Anything that goes wrong leaves projectRecords running its body in RAM (project_entry), which
// is the same code.
#include <fileioc.h>
#include <stdint.h>
#include <string.h>

#include "flashcode.h"
#include "../obj/project_relocs.h"

#pragma clang attribute push (__attribute__((minsize)), apply_to = function)

#define VAR_NAME    "CCPROJ"
#define PROBE_A     "CCPRBA"
#define PROBE_B     "CCPRBB"
#define TRIES       3

extern const uint8_t projectBody[], projectBodyEnd[];

void *project_entry = (void *)projectBody;
uint8_t project_flash;

static uint24_t word_at(const uint8_t *p) {
    return p[0] | (uint24_t)p[1] << 8 | (uint24_t)p[2] << 16;
}

// The body relocated by delta, to the variable h (write) or compared with flash (not write)
static uint8_t stream(uint8_t h, const uint8_t *flash, uint24_t delta) {
    const uint8_t *src = projectBody;
    const uint8_t *const end = projectBodyEnd;
    uint8_t word[3];
    for (unsigned i = 0; i <= PROJECT_RELOCS; i++) {
        const uint8_t *stop = i < PROJECT_RELOCS ? projectBody + project_relocs[i] : end;
        const unsigned n = stop - src;
        if (h ? n && ti_Write(src, n, 1, h) != 1 : memcmp(src, flash + (src - projectBody), n)) {
            return 0;
        }
        if (i == PROJECT_RELOCS) {
            break;
        }
        const uint24_t v = word_at(stop) + delta;
        word[0] = v;
        word[1] = v >> 8;
        word[2] = v >> 16;
        if (h ? ti_Write(word, 3, 1, h) != 1 : memcmp(word, flash + (stop - projectBody), 3)) {
            return 0;
        }
        src = stop + 3;
    }
    return 1;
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

uint8_t projectFlashInit(void) {
    const unsigned len = projectBodyEnd - projectBody;
    uint8_t h = ti_Open(VAR_NAME, "r");
    if (h) {
        const uint8_t *const at = ti_GetDataPtr(h);
        const uint8_t ok = ti_GetSize(h) == len && ti_IsArchived(h) &&
                           stream(0, at, (uint24_t)at - (uint24_t)projectBody);
        ti_Close(h);
        if (ok) {
            project_entry = (void *)at;
            return project_flash = 1;
        }
        ti_Delete(VAR_NAME);
    }
    // where the next variable will start: after the last one (its data and the gap between)
    const unsigned psize = 16 + len % 16;       // the same alignment as the real one, if any
    if (!ti_ArchiveHasRoom(2 * (psize + 64) + len + 64)) {
        return 0;
    }
    const uint24_t a = probe(PROBE_A, psize), b = probe(PROBE_B, psize);
    ti_Delete(PROBE_A);
    ti_Delete(PROBE_B);
    if (!a || b <= a) {
        return 0;
    }
    uint24_t last = b, last_size = psize, gap = b - a - psize;
    for (uint8_t tries = 0; tries < TRIES; tries++) {
        const uint24_t want = last + last_size + gap;
        h = ti_Open(VAR_NAME, "w");
        if (!h) {
            return 0;
        }
        const uint8_t written = stream(h, NULL, want - (uint24_t)projectBody);
        uint24_t at = 0;
        if (written && ti_SetArchiveStatus(true, h)) {
            ti_Rewind(h);
            at = (uint24_t)ti_GetDataPtr(h);
        }
        ti_Close(h);
        if (at == want) {
            project_entry = (void *)at;
            return project_flash = 1;
        }
        ti_Delete(VAR_NAME);
        if (!at || at < last) {
            return 0;
        }
        gap = at - last - last_size;            // measured: aim again
        last = at;
        last_size = len;
    }
    return 0;
}

#pragma clang attribute pop
