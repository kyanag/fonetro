# Fonetro

面向**功能机时代手机游戏**的跨平台 libretro 模拟器前端。

Fonetro 只做宿主（host）：窗口/显示、音频、输入、虚拟功能机键盘、游戏库、存档管理与 core 加载。
各平台引擎以独立 **`*_libretro` 动态库插件**的形式接入，宿主不关心其内部实现。

- **主语言**：C++20（core 侧为 C/C++，不使用 Java/Kotlin 作为主代码库）
- **平台抽象**：SDL3
- **构建**：CMake（Android 侧 Gradle + NDK）
- **目标平台**：**Android 为第一优先**；兼容 Linux（x64 / arm64）、Windows（x64）
- **内置 core**：MRP（`cores/mrp`）与 J2ME（`cores/j2me`）源码内嵌在本仓库，但仍作为彼此独立的 libretro 插件编译单元（`mrp_libretro`、`j2me_libretro`），宿主只通过 libretro 契约加载，不链接其代码；仍可放入任意第三方 `*_libretro` core
- **许可**：Fonetro.MRP 为 GPL-3.0，Fonetro.J2ME 为 MIT，详见各 core 目录下的 `LICENSE` 与 `THIRD_PARTY_NOTICES`

## 目录

```
docs/
  architecture.md     总体架构、core 契约、Android 优先设计、里程碑
  tasks.md            任务拆分与完成状态
  release.md          桌面可复现构建与发布流程（T4.2）
src/                  宿主代码（core/host/input/storage/ui）
cores/                内置 libretro core 源码（mrp/、j2me/，独立编译单元）
scripts/              回归与可复现打包脚本（regression.*、package.*）
assets/               内置中文字体、MRP 运行时资源（mrp/）与封面资源说明
android/              Android Gradle + NDK 工程骨架（最低 Android 11 / API 30）
third_party/imgui/    Dear ImGui 1.92.8 源码（MIT）
test/                 协议回归与测试用 libretro core
```

## 状态

已实现：专用 core 线程 + 有界队列 + SDL3 前端 + 虚拟功能机键盘 + 游戏库（`data/library.json` 索引持久化、扫描/导入同步模型）/per-game 配置/能力驱动存档 UI + `.info`/core 发现 + 无头 libretro v1 协议回归；仓库内自带 `cores/mrp`（Fonetro.MRP，GPL-3.0）与 `cores/j2me`（Fonetro.J2ME，MIT）源码，默认随构建编出 `mrp_libretro.dll/.so` 与 `j2me_libretro.dll/.so` 并打入发布包/APK；已用 `mrp_libretro` 跑通 `tetris.mrp` 并对齐帧 hash `72658317` / `EAF1CFE8`，用 `j2me_libretro` 跑通 `.jar` 并对齐帧 hash `29202CFC`，并用独立第三 core `spec_core` 验证零宿主改动接入；核心线程逐帧热路径已实现零堆分配；游戏库壳层完成（顶部 Tab 按已发现 core 自动生成 + SETTINGS、图标网格、底部搜索栏、点游戏直接玩）；中文字体与图标/封面资源完成（`<data>/covers` 封面解析优先级 `icon` → hash → 名称 → 内容同目录，支持 PNG/JPG/BMP/WebP，无封面时内置像素功能机/卡带图标兜底）；**全部 UI 已迁移到 Dear ImGui 1.92.8**（源码内置 `third_party/imgui`，SDL3 + SDLRenderer3 后端，动态字体渲染中文/搜索/游戏内菜单/虚拟键盘；旧自绘 UI 与 SDL3_ttf 已移除；事件驱动重绘，库界面空闲时不渲染任何帧）；**桌面可复现构建与便携包（T4.2）完成**（Windows ZIP / Linux tar.gz，固定时间戳与排序，校验和一致；Windows 默认 16/16 CTest 全绿，提供外部测试 content 后 19/19 全绿）。Android 工程（T2.1，最低 Android 11 / API 30，SDL3 AAR + prefab + Kotlin 薄壳 + 内置中文字体）已在本机 SDK/NDK 下跑通 `assembleDebug` 并在真机验证启动、中文渲染、测试 core 加载与 AAudio 低延迟；SAF 选择与私有目录导入（T2.2）已通过 JVM 单测 3/3 与真机 SAF 选文件闭环；后台生命周期与性能（T2.4）完成并真机验证：切后台停帧/清音频/标准 SAVE_RAM 与 core 自管存档落盘、回前台不追帧、240×320 整数缩放稳定 60 fps、AAudio low-latency 模式，`--perf-log` 可按秒输出帧率摘要；Android APK 与桌面发布包均自带从源码构建的 Fonetro.MRP（`mrp_libretro`，GPL-3.0）与 Fonetro.J2ME（`j2me_libretro`，MIT）core 及 MRP 运行时资源（Android 端由 NDK 随宿主一起从 `cores/` 编译进 APK）。详见 [docs/architecture.md](docs/architecture.md)、[docs/tasks.md](docs/tasks.md)、[docs/release.md](docs/release.md) 与 [android/README.md](android/README.md)。

