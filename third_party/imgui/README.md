# Dear ImGui (vendored)

- Upstream: https://github.com/ocornut/imgui
- Version: v1.92.8 (tarball `ocornut-imgui-v1.92.8`)
- License: MIT (see `LICENSE.txt`)

Only the files needed by Fonetro are copied here:

- Core: `imgui.cpp`, `imgui_draw.cpp`, `imgui_tables.cpp`, `imgui_widgets.cpp`
  and their headers (`imgui.h`, `imgui_internal.h`, `imconfig.h`, `imstb_*.h`)
- Backends: `backends/imgui_impl_sdl3.*`, `backends/imgui_impl_sdlrenderer3.*`

Vendoring keeps Windows (MinGW/GCC), Linux and Android on the same compiler
ABI (vcpkg's imgui is an MSVC static library and cannot be linked by MinGW).
The sources are compiled into the `fonetro_imgui` CMake target; see the root
`CMakeLists.txt`. Font rasterization uses ImGui's built-in stb_truetype path
(no FreeType dependency).
