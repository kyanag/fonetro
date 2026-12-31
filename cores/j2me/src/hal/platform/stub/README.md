# stub profile（不是平台）

这是一个 **headless / no-op 构建配置**，不是操作系统平台，也不用于产品。

- `thread.c`：单线程兜底。`sm_os_thread_create()` 返回 false，mutex/cond 是 no-op；
  guest `Thread.start()` 不可用。只用于既没有 Win32 也没有 POSIX/FreeRTOS 的构建；
  Linux/macOS 用 `../posix/thread.c`。
- `display.c`：不创建窗口；`SmHalDisplay.init()` 返回 false，`--window` 不可用。
  输入源同样不启动。
- `audio.c`：只实现 `SmHalAudio` 的空设备（`init` 返回 false，`write` 按时长睡眠）；
  真正的混音泵在 `src/shell/common/audio_pump.c`，所以不会在 stub 后端里混音。
- 工厂/事件泵在 `src/shell/stub/shell.c`：实现 `sm_shell_create()` / `sm_shell_pump()`，
  把上述空后端装进 `SmHal`；`sm_shell_pump()` 永远返回 true。

真实平台服务适配器在 `../win32/`、`../posix/`、`../android/`、`../esp32/`；对应的软件壳在
`src/shell/<os>/`。
