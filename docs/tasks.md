# Fonetro 任务拆分

> 依据：`docs/architecture.md`，以 **libretro API v1** 接口和协议为唯一验收标准。
> 状态：T0.1–T0.8、T1.1–T1.4、T2.2、T2.3、T2.4、T3.1–T3.3、T4.1（桌面部分）、T4.2（桌面部分）、T5.1（游戏库数据模型与 JSON 持久化）、T5.2（游戏库 UI 壳层）、T5.3（中文字体 + 图标/封面资源）、T5.4（UI 迁移到 Dear ImGui，移除自绘 UI）已完成，Windows 19/19 CTest 全绿；Android SDK/NDK 已就位，T2.1 宿主 `libfonetro.so` 已在真机（Xiaomi 24129PN74C / Android 17 / arm64-v8a）跑通启动、中文渲染、测试 core 与真实 MRP core 加载，T2.2 SAF 导入完成 JVM 单测 3/3 与真机 SAF 选文件闭环，T2.4 后台生命周期/不追帧/240×320 整数缩放 60 fps/AAudio 低延迟已真机验证；T4.1/T4.2 的 Android 部分待续。每完成一个任务即更新「状态」列。
> 暂停语义：暂停 = 不调用 `retro_run()`，且暂停期间的按键直接丢弃、不进输入队列，进入暂停时清空队列并向 core 释放已按住的键，恢复后不会补播历史输入（`test/pause_input_test.cpp` 回归）。
> 输入层边界：SDL 键码 → libretro 键码/RetroPad 映射、虚拟键盘、输入日志全在 host（`src/input/`）；core（如 `embed_mrp`）只接收标准 libretro 输入，不做任何改动。方向键与 WASD 在 host 统一映射为 `RETROK_UP/DOWN/LEFT/RIGHT` 及对应 RetroPad 方向位。物理按键与虚拟按键一样走**单路径互斥**：core 注册了 `SET_KEYBOARD_CALLBACK` 时只发键盘事件，否则有 RetroPad 映射的键只发 RetroPad、无映射的键（数字等）走键盘轮询，避免同时消费两条路径的 core 把一次按键算两次（`test/physical_input_test.cpp`）。
> 通用输入探针：`test/input_probe_core/input_probe_core.c`（`input_probe_libretro`）不含游戏逻辑，记录 host 发来的全部 T9/普通键盘键码、UTF-32 字符、修饰键、RetroPad 与指针；core 视频输出用内置 5×7 点阵字体在画面上实时显示「DN/UP 动作 + 键名(键码) + U+字符 + M修饰键 + 路径」，绿色为 down、橙色为 up，最近 14 条按新到旧排列，另有 DN/UP 计数；默认 `input_probe_frames=0`（不自动退出，关窗即止）；交互运行 `.\run.ps1 -InputProbe`（core 日志在 stderr，host `[input]` 在 stdout），自动回归 `ctest -R generic_input_probe`（测试通过 option 指定帧数）。
> 输入延迟与触感：core 线程用共享 wake 条件变量在帧间即时唤醒 `drain_input()`（避免 Windows CV ~15ms 定时粒度），按到达顺序**原样转发** `SET_KEYBOARD_CALLBACK` 事件并维护 `input_state()` 状态快照，不改写按键时序；SDL 前端关闭 renderer vsync、用 `SDL_WaitEventTimeout(2ms)` 取事件；焦点丢失/非左键抬起时释放虚拟键，防止卡键；物理 `W/A/S/D` 映射为 `RETROK_UP/LEFT/DOWN/RIGHT` + RetroPad 方向键。
> 窗口定位：`SDL_GetDisplayUsableBounds` 取工作区（排除上方任务栏等），窗口按 2× 游戏区 + 额外外壳尺寸居中于工作区内；`SDL_EVENT_WINDOW_RESIZED` 时重新钳制。
> 输入日志：`CoreThread::drain_input()` **先派发给 core、再**通过 `HostEnvironment::log_input_event()` 输出转换后的 libretro 值（`[input] down key=RETROK_LEFT(263) pad=LEFT` 等），默认开启，`--no-input-log` 可关闭；仅观察，不改变纯转发语义。SDL 侧过滤 OS `repeat` 重复 down，输入队列满时输出 `QUEUE FULL, dropped:` 告警而非静默丢弃。core 线程日志只入队（2048，满时丢最旧），由 UI 主循环唯一负责写控制台，core 线程不阻塞在 I/O；输入事件保持纯转发，不带诊断时间戳。
> 窗口布局：游戏画面区固定为 **2× 原始分辨率**（`--scale N` 可调，默认 2），软件外壳（虚拟键盘/菜单条）的高度在窗口尺寸中额外叠加，不从游戏区扣除；窗口多出的高度只归外壳。

## 任务总览

