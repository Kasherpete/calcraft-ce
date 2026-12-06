// Probes the flash cache with calls into an archived variable of ret instructions (0xC9: any
// address is a valid entry), timing each call in CPU cycles with timer 2 and subtracting the same
// loop calling a ret in RAM. Cached line ~3 cycles, a miss ~197 (CLAUDE.md, Fetch cost).
//  CAPACITY: n consecutive 32-byte lines, called round robin. They fit while n * 32 <= the cache.
//  CONFLICT: k lines 4096 bytes apart (the same set if 128 sets of 32 bytes), round robin: they
//            fit while k <= the ways. Lines 2048 apart are the control: 2 per set at most.
#include <fileioc.h>
#include <stdio.h>
#include <string.h>
#include <sys/timers.h>
#include <ti/getcsc.h>
#include <ti/screen.h>

#define SIZE    24576u
#define CYCLES() (*(volatile uint24_t *)TIMER_COUNT_ADDR(2))

unsigned probe(const uint8_t *base, unsigned step, unsigned n, unsigned reps);

static uint8_t ram_ret = 0xC9;
static uint8_t row;

// cycles per call, x10: warm pass first, then the timed one
static unsigned per_call(const uint8_t *base, unsigned step, unsigned n)
{
    const unsigned reps = n < 64 ? 64 : 8;
    __asm__("di");
    probe(base, step, n, 2);
    const uint24_t t = CYCLES();
    probe(base, step, n, reps);
    const uint24_t d = CYCLES() - t;
    __asm__("ei");
    return (uint32_t)d * 10 / ((uint24_t)n * reps);
}

static void show(const char *name, const uint8_t *base, unsigned step, unsigned n)
{
    char s[27];
    unsigned x10 = per_call(base, step, n);
    const unsigned e = per_call(&ram_ret, 0, n);    // the same loop over a ret in RAM
    x10 = x10 > e ? x10 - e : 0;
    sprintf(s, "%-21s%3u.%u", name, x10 / 10, x10 % 10);
    os_SetCursorPos(row++, 0);
    os_PutStrFull(s);
}

int main(void)
{
    os_ClrHome();
    static uint8_t block[SIZE];
    memset(block, 0xC9, SIZE);
    uint8_t h = ti_Open("CACHEBLK", "w");
    if (!h || ti_Write(block, SIZE, 1, h) != 1 || !ti_SetArchiveStatus(true, h)) {
        os_PutStrFull("Could not archive");
        goto done;
    }
    ti_Rewind(h);
    const uint8_t *const flash = (const uint8_t *)(((uint24_t)ti_GetDataPtr(h) + 31) & ~31u);

    timer_Disable(2);
    timer_Set(2, 0);
    timer_Enable(2, TIMER_CPU, TIMER_NOINT, TIMER_UP);
    show("128 lines  4 KB", flash, 32, 128);
    show("256 lines  8 KB", flash, 32, 256);
    show("264 lines  8.25 KB", flash, 32, 264);
    show("288 lines  9 KB", flash, 32, 288);
    show("384 lines 12 KB", flash, 32, 384);
    show("512 lines 16 KB", flash, 32, 512);
    show("2 lines /4096 (set)", flash, 4096, 2);
    show("3 lines /4096 (set)", flash, 4096, 3);
    show("4 lines /2048 (2/set)", flash, 2048, 4);
    show("8 lines /2048 (4/set)", flash, 2048, 8);
    timer_Disable(2);
    while (!os_GetCSC());
done:
    if (h) ti_Close(h);
    ti_Delete("CACHEBLK");
    return 0;
}
