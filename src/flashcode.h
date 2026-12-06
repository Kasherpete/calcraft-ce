// projectRecords from flash (flashcode.c): projectFlashInit once, before the world is opened
// (creating or archiving a variable can move RAM variables and the archive). If it does not
// work the body of projectRecords runs from RAM, the same code. Returns 1 when it runs from flash
#ifndef FLASHCODE_H
#define FLASHCODE_H

#include <stdint.h>

uint8_t projectFlashInit(void);
extern uint8_t project_flash;       // 1: projectRecords runs from flash

#endif