| ID | 任务 | 依赖 | 验收标准 | 状态 |
|---|---|---|---|---|
| **T0.1** | 工程骨架与 libretro.h | — | CMake + CTest 可配置；vendored `include/libretro.h`（API v1）被所有目标共用 | 完成 |
| **T0.2** | CoreLoader 与标准生命周期 | T0.1 | 动态加载 + 全量必需符号解析 + §3.2 调用顺序 + 失败路径 `retro_deinit`/`dlclose` | 完成 |
| **T0.3** | Host Environment 回调 | T0.2 | §4.2 全部必须项；core options v0/v1/v2 与 `GET_VARIABLE_UPDATE`；未知命令返回 false；`SHUTDOWN` 延迟处理 | 完成 |
| **T0.4** | 视频/音频/输入回调与帧循环 | T0.3 | 像素协商 + 逐帧 `width/height/pitch` + `GET_CAN_DUPE`；双音频回调与 batch 返回帧数；`input_poll`/`input_state` 由 core 调用；能力探测在 load 之后 | 完成 |
| **T0.5** | dummy core + 无头协议回归 | T0.2–T0.4 | dummy core 按协议回调 host；CTest 断言调用顺序、帧 hash、音频帧数、选项更新、shutdown 延迟 | 完成 |
| **T0.6** | SDL3 窗口/纹理/音频输出 | T0.5 | SDL3 出帧出声；XRGB8888 关闭 alpha 混合；`SDL_AudioStream` 从 `sample_rate` 重采样；窗口关闭退出 | 完成 |
| **T0.7** | 专用 core 线程与有界队列 | T0.6 | UI 线程与 core 线程解耦；帧/音频/命令队列有界；无数据竞争；SHUTDOWN 不在 env 回调内销毁 | 完成 |
| **T0.8** | host 契约缺口收口 | T0.7 | 键盘回调 UTF-32 字符与修饰键、`RETRO_DEVICE_POINTER`、per-core/per-content 目录与 UTF-8 路径、暂停清音频、`aspect_ratio` 布局、`SET_VARIABLE(NULL)`、CoreThread 析构清回调 | 完成 |
| **T1.1** | `.info` 解析与 core 发现 | T0.8 | 解析 `display_name`/`supported_extensions`；无 `.info` 时以 `retro_get_system_info` 为准；core options 不读 `.info` | 完成 |
| **T1.2** | embed_mrp 接入适配 | T0.8 | `need_fullpath=true`、`block_extract=true`；`RGB565`；`SET_KEYBOARD_CALLBACK` + RetroPad + Pointer；`<system>/embed_mrp/` 运行时资源；无音频/SRAM/即时存档 | 完成 |
| **T1.3** | embed_mrp 存档与回归 | T1.2 | 无头 host 跑 `tetris.mrp` 100 帧，帧 hash 对齐 `72658317`；按键注入后对齐 `EAF1CFE8`；验证每游戏 runtime 目录 | 完成 |
| **T1.4** | SharpME 接入 | T1.1 | `need_fullpath=true`、`block_extract=true`；`XRGB8888`；旧版 `SET_VARIABLES`；选项变更重载会话；双层 `rms/` 目录 | 完成 |
| **T2.1** | Android Gradle + NDK 打包 | M1 | `libfonetro.so` 与 `lib<id>_libretro.so` 进 `jniLibs/arm64-v8a/`；遵守 W^X | 部分（宿主 APK 真机启动/中文渲染/测试 core 与真实 MRP core 加载验证通过；SharpME 打包待续） |
| **T2.2** | Kotlin SAF 桥接与私有目录导入 | T2.1 | SAF 选择流复制到 `files/imported/<hash>/<name>`；传真实路径给 `retro_load_game` | 完成（JVM 单测 3/3 + 真机 SAF 导入闭环） |
| **T2.3** | 虚拟功能机键盘 | M1 | 预设/自定义布局；映射 RetroPad 或 `RETRO_DEVICE_KEYBOARD`，并支持 `SET_KEYBOARD_CALLBACK`；不重复注入 | 完成 |
| **T2.4** | 后台生命周期与性能 | T2.3 | 后台停帧/清音频/双存档落盘；前台不追帧；240×320 整数缩放 60 fps；AAudio 低延迟 | 完成（跨平台实现 + Windows 回归 + Android 真机验证） |
| **T3.1** | 游戏库、筛选与 per-game 配置 | M2 | 按 core/扩展名筛选；每游戏独立键位与 core option；capability 驱动 UI | 完成 |
| **T3.2** | 标准 SAVE_RAM 与即时存档 | T3.1 | `RETRO_MEMORY_SAVE_RAM` 加载/回写 `.srm`；`serialize_size>0` 才开放 state；检查 serialize/unserialize 返回 | 完成 |
| **T3.3** | 第二 core 零改动接入验证 | T3.2 | 新 core 仅按契约实现，宿主不修改代码 | 完成 |
| **T4.1** | 性能/功耗调优与自动化回归 | M3 | 三端 CTest/回归脚本；core 线程零每帧堆分配 | 部分（Windows/Linux 完成，Android 脚本待 T2.1） |
| **T4.2** | 三端发布流程 | T4.1 | Android APK/AAB、Linux、Windows 可复现构建 | 部分（Windows/Linux 完成，Android 待 T2.1） |
| **T5.1** | 游戏库数据模型与持久化 | T3.1 | 库条目/来源结构；扫描/导入产出条目；`library.json` 持久化与同步/去重/容错 | 完成 |
| **T5.2** | 游戏库 UI 壳层（Tab / 图标网格 / 搜索栏） | T5.1 | 顶部 Tab（按已发现 core 生成 + SETTINGS）、主体图标网格、底部搜索栏；点游戏直接玩；空库/错误态引导 | 完成 |
| **T5.3** | 中文字体 + 图标/封面资源 | T5.2 | UTF-8/中文名称、路径、搜索与菜单用 TTF 正常显示（无字体时回退 ASCII 调试字体）；`GameEntry::icon`/hash/名称/内容同目录封面解析与渲染；无封面时内置像素图标兜底；资源缺失不崩溃 | 完成 |
| **T5.4** | UI 迁移到 Dear ImGui，移除旧自绘 UI | T5.3 | 库界面/Tab/搜索/设置/游戏内菜单/虚拟键盘全部由 ImGui 控件与布局驱动；不再有 `--ui` 开关或手写命中测试/按钮绘制；事件驱动重绘（库界面空闲不渲染）；中文字体动态图集与封面资源保留；18/18 CTest 全绿 | 完成 |

## M0 子任务说明（当前开工范围）

### T0.1 工程骨架与 libretro.h
- 根目录 `CMakeLists.txt`（C++20 / C11、CTest），`include/libretro.h` 复制自 SharpME 的 API v1 头文件。
- 目录按 `docs/architecture.md §2.2`：`src/core/`、`src/host/`、`test/dummy_core/`、`test/`。

### T0.2 CoreLoader 与标准生命周期
- `src/core/CoreLoader.hpp/.cpp`：封装 `dlopen`/`LoadLibraryA`、`dlsym`/`GetProcAddress`。
- 解析全部必需符号；可选符号（reset/serialize/memory/controller port device）单独探测。
- 严格按 `§3.2`：set_environment → 五个 set_* → api_version 校验 → init → get_system_info → load_game → get_system_av_info → set_controller_port_device；卸载按 save SAVE_RAM → unload_game → deinit → 关闭句柄。
- 任一前置步骤失败时按协议清理，不允许泄漏句柄。

### T0.3 Host Environment 回调
- `src/host/Environment.hpp/.cpp`：因 libretro env 回调无 userdata，单例持有当前会话；按 `§4.2` 分派。
- 覆盖：像素格式、目录、日志、消息（含 ext 协商）、core options v0/v1/v2、GET_VARIABLE_UPDATE、GET_CAN_DUPE、SET_GEOMETRY、SET_SYSTEM_AV_INFO、SET_KEYBOARD_CALLBACK、GET_INPUT_DEVICE_CAPABILITIES、GET_FASTFORWARDING、SHUTDOWN；其余返回 false。
- `GET_VARIABLE` 即使 key 未命中也返回 true 且 `value=NULL`；`SHUTDOWN` 仅置标记。

### T0.4 视频/音频/输入回调与帧循环
- `src/host/Callbacks.hpp/.cpp` 与 `src/host/CoreSession.hpp/.cpp`：宿主注册五个回调 + env 回调；每帧只调用 `retro_run()`。
- 视频回调按帧参数保存 `width/height/pitch` 与像素格式；`data==NULL` 仅在已对 `GET_CAN_DUPE` 返回 true 时才表示复用上一帧。
- 音频同时注册 `audio_sample` 与 `audio_sample_batch`，batch 返回实际接收帧数。
- 输入：`input_poll` 刷新快照，`input_state` 返回快照；键盘轮询与事件两条路径并存。

### T0.7 专用 core 线程与有界队列（已完成）
- `src/host/BoundedQueue.hpp`：有界 FIFO，视频/音频满时丢弃最旧帧，命令/通知满时拒绝覆盖。
- `src/host/CoreThread.hpp/.cpp`：`std::thread` 独占 `CoreSession`，所有 `retro_*` 与五个回调仅在 core 线程执行；UI 通过命令队列（load/unload/reset/pause/快进/选项）、输入事件队列、视频/音频/通知队列通信。
- 暂停 = 不调用 `retro_run()`；快进 = 免节拍并静音/丢弃音频；`SHUTDOWN` 在当前 `retro_run()` 返回后于 core 线程执行延迟卸载。
- `test/core_thread_test.cpp`：断言全部 core 调用点在同一线程且与主线程不同、队列投递、暂停语义与 SHUTDOWN 延迟。

