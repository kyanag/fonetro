# J2ME libretro core

J2ME (CLDC/MIDP) runtime packaged as an independent libretro v1 core. It is a
separate compilation unit from the Fonetro host: the host only loads
`j2me_libretro.dll` / `.so` through the standard libretro ABI.

## Build

Built from the top-level CMake project (`FONETRO_BUILD_BUNDLED_CORES=ON`) as
the `j2me_core` + `j2me_libretro` targets; the library is written to
`build/cores/` on desktop and packaged into the APK `jniLibs/` on Android.

Sources live under `src/` (`common`, `classfile`, `engine`, `hal`, `host`,
`vm`, `shell/libretro`). Device/desktop shells that are not part of the
libretro core are not vendored here. The shared API header is the top-level
`include/libretro.h`.

## Core options

`j2me_midlet`, `j2me_fps`, `j2me_clock`, `j2me_dpad`, `j2me_softkeys`,
`j2me_keyboard`, `j2me_http`, `j2me_font` (legacy `SET_VARIABLES` v0).

## Runtime layout

- Per-game saves: `<save_dir>/J2ME/<jar-name>_<hash>/` with `rms/` (or the
  core's RecordStore files) and `files/` for the JSR-75 sandbox.

## License and notices

Fonetro.J2ME is licensed under MIT, see `LICENSE`. Third-party components are
listed in `THIRD_PARTY_NOTICES.txt`; the CJK bitmap table notice is in
`src/hal/shared/fonts/`.
