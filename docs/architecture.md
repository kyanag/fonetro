# Fonetro 架构设计

> 状态：v1 设计稿（2026-12-28）
> 范围：宿主前端 + libretro core 插件契约；**不含任何平台引擎实现**。

## 1. 项目定位与边界

Fonetro 是一个自研的 **libretro 前端（host）**，用来运行功能机时代的手机游戏与平台引擎（J2ME/MIDP、MRP 冒泡等）。每个平台引擎是一个独立的动态库，按 libretro ABI 导出 `retro_*` 符号，由宿主按需加载。

| 归属 | 负责 | 不负责 |
|---|---|---|
| Fonetro 宿主 | 显示/缩放、音频输出、物理输入、虚拟功能机键盘、菜单与游戏库、core 发现与加载、存档目录与标准 SAVE_RAM 持久化、core option UI、生命周期 | 任何平台引擎、字节码解释、游戏资源分发 |
| 各平台 core | 内容解析、引擎运行时、逐帧产出视频/音频、输入语义映射、经 `GET_SAVE_DIRECTORY` 自管理存档 | 窗口、系统音频设备、系统文件选择器、虚拟按键绘制 |

**平台优先级**：Android（第一优先，体验基准）→ Linux x64/arm64 → Windows x64。
三端共用同一套 C++ 宿主核心，平台差异收敛在 SDL3 与极薄的原生桥接层。

**明确非目标**：
- 不内置或重实现 J2ME 引擎：SharpME 项目已有纯 C11 运行时并产出 `sharpme_libretro.dll/.so`，后续直接以 core 接入；
- 不分发游戏 JAR/MRP/ROM 与厂商素材；
- 不为不支持的 core 提供即时存档/倒带/网络对战（能力驱动，见 §4.5）。

---

## 2. 技术栈与分层

| 层 | 选型 | 理由 |
|---|---|---|
| 主语言 | C++20 | libretro.h 是 C ABI；`dlopen`/`LoadLibrary`、帧驱动、输入映射、UI 一次写完三端复用 |
| 平台抽象 | SDL3 | Android（SDLActivity + AAudio）、Linux（KMSDRM/X11/Wayland）、Windows（D3D11/OpenGL）一套后端 |
| UI | Dear ImGui 1.92.8（SDLRenderer3 后端，动态字体） | 菜单与「虚拟功能机键盘」同属一个渲染上下文，切换零黑屏；三端视觉一致 |
| Core | C/C++ 动态库 | 与 libretro 生态和现有 SharpME 一致 |
| 构建 | CMake + Ninja；Android 用 Gradle/NDK 调用同一套 CMake | 复用 CMakeLists，只换工具链 |
| Android 桥接 | 极薄 Kotlin（仅 SAF 文件选择、权限、存储访问） | 约百行胶水；主代码库保持 C++ |

### 2.1 分层图

```
┌─────────────────────────────────────────────────────────────┐
│ UI 层（SDL3 + Nuklear + SDL_ttf）                            │
│   主菜单 / 游戏库 / Core 管理 / 虚拟键盘编辑器 / 游戏内覆盖层   │
├─────────────────────────────────────────────────────────────┤
│ 宿主核心（纯 C++20，无平台 API）                               │
│   CoreLoader · FrameLoop · InputRouter · SaveManager · Config │
├─────────────────────────────────────────────────────────────┤
│ 平台适配（SDL3 Video/Audio/Input/Events + 各端文件系统）        │
│   Android: SDLActivity/AAudio/SAF   ·  Linux: DRM/X11 · Win32│
├─────────────────────────────────────────────────────────────┤
│ libretro ABI 边界（retro_* 回调）                             │
├─────────────────────────────────────────────────────────────┤
│ 插件：sharpme_libretro · mrp_libretro · ...（各自独立 .so/.dll）│
└─────────────────────────────────────────────────────────────┘
```

### 2.2 目录结构草案

```
Fonetro/
├── CMakeLists.txt
├── README.md
├── docs/
│   └── architecture.md
├── src/
│   ├── main.cpp                 入口（SDL3 主循环）
│   ├── core/                    CoreLoader / CoreInstance / CoreInfo(.info 解析)
│   ├── host/                    Environment 回调、帧循环、音视频桥、能力探测
│   ├── input/                   RetroPad 映射、虚拟键盘、物理输入合并
│   ├── storage/                 目录布局、内容导入、存档管理、游戏库索引
│   ├── ui/                      库壳层、覆盖层菜单、虚拟键盘、主题与字体（Dear ImGui + SDLRenderer3）
│   └── platform/                SDL3 适配 + android/ 原生桥接
├── assets/
│   ├── fonts/                   内置中文字体（Noto Sans SC，OFL-1.1）与查找说明
│   └── covers/                  封面/图标命名约定（运行时资源在 <data>/covers）
├── third_party/imgui/           内置 Dear ImGui 1.92.8 源码（MIT，SDL3 + SDLRenderer3 后端）
├── cores/                       第三方 core 的打包/发现入口（不承载引擎源码）
├── test/                        最小 dummy core + 无头 host 回归
└── android/                     Gradle 工程、AndroidManifest、Kotlin SAF 桥接
```