### T3.1 / T3.2 游戏库、per-game 配置与存档 UI（已完成）
- `src/storage/GameLibrary.hpp/.cpp`：递归扫描内容目录、按 core `supported_extensions` 匹配、FNV-1a 64 位内容 hash、per-game 配置（`<data>/config/<core_id>/<hash>.cfg`：虚拟键盘预设/显隐/映射模式 + core option 覆盖）、state 路径。
- `src/ui/OverlayMenu.hpp/.cpp`：SDL3 自绘文本覆盖层（库界面与游戏内菜单，无窗口/渲染器重建）。
- `src/host/CoreThread.hpp/.cpp`：`SaveStateCommand` / `LoadStateCommand` / `FlushSramCommand` + `ActionResultNotification`；`StartedNotification` 增加 `serialize_size` / `save_ram_size` 能力字段，UI 按能力显示存档项，不跨线程调用 `retro_*`。
- `src/main.cpp`：`--content-dir` 无内容参数进游戏库；`F6` 呼出游戏内菜单（继续、键盘设置、core option 循环、按能力显示 Save/Load State 与 SAVE_RAM 备份、返回游戏库、退出）；`F5` 返回游戏库/退出；`--frames N` 用于自动退出与配置落盘回归。
- Host 控制键统一收拢到 F5–F12 且不再透传给 core（T5.4 起游戏内 `Esc` 也归宿主：呼出/关闭菜单，同 `F6`/`F5`）：`F5` 库/退出、`F6` 菜单、`F7` 暂停、`F8` 虚拟键盘显隐、`F9` 预设、`F10` 键盘/RetroPad 映射模式、`F11` 全屏、`F12` 快进（原 `P` / `Space` / `ESC` 释放为普通游戏按键）。
- `src/ui/GameLayout.hpp/.cpp`：`compute_window_size()` / `compute_game_layout()` / `compute_game_scale()` 将游戏区锁定在 2× 原始分辨率（不铺满高度），外壳高度/宽度作为窗口额外增量；`test/game_layout_test.cpp` 验证 2× 游戏区、外壳额外高度、窗口拉高只扩外壳与横屏侧边外壳。
- `src/host/CoreThread.cpp/.hpp`、`src/main.cpp`、`src/host/Environment.hpp/.cpp`：输入跟手性修复与短按防吞（见顶部说明）；`test/dummy_core/dummy_core.c` 注册 `SET_KEYBOARD_CALLBACK` 并记录 `key= down= frame=`，`test/input_latency_test.cpp` 断言帧间派发延迟远小于一帧（实测 0.029ms / 16.667ms）、down/up 原样按序送达、不丢事件，且输入日志包含转换后的 `RETROK_*` 值。
- `test/game_library_test.cpp`、`test/core_thread_test.cpp`：CTest 验证扫描/匹配/hash/配置读写与 save/load state、SAVE_RAM 命令闭环。

### T5.4 UI 迁移到 Dear ImGui，移除旧自绘 UI（已完成）
- 选型：**Dear ImGui 1.92.8**（MIT），源码内置 `third_party/imgui/`（core 4 个 cpp + `imgui_impl_sdl3` + `imgui_impl_sdlrenderer3`），由项目编译器直接编译为 `fonetro_imgui` 静态库；不再依赖 vcpkg 的 imgui（其为 MSVC 静态库，与 MinGW 工具链 ABI 不兼容），也不再把 SDL3_ttf 作为 UI 字体依赖。三端（Windows/Linux/Android）使用同一份 ImGui 源码 + SDL3 后端。
- `src/ui/UiLayer.hpp/.cpp`：ImGui 上下文/后端/样式/事件转发/帧控制与字体加载。`init(window, renderer, ...)` 走真实 SDL3 平台 + SDLRenderer3 后端；`init_headless(renderer, w, h, ...)` 供无窗口测试直接喂 `ImGuiIO`。字体沿用原探测顺序（`--font`/`FONETRO_FONT` → `<data>/fonts` → `assets/fonts` → 系统 CJK），按 16/20/28px 三档通过 `AddFontFromFileTTF` 加载，使用 1.92 **动态字体图集**按可见字形栅格化（不预烘焙 CJK 范围）；全部失败时回退 ImGui 内置字体。`ellipsize()` 按真实字体宽度做 UTF-8 码点截断；`process_event()` 转发 SDL 事件（文本/IME/鼠标/触摸/键盘/手柄）。
- `src/ui/LibraryUi.hpp/.cpp`：改为 ImGui 壳层。根窗口全屏无边框；顶部 Tab 为 `ImGui::Button` 并记录命中矩形；瓦片使用 `ImGui::InvisibleButton`（键盘/手柄/鼠标/触摸导航由 ImGui 提供）＋ `ImDrawList` 贴封面/像素图标/扩展名徽标/名称；网格放在无背景 `BeginChild` 滚动容器中自适应列数；搜索使用 `ImGui::InputTextWithHint`（`EscapeClearsAll | EnterReturnsTrue`，`/` 快捷键 `SetKeyboardFocusHere`，UTF-8/中文与 Backspace 由 ImGui 处理）；设置行使用 `ImGui::Selectable`；F5 退出。`render()` 返回 `LibraryAction`；状态模型（Tab 生成、过滤、`OTHER`/`SETTINGS`、CLI 指定初始 Tab）保持原语义。`Layout`/`tile_rect()` 暴露当帧控件矩形供测试点击定位。
- `src/ui/OverlayMenu.hpp/.cpp`：游戏内菜单改为居中 ImGui 窗口，`Selectable` 行 + 鼠标悬停/点击，Up/Down/W/S 移动、Enter/Space 激活（行禁用 ImGui 导航避免双触发），`render()` 返回被激活行 id，由 main 的 `apply_menu_action()` 派发（存档/读档/SRAM/core option/返回库/退出等原逻辑不变）；F5 仍由 main 直接恢复游戏。
- `src/ui/KeypadUi.hpp/.cpp`：虚拟功能机键盘改为 ImGui 透明窗口内的 `InvisibleButton` 命中目标（按下/抬起由 `IsItemActivated`/`IsItemDeactivated` 产生 press/release 边沿），绘制仍走 `ImDrawList`；暂停或菜单打开时键盘只绘制不注入（`interactive=false`）。main 仅在指针落在键盘区域外时把点击交给 core 的 `RETRO_DEVICE_POINTER`，保持单路径互斥。
- `src/ui/Utf8.hpp/.cpp`：从原 `TextRenderer` 抽出的 UTF-8 工具；删除 `TextRenderer.hpp/.cpp` 与所有自绘按钮/命中测试（`handle_key`/`handle_text`/`handle_pointer`/`draw_keypad` 等）。
- `src/main.cpp`：接入 `UiLayer`；所有 SDL 事件先 `ui_layer.process_event()` 再走宿主逻辑；库模式下 ImGui 接管键盘/文本/鼠标；不再无条件 `SDL_StartTextInput`（由 ImGui 在文本输入激活时驱动 IME，利于 Android 软键盘）。**事件驱动节电**：库界面空闲时 `SDL_WaitEventTimeout` 最长休眠 500ms 且不调用 `begin_frame/end_frame`；仅搜索框聚焦时按 ~100ms 节拍重绘以推进光标闪烁；仅在有事件/脏标记/游戏新帧时渲染。游戏内仍保留 2ms 事件等待保证输入跟手。退出前依次 `cover_cache.release()`、`ui_layer.shutdown()` 再销毁 SDL renderer。新增 `--core-log <debug|info|warn|error|off>`（默认 `error`）：在 `env.set_log_sink` 入口按 `retro_log_level` 过滤，避免 embed_mrp 每次系统调用的 INFO/WARN 日志刷屏拖慢 UI 线程；游戏内 `Esc` 呼出/关闭游戏菜单（同 `F6`/`F5`）且不透传给 core。
- `CMakeLists.txt`：`FONETRO_UI_SOURCES = Utf8/UiLayer/CoverAssets/KeypadUi`；新增 `fonetro_imgui` 静态库目标；保留可选 `SDL3_image`（`FONETRO_HAVE_SDL3_IMAGE`）加载 PNG/JPG 等封面，未找到时仅 BMP；两个 SDL UI 测试目标补链接 `fonetro_imgui` 与 `OverlayMenu.cpp`。
- `test/library_ui_test.cpp`：重写为「纯模型断言 + 无头 ImGui 交互」：真实鼠标点击 Tab/瓦片/ADD GAME/搜索框/设置行，键盘输入过滤与 Enter 启动，中文搜索与按码点 Backspace，斜杠聚焦，Esc 清空/离开，F5 退出，空库 ADD GAME；新增 `OverlayMenu` 键盘选择/激活与 `KeypadUi` 按下/抬起/非交互态回归。
- `test/font_asset_test.cpp`：改用 `UiLayer` 无头模式 + 软件渲染器；覆盖 UTF-8 工具、字体候选顺序（显式/坏路径回退/用户目录优先）、ImGui 测量中文宽度与 `ellipsize`、软件渲染截图统计（库界面中文瓦片名称真实像素）、封面解析/缓存（BMP + PNG）与渲染加载。
- 实测：Windows `scripts/regression.ps1` 18/18 全绿；`SDL_VIDEODRIVER=dummy` 冒烟库界面（7 个中文演示游戏 + 3 张生成 PNG 封面）与游戏内 `tetris.mrp` 8 帧（含 ImGui 键盘叠加层）均正常退出无崩溃；虚拟功能机键盘、封面、`--font`/`--covers-dir`、`library.json` 行为保持不变。
- 交互反馈（物理键盘 → 虚拟键盘）：`sdl_key_to_virtual_key()`（`KeyboardMap`）把物理按键映射到虚拟键：`0-9`/小键盘数字→数字键，方向键与 `WASD`→方向键，`Enter`/小键盘 Enter→`OK`，`Backspace`→`CLEAR`，`Tab`→`SEND`，`Q`/`E`→左右软键，`*`/小键盘乘号→`*`，`#`→`#`；宿主键（Esc/F5-F12）与无对应关系的字母不产生反馈。main 维护物理键按住集合与最短 `140ms` 闪烁截止时间（`note_keypad_physical_key`/`keypad_physical_feedback_mask`，`SDL_GetTicks`），把掩码传给 `render_keypad(..., highlight_mask, ...)`；ImGui 按键绘制以同一按下态高亮（按下持续高亮，短按至少闪 140ms，闪烁期间约 60fps 重绘直到过期）。暂停、菜单打开、焦点丢失、返回库时清空反馈；`KeypadUi` 对纯高亮掩码不产生 press/release 边沿；`keyboard_map_test` 覆盖映射表，`library_ui_test` 用软件渲染像素验证 `highlight_mask` 重绘按键按下态。

