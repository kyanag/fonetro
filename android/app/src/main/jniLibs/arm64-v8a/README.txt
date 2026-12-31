Extra libretro v1 cores can be placed here as lib<id>_libretro.so (with optional
lib<id>_libretro.info in assets/cores/), for example a third-party core.

The bundled mrp_libretro and j2me_libretro cores are NOT stored here: they are
built from source by the root CMakeLists.txt (targets mrp_libretro and
j2me_libretro) and AGP packages the CMake output into APK lib/arm64-v8a/
alongside libfonetro.so.

AGP packages this directory into APK lib/arm64-v8a/; SDL3 loads the cores from
applicationInfo.nativeLibraryDir (read-only, satisfying Android 10+/11 W^X).
Do NOT place libfonetro.so or libSDL3.so here: libfonetro.so is built from the
root CMakeLists.txt and libSDL3.so comes from the SDL3 AAR.