---

## 3. 运行时模型

### 3.1 单进程 + 专用 core 线程

libretro API 不保证线程安全。宿主是单进程，通过 `dlopen` / `LoadLibraryA` 加载 core，并开一条**专用 core 线程**串行执行所有 core 导出函数 `retro_*`。

- **所有 core 导出函数以及 `retro_video_refresh` / `retro_audio_*` / `retro_input_*` 回调只在 core 线程上调用**：这是对 libretro 前端最安全的实现方式，也满足 SharpME 的 guest 主线程绑定要求（`src/vm/thread.c` 的 `_Thread_local g_self`，要求 `retro_load_game` 与 `retro_run` 同线程）。
- core 可能从内部线程调用日志等回调，因此宿主的 `retro_log_printf_t` 等接收端必须线程安全。
- 切换菜单/游戏不重启进程、不重建 SDL 渲染器与 DRM master，天然避免黑屏与权限交接。
- UI 线程与 core 线程通过有界队列传递：命令（load/unload/reset/暂停/核心选项变更）、输入事件、视频帧、音频采样、日志与消息。
- `RETRO_ENVIRONMENT_SHUTDOWN` 只设置退出标记；宿主等当前 `retro_run()` 返回后再执行 `retro_unload_game() → retro_deinit()`，不在 env 回调内同步销毁 core。

### 3.2 标准调用顺序（libretro API v1）

```
CoreLoader::load(path)
  → retro_set_environment(host_env)      // 必须最先；core 可能立即调用 host_env
  → retro_set_video_refresh(host_video_refresh)
  → retro_set_audio_sample(host_audio_sample)
  → retro_set_audio_sample_batch(host_audio_sample_batch)
  → retro_set_input_poll(host_input_poll)
  → retro_set_input_state(host_input_state)
  → retro_api_version() 校验 == RETRO_API_VERSION (1)
  → retro_init()
  → retro_get_system_info(&sys_info)     // 也可在 retro_init 前调用
  → 按 sys_info.need_fullpath 组装 retro_game_info
  → retro_load_game(&game_info)          // 失败：retro_deinit() → dlclose()
  → retro_get_system_av_info(&av_info)   // 仅可在 retro_load_game 成功后调用
  → 可选：retro_set_controller_port_device(0, RETRO_DEVICE_JOYPAD)

FrameLoop（每帧，core 线程）
  → retro_run()
      ├─ core 调用 input_poll 回调（每帧至少一次）
      ├─ core 调用 input_state 回调查询按键（边沿由 core 自行检测）
      ├─ core 调用 video_refresh / audio_sample(_batch) 回调
      └─ core 调用 host_env（如 GET_VARIABLE、SET_GEOMETRY、SHUTDOWN）
  → 宿主消费已提交的视频帧/音频采样，缩放渲染并叠加虚拟键盘

CoreLoader::unload()
  → 保存宿主侧 SAVE_RAM 等持久化数据
  → retro_unload_game() → retro_deinit() → dlclose()
```

- `retro_environment_t` 是**宿主提供给 core 的回调**，由 core 调用；宿主不直接调用 `retro_environment()`。`SET_PIXEL_FORMAT`、`SET_INPUT_DESCRIPTORS`、`GET_SAVE_DIRECTORY`、`SET_VARIABLES` / `SET_CORE_OPTIONS*` 等都由 core 在 `retro_set_environment`、`retro_init`、`retro_load_game` 或 `retro_run` 中发起。
- 宿主必须从调用 `retro_set_environment` 起就让 env 回调完全就绪：core 可能在 `retro_set_environment` 内立即注册 core options（SharpME 即为 `SET_VARIABLES`）。
- `retro_set_video_refresh` / `audio_sample` / `audio_sample_batch` / `input_poll` / `input_state` 至少必须在首次 `retro_run()` 前由宿主设置；本设计统一在 `retro_init()` 前完成。
- `retro_get_system_av_info()` 只能在 `retro_load_game()` 成功返回后读取；core 的 fps、采样率、分辨率依赖已加载内容与 core options（SharpME 的 `sharpme_fps` 即如此）。
- `retro_game_info` 按 `retro_system_info` 的 `need_fullpath` / `block_extract` 规则填写，详见 §4.6。
- `retro_input_poll` / `retro_input_state` / `retro_video_refresh` / `retro_audio_*` 是宿主注册给 core 的回调，宿主不得把它们当作 core 导出符号直接调用；宿主每帧只调用 `retro_run()`。

### 3.3 时序与暂停语义

