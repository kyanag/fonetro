# engine/ — portable MRP engine core

No SDL / Win32 / ESP-IDF dependencies. Everything OS-specific goes through
`include/pal.h`; everything CPU-specific goes through `include/cpu.h`.

## Files

```
include/mrp_engine.h   public API: init / key(T9) / tick / shutdown
include/pal.h          platform: time, sleep, mem, cwd, present, log
include/cpu.h          CPU backend selection
src/engine.c           engine loop, input queue, timer, host callbacks
src/net_stub.c         network disabled (offline baseline)
src/vm/                vmrp host layer (GPL-3.0), adapted
```

## Host layer changes vs. upstream vmrp

`src/vm/` is a maintained copy of vmrp's host layer, not a generated tree.
Changes made for cross-platform / 64-bit hosts and for the engine:

1. **Guest-shared structs use 32-bit pointers**
   - `mr_c_function_P_t` (`bridge.c`)
   - `start_t` (`mythroad/include/dsm.h`)
   - `DSM_REQUIRE_FUNCS.flags` is written at the guest offset
     `4 * countof(dsm_require_funcs_funcMap)`, not via the host struct layout.
2. **Host pointer handling**
   - `memory.c`: `uintptr_t` instead of `uint32`.
   - `rbtree.h`: `uintptr_t` instead of `unsigned long` (Windows LLP64 has
     32-bit `long`, which truncated 64-bit heap pointers).
   - `vmrp.c`: guest RAM comes from `pal_alloc(size, 4096)`; `initVmrp` uses
     the file-scope `uc` (the original local variable shadowed it).
3. **Single-threaded**
   - `bridge.c` no longer includes `pthread.h`; the mutex calls are no-ops.
     All host callbacks run on the engine thread.
4. **PAL**
   - `utils.c`: `get_uptime_ms` / `get_time_ms` → `pal_now_ms()`.
   - `bridge.c`: `sleep` → `pal_sleep_ms()`; `exit` → `mrp_engine_request_exit()`
     + `uc_emu_stop()`; `runCode` no longer calls `exit(1)` on emulation errors.
   - `vmrp.c`: `loadCode` rejects a bad length; frees the file buffer.
5. **Filesystem**
   - `fileLib.c`: drop the unused `zlib.h`; define `O_RAW` to 0 when absent.
     The code stays POSIX (`open/read/lseek/stat/opendir/...`), which minGW,
     ESP-IDF VFS and Linux/Android all provide.
6. **Network**
   - `net_stub.c` returns `MR_FAILED` for all `my_*` socket functions.
     Replace it with a platform implementation later; `bridge.c` does not change.

## Adding a CPU backend

Implement the small Unicorn API surface used by `src/vm/`:

```
uc_open / uc_close
uc_mem_map_ptr
uc_mem_read / uc_mem_write
uc_reg_read / uc_reg_write
uc_hook_add(UC_HOOK_CODE)
uc_emu_start
UC_ARM_REG_* / uc_err / uc_strerror
```

The Windows shell uses `MRP_CPU_UNICORN` by default. `MRP_CPU_ARMCORE`
(`src/cpu/arm_core/`) is the portable ARMv5TE + Thumb interpreter for the
ESP32-S3. Build it with:

```
.\build_windows.ps1 -Cpu armcore
```

Status: the armcore backend now gets through `cfunction.ext` init, `DSM_INIT`,
font loading, path conversion, the MRP loader and the Lua startup. The seven
runtime test games (`tetris`, `box`, `dsm_gm`, `gxrxd`, `lines`, `QQDSM2007`,
`shot`) produce exactly the same screen hashes as Unicorn. `atxllq`, `mpc`
and most of the 17 newer MRPs still need Thumb-2/interworking or the extended
DSM table. See `docs/arm-core.md` for details and the next debugging steps.

## Memory sizing (ESP32-S3)

Override the defaults from `src/vm/header/vmrp.h` at build time:

```
-DCODE_SIZE=524288 -DSTACK_SIZE=262144 -DMEMORY_MANAGER_SIZE=5242880
```

=> emulated space = 5.75 MB. The 4 MB `mr_mem_get` pool handed to the ext is
carved from the 5 MB manager, as on the original platform.

A separate **64 KB zero page** is mapped at `0..0xFFFF` because some MRPs probe
low addresses (observed with 地下城勇士; without it Unicorn raises
`UC_ERR_READ_UNMAPPED` during startup). The arm_core backend should treat these
addresses as read-as-zero / write-discard instead of allocating a page.
