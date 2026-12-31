#ifndef MRP_CPU_H
#define MRP_CPU_H

/*
 * CPU backend selection.
 *
 * The engine only needs the small Unicorn API surface used by vmrp's bridge:
 *   uc_open / uc_close, uc_mem_map_ptr, uc_mem_read/write,
 *   uc_reg_read/write, uc_hook_add, uc_emu_start.
 *
 * - MRP_CPU_UNICORN: development/debug backend (Windows/Linux/macOS/Android).
 * - MRP_CPU_ARMCORE: portable ARMv5TE interpreter (ESP32-S3, embedded Linux).
 */
#if defined(MRP_CPU_UNICORN)
#include <unicorn/unicorn.h>
#elif defined(MRP_CPU_ARMCORE)
#include "arm_core.h"
#else
#error "define MRP_CPU_UNICORN or MRP_CPU_ARMCORE"
#endif

#endif /* MRP_CPU_H */