- 帧节拍由 `av_info.timing.fps` 驱动（Android 上以 `SDL_GetPerformanceCounter` 对齐 vsync，避免墙钟漂移）；`av_info.timing.sample_rate` 用于音频重采样。
- **暂停 = 不调用 `retro_run()`**，这是 libretro 允许的暂停方式。SharpME 默认 `frame_clock=true + no_sleep=true`，guest 线程被帧门挡住，暂停/快进语义天然正确。
- **快进 = 以更高倍率调用 `retro_run()`**，同时静音/丢弃音频输出。快进不要求 core 做特殊配合，但标准 core 可通过 `RETRO_ENVIRONMENT_GET_FASTFORWARDING` 查询快进状态、通过 `SET_FASTFORWARDING_OVERRIDE` 限制快进；宿主应如实回答与遵守。
- 后台（Android `SDL_APP_DIDENTERBACKGROUND`）：暂停帧循环 + 释放/静音音频流 + 触发一次存档同步（标准 SAVE_RAM 回写与 core 自管存档各自按 §4.6 处理）；前台恢复时不补偿丢失的时间（不追帧）。
- `RETRO_ENVIRONMENT_SHUTDOWN`：core 主动请求结束当前会话（例如 MIDlet `notifyDestroyed`）。宿主在当前 `retro_run()` 返回后卸载会话并回到游戏库；退出原因由 core 先用 `SET_MESSAGE`（或 `SET_MESSAGE_EXT`，若宿主支持）提供。

---

## 4. Core 插件契约（libretro 标准）

> 本节以 **libretro API v1** 为唯一契约标准。§4.1–§4.6 适用于任何 libretro core；SharpME 的具体行为与特例单独列在 §4.7。libretro.h 未定义的接口不进入标准契约。

### 4.1 命名与元数据

- 动态库命名遵循 libretro 惯例：`<id>_libretro.so`（Android/Linux）、`<id>_libretro.dll`（Windows），如 `sharpme_libretro.so`。
- 每个 core 可附 `<id>_libretro.info`（RetroArch 兼容格式），宿主解析 `display_name`、`authors`、`supported_extensions`、`license`、`corename`、`systemname` 等展示/索引字段。
  - `.info` 中**不包含 core options**；core option 由 core 在运行时通过 `SET_VARIABLES` / `SET_CORE_OPTIONS*` 注册（见 §4.2）。
  - `.info` 的 `supported_extensions` 用于 core 未加载时的游戏库筛选；已加载时以 `retro_get_system_info().valid_extensions` 为准。
- **发现顺序**（Android）：扫描应用 `nativeLibraryDir` 中 `lib*_libretro.so`；桌面：扫描 `cores/` 目录与用户自定义目录。
- 加载前校验动态库导出符号齐全，调用 `retro_api_version()` 并确认返回 `RETRO_API_VERSION`（1）。

### 4.2 环境回调

环境回调由 core 调用宿主的 `retro_environment_t(cmd, data)`；宿主不得直接调用 `retro_environment()`。**任何未识别或 v1 不实现的命令一律返回 `false`**，core 按 libretro 约定降级。

