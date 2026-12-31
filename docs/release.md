# Fonetro 桌面发布与可复现构建（T4.2）

> 范围：Windows x64、Linux x64/arm64 的构建、回归与便携包产出。
> Android APK/AAB 发布基于 `android/` 工程（最低 Android 11 / API 30，见 `android/README.md`）；本机 SDK/NDK 下 `assembleDebug testDebugUnitTest` 已通过（JVM 单测 3/3），宿主 `libfonetro.so` 已进 `app-debug.apk`，T2.2 SAF 导入已在真机跑通闭环（中文名文件落到 `files/imported/<hash>/<name>` 并写入 `library.json`）。真实 core 打包待续；Android 回归入口为 `scripts/regression-android.sh`（MIUI/HyperOS 需开启「USB 安装」并切 MTP）。

## 1. 工具链与依赖

| 项 | 版本 / 来源 | 说明 |
|---|---|---|
| CMake | ≥ 3.20（建议 3.22+，CTest `ENVIRONMENT_MODIFICATION`） | 生成 Ninja 构建图 |
| 编译器 | C++20 + C11（MSVC/MinGW/GCC/Clang） | 宿主 C++20，core 契约 C11 |
| SDL3 | vcpkg `sdl3 "sdl3-image[png]"` / 发行版 `libsdl3-dev` | 缺失时仅构建无头目标（`FONETRO_ENABLE_SDL3=OFF`） |
| Dear ImGui | **1.92.8**，源码内置 `third_party/imgui`（MIT） | 随项目源码编译，不依赖外部 imgui，避免 ABI 不一致 |
| 中文字体 | `assets/fonts/NotoSansSC-VF.ttf`（OFL-1.1） | 随包分发；亦可由 `data/fonts` 或 `--font` 覆盖 |

发布包同时捆绑从源码构建的 **Fonetro.MRP（`mrp_libretro`，GPL-3.0）** 与 **Fonetro.J2ME（`j2me_libretro`，MIT）** core：桌面由 `cmake --install` 从 `cores/mrp`、`cores/j2me` 目标安装到 `cores/`（附 `mrp_libretro.info`、`j2me_libretro.info`、`LICENSE.mrp.txt`、`LICENSE.j2me.txt`）；Android APK 通过同一 CMake 工程由 NDK 编出 `libmrp_libretro.so`、`libj2me_libretro.so` 并打包。MRP 运行时资源 `cfunction.ext` / `gb16.uc2` 放在 `assets/mrp/` 并在启动时自动释放到 `<data>/system/mrp/`。用户仍可向 `cores/` 放入额外的 `*_libretro.dll/.so`（及可选 `.info`）。

## 2. 可复现性约定

构建与打包满足：相同源码 + 相同工具链/依赖版本 + 相同构建类型 ⇒ 逐字节相同的发布归档。

- 源码不嵌入 `__DATE__` / `__TIME__`、绝对路径或构建机标识；`BUILD_INFO.txt` 只记录版本、平台/架构、构建类型与启用的可选特性。
- `cmake --install` 使用固定相对布局，不复制本机临时文件。
- 归档条目按相对路径排序、统一分隔符 `/`、固定修改时间（`1980-01-01T00:00:00Z`，即 `SOURCE_DATE_EPOCH=315532800`）、固定属主 `0:0`，ZIP 不写入本地时区、tar 用 `gzip -n` 不写 gzip 时间戳。
- 每次打包另产出 `out/release/SHA256SUMS.txt`（按文件名排序）用于校验与溯源；重复打包应得到相同校验和。

## 3. Windows x64

使用 vcpkg 固定快照（示例为 `C:\Users\yk\scoop\apps\vcpkg\2026.06.24`）：

```powershell
# 依赖（一次性）
vcpkg install sdl3 "sdl3-image[png]" --triplet x64-windows

# 全量回归（配置 + 构建 + 18 项 CTest）
.\scripts\regression.ps1 -Reconfigure -VcpkgRoot C:\Users\yk\scoop\apps\vcpkg\2026.06.24\installed\x64-windows

# 产出便携包：out\release\fonetro-<version>-win64.zip
.\scripts\package.ps1 -VcpkgRoot C:\Users\yk\scoop\apps\vcpkg\2026.06.24\installed\x64-windows
```

`package.ps1` 参数：`-BuildDir`（默认 `build`）、`-OutputDir`（默认 `out/release`）、`-BuildType`（默认 `Release`）、`-VcpkgRoot`、`-SkipBuild`（复用已构建产物）、`-SkipTests`、`-SkipSmoke`、`-SourceDateEpoch`。

运行时 DLL 从 SDL3 CMake 包位置（或 vcpkg `bin/`）自动收集，仅拷贝前端实际依赖（`SDL3.dll`、`SDL3_image.dll` 及其 PNG 依赖），与 `fonetro.exe` 同目录，保证解压即用。

## 4. Linux x64 / arm64

```sh
# 全量回归
./scripts/regression.sh --reconfigure

# 产出便携包：out/release/fonetro-<version>-linux-<arch>.tar.gz
./scripts/package.sh
```

无 SDL3 的纯宿主环境仍可做主机回归：

```sh
./scripts/regression.sh --build-dir build-linux --no-sdl
```

`package.sh` 需要 SDL3 前端（无前端时明确报错退出，不产出空包）；环境变量 `BUILD_DIR`、`OUTPUT_DIR`、`SOURCE_DATE_EPOCH` 可覆盖默认值，参数同 `regression.sh` 风格（`--skip-build` / `--skip-tests` / `--skip-smoke` / `--build-dir` / `--output-dir`）。

## 5. 产物布局与验证

便携包解压后为可移植目录（不要安装到 `C:\Program Files`）：

```
fonetro-<version>-<platform>/
  fonetro[.exe]          # 前端主程序（Windows 同目录附所需 DLL）
  assets/fonts/          # NotoSansSC-VF.ttf + 说明
  assets/covers/         # 封面命名约定
  docs/                  # README.md、architecture.md、tasks.md、release.md
  cores/                 # 已捆绑 mrp_libretro.dll/.info（+ 可放额外 core）
  assets/mrp/      # MRP 运行时资源（启动时释放到 data/system/mrp/）
  BUILD_INFO.txt         # 版本、平台、构建类型、特性
  THIRD_PARTY_NOTICES.md # ImGui (MIT) / Noto Sans SC (OFL-1.1) / SDL3 (zlib) / mrp (GPL-3.0)
```

验证步骤：

1. `ctest --test-dir <build> --output-on-failure`：Windows/Linux 默认 16/16 通过；用 `-DFONETRO_MRP_TEST_CONTENT=<tetris.mrp>` 与 `-DFONETRO_J2ME_TEST_JAR=<test.jar>` 提供外部测试 content 后 19/19 通过。
2. 在解压目录运行 `fonetro --frames 2 --cores-dir cores --data <临时目录>`：正常初始化 ImGui/字体并退出（打包脚本内置该冒烟检查）。
3. 可复现性验证：连续打包两次，`Get-FileHash` / `sha256sum` 对比归档一致；或用 `sha256sum -c SHA256SUMS.txt` 校验发布文件。

运行时数据默认写入 `./data`（`library.json`、`config/`、`covers/`、`imported/`、`system/`、按 core 划分的 `saves/`）；也可通过 `--data` / `--cores-dir` / `--covers-dir` / `--font` 指定。
