Place libretro v1 cores here as lib<id>_libretro.so (with optional <id>_libretro.info),
for example libsharpme_libretro.so or libembed_mrp_libretro.so.

AGP packages this directory into APK lib/arm64-v8a/; SDL3 loads the cores from
applicationInfo.nativeLibraryDir (read-only, satisfying Android 10+/11 W^X).
Do NOT place libfonetro.so or libSDL3.so here: libfonetro.so is built from the
root CMakeLists.txt and libSDL3.so comes from the SDL3 AAR.