## 构建与验证

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

内置 core 默认一起构建（`FONETRO_BUILD_BUNDLED_CORES=ON`，设为 `OFF` 可只编宿主）。MRP/J2ME 基线回归需要外部测试 content（第三方游戏数据不随仓库分发）：

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DFONETRO_MRP_TEST_CONTENT=<path/to/tetris.mrp> \
  -DFONETRO_J2ME_TEST_JAR=<path/to/test.jar>
```

一键回归脚本（T4.1）：

```powershell
.\scripts\regression.ps1            # Windows (add -NoSdl for host-only)
```
```sh
./scripts/regression.sh             # Linux/POSIX (--no-sdl for host-only)
./scripts/regression-android.sh     # Android (requires T2.1/T2.2 SDK/NDK)
```

游戏内控制键：`Esc`/`F6` 呼出或关闭菜单，`F5` 返回游戏库，`F7` 暂停，`F8` 虚拟键盘显隐，`F9` 换预设，`F10` 切换映射，`F11` 全屏，`F12` 快进；`--core-log <debug|info|warn|error|off>` 控制 core 日志级别（默认 `error`）；`--perf-log` 在游戏运行时每秒输出 `[perf] fps=.. frames=.. game=WxH scale=N window=WxH`（Android debug 构建自动开启）。物理键盘按下的数字/方向键/WASD/Enter/Backspace/Tab/Q/E/*/# 会在虚拟键盘对应按键上同步高亮（按住持续显示，短按至少闪烁 140ms）。

通用无头回归（可对齐真实 core 的帧 hash）：

```bash
./build/bin/fonetro_headless_run --core <libretro> --content <file> \
  --system <dir> --save <dir> --frames 100 --expect-hash <HEX>
```

SDL3 前端（需 SDL3 CMake 包，Windows 可用 vcpkg 的 `CMAKE_PREFIX_PATH`）：

```bash
./build/bin/fonetro --core build/cores/dummy_libretro.dll --content <file>
```

Windows vcpkg 依赖：`sdl3 "sdl3-image[png]"`（Dear ImGui 1.92.8 以源码形式内置在 `third_party/imgui`，不依赖 vcpkg imgui；sdl3-image 默认仅内置 BMP，需 `png` 特性才能加载 PNG 封面；缺少 SDL3_image 时宿主仍可构建并回退仅 BMP）。中文界面资源：

- 字体：仓库内置 `assets/fonts/NotoSansSC-VF.ttf`（OFL-1.1），由 ImGui 动态字体图集按需栅格化，也可用 `--font <file>`、`FONETRO_FONT` 或 `<data>/fonts/` 覆盖；查找顺序与回退规则见 `assets/fonts/README.md`。
- 封面/图标：`<data>/covers/`（或 `--covers-dir <dir>`，默认 `data/covers`），命名约定见 `assets/covers/README.md`；`library.json` 的 `icon` 字段可为直接图片路径或 `cover:<key>`。
- MRP 运行时资源：`assets/mrp/`（`cfunction.ext`、`mythroad/system/gb16.uc2`），启动时自动释放到 `<data>/system/mrp/`。

## 发布包（T4.2，桌面）

```powershell
.\scripts\package.ps1      # Windows -> out/release/fonetro-<version>-win64.zip
```
```sh
./scripts/package.sh       # Linux   -> out/release/fonetro-<version>-linux-<arch>.tar.gz
```

脚本先跑回归与启动冒烟，再产出包含前端、运行时库、内置字体/文档与 `cores/` 的可移植目录，以及固定时间戳/排序的确定性归档与 `SHA256SUMS.txt`。固定依赖版本、可复现性约定与校验步骤见 [docs/release.md](docs/release.md)。
