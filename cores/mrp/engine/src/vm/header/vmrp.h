#ifndef __VMRP__H__
#define __VMRP__H__

#include <ctype.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "utils.h"

#ifndef SCREEN_WIDTH
#define SCREEN_WIDTH 240
#endif
#ifndef SCREEN_HEIGHT
#define SCREEN_HEIGHT 320
#endif

#ifndef CODE_ADDRESS
#define CODE_ADDRESS 0x80000
#endif

#ifdef MRP_TARGET_ESP32S3
/* S3 profile: 512K low page + 512K code + 256K stack + 5M heap = 6.25M. */
#ifndef CODE_SIZE
#define CODE_SIZE (512 * 1024)
#endif
#ifndef STACK_SIZE
#define STACK_SIZE (256 * 1024)
#endif
#ifndef MEMORY_MANAGER_SIZE
#define MEMORY_MANAGER_SIZE (5 * 1024 * 1024)
#endif
#endif

#ifndef CODE_SIZE
#define CODE_SIZE (1024 * 1024 * 1)
#endif

#ifndef STACK_ADDRESS
#define STACK_ADDRESS (CODE_ADDRESS + CODE_SIZE)
#endif
#ifndef STACK_SIZE
#define STACK_SIZE (1024 * 1024 * 1)
#endif

#ifndef MEMORY_MANAGER_ADDRESS
#define MEMORY_MANAGER_ADDRESS (STACK_ADDRESS + STACK_SIZE)
#endif
#ifndef MEMORY_MANAGER_SIZE
#define MEMORY_MANAGER_SIZE (1024 * 1024 * 6)
#endif

#define START_ADDRESS CODE_ADDRESS
#define END_ADDRESS (MEMORY_MANAGER_ADDRESS + MEMORY_MANAGER_SIZE)
#define TOTAL_MEMORY (END_ADDRESS - START_ADDRESS)

void *getMrpMemPtr(uint32_t addr);
uint32_t toMrpMemAddr(void *ptr);

int32_t event(int32_t code, int32_t p1, int32_t p2);
int32_t timer();
int startVmrp();

#endif