### T5.3 中文字体 + 图标/封面资源（已完成）
> 注：以下 UI 绘制实现（`TextRenderer`/SDL3_ttf）已在 T5.4 中替换为 Dear ImGui 动态字体与控件；字体查找顺序、`assets/` 资源与封面解析规则继续沿用。
- `src/ui/TextRenderer.hpp/.cpp`：`utf8` 工具（解码/编码/按码点截取/ASCII 大小写折叠）+ `TextRenderer`。通过 **SDL3_ttf**（可选依赖，`FONETRO_HAVE_SDL3_TTF`）按像素尺寸渲染任意 UTF-8 文本（居中自动缩字、左对齐适配省略、右对齐、测量），带 512 条纹理缓存并在 renderer 变化/关闭时释放；字体按 `--font`/`FONETRO_FONT` → `<data>/fonts`、`<data>/assets/fonts` → 可执行文件旁/构建树/源码树 `assets/fonts` → 系统 CJK 字体（Windows `NotoSansSC-VF.ttf`/`msyh.ttc`/`simhei.ttf`/`Deng.ttf`/`simsun.ttc`，Linux Noto CJK/WenQuanYi/Droid，Android `/system/fonts`）顺序探测，且要求字体含 `中`(U+4E2D)/`文`(U+6587) 字形；找不到或未编译 SDL3_ttf 时回退 SDL 8×8 调试字体（非 ASCII 逐码点映射 `?`）。
- `assets/fonts/NotoSansSC-VF.ttf` + `assets/fonts/README.md`：仓库内置 Noto Sans SC（OFL-1.1）保证三端开箱渲染中文；`assets/covers/README.md` 记录封面命名约定。
- `src/ui/LibraryUi.cpp`：Tab/设置/状态栏/搜索栏/空态/无结果态/页码全部改用 `TextRenderer`（不再 `ascii_only` 折叠）；搜索按真实 UTF-8 名称匹配（中文可搜、ASCII 仍大小写不敏感），Backspace 删除完整 UTF-8 码点；状态栏显示中文游戏名；游戏内 `OverlayMenu` 复用同一 `TextRenderer`。
- `src/ui/CoverAssets.hpp/.cpp`：`CoverResolver::resolve()` 纯路径解析，优先级 `GameEntry::icon`（直接路径或 `cover:<key>`/`cover/<key>` 相对 covers 目录，尝试 `.png/.jpg/.jpeg/.bmp/.webp` 及大写扩展）→ `<covers>/<content_hash>.*` → `<covers>/<core_id>/<content_hash>.*` → `<covers>/<name>.*` → `<covers>/<core_id>/<name>.*` → 内容文件同目录同名图片；`name` 含路径分隔符/`..` 时跳过，不越出 covers 目录。`CoverCache` 按路径缓存纹理（上限 128，记住失败查询，renderer 变化清空）；加载用 SDL3_image（`FONETRO_HAVE_SDL3_IMAGE`，需 vcpkg `sdl3-image[png]` 才有 PNG 解码；否则仅 `SDL_LoadBMP`）。
- 图标兜底：`LibraryUi::render` 无封面/解码失败时绘制内置像素风功能机/卡带图标（按 core 哈希取色与图形）+ 右上角扩展名徽标；有封面时按比例 letterbox 绘制并叠加选中边框。
- `src/main.cpp`：新增 `--font <file>`、`--covers-dir <dir>`（默认 `<data>/covers`），启动时初始化字体与封面目录并输出 `[font] <path>`（回退时输出提示），退出前 `shutdown_assets()` 先于 `SDL_DestroyRenderer` 释放纹理；`usage` 同步更新。
- `CMakeLists.txt`：`find_package(SDL3_ttf CONFIG QUIET)` / `find_package(SDL3_image CONFIG QUIET)`，找到即链接并定义 `FONETRO_HAVE_SDL3_TTF` / `FONETRO_HAVE_SDL3_IMAGE` 与 `FONETRO_SOURCE_DIR`，缺失时仅打印状态并走回退；新增 `fonetro_font_asset_test` + CTest `font_and_cover_assets`。
- `test/font_asset_test.cpp`：覆盖 UTF-8 码点/往返/截取、中文库内搜索与单码点 Backspace、封面解析全部优先级与防目录穿越、坏 `--font` 回退与合法 `--font`/额外字体目录、软件渲染器真实绘制中文像素、BMP/PNG 封面加载与缓存复用/失败记忆/释放、`LibraryUi::render` 加载真实封面并绘制中文瓦片。Windows 实测 `font_and_cover_assets` 通过（字体解析到 `assets/fonts/NotoSansSC-VF.ttf`）。
- 构建依赖说明：Windows vcpkg 需 `sdl3 sdl3-ttf "sdl3-image[png]"`（本机已将 sdl3-image 以 `[png]` 特性重装，PNG 封面可用；未启用 PNG 时仅 BMP 可用）。

