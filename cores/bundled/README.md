# Bundled libretro cores

Testing-stage releases must ship at least one working core. Final releases are
expected to bundle both MRP and J2ME (SharpME).

| Platform | Directory | Core | Provenance |
|---|---|---|---|
| Windows x64 | `win64/` | `embed_mrp_libretro.dll` | Built from `F:\projects\embed_mrp` (`build_libretro.ps1`), GPL-3.0 |
| Android arm64-v8a | `android/app/src/main/jniLibs/arm64-v8a/` | `libembed_mrp_libretro.so` | Built from `F:\projects\embed_mrp` (`build_libretro_android.ps1`), GPL-3.0 |

Each core is paired with an `*.info` file (display name, `supported_extensions = "mrp"`).
On Android the `.info` lives in `android/app/src/main/assets/cores/` and is copied
to `<data>/core-info/` at startup because `nativeLibraryDir` is read-only.

`embed_mrp` also needs runtime files (`cfunction.ext`,
`mythroad/system/gb16.uc2`). They are stored under `assets/embed_mrp/` (and
mirrored in `android/app/src/main/assets/embed_mrp/`) and seeded automatically
to `<data>/system/embed_mrp/` on first launch.

Linux packages pick up `cores/bundled/linux-<arch>/` when populated; no MRP
Linux binary is checked in yet.
