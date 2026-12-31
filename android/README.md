# Fonetro Android（T2.1 骨架）

Android 第一优先目标，**最低支持 Android 11（API 30）**，ABI `arm64-v8a`。

## 结构

```
android/
  settings.gradle / build.gradle / gradle.properties
  gradlew / gradlew.bat / gradle/wrapper/     Gradle 8.10.2 wrapper
  app/
    build.gradle                              AGP 8.7.3, prefab, CMake -> ../../CMakeLists.txt
    libs/SDL3-3.4.22.aar                      官方 SDL3 AAR（Java 胶水 + prefab SDL3::SDL3）
    src/main/AndroidManifest.xml               minSdk 30 / targetSdk 36 / extractNativeLibs
    src/main/java/com/fonetro/app/FonetroActivity.kt
    src/main/jniLibs/arm64-v8a/               第三方 lib<id>_libretro.so 放置目录（内置 core 由 CMake 从 cores/ 构建）
    src/main/assets/cores/                    随包 core 的 *.info（启动时复制到 files/core-info/）
    src/main/assets/mrp/                MRP 运行时资源（启动时释放到 files/system/mrp/）
```

`FonetroActivity` 继承 SDL3 的 `org.libsdl.app.SDLActivity`，指定加载 `libfonetro.so` 并调用其导出的 `SDL_main()`，同时把 `--cores-dir <nativeLibraryDir>` 与 `--data <filesDir>` 传给宿主：core 从只读系统解压目录加载，库/配置/存档写在应用私有目录，符合 Android 11 的 W^X 与分区存储约束。

## 环境要求

- JDK 17
- Android SDK Platform 36 + Build Tools + Platform Tools + CMake 3.22.1
- Android NDK `28.2.13676358`
- 设置 `ANDROID_HOME` 与 `ANDROID_NDK_HOME`（`scripts/regression-android.sh` 会检查）

## 构建与安装

内置的 `mrp_libretro`、`j2me_libretro` 会由 Gradle 调用的根 CMake 自动从仓库 `cores/mrp`、`cores/j2me` 构建并打进 APK，无需手动放 `.so`；若要加入第三方 libretro v1 core，可将其放进 `app/src/main/jniLibs/arm64-v8a/`。然后：

```powershell
cd android
.\gradlew.bat assembleDebug testDebugUnitTest
.\gradlew.bat installDebug
```
```sh
cd android
./gradlew assembleDebug testDebugUnitTest
./gradlew installDebug
```

仓库根目录一键回归（POSIX shell）：

```sh
./scripts/regression-android.sh
```

CMake 使用根 `CMakeLists.txt`（`ANDROID` 下编译 `libfonetro.so` 以及 `cores/mrp`、`cores/j2me` 两个独立目标 `libmrp_libretro.so`、`libj2me_libretro.so`，不构建主机 CTest 目标），输出位于 `app/build/jniLibs/arm64-v8a/`（AGP 的 CMake 输出目录），由 AGP 与 `jniLibs/` 中的第三方 core 一起打进 APK 的 `lib/arm64-v8a/`。

## 依赖溯源与当前边界