### T5.2 游戏库 UI 壳层（已完成）
- 顶部 Tab **不硬编码 MRP/JAR**：每个已发现 core 生成一个 Tab，标签取该 core `supported_extensions` 第一个扩展名大写（embed_mrp→`MRP`、sharpme `jar|jad`→`JAR`，未声明扩展时回退 `display_name`/id）；未安装 core 的遗留条目归入自动出现的 `OTHER` Tab，最后固定一个 `SETTINGS` Tab。安装新 core 即自动多出对应内容 Tab。
- 扫描/导入过滤与 core 解耦：`GameLibrary::scan_directory()` 只索引 `resolve_core_id()` 命中的文件（受已发现 core 的扩展名驱动，当前即 `.mrp`/`.jar`/`.jad`），`import_file()` 对无 core 支持的扩展返回错误；`.jad` 与 `.jar` 同属 `sharpme` Tab。
- `src/ui/LibraryUi.hpp/.cpp`：SDL3 字符字体（`SDL_RenderDebugText` + 渲染缩放）自绘壳层——Tab 栏、分页图标网格（列数随宽度 2–6 自适应、图标底块按 core 着色 + 扩展名徽标 + 名称、选中高亮、`ADD GAME` 格）、底部搜索栏（实时大小写不敏感过滤 name/extension/core_id，`/` 或网格底行 Down 聚焦、`Esc` 清空/退出、`Backspace`、Enter 启动首个结果）、状态行（选中项 name|ext|core 或操作结果）、空库引导（提示导入目录与 `ADD GAME` 扫描格）、搜索无结果态。
- 交互：方向键/WASD 在 Tab、网格、搜索、设置间移动；点击 Tab/图块/搜索栏/设置行；点游戏立即 Launch（按条目绑定 core 启动，不经过“先选 core”）；`ADD GAME` 与设置页“RESCAN LIBRARY”重扫所有 directory 来源并刷新库；设置页含 Game scale 1x/2x/3x、Fullscreen、Rescan、Exit，下方列出导入目录与已发现 core。
- `src/main.cpp`：库界面与玩法界面分离；`--core <id>` 无 `--content` 时直接打开对应 core Tab；core 自行 `SHUTDOWN`/停止/出错时返回游戏库并显示状态而不是退出应用；`F5` 在库内退出、在游戏中返回库；`SDL_StartTextInput` 启用搜索输入。
- `test/library_ui_test.cpp` + CTest `library_ui_shell`（Windows 17/17 全绿）：覆盖 Tab 标签通用生成、按 core 过滤、`.jar/.jad` 同 Tab、方向键与 Enter 启动、`ADD GAME`/设置动作、搜索大小写/清空/启动首项、`OTHER` Tab、Tab 循环、`--core` 初始 Tab、空库扫描；用 `SDL_VIDEODRIVER=dummy` 冒烟 `fonetro.exe --frames 20` 启动壳层无崩溃并写出过滤后的 `library.json`。
- 说明：T5.2 当时文字使用 SDL 内置 8×8 调试字体（仅 ASCII，中文名映射为 `?` 占位）；中文渲染与真实图标/封面资源已由 T5.3 完成。

### T5.1 游戏库数据模型与持久化（已完成）
- 选型：**JSON**（`<data>/library.json`，version 1）而非 SQLite——游戏库规模小且 UI 需要整表加载做图标网格/搜索，JSON 无第三方原生依赖（Windows/Linux/Android NDK 同一实现）、可读可手改、整文件临时文件 + rename 原子替换；全部读写封装在 `GameLibrary` 内，若未来库规模变大可在不改 UI 的前提下替换为 SQLite。
- `src/storage/GameLibrary.hpp/.cpp`：直接升级旧 `GameEntry`，新增 `GameSource`（`directory`/`file_import`/`saf_uri`）、`LibrarySource{type, location}`、`GameEntry{id, content_hash, name, extension, path, core_id, icon, source, added_at, last_played_at}`、`GameLibraryData{version, sources, games}`；`id == content_hash`（FNV-1a 64 hex），per-game 配置/存档仍按 `core_id + content_hash` 独立存放。
- 下层接口：`extension_of`、`resolve_core_id`、`scan_directory`（递归、按内容 hash 去重、按名称排序、解析核心）、`import_file`（单文件生成条目，不复制）——**只接收已发现 core 支持扩展名的文件**（后续 T5.2 明确：扩展名匹配由 core 声明驱动，不硬编码；`import_file` 对不支持的扩展名报错）；`sync_directory`（增量合并来源目录：新增/更新路径、保留自定义 name/icon/core 绑定/added_at/last_played_at、清理已消失的 directory 来源条目、不影响 import/SAF 条目）、`upsert`。
- 持久化：`serialize`/`deserialize`/`load`/`save`。内置零依赖 JSON 解析/输出（支持转义、`\uXXXX` 与代理对转 UTF-8、整数与类型校验、嵌套深度限制；拒绝未知版本/非整数/尾随数据/未知 source）；`load` 对不存在的文件返回空库，解析失败时报错（main 将损坏文件重命名为 `.bak` 后重建）。
- `src/main.cpp`：启动加载 `library.json`，确保 `--content-dir`（默认 `<data>/imported`）作为 `directory` 来源并同步，成功后保存；新增 `--library <file>`；修正 `--data` 未同步更新默认 `content_dir` 的问题；从库启动游戏按 `core_id` 解析核心，成功后更新并保存 `last_played_at`；旧的库/游戏内 overlay UI 保持可用（新 UI 壳层见 T5.2）。
- `test/game_library_test.cpp`：扩展覆盖扫描元数据/去重、导入、同步新增/保留/清理/非目录条目存活、JSON 转义与中文/emoji 往返、`\u` 解码、缺省字段、非法输入拒绝、文件保存/覆盖/损坏报错、`GameSource` 往返；CTest 仍 16/16 全绿。
- 实测：临时 `--data` 目录启动 `fonetro.exe --frames 2` 生成 `library.json`，条目包含 hash、核心匹配、来源与 `last_played_at`。

### T2.4 后台生命周期与性能（已完成）
- `src/host/CoreThread.hpp/.cpp`：`FlushSramCommand` 增加一次性完成信号 `SyncSignal`，新增同步接口 `CoreThread::flush_sram_and_wait(timeout)`。命令 FIFO，因此它排在 `set_paused(true)` 之后：返回即代表暂停已生效（无在途 `retro_run()`）且标准 SAVE_RAM 已写入 `<save_dir>/<content>.srm`；原异步 `flush_sram()` 行为不变。
- `src/host/StorageSync.hpp/.cpp`：`sync_directory_durable(dir)` 对 core 自管存档目录（`GET_SAVE_DIRECTORY` 返回值，如 SharpME 的 RMS 文件）递归逐文件 `fsync`（Windows `_commit`）并在 POSIX 上 fsync 目录；缺失目录视为成功、不抛异常。
- `src/main.cpp` 生命周期（按 SDL3 契约用 `SDL_AddEventWatch` 在事件入队时同步处理 `WILL/DID_ENTER_BACKGROUND`、`WILL/DID_ENTER_FOREGROUND`——Android 阻塞暂停时事件泵在入队后立刻阻塞，普通 `SDL_PollEvent` 在后台期间收不到这些事件，且 SDL 头文件明确要求用 event watch 处理）：
  - **进后台**：释放虚拟键/指针与物理键反馈 → `core.set_paused(true)` 停帧 → `flush_sram_and_wait(1500ms)` 同步回写 `.srm` → `sync_directory_durable(<save_dir>)` 落盘 core 自管存档 → 清空音频队列与 `SDL_AudioStream`（Android 由 SDL AAudio 后端暂停设备，桌面同时 `SDL_PauseAudioDevice`）→ 立即输出 `[lifecycle] background in_game=.. resume_on_foreground=.. sram=ok core_saves=ok`（直接写日志，不进 UI 队列，避免 Android 阻塞期间看不到）。
  - **回前台**：重算窗口布局（不重启 core 会话）→ 清空并恢复音频 → 仅当进后台前游戏在运行（未暂停、无菜单）才 `core.set_paused(false)`；`CoreThread` 恢复时把 `next_frame_` 重置为当前时刻，后台时长不会被补帧（不追帧）→ `[lifecycle] foreground resumed=..`。
  - 进后台前已按 F7 暂停或菜单打开时保持暂停（`resume_on_foreground=0`）；Android 不再用 `WINDOW_FOCUS_LOST/GAINED` 控制暂停（统一由生命周期事件处理，桌面保留失焦自动暂停）。