| 分类 | Environment 命令 | 支持级别 | 说明 |
|---|---|---|---|
| 通用 | `SET_PIXEL_FORMAT` | 必须 | core 请求像素格式；宿主支持则返回 true，否则 false（见 §4.3） |
| 通用 | `SET_INPUT_DESCRIPTORS` | 必须 | 按键说明，驱动手柄映射屏与虚拟键盘提示 |
| 通用 | `SET_MESSAGE` | 必须 | core 提示以 toast/覆盖层展示；宿主自持字符串副本 |
| 通用 | `SHUTDOWN` | 必须 | 仅置退出标记，待当前 `retro_run()` 返回后卸载会话 |
| 通用 | `GET_LOG_INTERFACE` | 必须 | 转发到宿主日志（`logcat` / 文件）；日志回调需线程安全 |
| 通用 | `GET_MESSAGE_INTERFACE_VERSION` / `SET_MESSAGE_EXT` | 可选 | 不实现时分别返回 false / 0，core 使用旧 `SET_MESSAGE`；若返回 1 则必须同时支持 `SET_MESSAGE_EXT` |
| 通用 | `GET_LANGUAGE` | 推荐 | 返回宿主/系统语言，供 core 本地化消息与选项 |
| 通用 | `GET_LIBRETRO_PATH` | 推荐 | 返回 core 动态库绝对路径 |
| 通用 | `SET_PERFORMANCE_LEVEL`、`SET_SUPPORT_NO_GAME` | 可选 | v1 不支持无内容启动，返回 false；core 不会以 NULL 调用 `retro_load_game` |
| 目录 | `GET_SAVE_DIRECTORY` | 必须 | `<data>/cores/<id>/saves/<content_hash>/`，指向真实可写 UTF-8 目录 |
| 目录 | `GET_SYSTEM_DIRECTORY` | 必须 | `<data>/system/<id>/`（BIOS、字体、公共资源） |
| 目录 | `GET_CORE_ASSETS_DIRECTORY` | 必须 | `<data>/assets/<id>/` |
| Core options | `GET_VARIABLE` / `SET_VARIABLES` | 必须 | libretro core options v0（旧版，SharpME 使用）；`GET_VARIABLE` 在宿主支持该 call 时始终返回 true，key 未命中的 `value` 为 NULL |
| Core options | `GET_VARIABLE_UPDATE` | 必须 | 前端修改过任一 core option 后返回 true（直到 core 重新读取），core 随后以 `GET_VARIABLE` 取新值 |
| Core options | `GET_CORE_OPTIONS_VERSION` | 必须 | 返回宿主支持的最高版本（2） |
| Core options | `SET_CORE_OPTIONS_V2` / `SET_CORE_OPTIONS_V2_INTL` | 必须 | 当前首选的 core options v2 注册接口 |
| Core options | `SET_CORE_OPTIONS` / `SET_CORE_OPTIONS_INTL` | 必须 | core options v1 兼容 |
| Core options | `SET_CORE_OPTIONS_DISPLAY`、`SET_CORE_OPTIONS_UPDATE_DISPLAY_CALLBACK`、`SET_VARIABLE` | 可选 | 动态显示/隐藏与 core 侧强制设值；返回 false 时 core 忽略 |
| 视频/几何 | `GET_CAN_DUPE` | 必须 | 返回 true：允许 core 以 `video_refresh(NULL)` 复制上一帧 |
| 视频/几何 | `SET_GEOMETRY` | 必须 | 运行中更新视口/宽高比，须在常量时间完成 |
| 视频/几何 | `SET_SYSTEM_AV_INFO` | 推荐 | 运行中更新 av_info；支持时须能安全重初始化音视频输出 |
| 视频/几何 | `SET_ROTATION` | 可选 | 返回 false 时由 core 自行输出旋转后的画面，宿主仍按 aspect 布局 |
| 视频/几何 | `SET_HW_RENDER`、`GET_PREFERRED_HW_RENDER`、`GET_HW_RENDER_INTERFACE` | 可选 | v1 仅软件渲染：`SET_HW_RENDER` 返回 false，要求 core 回退软件渲染；依赖硬件渲染的 core 不在 v1 支持范围 |
| 输入 | `SET_KEYBOARD_CALLBACK` | 必须 | 宿主提供键盘时必须接受并保存 `retro_keyboard_callback`，按 `retro_keyboard_event_t` 派发 keycode / UTF-32 字符 / 修饰键（见 §4.5） |
| 输入 | `GET_INPUT_DEVICE_CAPABILITIES` | 推荐 | 返回宿主支持设备位掩码（至少 `1 << RETRO_DEVICE_JOYPAD`，含键盘时加 `KEYBOARD`） |
| 输入 | `GET_INPUT_BITMASKS` | 可选 | 返回 false 时 core 逐键查询；若返回 true 必须实现 `RETRO_DEVICE_ID_JOYPAD_MASK` |
| 输入 | `SET_CONTROLLER_INFO`、`SET_SUBSYSTEM_INFO` | 可选 | v1 可返回 false，core 使用默认 JOYPAD / 普通 `retro_load_game` |
| 内容 | `SET_CONTENT_INFO_OVERRIDE` / `GET_GAME_INFO_EXT` | 可选 | v1 返回 false，按 `retro_game_info` 基础字段加载（见 §4.6） |
| 快进 | `GET_FASTFORWARDING` | 推荐（提供快进时） | 快进期间返回 true；退出后返回 false |
| 快进 | `SET_FASTFORWARDING_OVERRIDE` | 可选 | 支持时遵守 core 对快进开关、通知与静音的要求；不支持返回 false |
| 其他 | `SET_SERIALIZATION_QUIRKS`、`GET_SAVESTATE_CONTEXT`、`SET_MEMORY_MAPS`、`GET_AUDIO_VIDEO_ENABLE`、`SET_AUDIO_CALLBACK`、`SET_FRAME_TIME_CALLBACK`、`SET_AUDIO_BUFFER_STATUS_CALLBACK`、`SET_MINIMUM_AUDIO_LATENCY` 等 | 可选 | v1 返回 false；core 应能降级到普通 `retro_run` 驱动与 `audio_sample(_batch)` |

> **扩展规则**：Symbian/MRP 等未来 core 需要震动、LED、传感器、摄像头、定位、网络等额外能力时，优先使用 libretro 对应的标准环境接口；v1 未实现的返回 `false` 让 core 降级。确实没有 libretro 标准等价物的私有扩展只能使用私有命名空间，并单独标注为非标准，不得混入本节的通用契约。

### 4.3 视频与像素格式

