# J2ME (MIDP/CLDC) libretro core: independent compilation unit, no dependency
# on the host. Builds <j2me_libretro.dll/.so> into the shared cores directory.
add_library(j2me_core STATIC
   src/common/arena.c
   src/common/audio.c
   src/common/bytes.c
   src/common/font5x9.c
   src/common/gif.c
   src/common/hash.c
   src/common/inflate.c
   src/common/input_hub.c
   src/common/jpeg.c
   src/common/keymap.c
   src/common/manifest.c
   src/common/png.c
   src/common/png_write.c
   src/common/zip.c
   src/classfile/classfile.c
   src/engine/engine.c
   src/hal/shared/rms_name.c
   src/vm/builtins.c
   src/vm/clock.c
   src/vm/class_loader.c
   src/vm/class_registry.c
   src/vm/descriptor.c
   src/vm/frame.c
   src/vm/heap.c
   src/vm/interpreter.c
   src/vm/lcdui.c
   src/vm/native.c
   src/vm/thread.c
   src/vm/vm.c
)

if(WIN32)
   target_sources(j2me_core PRIVATE src/hal/platform/win32/thread.c)
elseif(UNIX)
   target_sources(j2me_core PRIVATE src/hal/platform/posix/thread.c)
   find_package(Threads REQUIRED)
   target_link_libraries(j2me_core PUBLIC Threads::Threads)
else()
   target_sources(j2me_core PRIVATE src/hal/platform/stub/thread.c)
endif()

set_target_properties(j2me_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(j2me_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")

if(NOT MSVC)
   target_link_libraries(j2me_core PUBLIC m)
   target_compile_options(j2me_core PRIVATE -Wall -Wextra -Wpedantic)
else()
   target_compile_options(j2me_core PRIVATE /W4)
endif()

add_library(j2me_libretro MODULE
   src/shell/libretro/libretro.c
   src/shell/libretro/session.c
   src/shell/libretro/input_map.c
   src/shell/libretro/audio_out.c
   src/host/file.c
   src/host/jar.c
   src/hal/shared/fs_stdio.c
   src/hal/shared/rms_stdio.c
   src/hal/shared/charset_gbk.c
   src/hal/shared/font_cjk.c
)

target_include_directories(j2me_libretro PRIVATE
   "${CMAKE_CURRENT_SOURCE_DIR}/src"
   "${CMAKE_SOURCE_DIR}/include"
)

target_link_libraries(j2me_libretro PRIVATE j2me_core)

set_target_properties(j2me_libretro PROPERTIES
   PREFIX ""
   OUTPUT_NAME "j2me_libretro"
)
if(ANDROID)
   # Android/JNI convention and core-info naming use lib<id>_libretro.so.
   set_target_properties(j2me_libretro PROPERTIES PREFIX "lib")
endif()

if(WIN32)
   # Optional network backends behind the j2me_http core option.
   target_sources(j2me_libretro PRIVATE
      src/hal/platform/win32/font.c
      src/hal/platform/win32/http.c
      src/hal/platform/win32/net.c)
   # timeBeginPeriod/timeEndPeriod for guest sleep and condvar granularity.
   target_link_libraries(j2me_libretro PRIVATE winmm winhttp ws2_32 gdi32)
endif()

if(MSVC)
   target_compile_options(j2me_libretro PRIVATE /W4 /utf-8)
else()
   target_compile_options(j2me_libretro PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(NOT ANDROID)
   # Keep the RetroArch-style .info next to the built core for discovery.
   add_custom_command(TARGET j2me_libretro POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
         "${CMAKE_CURRENT_SOURCE_DIR}/src/shell/libretro/j2me_libretro.info"
         "$<TARGET_FILE_DIR:j2me_libretro>/j2me_libretro.info")
endif()