- AAudio 低延迟：`setup_audio()` 先通过 `SDL_GetAudioDeviceFormat(DEFAULT_PLAYBACK)` 取默认设备原生格式并用它打开设备，`SDL_AudioStream` 直接从 core 的 S16/采样率重采样到设备格式；`SDL_SetHint(SDL_HINT_ANDROID_LOW_LATENCY_AUDIO,"1")`（AAudio performance mode = LOW_LATENCY）与 `SDL_SetHint(SDL_HINT_ANDROID_BLOCK_ON_PAUSE,"1")` 在 `SDL_Init` 前设置；启动输出 `[audio] driver=AAudio ... low_latency=1`。
- 诊断：`--perf-log` 每秒输出 `[perf] fps=.. frames=.. game=WxH scale=N window=WxH [paused]`（库界面/空闲不输出；Android debug 构建由 `FonetroActivity.getArguments()` 自动附加，release 保持安静）。宿主日志在 Android 经 `SDL_Log` 进入 logcat（tag `SDL/APP`），桌面仍走 stdout。debug 构建额外支持 `am start ... --es fonetro_core <id> --es fonetro_content <绝对路径>` 直接启动会话，用于真机自动化验证（仅 debuggable）。
- 测试：新增 `test/lifecycle_core/lifecycle_core.c`（240×320@60fps、44100 Hz 音频、64B 标准 SAVE_RAM + 自管 `core_save.bin`、永不 SHUTDOWN）与 `test/background_lifecycle_test.cpp`（CTest `background_lifecycle`）：断言暂停期间 0 帧/0 音频、`flush_sram_and_wait` 及时返回且 `.srm` 与 core 自管存档帧号一致、`sync_directory_durable` 对嵌套/缺失目录成功、恢复后 150ms 窗口内仅 3–14 帧（不追帧）且首帧即时到达、无协议错误。Windows `scripts/regression.ps1` 19/19 全绿（`background_lifecycle` 连续 15 次重复运行通过）。
- 真机实测（Xiaomi 24129PN74C / Android 17 / arm64-v8a，debug APK）：
  - lifecycle 测试 core：`[perf] fps=58.9–61.0 game=240x320 scale=5 window=1200x2670`（240×320 整数 5× 缩放 1200×1600，稳定 60 fps）；HOME 切后台 `[lifecycle] background in_game=1 resume_on_foreground=1 sram=ok core_saves=ok`，`.srm` 与 `core_save.bin` 同为第 222 帧（`de 00 4c 46`），后台 12 s 期间帧号不再变化、进程 CPU 0%；回前台 `resumed=1`，恢复后首个 1 s 窗口 58 帧（无补帧突发），后续 58.9–60.0 fps。
  - 真实 `embed_mrp` + `tetris.mrp`：同样 240×320 scale=5 60 fps，切后台/回前台正常（MRP 无 SAVE_RAM，`sram=ok`），恢复首个 1 s 窗口 58 帧。
  - 先按 F7 暂停再切后台：`resume_on_foreground=0`，回前台保持暂停（`frames=0 ... paused`），再按 F7 恢复 60 fps。
  - 音频：`[audio] driver=AAudio src=44100Hz s16/stereo dst=44100Hz SDL_AUDIO_S16LE/2ch low_latency=1`，SDL 日志 `Low latency audio enabled`。
  - 最终 debug APK（已移除临时测试 core）`.\gradlew.bat assembleDebug testDebugUnitTest` 通过，库界面冒烟正常且无 `[perf]` 噪音。

### T2.1 Android Gradle + NDK 打包（宿主 APK 已验证）
- **系统基线**：最低支持 **Android 11（API 30）**（用户明确要求），`compileSdk`/`targetSdk` 36，`arm64-v8a`，JDK 17；Android 10+ W^X 通过随 APK 打包 core 到只读 `nativeLibraryDir` 满足，不支持运行时下载 core。
- `android/` Gradle 工程：Gradle 8.10.2 wrapper + AGP 8.7.3 + Kotlin 2.0.21，NDK `28.2.13676358`，CMake 3.22.1；`app/build.gradle` 的 `externalNativeBuild.cmake` 直接指向根 `CMakeLists.txt` 且只构建 `fonetro` 目标。
- 根 `CMakeLists.txt`：新增 `ANDROID` 分支——跳过主机 CTest/测试 core 目标，把 `fonetro` 编译为 `SHARED`（`libfonetro.so`）并链接 `android`/`log`，输出至 `${CMAKE_BINARY_DIR}/jniLibs/${ANDROID_ABI}`；`src/main.cpp` 在 `__ANDROID__` 下包含 `<SDL3/SDL_main.h>` 导出 `SDL_main()`，桌面行为不变。
- `FonetroActivity.kt`：继承官方 SDL3 AAR 的 `org.libsdl.app.SDLActivity`，`getLibraries()` 加载 `SDL3` 与 `fonetro`，`getMainSharedObject()` 指向 `libfonetro.so`，`getArguments()` 传 `--cores-dir <nativeLibraryDir>` 与 `--data <filesDir>`（对应 `library.json`/`imported/`/`config/`/`covers/`/`saves/` 私有目录约定）。
- 依赖：`android/app/libs/SDL3-3.4.22.aar`（SDL3 官方 `SDL3-devel-3.4.22-android.zip`，SHA-256 `92f75710f7456e87792dd74503f5d32807cfa7bde3d58af53114cd9e53c0468a`），启用 `prefab` 提供 `SDL3::SDL3` 与 Java 胶水；`app/src/main/jniLibs/arm64-v8a/` 放置外部构建的 `lib<id>_libretro.so`（及 `.info`）。详见 `android/README.md`。
- `scripts/regression-android.sh`：检查 `ANDROID_HOME`/`ANDROID_NDK_HOME` 与 `android/gradlew`，默认执行 `assembleDebug testDebugUnitTest`，通过 `sh ./gradlew` 避免 NTFS 可执行位问题。
- 真机修复（Xiaomi 24129PN74C / Android 17 / arm64-v8a）：
  - `src/ui/UiLayer.cpp`：Android 系统 CJK 字体是 CFF/TTC（`NotoSansCJK-Regular.ttc`），ImGui 1.92 内置 stb_truetype 解析失败直接 `IM_ASSERT` 崩溃。新增 TrueType sfnt 表结构校验后通过 `SDL_IOFromFile` 跳过不兼容候选；把仓库已验证的 `NotoSansSC-VF.ttf` 打进 `android/app/src/main/assets/fonts/`，AAssetManager 相对路径 `fonts/NotoSansSC-VF.ttf` 加载成功（`SDL/APP : [font] fonts/NotoSansSC-VF.ttf`），中文游戏名正常渲染。
  - `UiLayer::process_event`：SDL3 Android 从触摸合成 `MOUSE_BUTTON_DOWN` 但不发前置 `MOUSE_MOTION`，导致 ImGui `io.MousePos` 未更新、点击无响应；在 `__ANDROID__` 下补 `io.AddMousePosEvent(event.button.x, event.button.y)` 后瓦片点击/启动正常。
- 已验证：`.\gradlew.bat assembleDebug testDebugUnitTest` BUILD SUCCESSFUL（JVM 3/3）；`app-debug.apk` 含 `lib/arm64-v8a/libfonetro.so`、`libSDL3.so`、`libc++_shared.so`、`SDL_main` 与 JNI 导出；`adb install -r` 真机启动稳定，临时交叉编译 `libdummy_libretro.so` 验证 core 发现、中文游戏名渲染、点击启动（`last_played_at` 更新）与 AAudio 低延迟路径；桌面 18/18 CTest 与 `package.ps1` 不受影响；`AndroidManifest.xml` 已移除 API 36 不接受的 `configChanges="configuration"`，`extractNativeLibs` 迁至 `build.gradle` 的 `packagingOptions.jniLibs.useLegacyPackaging = true`。**待补**：放入真实 `lib<id>_libretro.so` 后的真机游戏验证。