- **像素格式由 core 通过 `SET_PIXEL_FORMAT` 请求**：默认格式是 `RETRO_PIXEL_FORMAT_0RGB1555`（未调用 `SET_PIXEL_FORMAT` 时生效）。宿主必须支持 `0RGB1555`、`RGB565`、`XRGB8888`；core 请求时宿主支持则返回 true，不支持则返回 false，由 core 决定回退或中止加载。
- **XRGB8888 为首选工作格式**：SharpME 只请求 `XRGB8888` 并 240×320 零拷贝直送；宿主必须接受该格式，拒绝会导致 SharpME `retro_load_game()` 返回 false。
- **SDL3 关键坑**：libretro 的 XRGB8888 为 native endian，最高字节是 `X`（忽略，不保证为 0）。用 `SDL_PIXELFORMAT_ARGB8888` 创建纹理时必须关闭 alpha 混合（`SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_NONE)`），否则整幅画面可能被当成透明；或上传前把高字节置 `0xFF`。
- **逐帧参数**：`retro_video_refresh(data, width, height, pitch)` 必须以每次传入的 `width` / `height` / `pitch` 为准，不得写死 `240×320` 或 `pitch=960`；`pitch` 单位为字节，可大于 `width × bytes_per_pixel`。
- **帧复制**：仅当宿主对 `GET_CAN_DUPE` 返回 true 时，core 才可能传入 `data == NULL` 表示复用上一帧纹理。宿主不得主动以 NULL 调 core 回调。
- **几何与横竖屏**：初始值取 `retro_get_system_av_info().geometry`。`aspect_ratio <= 0` 时按 `base_width / base_height` 计算；`max_width` / `max_height` 为上限。运行中 core 可通过 `SET_GEOMETRY`（以及 `SET_SYSTEM_AV_INFO`）变更几何，宿主必须重新计算视口与布局；若实现 `SET_ROTATION`，按其要求额外旋转显示。
- 缩放策略：默认**整数倍 + 最近邻**，保持功能机小屏（128×128 / 176×220 / 240×320）像素锐利；可选双线性、CRT/点阵滤镜。
- 竖屏游戏在 Android 手机全屏居中显示，虚拟键盘布局在画面下方或两侧（见 §5.3）。
- v1 不实现硬件渲染；`SET_HW_RENDER` 返回 false 后 core 必须回退软件帧，无法回退的 core 视为不兼容。

### 4.4 音频

- 宿主必须同时设置 `retro_audio_sample` 与 `retro_audio_sample_batch` 两个回调；core 只会使用其中一个。采样格式为 native endian `int16_t` 交错立体声，采样率取 `av_info.timing.sample_rate`（SharpME 为 22050 Hz）。
- `retro_audio_sample_batch(data, frames)` 的返回值是宿主实际处理/接收的帧数，应如实返回；核心通常忽略返回值。
- 宿主用 `SDL_AudioStream` 接收 core 格式的采样，转换/重采样到设备实际格式（Android AAudio 常为 48000 Hz float），Android 目标缓冲延迟 ≤ 15 ms（工程目标，非协议要求）。
- core 可能在一帧内多次调用音频回调，也可能不调用；音频流随 core 会话创建/销毁。暂停时清空缓冲，避免恢复后爆音或延迟堆积。
- 快进时宿主丢弃/静音音频并如实回答 `GET_FASTFORWARDING`；切后台时暂停输出并可清空缓冲。

### 4.5 输入与能力探测

- 输入回调关系：宿主注册 `retro_set_input_poll` 与 `retro_set_input_state`；core 在每次 `retro_run()` 内至少调用一次 `input_poll`，再调用 `input_state` 查询按键。`input_poll` 用于刷新宿主按键快照，`input_state` 返回快照值。宿主不得直接调用这两个名字。
- **设备类型**：默认所有端口为 `RETRO_DEVICE_JOYPAD`；用户切换设备时宿主调用 `retro_set_controller_port_device(port, device)`。`SET_INPUT_DESCRIPTORS` 用于手柄映射屏与虚拟键盘提示；若 core 支持 `SET_CONTROLLER_INFO`，宿主可据此提供设备选择。
- 宿主向 core 提供 RetroPad（port 0）+ 可选 `RETRO_DEVICE_KEYBOARD`。键盘支持必须覆盖两条标准路径：
  - 轮询：`input_state(port, RETRO_DEVICE_KEYBOARD, 0, RETROK_*)` 返回当前按键状态；
  - 事件：core 通过 `SET_KEYBOARD_CALLBACK` 注册回调后，宿主对按下/抬起调用 `keyboard_event(down, keycode, character, key_modifiers)`，字符为 UTF-32，修饰键为 `RETROKMOD_*` 位掩码。
- 默认开启 RetroPad、按需开启键盘，避免同一物理/虚拟按键同时以 RetroPad 与键盘事件重复发键（SharpME 以 `sharpme_keyboard=disabled` 为默认策略；见 §4.7）。
- core 自行完成按键边沿检测（SharpME 即如此），宿主只需保证 `input_poll` 后快照在一帧内稳定。
- 能力探测（均在 `retro_load_game()` 成功后进行）决定 UI 功能开关：
  - `retro_serialize_size() > 0` → 开放即时存档/读档；`retro_serialize()` / `retro_unserialize()` 仍可能失败，必须检查返回值；返回 0 则隐藏（SharpME v1 返回 0）；
  - `retro_get_memory_data(id)` + `retro_get_memory_size(id)` → 按内存类型开放查看/备份，其中 `RETRO_MEMORY_SAVE_RAM` 参与标准持久化（见 §4.6）；
  - `av_info.timing.fps > 0` 且 `sample_rate > 0` → 显示帧率与配置音频输出。
