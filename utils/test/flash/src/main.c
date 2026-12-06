// Times code and data reads from RAM, the LCD cursor RAM and the archive (flash), in CPU cycles
// per byte. Code under test is a run of nops ending in ret; entering it n bytes before the end
// runs n bytes. The flash copy is an AppVar, FTESTBLK, archived and then deleted.
#include <fileioc.h>
#include <stdio.h>
#include <string.h>
#include <sys/timers.h>
#include <ti/getcsc.h>
#include <ti/screen.h>

#define SIZE   16384u               // twice the 8 KB cache CEmu models
#define CURSOR ((uint8_t *)0xE30900)
#define CUR_N  768u
#define CYCLES() (*(volatile uint24_t *)TIMER_COUNT_ADDR(2))

static uint8_t block[SIZE], dst[1024];

void spanRun(const uint8_t *entry, uint8_t *dst, unsigned reps);

static uint24_t calls(const uint8_t *entry, unsigned reps)
{
    void (*const f)(void) = (void (*)(void))entry;
    const uint24_t t = CYCLES();
    do f(); while (--reps);
    return CYCLES() - t;
}

static void show(const char *name, uint24_t cycles, uint24_t bytes)
{
    const unsigned x100 = (uint32_t)cycles * 100 / bytes;
    char s[27];
    sprintf(s, "%-17s%3u.%02u", name, x100 / 100, x100 % 100);
    static uint8_t row;
    os_SetCursorPos(row++, 0);     // no newline: nothing scrolls off
    os_PutStrFull(s);
}

// base is block, CUR_N or SIZE bytes ending in ret
static void code(const char *name, const uint8_t *base, unsigned len, unsigned n)
{
    const uint8_t *entry = base + len - n;
    const unsigned reps = 65536u / n;
    __asm__("di");
    calls(entry, 1);                // warm the cache
    const uint24_t empty = calls(block + SIZE - 1, reps);   // a lone ret in RAM
    const uint24_t t = calls(entry, reps);
    __asm__("ei");
    show(name, t - empty, (uint24_t)reps * (n - 1));
}

// copies 16 KB, stepping through len bytes of src: len 1024 stays cached, SIZE never is
static void copy(const char *name, const uint8_t *src, unsigned len)
{
    __asm__("di");
    memcpy(dst, src, sizeof dst);
    const uint24_t t0 = CYCLES();
    for (unsigned i = 0; i < SIZE; i += sizeof dst)
    {
        memcpy(dst, src + i % len, sizeof dst);
        __asm__ volatile("" : : "l"(dst) : "memory");   // or the copy is optimised away
    }
    const uint24_t t = CYCLES() - t0;
    __asm__("ei");
    show(name, t, SIZE);
}

// the span writer's shape: 120 x (ld (hl),a / inc hl) then ret, entered 2 L bytes before the end
#define SPAN_N 120
static uint24_t span(const uint8_t *code, unsigned len)
{
    const unsigned reps = 1000;
    __asm__("di");
    spanRun(code + 2 * SPAN_N - 2 * len, dst, 3);
    const uint24_t t = CYCLES();
    spanRun(code + 2 * SPAN_N - 2 * len, dst, reps);
    const uint24_t d = CYCLES() - t;
    __asm__("ei");
    return d / reps;
}

static uint8_t ram[2 * SPAN_N + 1];

static void spans(const uint8_t *flash)
{
    memcpy(CURSOR, ram, sizeof ram);
    static const unsigned lens[] = {0, 1, 4, 10, 25, 100};
    os_ClrHome();
    os_SetCursorPos(0, 0);
    os_PutStrFull("Cycles per span (call+run)");
    for (unsigned i = 0; i < 6; i++) {
        char s[27];
        sprintf(s, "%3u px R%4u C%4u F%4u", lens[i], (unsigned)span(ram, lens[i]),
                (unsigned)span(CURSOR, lens[i]), (unsigned)span(flash, lens[i]));
        os_SetCursorPos(i + 1, 0);
        os_PutStrFull(s);
    }
}

int main(void)
{
    os_ClrHome();
    memset(block, 0x00, SIZE);      // nop
    block[SIZE - 1] = 0xC9;         // ret

    for (unsigned i = 0; i < SPAN_N; i++) {
        ram[2 * i] = 0x77;      // ld (hl), a
        ram[2 * i + 1] = 0x23;  // inc hl
    }
    ram[2 * SPAN_N] = 0xC9;
    uint8_t h = 0, h2 = ti_Open("FTESTSPN", "w");
    if (!h2 || ti_Write(ram, sizeof ram, 1, h2) != 1 || !ti_SetArchiveStatus(true, h2)) {
        os_PutStrFull("Could not archive");
        goto done;
    }
    ti_Rewind(h2);
    const uint8_t *const spanflash = ti_GetDataPtr(h2);

    h = ti_Open("FTESTBLK", "w");
    if (!h || ti_Write(block, SIZE, 1, h) != 1 || !ti_SetArchiveStatus(true, h)) {
        os_PutStrFull("Could not archive");
        goto done;
    }
    ti_Rewind(h);
    const uint8_t *const flash = ti_GetDataPtr(h);

    timer_Disable(2);
    timer_Set(2, 0);
    timer_Enable(2, TIMER_CPU, TIMER_NOINT, TIMER_UP);
    memcpy(CURSOR, block + SIZE - CUR_N, CUR_N);

    code("RAM code 768", block, SIZE, 768);
    code("CURSOR code 768", CURSOR, CUR_N, 768);
    code("FLASH code 256", flash, SIZE, 256);  // a crash here: flash cannot run code
    code("FLASH code 768", flash, SIZE, 768);
    code("FLASH code 4096", flash, SIZE, 4096);
    code("FLASH code 16384", flash, SIZE, SIZE);
    copy("RAM copy", block, sizeof dst);
    copy("FLASH copy hit", flash, sizeof dst);
    copy("FLASH copy miss", flash, SIZE);
    while (!os_GetCSC());
    spans(spanflash);
    timer_Disable(2);

done:
    if (h) ti_Close(h);
    ti_Delete("FTESTBLK");
    if (h2) ti_Close(h2);
    ti_Delete("FTESTSPN");
    while (!os_GetCSC());
    return 0;
}