- `app/libs/SDL3-3.4.22.aar` 提取自 SDL3 官方 `SDL3-devel-3.4.22-android.zip`，SHA-256 `92f75710f7456e87792dd74503f5d32807cfa7bde3d58af53114cd9e53c0468a`（zlib 许可）。
- 中文界面使用随 APK 打包的 `app/src/main/assets/fonts/NotoSansSC-VF.ttf`（通过 `SDL_IOFromFile(AAssetManager)` 加载，路径 `fonts/NotoSansSC-VF.ttf`）；Android 系统 `.ttc`/CFF 字体不被 ImGui 1.92 内置 stb_truetype 支持，`UiLayer` 会在加载前校验 sfnt TrueType 表并跳过不兼容候选。
- PNG 封面需要额外的 `SDL3_image` Android 库；未接入时仅系统 BMP/兜底像素图标可用。
- **已自带 Fonetro.MRP 与 Fonetro.J2ME core（源码在 `cores/mrp`、`cores/j2me`）**：`libmrp_libretro.so`（arm64-v8a，GPL-3.0）与 `libj2me_libretro.so`（arm64-v8a，MIT）由 NDK 随 APK 从源码构建打包；`assets/cores/libmrp_libretro.info`、`assets/cores/libj2me_libretro.info` 在启动时复制到 `files/core-info/`（`nativeLibraryDir` 只读，不能放 `.info`），`assets/mrp/`（`cfunction.ext`、`mythroad/system/gb16.uc2`）在启动时释放到 `files/system/mrp/`。真机已验证：MRP Tab 自动出现，导入 `tetris.mrp` 后成功加载并渲染。
- **T2.2 已实现并真机验证**：库界面 `ADD GAME`/`RESCAN` 经 JNI 调 `FonetroActivity.requestGameImport()` 打开 SAF 多选；`FonetroImport` 边复制边算 FNV-1a 64（与宿主 `GameLibrary::hash_content` 一致）落盘到 `files/imported/<hash>/<name>`，再经 `nativeOnGamesImported()` 通知宿主重扫；另支持 `ACTION_SEND`/`ACTION_SEND_MULTIPLE`「分享到 Fonetro」。
- **T2.4 后台生命周期与性能已实现并真机验证**：宿主用 `SDL_AddEventWatch` 处理 `WILL/DID_ENTER_BACKGROUND` / `WILL/DID_ENTER_FOREGROUND`。切后台时暂停 core（停帧）、同步回写标准 SAVE_RAM 到 `.srm`、对 core 自管存档目录 `fsync`、清空音频缓冲并静音（SDL 的 AAudio 后端在阻塞暂停时自动暂停/恢复设备）；回前台重算布局、恢复音频，仅当后台前在运行才恢复 core，`CoreThread` 重置帧时钟因此不追帧；后台前已暂停（F7/菜单）则保持暂停。宿主日志在 Android 经 `SDL_Log` 进入 logcat（tag `SDL/APP`）。
- **性能/诊断**：`setup_audio()` 使用 AAudio 设备原生格式 + `SDL_AudioStream` 重采样，`SDL_HINT_ANDROID_LOW_LATENCY_AUDIO=1` 请求 AAudio low-latency 模式（`[audio] driver=AAudio ... low_latency=1`）；debug 构建自动附加 `--perf-log`，游戏中每秒输出 `[perf] fps=.. frames=.. game=WxH scale=N window=WxH`。debug 构建还可通过 `adb shell am start -n com.fonetro.app/.FonetroActivity --es fonetro_core <id> --es fonetro_content <绝对路径>` 直接启动某个会话（仅 `FLAG_DEBUGGABLE` 生效）。
- 运行时下载 core 在 Android 10+ 受 W^X 禁止，不支持。

## 本机构建实测（2026-12-29 / 2026-12-30）

- 环境：Scoop `android-clt` SDK + NDK `28.2.13676358`、JDK 21（Temurin）、Gradle 8.10.2 wrapper；Gradle 自动补齐 Build-Tools 34、Platform 36、Platform-Tools 37.0.3、CMake 3.22.1。
- `.\gradlew.bat assembleDebug testDebugUnitTest` BUILD SUCCESSFUL（含 `FonetroImportTest` 3/3）；`app/build/outputs/apk/debug/app-debug.apk` 含 `lib/arm64-v8a/libfonetro.so`、`libSDL3.so`、`libc++_shared.so`、`libmrp_libretro.so`、`libj2me_libretro.so` 与 DEX（内置 core 已随 APK）；`llvm-nm` 与 `javap` 核对 `Java_com_fonetro_app_FonetroActivity_nativeOnGamesImported` 签名一致。
- 真机（Xiaomi 24129PN74C / Android 17 / arm64-v8a）：库界面中文字体与中文游戏名渲染正常；MRP Tab 自动出现，导入 `tetris.mrp` 后成功加载并渲染（240×320 整数 5× 缩放 1200×1600，`[perf] fps≈60`）；`--perf-log` 下切 HOME 后台输出 `[lifecycle] background in_game=1 resume_on_foreground=1 sram=ok core_saves=ok`（后台期间进程 CPU 0%、帧计数不再增长），回前台 `resumed=1` 且首个 1 s 窗口 58 帧（不追帧）；F7 暂停后切后台保持暂停；临时交叉编译 `lifecycle_libretro.so` 验证 `.srm` 与 core 自管 `core_save.bin` 在后台瞬间同为同一帧（测试 core 与测试文件验证后已从 APK/设备清理）。
- `AndroidManifest.xml` 已移除 API 36 不接受的 `configChanges="configuration"` 标志；`extractNativeLibs` 迁至 `app/build.gradle` 的 `packagingOptions.jniLibs.useLegacyPackaging = true`，保留 W^X 下从只读 `nativeLibraryDir` 扫描 core 的语义。
- 音频：`[audio] driver=AAudio src=44100Hz s16/stereo dst=44100Hz SDL_AUDIO_S16LE/2ch low_latency=1`，SDL 输出 `Low latency audio enabled`。
- 真机（Xiaomi 24129PN74C / Android 17 / arm64-v8a）：`adb install -r` 启动稳定，中文字体与中文游戏名渲染正常；`ADD GAME` → SAF 选中 `导入测试.dummy` → 落盘 `files/imported/a2aad1d88c2e48de/导入测试.dummy` → `library.json` 自动更新闭环通过（测试 core 与测试文件已清理）。
- MIUI/HyperOS 的 `adb install` 需要开启开发者选项「USB 安装」并将 USB 模式切到「传输文件 (MTP)」，否则报 `INSTALL_FAILED_USER_RESTRICTED`。