- core option 设置页由运行时注册的 `SET_VARIABLES` / `SET_CORE_OPTIONS*` schema 生成，按 core + 按游戏两级持久化，并通过 `GET_VARIABLE_UPDATE` / `GET_VARIABLE` 让 core 感知变更；不依赖 `.info`。

### 4.6 存档与内容路径

**内容加载（通用规则）**

- `need_fullpath=true`：`retro_game_info.path` 必须是有效、UTF-8 编码的真实文件路径；`data` / `size` 无效。若同时 `block_extract=true`，宿主不得把内容当作归档解包。
- `need_fullpath=false`：宿主必须把内容读入内存，提供有效的 `data` / `size`；`path` 可为 NULL（建议仍填真实路径）。缓冲区至少有效到 `retro_load_game()` 返回；若通过 `SET_CONTENT_INFO_OVERRIDE` 约定 `persistent_data=true`（v1 不支持该 override），则需有效到 `retro_deinit()` 返回。
- `block_extract=false` 时前端可按自身能力处理归档，但 `block_extract=true` 时必须原样交给 core。
- SharpME 声明 `need_fullpath=true`、`block_extract=true`：宿主必须把 `.jar` 放到 core 可读的真实文件系统路径，不得把 `.jar` 解包后传入。
- 仅当 core 通过 `SET_SUPPORT_NO_GAME` 声明支持无内容启动时，宿主才可以用 `retro_load_game(NULL)` 启动；v1 Fonetro 不启用无内容 core。

**存档（两种 libretro 模型并存）**

- **标准内存型 SAVE_RAM（所有 core 的宿主责任）**：在 `retro_load_game()` 成功后、首次 `retro_run()` 前，宿主读取 `retro_get_memory_data(RETRO_MEMORY_SAVE_RAM)` / `retro_get_memory_size(RETRO_MEMORY_SAVE_RAM)`，将对应 `.srm` 写入该缓冲；在卸载、切后台或退出前把缓冲回写到 `<save_dir>/<content>.srm`。`RETRO_MEMORY_RTC` 等可按同样方式处理。SharpME 的这两个函数返回 NULL/0，不参与此模型。
- **core 自管理存档（GET_SAVE_DIRECTORY）**：core 可直接在宿主返回的 save directory 中写入文件（复杂存档、沙箱或文件型存档）。宿主返回每 core / 每内容的独立目录 `<data>/cores/<id>/saves/<content_hash>/`，不要假设 core 的文件名布局，导出/导入时归档整个目录。
- SharpME 在该目录下再建 `SharpME/<jar名>_<hash>/`，其中直接存放 RMS 记录（如 `BS001.rms`）与 JSR-75 `files/` 沙箱，因此实际完整路径为 `<data>/cores/<id>/saves/<content_hash>/SharpME/<jar名>_<hash>/`；宿主导出/清理必须按实际子目录处理，不能假设 `<save_dir>/rms/`。
- **即时存档**：`state/` 仅在 `retro_serialize_size() > 0` 时使用；每次保存前重新查询大小并检查 `retro_serialize()` 返回值，读取前检查 `retro_unserialize()` 返回值。
- `screenshot/` 为宿主截图。

### 4.7 SharpME 接入清单（对齐当前实现）

参考 SharpME 项目的 `docs/retroarch-libretro-plan.md`、`src/shell/libretro/libretro.c` 与 `publish-libretro.ps1`：

| 项 | SharpME 现状 | Fonetro 对应做法 |
|---|---|---|
| 产物 | `sharpme_libretro.dll` / `.so` + `sharpme_libretro.info` | 复制到 `cores/` 或 Android `jniLibs/<abi>/` 即被自动发现 |
| 内容 | `.jar`，`need_fullpath=true`，`block_extract=true` | 传真实路径，不做 zip 解压 |
| 视频 | 只请求 `XRGB8888`（拒绝即加载失败）；240×320，pitch 960，aspect 3:4 | 宿主接受 `XRGB8888`；`SDL_BLENDMODE_NONE` + 整数缩放；按帧参数取 width/height/pitch |
| 音频 | 22050 Hz 单声道混音 → s16 立体声；优先 `audio_sample_batch`，无 batch 回调时回退 `audio_sample` | 两个回调都注册；`SDL_AudioStream` 22050 → 设备采样率 |
| 输入 | RetroPad 轮询 + 可选键盘轮询（`input_state(RETRO_DEVICE_KEYBOARD)`）；**未注册** `SET_KEYBOARD_CALLBACK`；`A=Fire`、`B='5'`、`X/Y` 软键、`L/R='*'/'#'` | 虚拟键盘映射到 RetroPad 按钮或 `RETRO_DEVICE_KEYBOARD` 键码；提供键盘轮询状态以支持文本输入；通用 core 的 `SET_KEYBOARD_CALLBACK` 另行实现 |
| Core options | 在 `retro_set_environment` 内以旧版 `SET_VARIABLES` 注册；`sharpme_dpad / sharpme_softkeys / sharpme_keyboard / sharpme_midlet / sharpme_fps / sharpme_clock / sharpme_http / sharpme_font`；读取发生在 `retro_load_game`；不调用 `GET_VARIABLE_UPDATE` | 宿主从 `retro_set_environment` 起即可捕获变量；设置页暴露这些选项；通用 core 支持 v2/v1 与运行时更新。SharpME 的 fps/midlet/clock 等变更需重载会话生效 |
| AV 信息 | `retro_get_system_av_info` 的 fps 取自已加载会话；加载前调用返回默认 60 | 仅在 `retro_load_game` 成功后读取 `av_info` |
| 存档 | `retro_get_memory_data/size` 返回 NULL/0；在 `<SAVE_DIRECTORY>/SharpME/<jar名>_<hash>/` 自管 RMS（如 `BS001.rms`）与 `files/`；不支持即时存档 | 不启用标准 SAVE_RAM 写回；隐藏即时存档入口；备份整个宿主返回的 save dir（实际包含两层 per-game 目录） |
| 生命周期 | MIDlet 结束/帧失败时先 `SET_MESSAGE` 再 `SHUTDOWN`；`retro_reset` 以原路径重建会话 | SHUTDOWN 延迟到 `retro_run()` 返回后卸载；`retro_reset` 同步重建会话 |
| 线程 | guest 主线程绑定 `retro_load_game` 调用线程 | 专用 core 线程，所有 core 导出函数与音视频/输入回调同线程 |
| 回归参考 | `tests/libretro_host.c` 已有无头 host（dlopen/LoadLibrary + 环境回调 + 帧 hash） | 作为 Fonetro host 最小实现的起点参考；注意按 §3.2 标准时序实现 |

