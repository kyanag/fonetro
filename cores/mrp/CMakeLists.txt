# MRP libretro core: independent compilation unit, no dependency on the host.
# Builds <mrp_libretro.dll/.so> into the shared cores output directory.
add_library(mrp_libretro MODULE
   engine/src/engine.c
   engine/src/network.c
   engine/src/pal_net_stub.c
   engine/src/vm/alloc_trace.c
   engine/src/vm/bridge.c
   engine/src/vm/fileLib.c
   engine/src/vm/memory.c
   engine/src/vm/rbtree.c
   engine/src/vm/utils.c
   engine/src/vm/vmrp.c
   engine/src/cpu/arm_core/arm_core.c
   libretro/pal_libretro.c
   libretro/libretro.c
)

target_compile_definitions(mrp_libretro PRIVATE
   VMRP
   MRP_ENGINE
   MRP_CPU_ARMCORE
   VMRP_CORE_LIBRETRO
)

target_include_directories(mrp_libretro PRIVATE
   "${CMAKE_CURRENT_SOURCE_DIR}/engine/include"
   "${CMAKE_CURRENT_SOURCE_DIR}/engine/src/vm"
   "${CMAKE_CURRENT_SOURCE_DIR}/engine/src/vm/header"
   "${CMAKE_CURRENT_SOURCE_DIR}/engine/src/cpu/arm_core"
   "${CMAKE_CURRENT_SOURCE_DIR}/libretro"
   "${CMAKE_SOURCE_DIR}/include"
)

set_target_properties(mrp_libretro PROPERTIES
   PREFIX ""
   OUTPUT_NAME "mrp_libretro"
)
if(ANDROID)
   # Android/JNI convention and core-info naming use lib<id>_libretro.so.
   set_target_properties(mrp_libretro PROPERTIES PREFIX "lib")
endif()

if(NOT MSVC)
   target_link_libraries(mrp_libretro PRIVATE m)
   target_compile_options(mrp_libretro PRIVATE
      -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare)
endif()

if(NOT ANDROID)
   # Keep the RetroArch-style .info next to the built core for discovery.
   add_custom_command(TARGET mrp_libretro POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
         "${CMAKE_CURRENT_SOURCE_DIR}/mrp_libretro.info"
         "$<TARGET_FILE_DIR:mrp_libretro>/mrp_libretro.info")
endif()