### T2.2 Kotlin SAF 桥接与私有目录导入（已完成）
- `android/app/src/main/java/com/fonetro/app/FonetroActivity.kt`：`requestGameImport()` 由宿主 `ADD GAME`/`RESCAN` 经 JNI 调用，启动 `ACTION_OPEN_DOCUMENT`（`CATEGORY_OPENABLE`、多选），回调用 `contentResolver.openInputStream()` 逐条导入并调用 `nativeOnGamesImported(count)`；同时支持 `ACTION_SEND`/`ACTION_SEND_MULTIPLE`（「分享到 Fonetro」，由宿主启动扫描拾取）。
- `android/app/src/main/java/com/fonetro/app/FonetroImport.kt`：纯逻辑导入器（可在 JVM 单测）——按 FNV-1a 64 位对内容流边复制边计算 hash（与 `GameLibrary::hash_content` 一致，小写 16 位十六进制），先写 `imported/` 内临时文件再原子改名为 `files/imported/<hash>/<sanitizedName>`；`sanitizeName()` 去除路径分隔符/前导点/控制字符并限长 128，防止目录穿越；坏流不留残余临时文件。
- `src/main_android.hpp/.cpp`（仅 `ANDROID` 编译）：`android_request_game_import()` 通过 `SDL_GetAndroidJNIEnv()`/`SDL_GetAndroidActivity()` 调用 Java 方法；JNI 入口 `Java_com_fonetro_app_FonetroActivity_nativeOnGamesImported` 只做原子计数，由 `src/main.cpp` 的 UI 线程消费后调用 `rescan_library()` 并刷新库界面状态，避免跨线程操作 UI。
- `AndroidManifest.xml` 增加 `ACTION_SEND`/`ACTION_SEND_MULTIPLE` 入口；`app/build.gradle` 增加 `junit:junit:4.13.2` 与 `app/src/test/java/com/fonetro/app/FonetroImportTest.kt`（路径穿越/中文名、FNV-1a 与宿主对齐、hash 目录原子落盘/幂等/坏流清理）。
- 实测：`assembleDebug testDebugUnitTest` 3/3 JVM 单测通过，`javap` 与 `llvm-nm` 核对 JNI 符号/签名一致，桌面 18/18 CTest 仍全绿；真机（Android 17）点击 `ADD GAME` 拉起小米 SAF 选择器并选中 `导入测试.dummy`，文件落盘 `files/imported/a2aad1d88c2e48de/导入测试.dummy`（FNV-1a 64 与宿主一致），`nativeOnGamesImported` 触发重扫并写入 `library.json`（保留旧条目 `last_played_at`），完整闭环验证通过。

### T4.2 三端发布流程（桌面部分已完成，Android 待 T2.1）
- `CMakeLists.txt`：新增 `install()` 发布布局（前端可执行文件 + `assets/` + `docs/`），全部使用相对路径，不嵌入 `__DATE__`/`__TIME__`、绝对路径或构建机标识，保证相同输入产出相同文件树；版本取自 `project(Fonetro VERSION 0.1)`。
- `scripts/package.ps1`（Windows）：调用回归脚本（可 `-SkipBuild`/`-SkipTests`），`cmake --install` 暂存便携目录，按 PE 导入表递归收集前端实际依赖的运行时 DLL（`SDL3.dll`、`SDL3_image.dll`、`libpng16.dll`、`z.dll`），生成确定性 `BUILD_INFO.txt` / `THIRD_PARTY_NOTICES.md` / `cores/README.txt`，`SDL_VIDEODRIVER=dummy --frames 2` 冒烟验证后写出固定时间戳（1980-01-01）、按 Ordinal 排序、无本地时区元数据的 `out/release/fonetro-<version>-win64.zip` 与 `SHA256SUMS.txt`。
- `scripts/package.sh`（Linux/POSIX）：同样的暂存/通知/`cores/` 与冒烟流程，递归收集非系统 `.so` 到 `lib/` 并生成 `fonetro.sh` 启动器（设置 `LD_LIBRARY_PATH`），用 `tar --sort=name --mtime=@$SOURCE_DATE_EPOCH --owner=0 --group=0 --numeric-owner | gzip -n` 产出 `fonetro-<version>-linux-<arch>.tar.gz` 与 `SHA256SUMS.txt`。
- `docs/release.md`：记录固定依赖版本（SDL3 / `sdl3-image[png]`、内置 ImGui 1.92.8、Noto Sans SC OFL-1.1）、可复现性约定、Windows/Linux 命令、产物布局与校验步骤；Android APK/AAB 仍待 T2.1/T2.2 解锁。
- 实测：Windows `scripts/package.ps1` 18/18 CTest + 暂存冒烟通过，连续两次打包 `SHA256SUMS.txt` 完全一致（当前 `out/release/SHA256SUMS.txt` 为本次产物校验和）；WSL Debian `sh -n` 与 tar 管线两次产出哈希一致，无 SDL3 时明确报错退出码 1。

### T4.1 性能/功耗调优与自动化回归（桌面部分已完成，Android 待 T2.1）
- `src/host/BoundedQueue.hpp`：`std::deque` 改为预分配环形缓冲（`std::vector<T>` 槽位 + head/size），`push`/`try_pop`/`wait_pop` 不再分配节点；保持满队列 drop-oldest/拒绝语义不变。
- `src/host/CoreThread.hpp/.cpp`：逐帧零堆分配改造——视频帧像素缓冲跨线程池（`video_free_`，核心线程写入复用缓冲、UI `pop_video()` 归还调用方旧缓冲）；音频回调先聚合到复用的 `audio_staging_`（单样本 `audio_sample` 每帧数百次调用也只入栈缓冲），`step_frame()` 每帧 flush 一个从 `audio_free_` 池取出的块，`drain_audio()` 回调后把块归还池；`finish_session()` 清理队列时同样回收音频块；池容量在构造函数预留，回收不触发扩容。
- `src/main.cpp`：主循环 `VideoFrame frame;` 提到循环外复用，使 `pop_video()` 能把上一帧像素缓冲还给核心线程池。
- `test/stream_core/stream_core.c` + `test/zero_alloc_core_thread_test.cpp` + CTest `core_thread_zero_per_frame_alloc`：测试可执行文件重载全局 `operator new/delete` 计数；预热 12 帧后测量 40 帧，分别覆盖 `audio_sample_batch` 与 `audio_sample` 单样本两条路径，实测 `core_thread_allocs=0`（两条路径均 0 次分配，视频/音频均持续投递）。
- 回归脚本：`scripts/regression.ps1`（Windows：配置/构建/CTest，支持 `-NoSdl`/`-Reconfigure`/`-VcpkgRoot`）、`scripts/regression.sh`（Linux/POSIX：同上）、`scripts/regression-android.sh`（检查 SDK/NDK 与 `android/gradlew`，当前因 T2.1/T2.2 阻塞明确退出码 2，不伪造成功）。
- 实测：Windows `scripts/regression.ps1` 16/16 全绿（含 embed_mrp/SharpME 真实 core 与 SDL3 测试）；WSL Debian `regression.sh --build-dir build-linux --no-sdl` 11/11 主机回归全绿（无 SDL3、真实 core 因 Windows 路径未启用）。