---

## 5. Android 第一优先设计

- **系统版本基线**：最低支持 **Android 11（API 30）**，targetSdk/compileSdk 36，ABI `arm64-v8a`；SDL3 官方 Android 入口为 `org.libsdl.app.SDLActivity`（Java 胶水）+ AAudio，Kotlin 侧仅做薄桥接（`FonetroActivity`）。

### 5.1 打包与 Core 加载

- Android 主模块产出 `libfonetro.so`（C++ 宿主），各 core 以 `lib<id>_libretro.so` 放进 `android/app/src/main/jniLibs/arm64-v8a/`；Gradle 通过 `android/app/build.gradle` 调用同一根 `CMakeLists.txt`（NDK + CMake）。
- **Android 10+ 的 W^X 限制**：应用私有可写目录下 `dlopen` 动态库受限，因此 core 必须随 APK 打包到 `jniLibs/<abi>/`，由系统解压到只读 `nativeLibraryDir` 后加载；不支持运行时从下载目录直接加载 core。
- 首批 ABI 仅 `arm64-v8a`；桌面 Linux 覆盖 x64/arm64，Windows 覆盖 x64。
- core 与宿主必须同 ABI、同架构，加载前校验 `dlopen` 错误并给出可读提示。

### 5.2 内容导入（SAF + 私有目录）

Android 分区存储下不能任意扫描 `/sdcard` 或长期持有 `content://` 权限：

1. 宿主通过极薄 Kotlin 桥接调用系统文件选择器（SAF），让用户选择 `.jar`/`.jad`/`.mrp` 等；
2. 将选择的流复制到应用私有 `files/imported/<hash>/<name>`；
3. 游戏库索引该私有路径，启动 core 时把该真实路径传给 `retro_load_game`；
4. 可选：支持 OTG/U 盘与「分享到 Fonetro」入口（ACTION_SEND），同样落到私有目录。

游戏库索引持久化在 `<data>/library.json`（version 1）：`sources`（directory / file_import / saf_uri 来源）+ `games`（`id`=`content_hash`、`name`、`extension`、`path`、`core_id`、`icon`、`source`、`added_at`、`last_played_at`）。选择 JSON 而非 SQLite：库规模小、UI 需整表加载，JSON 在 Windows/Linux/Android NDK 上零第三方依赖、可读且可整文件原子替换；读写全部封装在 `GameLibrary`，以后可无痛替换为 SQLite。库数据只回答“有哪些游戏”，按键/核心选项/存档仍由 `core_id + content_hash` 关联的独立配置与存档目录管理。

### 5.3 虚拟功能机键盘（第一优先级体验）

这是 Fonetro 相对通用 Retro 前端的核心差异化。虚拟键盘由宿主自绘在 SDL3 渲染层，**不画进 core 的 surface**（保持 core 输出纯净、不破坏其 golden/确定性）：

- **按键面**：`0-9`、`*`、`#`、左/右软键、五向键（上下左右 + 中键）、音量/接听等可配置扩展键；
- **布局**：竖屏（240×320 类）画面居中，虚拟键盘置于下方与两侧；横屏（320×240 类）自动切换横屏布局；提供几套预设（经典直板、智能机、紧凑）+ 自定义拖拽编辑与透明度/缩放/震动反馈；
- **映射**：虚拟键 → RetroPad 标准按钮或 `RETRO_DEVICE_KEYBOARD` 键码，并可由 core option（如 `sharpme_dpad=numbers`、`sharpme_softkeys=xy` 或 `lr`）切换语义；支持每游戏独立键位配置。
  - 键盘输入遵循 libretro 两条标准路径：对轮询型 core 提供 `input_state(RETRO_DEVICE_KEYBOARD, RETROK_*)` 状态（SharpME 属于此类），对注册了 `SET_KEYBOARD_CALLBACK` 的 core 派发 `retro_keyboard_event_t` 事件（keycode / UTF-32 字符 / `RETROKMOD_*`）；同一按键不得同时以 RetroPad 与键盘事件重复注入；
