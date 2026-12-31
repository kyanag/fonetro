# MRP libretro core

MRP (Mythroad / 冒泡) runtime packaged as an independent libretro v1 core.
It is a separate compilation unit from the Fonetro host: the host only loads
`mrp_libretro.dll` / `.so` through the standard libretro ABI.

## Build

Built from the top-level CMake project (`FONETRO_BUILD_BUNDLED_CORES=ON`) as
the `mrp_libretro` target; the library is written to `build/cores/` on desktop
and packaged into the APK `jniLibs/` on Android.

Sources: `engine/` (CPU/runtime) and `libretro/` (libretro core shim, using the
shared `include/libretro.h` API header). The `libretro.h` copy that came with
the upstream core is intentionally not duplicated here.

## Runtime layout

- System assets: `<system_dir>/mrp/cfunction.ext` and
  `<system_dir>/mrp/mythroad/system/gb16.uc2` (optional `gb12.uc2`,
  `gb12_uc2.adl`). Fonetro seeds them from `assets/mrp/` on startup.
- Per-content writable runtime: `<save_dir>/mrp/<safe-content-stem>/`.

## License

Fonetro.MRP is licensed under GPL-3.0, see `LICENSE`. The core is distributed
as a separate plugin and does not link against the Fonetro host.
