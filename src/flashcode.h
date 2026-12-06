// The hottest routines (projectRecords, fillBoxes, sortRecords) run from flash (flashcode.c):
// flashCodeInit once, before the world is opened (creating or archiving a variable can move RAM
// variables and the archive), and fillInit (fill.h) after it. If it does not work the
// bodies run from RAM: the same code, slower
#ifndef FLASHCODE_H
#define FLASHCODE_H

#include <stdint.h>

// flashCodeInit's result: why the code is not in flash, or FAST_OK
#define FAST_OK         0
#define FAST_NO_CACHE   1   // this hardware revision has no flash cache: flash code would be slow
#define FAST_NO_ROOM    2   // no archive room without a garbage collection
#define FAST_FAILED     3   // the variable could not be made, or did not land where it was written for

uint8_t flashCodeInit(void);
unsigned flashLines(void);          // bench: lines of the modules in flash that are not in the cache
extern uint8_t flash_code;          // 1: the routines run from flash

#endif