- **物理输入**：蓝牙手柄、OTG 键盘与虚拟键盘合并到同一个 `InputRouter`，避免双发；手柄可映射全部数字键与软键。

### 5.4 生命周期与性能

- 切后台：停帧循环、暂停/清空音频、回写标准 SAVE_RAM，并触发 core 自管存档落盘（如 SharpME 的 RMS）；长时间后台或被系统回收前尽量保证存档已落盘。
- 回前台：直接恢复画面，不追帧；屏幕旋转时重算布局而不重启 core。
- 性能预算：中端 arm64 设备上 240×320 内容整数缩放到全屏 + 60 fps 稳定；音频使用 AAudio 低延迟路径；core 线程避免每帧堆分配。

---

## 6. 跨平台差异与构建

| 维度 | Android | Linux (x64/arm64) | Windows (x64) |
|---|---|---|---|
| 图形 | SDL3 video（GameActivity） | SDL3（KMSDRM / X11 / Wayland） | SDL3（D3D11 / OpenGL） |
| 音频 | AAudio（SDL3） | ALSA / PipeWire（SDL3） | WASAPI（SDL3） |
| 输入 | 触摸虚拟键盘 + 手柄/OTG | 键鼠 + 手柄 + 虚拟键盘 | 键鼠 + 手柄 + 虚拟键盘 |
| Core 后缀 | `lib<id>_libretro.so` | `<id>_libretro.so` | `<id>_libretro.dll` |
| Core 目录 | APK `jniLibs/<abi>/` | `<share>/fonetro/cores/` 或相对 `cores/` | 程序目录 `cores/` |
| 数据目录 | `Context.getFilesDir()` | `$XDG_DATA_HOME/fonetro` | `%APPDATA%\Fonetro` |
| 原生桥接 | Kotlin SAF/权限（薄层） | 无 | 无 |

构建命令草案（桌面）：

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

Android 由 `android/` 下 Gradle 工程调用同一根 `CMakeLists.txt`，通过 `-DANDROID_ABI=arm64-v8a` 交叉编译。

---

## 7. UI / UX 骨架

- **主界面**：游戏库（按 core / 扩展名筛选、封面、最近游玩）、导入游戏、Core 管理、虚拟键盘编辑器、存档备份、全局设置。
- **启动流程**：选择游戏 → 按扩展名/用户指定匹配 core → 读取 per-game 配置 → 加载 core 并进入全屏游戏。
- **游戏内覆盖层**：唤出暂停菜单（继续 / 快进 / 按键布局 / 核心选项 / 存档管理 / 截图 / 退出），覆盖层与游戏画面同上下文渲染，切换无黑屏。

---

## 8. 里程碑

| 阶段 | 目标 | 验收 |
|---|---|---|
| M0 | 最小宿主骨架 + dummy test core | `dlopen`/`LoadLibrary` 加载 → `retro_run()` → SDL3 出帧出声；三端均跑通 |
| M1 | 接入 SharpME core | Windows/Linux 宿主加载 `sharpme_libretro.dll/.so` 跑真实 `.jar`，画面/按键/音频/RMS 正常 |
| M2 | Android 优先体验 | APK 打包、SAF 导入、虚拟功能机键盘、后台生命周期、AAudio 低延迟 |
| M3 | 多 core 扩展 | 第二个 core（如 MRP）按同一契约接入，宿主零改动；游戏库与存档管理完善 |
| M4 | 打磨与发布 | 性能/功耗调优、按键预设与自定义、自动化回归、三端发布流程 |

---

## 9. 风险与待定项

1. **SDL3 vs SDL2**：方案选 SDL3（Android GameActivity/AAudio 体验更好）；若某个 core 或第三方库绑定 SDL2，需注意 SDL3 与 SDL2 可共存但不可混用窗口。
2. **UI 库**：Nuklear 轻量、易嵌入但移动端触控细节需打磨；若菜单复杂度上升，可评估 RmlUi。
3. **MRP 等后续 core**：引擎运行时来源与授权尚未确定；Fonetro 只规定契约，不负责实现。
4. **Android 10+ 动态库加载限制**：core 必须随 APK 打包，不能做「运行时下载 core 即插即用」；如需可扩展 core 分发，需设计配套插件包方案（受平台政策约束）。
5. **core 线程与暂停兼容性**：不同 core 对 `retro_run` 停顿的容忍度不同（如墙钟模式 guest 线程仍跑），宿主需在 core 配置说明中标注并优先推荐 frame-clock 模式。
