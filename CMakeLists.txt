cmake_minimum_required(VERSION 3.20)
project(Fonetro VERSION 0.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/cores")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
if(ANDROID)
   # AGP packages CMake-built shared libraries into APK lib/<ABI>/ from here.
   set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/jniLibs/${ANDROID_ABI}")
endif()

if(NOT ANDROID)
   enable_testing()
endif()

add_library(fonetro_host_core STATIC
   src/core/CoreLoader.cpp
   src/core/CoreInfo.cpp
   src/host/Environment.cpp
   src/host/Callbacks.cpp
   src/host/CoreSession.cpp
   src/host/CoreThread.cpp
   src/host/StorageSync.cpp
   src/input/VirtualKeypad.cpp
   src/storage/GameLibrary.cpp
   src/ui/GameLayout.cpp
)
target_include_directories(fonetro_host_core PUBLIC
   "${CMAKE_CURRENT_SOURCE_DIR}/include"
   "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
if(NOT WIN32)
   target_link_libraries(fonetro_host_core PUBLIC ${CMAKE_DL_LIBS})
endif()

# First-party runtime cores are vendored as independent compilation units
# (separate libretro plugins). They are built for desktop and Android alike;
# the host never links against them and only discovers *_libretro libraries.
option(FONETRO_BUILD_BUNDLED_CORES "Build bundled MRP/J2ME libretro cores from source" ON)
if(FONETRO_BUILD_BUNDLED_CORES)
   add_subdirectory(cores/mrp)
   add_subdirectory(cores/j2me)
endif()

# Host-side test cores and CTest executables are not part of the Android APK.
if(NOT ANDROID)

add_library(dummy_libretro MODULE test/dummy_core/dummy_core.c)
target_include_directories(dummy_libretro PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
set_target_properties(dummy_libretro PROPERTIES
   PREFIX ""
   OUTPUT_NAME "dummy_libretro"
)

add_library(input_probe_libretro MODULE test/input_probe_core/input_probe_core.c)
target_include_directories(input_probe_libretro PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
set_target_properties(input_probe_libretro PROPERTIES
   PREFIX ""
   OUTPUT_NAME "input_probe_libretro"
)

add_library(spec_libretro MODULE test/spec_core/spec_core.c)
target_include_directories(spec_libretro PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
set_target_properties(spec_libretro PROPERTIES
   PREFIX ""
   OUTPUT_NAME "spec_libretro"
)

add_library(stream_libretro MODULE test/stream_core/stream_core.c)
target_include_directories(stream_libretro PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
set_target_properties(stream_libretro PROPERTIES
   PREFIX ""
   OUTPUT_NAME "stream_libretro"
)

add_library(lifecycle_libretro MODULE test/lifecycle_core/lifecycle_core.c)
target_include_directories(lifecycle_libretro PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
set_target_properties(lifecycle_libretro PROPERTIES
   PREFIX ""
   OUTPUT_NAME "lifecycle_libretro"
)

add_executable(fonetro_headless_test test/headless_host.cpp)
target_link_libraries(fonetro_headless_test PRIVATE fonetro_host_core)

add_test(NAME headless_libretro_v1_protocol
   COMMAND fonetro_headless_test "$<TARGET_FILE:dummy_libretro>"
   WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
)

add_executable(fonetro_game_layout_test test/game_layout_test.cpp)
target_link_libraries(fonetro_game_layout_test PRIVATE fonetro_host_core)

add_test(NAME game_layout
   COMMAND fonetro_game_layout_test
   WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
)

add_executable(fonetro_game_library_test test/game_library_test.cpp)
target_link_libraries(fonetro_game_library_test PRIVATE fonetro_host_core)

add_test(NAME game_library
   COMMAND fonetro_game_library_test
   WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
)

add_executable(fonetro_virtual_keypad_test test/virtual_keypad_test.cpp)
target_link_libraries(fonetro_virtual_keypad_test PRIVATE fonetro_host_core)

add_test(NAME virtual_keypad
   COMMAND fonetro_virtual_keypad_test
   WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
)

add_executable(fonetro_core_info_test test/core_info_test.cpp)
target_link_libraries(fonetro_core_info_test PRIVATE fonetro_host_core)

if(TARGET mrp_libretro)
   add_test(NAME core_info_and_discovery
      COMMAND fonetro_core_info_test "$<TARGET_FILE:mrp_libretro>"
      WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
   )
else()
   add_test(NAME core_info_and_discovery
      COMMAND fonetro_core_info_test
      WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
   )
endif()

add_executable(fonetro_headless_run test/headless_run.cpp)
target_link_libraries(fonetro_headless_run PRIVATE fonetro_host_core)

add_executable(fonetro_spec_core_test test/spec_core_test.cpp)
target_link_libraries(fonetro_spec_core_test PRIVATE fonetro_host_core)

add_test(NAME third_core_zero_host_change
   COMMAND fonetro_spec_core_test "$<TARGET_FILE:spec_libretro>"
   WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
)

add_executable(fonetro_zero_alloc_test test/zero_alloc_core_thread_test.cpp)
target_link_libraries(fonetro_zero_alloc_test PRIVATE fonetro_host_core)

add_test(NAME core_thread_zero_per_frame_alloc
   COMMAND fonetro_zero_alloc_test "$<TARGET_FILE:stream_libretro>"
   WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
)

add_executable(fonetro_core_thread_test test/core_thread_test.cpp)
target_link_libraries(fonetro_core_thread_test PRIVATE fonetro_host_core)

add_test(NAME core_thread_and_queues
   COMMAND fonetro_core_thread_test "$<TARGET_FILE:dummy_libretro>"
   WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
)

add_executable(fonetro_input_latency_test test/input_latency_test.cpp)
target_link_libraries(fonetro_input_latency_test PRIVATE fonetro_host_core)

add_test(NAME inter_frame_input_latency
   COMMAND fonetro_input_latency_test "$<TARGET_FILE:dummy_libretro>"
   WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
)

add_executable(fonetro_input_probe_test test/input_probe_test.cpp)
target_link_libraries(fonetro_input_probe_test PRIVATE fonetro_host_core)

add_test(NAME generic_input_probe
   COMMAND fonetro_input_probe_test "$<TARGET_FILE:input_probe_libretro>"
   WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
)

add_executable(fonetro_pause_input_test test/pause_input_test.cpp)
target_link_libraries(fonetro_pause_input_test PRIVATE fonetro_host_core)

add_test(NAME paused_input_dropped
   COMMAND fonetro_pause_input_test "$<TARGET_FILE:input_probe_libretro>"
   WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
)

add_executable(fonetro_background_lifecycle_test test/background_lifecycle_test.cpp)
target_link_libraries(fonetro_background_lifecycle_test PRIVATE fonetro_host_core)

add_test(NAME background_lifecycle
   COMMAND fonetro_background_lifecycle_test "$<TARGET_FILE:lifecycle_libretro>"
   WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
)

# MRP baseline regression. Uses the bundled mrp_libretro core and in-repo
# runtime assets; only the test content (.mrp) is supplied externally because
# it is third-party game data and not redistributed in this repository.
set(FONETRO_MRP_TEST_CONTENT "" CACHE FILEPATH
   "Path to a .mrp file for the MRP core baseline tests (e.g. tetris.mrp)")
if(TARGET mrp_libretro AND FONETRO_MRP_TEST_CONTENT AND
   EXISTS "${FONETRO_MRP_TEST_CONTENT}")
   set(MRP_SYSTEM_DIR "${CMAKE_BINARY_DIR}/mrp_system")
   file(MAKE_DIRECTORY "${MRP_SYSTEM_DIR}/mrp/mythroad/system")
   file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/assets/mrp/cfunction.ext"
        DESTINATION "${MRP_SYSTEM_DIR}/mrp")
   file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/assets/mrp/mythroad/system/gb16.uc2"
        DESTINATION "${MRP_SYSTEM_DIR}/mrp/mythroad/system")
   add_test(NAME mrp_tetris_baseline
      COMMAND fonetro_headless_run
         --core "$<TARGET_FILE:mrp_libretro>"
         --content "${FONETRO_MRP_TEST_CONTENT}"
         --system "${MRP_SYSTEM_DIR}"
         --save "${CMAKE_BINARY_DIR}/mrp_save_baseline"
         --frames 100 --expect-hash 72658317
      WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
   )
   add_test(NAME mrp_keyboard_baseline
      COMMAND fonetro_headless_run
         --core "$<TARGET_FILE:mrp_libretro>"
         --content "${FONETRO_MRP_TEST_CONTENT}"
         --system "${MRP_SYSTEM_DIR}"
         --save "${CMAKE_BINARY_DIR}/mrp_save_keyboard"
         --frames 100 --keys "15:1:13,17:0:13,30:1:13,32:0:13"
         --expect-hash EAF1CFE8
      WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
   )
endif()

# J2ME core integration regression. Uses the bundled j2me_libretro core; the
# test .jar is supplied externally (third-party game data).
set(FONETRO_J2ME_TEST_JAR "" CACHE FILEPATH
   "Path to a .jar file for the J2ME core integration test")
if(TARGET j2me_libretro AND FONETRO_J2ME_TEST_JAR AND
   EXISTS "${FONETRO_J2ME_TEST_JAR}")
   add_executable(fonetro_j2me_test test/j2me_test.cpp)
   target_link_libraries(fonetro_j2me_test PRIVATE fonetro_host_core)
   add_test(NAME j2me_core_integration
      COMMAND fonetro_j2me_test "$<TARGET_FILE:j2me_libretro>" "${FONETRO_J2ME_TEST_JAR}"
      WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
   )
endif()

endif() # NOT ANDROID (host test targets)

option(FONETRO_ENABLE_SDL3 "Build the SDL3 frontend" ON)
if(FONETRO_ENABLE_SDL3)
   if(ANDROID)
      # SDL3 comes from the official SDL3 AAR (prefab package) added by Gradle.
      find_package(SDL3 CONFIG REQUIRED)
   else()
      find_package(SDL3 CONFIG QUIET)
   endif()
   if(SDL3_FOUND)
      # T5.4: all UI is rendered by Dear ImGui (vendored 1.92.8 source, MIT, in
      # third_party/imgui) with the SDL3 + SDLRenderer3 backends. Building the
      # sources with the project compiler keeps Android/Linux/Windows identical.
      add_library(fonetro_imgui STATIC
         third_party/imgui/imgui.cpp
         third_party/imgui/imgui_draw.cpp
         third_party/imgui/imgui_tables.cpp
         third_party/imgui/imgui_widgets.cpp
         third_party/imgui/backends/imgui_impl_sdl3.cpp
         third_party/imgui/backends/imgui_impl_sdlrenderer3.cpp
      )
      target_include_directories(fonetro_imgui PUBLIC
         "${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui"
         "${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui/backends"
      )
      target_link_libraries(fonetro_imgui PUBLIC SDL3::SDL3)

      set(FONETRO_UI_SOURCES
         src/ui/Utf8.cpp
         src/ui/UiLayer.cpp
         src/ui/CoverAssets.cpp
         src/ui/KeypadUi.cpp
      )
      set(FONETRO_UI_LIBS SDL3::SDL3 fonetro_imgui)
      if(ANDROID)
         set(FONETRO_UI_DEFS "")
      else()
         set(FONETRO_UI_DEFS FONETRO_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
      endif()
      find_package(SDL3_image CONFIG QUIET)
      if(SDL3_image_FOUND AND TARGET SDL3_image::SDL3_image)
         list(APPEND FONETRO_UI_LIBS SDL3_image::SDL3_image)
         list(APPEND FONETRO_UI_DEFS FONETRO_HAVE_SDL3_IMAGE=1)
      elseif(SDL3_image_FOUND AND TARGET SDL3_image::SDL3_image-shared)
         list(APPEND FONETRO_UI_LIBS SDL3_image::SDL3_image-shared)
         list(APPEND FONETRO_UI_DEFS FONETRO_HAVE_SDL3_IMAGE=1)
      else()
         message(STATUS "SDL3_image not found: covers limited to BMP via SDL")
      endif()

      set(FONETRO_FRONTEND_SOURCES
         src/main.cpp src/ui/OverlayMenu.cpp src/ui/LibraryUi.cpp
         src/input/KeyboardMap.cpp ${FONETRO_UI_SOURCES})
      if(ANDROID)
         list(APPEND FONETRO_FRONTEND_SOURCES src/main_android.cpp)
      endif()
      if(ANDROID)
         # SDL3's Java SDLActivity loads libfonetro.so and calls exported SDL_main().
         add_library(fonetro SHARED ${FONETRO_FRONTEND_SOURCES})
         set_target_properties(fonetro PROPERTIES PREFIX "lib" OUTPUT_NAME "fonetro")
         target_link_libraries(fonetro PRIVATE android log)
      else()
         add_executable(fonetro ${FONETRO_FRONTEND_SOURCES})
      endif()
      target_link_libraries(fonetro PRIVATE fonetro_host_core ${FONETRO_UI_LIBS})
      target_compile_definitions(fonetro PRIVATE ${FONETRO_UI_DEFS})

      if(NOT ANDROID)
      add_executable(fonetro_library_ui_test test/library_ui_test.cpp src/ui/LibraryUi.cpp
         src/ui/OverlayMenu.cpp ${FONETRO_UI_SOURCES})
      target_link_libraries(fonetro_library_ui_test PRIVATE fonetro_host_core ${FONETRO_UI_LIBS})
      target_compile_definitions(fonetro_library_ui_test PRIVATE ${FONETRO_UI_DEFS})
      add_test(NAME library_ui_shell COMMAND fonetro_library_ui_test
         WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
      )

      add_executable(fonetro_font_asset_test test/font_asset_test.cpp src/ui/LibraryUi.cpp
         ${FONETRO_UI_SOURCES})
      target_link_libraries(fonetro_font_asset_test PRIVATE fonetro_host_core ${FONETRO_UI_LIBS})
      target_compile_definitions(fonetro_font_asset_test PRIVATE ${FONETRO_UI_DEFS})
      add_test(NAME font_and_cover_assets COMMAND fonetro_font_asset_test
         WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
      )

      if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.22)
         set_tests_properties(library_ui_shell font_and_cover_assets PROPERTIES
            ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:SDL3::SDL3>;LD_LIBRARY_PATH=path_list_prepend:$<TARGET_FILE_DIR:SDL3::SDL3>"
         )
      endif()

      add_executable(fonetro_keyboard_map_test
         test/keyboard_map_test.cpp
         src/input/KeyboardMap.cpp
      )
      target_link_libraries(fonetro_keyboard_map_test PRIVATE fonetro_host_core SDL3::SDL3)
      add_test(NAME keyboard_map COMMAND fonetro_keyboard_map_test
         WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
      )

      add_executable(fonetro_physical_input_test
         test/physical_input_test.cpp
         src/input/KeyboardMap.cpp
      )
      target_link_libraries(fonetro_physical_input_test PRIVATE fonetro_host_core SDL3::SDL3)
      add_test(NAME physical_key_single_path
         COMMAND fonetro_physical_input_test "$<TARGET_FILE:input_probe_libretro>"
         WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
      )
      endif() # NOT ANDROID (desktop UI tests)
   else()
      message(WARNING "SDL3 not found; skipping SDL3 frontend (use -DCMAKE_PREFIX_PATH=...)")
   endif()
endif()

# --- Release staging (T4.2, desktop only) -----------------------------------
# `cmake --install <build> --prefix <stage>` produces the portable layout:
#   fonetro[.exe], assets/, docs/ (runtime DLLs are added by scripts/package.*)
# No build-time timestamp, absolute path or git state is embedded in the tree,
# so identical toolchain + inputs yield identical artifacts (reproducible build).
if(NOT ANDROID)
   include(GNUInstallDirs)
   if(TARGET fonetro)
      install(TARGETS fonetro RUNTIME DESTINATION .)
   endif()
   if(FONETRO_BUILD_BUNDLED_CORES)
      install(TARGETS mrp_libretro j2me_libretro
              RUNTIME DESTINATION cores
              LIBRARY DESTINATION cores)
      install(FILES
          "${CMAKE_CURRENT_SOURCE_DIR}/cores/mrp/mrp_libretro.info"
          "${CMAKE_CURRENT_SOURCE_DIR}/cores/j2me/src/shell/libretro/j2me_libretro.info"
          DESTINATION cores)
      install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/cores/mrp/LICENSE"
              DESTINATION cores RENAME LICENSE.mrp.txt)
      install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/cores/j2me/LICENSE"
              DESTINATION cores RENAME LICENSE.j2me.txt)
   endif()
   install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/assets/"
           DESTINATION assets)
   install(FILES
       "${CMAKE_CURRENT_SOURCE_DIR}/README.md"
       "${CMAKE_CURRENT_SOURCE_DIR}/docs/architecture.md"
       "${CMAKE_CURRENT_SOURCE_DIR}/docs/tasks.md"
       "${CMAKE_CURRENT_SOURCE_DIR}/docs/release.md"
       DESTINATION docs)
endif()