### T3.3 第二 core 零改动接入验证（已完成）
- 除已有的 `dummy`/`embed_mrp`/SharpME 外，新增第三个独立测试 core `test/spec_core/spec_core.c`（C11，仅实现 `docs/architecture.md` 公共契约），宿主 `src/` 一行未改为本任务前提：
  - 与已有 core 不同的契约组合：`need_fullpath=false`/`block_extract=false`（宿主读入内存提供 `data/size` + 真实 `path`）、`SET_CORE_OPTIONS_V2` + 运行时 `GET_VARIABLE_UPDATE`、`0RGB1555` 176×220@50Hz、44100Hz 且只用单样本 `audio_sample`（不调用 batch）、`SET_KEYBOARD_CALLBACK` + RetroPad + `RETRO_DEVICE_POINTER`、标准 SAVE_RAM（32B）与即时存档（16B）、运行时 `SET_SYSTEM_AV_INFO`（220×176@60Hz）、`GET_CAN_DUPE`、`GET_INPUT_DEVICE_CAPABILITIES`、`SET_MESSAGE` + `SHUTDOWN`、core 自管存档文件。
- `test/spec_core_test.cpp` + CTest `third_core_zero_host_change`：把 core 动态库（连同其自带 `.info` 包）放进临时 `cores/` 目录，走真实 `discover_cores()` → `CoreThread::load_and_wait()` → 输入队列（键盘回调 down/up + RetroPad + Pointer）→ 帧/音频队列 → `SET_SYSTEM_AV_INFO`/几何通知 → 运行时改 v2 选项 → SHUTDOWN → 二次加载默认值不泄漏且 SAVE_RAM 恢复 → save_state/load_state/flush_sram → unload 全链路；断言无协议错误、`.srm` 回写、状态文件 16B、core 自管存档落在 per-game save dir。
- 结论：新 core 只需按契约实现并作为 `*_libretro.dll/.so` + `.info` 放进 `cores/` 即可被宿主发现并完整运行，无需修改宿主代码。

### T2.1 Android Gradle + NDK 打包（宿主 APK 已验证）
- `CMakeLists.txt` 在 `ANDROID` 下只构建 `fonetro SHARED`（`src/main.cpp` + 宿主/ImGui/UI 源码，链接 prefab `SDL3::SDL3`、`android`、`log`），跳过桌面 CTest 目标；输出 `libfonetro.so` 到 `jniLibs/${ANDROID_ABI}`。
- `android/app/build.gradle`：AGP 8.7.3、Gradle 8.10.2 wrapper、官方 `SDL3-3.4.22.aar`（`SDLActivity` + prefab）、`arm64-v8a`、minSdk 30 / targetSdk 36、`packagingOptions.jniLibs.useLegacyPackaging = true` 保证系统把随 APK 打包的 core 解压到只读 `nativeLibraryDir`（W^X 合规，宿主可扫描 `lib*_libretro.so`）。
- `android/app/src/main/AndroidManifest.xml`：移除 API 36 不接受的 `configChanges="configuration"` 标志，并将 `extractNativeLibs` 迁至 `build.gradle` 的 `useLegacyPackaging`。
- 实测（SDK `android-clt` + NDK 28.2.13676358 + JDK 21 + Gradle 8.10.2）：`.\gradlew.bat assembleDebug testDebugUnitTest` BUILD SUCCESSFUL；`app/build/outputs/apk/debug/app-debug.apk` 含 `lib/arm64-v8a/libfonetro.so`、`libSDL3.so`、`libc++_shared.so` 与 DEX；`jniLibs/arm64-v8a/` 目前只有 `README.txt`，尚未放入真实 core，也未在真机加载验证。

### T2.3 虚拟功能机键盘（已完成）
- `src/input/VirtualKeypad.hpp/.cpp`：3 套预设（classic / smart / compact）× 竖屏/横屏布局，归一化矩形与命中测试；0–9、`*`、`#`、左右软键、五向键+OK、音量/接听/清除扩展键。
- 映射模式二选一：`Keyboard`（`RETROK_*` + 键盘回调）或 `RetroPad`（`1u << RETRO_DEVICE_ID_JOYPAD_*`），同一虚拟键绝不双发。
- `src/main.cpp`：SDL3 渲染层自绘半透明键盘覆盖层（不碰 core surface，golden hash 不受影响）；`F8` 显隐、`F9` 换预设、`F10` 换映射模式（均不转发给 core）；点击虚拟键时消费事件，不再下发给 core 的 Pointer。
- `test/virtual_keypad_test.cpp`：校验 6 套布局全部按键在 `[0,1]`、互不重叠、中心命中正确、两种映射模式互斥。

### T1.4 SharpME 接入（已完成）
- `src/host/Environment.hpp/.cpp`：`begin_session()` 在 `set_environment()`/`retro_load_game()` 之前安装会话级 `core_options`（替换上一会话覆盖，避免跨游戏泄漏）；`SessionConfig` 增加 `core_options`，由 `CoreSession::start()` 传入。
- 旧版 `SET_VARIABLES` 解析补全描述字段（`desc; value1|value2`），`options_need_reload()` 标记 v0 选项 core（SharpME 只在 `retro_load_game` 读选项、不轮询 `GET_VARIABLE_UPDATE`），菜单改选项后自动重载会话并保持暂停。
- `src/main.cpp`：未保存 per-game 配置且 core 未注册 `SET_KEYBOARD_CALLBACK` 时，虚拟键盘默认映射切到 RetroPad（SharpME 默认 `sharpme_keyboard=disabled`），新会话在加载时拿到已保存选项。
- `test/sharpme_test.cpp` + CTest `sharpme_core_integration`（存在 `<SharpMe>/out/libretro-build-release/src/shell/libretro/sharpme_libretro.dll` 与 `out/libretro-test.jar` 时启用）：验证 `need_fullpath`/`block_extract`、XRGB8888、240×320/60 fps/22050 Hz、8 项 `SET_VARIABLES` 描述/取值/默认、无键盘回调/无 SAVE_RAM/无即时存档、60 帧 hash `29202CFC`、`<save>/SharpME/<jar>_<hash>/BS001.rms` 与 `files/` 双层目录、`sharpme_fps=30`/`50` 在 `retro_load_game` 前生效且不泄漏。
- `test/headless_run.cpp` 支持 `--option key=value`（可重复），用于手工对齐选项 hash（如 `sharpme_fps=30` 60 帧 hash `6B1D851F`、audio=44100）。
- 实测 `fonetro.exe --cores-dir <built-sharpme-dir> --core sharpme --content ...jar --frames 10` 可加载、出帧、卸载。

### T1.1 `.info` 解析与 core 发现（已完成）
- `src/core/CoreInfo.hpp/.cpp`：`discover_cores()` 扫描 `*_libretro.dll`/`.so`（含 Android `lib*_libretro.so`）；`parse_info_file()` 解析 RetroArch `.info` 的展示/索引字段，不解析 core options；`supports_extension()` 在 `.info` 未声明扩展时返回 true，交由已加载 core 的 `retro_get_system_info().valid_extensions` 决定。
- `src/main.cpp`：新增 `--cores-dir`、`--list-cores`，`--core` 支持 core id 或路径。
- `test/core_info_test.cpp`：CTest 验证 `.info` 解析、无 `.info` 回退、id 提取与真实 `embed_mrp` 的 `valid_extensions`。

### T0.5 dummy core + 无头协议回归
- `test/dummy_core/dummy_core.c`：C11 最小 libretro core；验证并断言宿主时序；注册 core options（v2 与 legacy 分支）、产出稳定视频帧与音频、在若干帧后触发 `SHUTDOWN`。
- `test/headless_host.cpp`：使用 CoreSession 跑完整生命周期，检查 api_version、av_info 读取时机、选项更新、帧 hash、音频帧数、shutdown 延迟；CTest 接入。
