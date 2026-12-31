# Bundled libretro cores

First-party runtime cores are vendored here as **independent compilation
units** and are also shipped with Fonetro. They are still plain libretro v1
plugins: the host only discovers `*_libretro.dll/.so` files at runtime and
never links against core code. Third-party cores can still be dropped into
`cores/` (desktop) or `build/cores/`.

| Directory | Project | Core id | Library | License |
|---|---|---|---|---|
| `mrp/` | Fonetro.MRP | `mrp` | `mrp_libretro.dll` / `libmrp_libretro.so` | GPL-3.0 |
| `j2me/` | Fonetro.J2ME | `j2me` | `j2me_libretro.dll` / `libj2me_libretro.so` | MIT |

Both are built when `FONETRO_BUILD_BUNDLED_CORES=ON` (default): on desktop
they are written to `build/cores/`, on Android they are packaged into the APK
`jniLibs/` by Gradle. Their `.info` files are installed next to the libraries
for desktop packaging; on Android the `.info` files live in APK assets and are
copied to `files/core-info/`.

Runtime assets for the MRP core (`cfunction.ext`, `gb16.uc2`) live in
`assets/mrp/` and are seeded to `<data>/system/mrp/` on startup.
