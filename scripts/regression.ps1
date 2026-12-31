# Fonetro Windows regression entry (T4.1).
# Configures (if needed), builds, and runs the full CTest suite.
# Usage:
#   .\scripts\regression.ps1
#   .\scripts\regression.ps1 -Reconfigure -BuildType Release
#   .\scripts\regression.ps1 -NoSdl          # host-only (no SDL3 frontend)
param(
    [string]$BuildDir = 'build',
    [string]$BuildType = 'Release',
    [switch]$NoSdl,
    [switch]$Reconfigure,
    [string]$Generator = '',
    [string]$VcpkgRoot = $env:VCPKG_ROOT
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

if (-not $Generator) {
    if (Get-Command ninja -ErrorAction SilentlyContinue) {
        $Generator = 'Ninja'
    }
}

$cache = Join-Path $BuildDir 'CMakeCache.txt'
if ($Reconfigure -or -not (Test-Path $cache)) {
    $sdl = if ($NoSdl) { 'OFF' } else { 'ON' }
    $cmakeArgs = @(
        '-S', '.', '-B', $BuildDir,
        "-DCMAKE_BUILD_TYPE=$BuildType",
        "-DFONETRO_ENABLE_SDL3=$sdl"
    )
    if ($Generator) {
        $cmakeArgs += @('-G', $Generator)
    }
    if ($VcpkgRoot) {
        $toolchain = Join-Path $VcpkgRoot 'scripts/buildsystems/vcpkg.cmake'
        if (Test-Path $toolchain) {
            $cmakeArgs += "-DCMAKE_TOOLCHAIN_FILE=$toolchain"
        }
    }
    & cmake @cmakeArgs
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

& cmake --build $BuildDir
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& ctest --test-dir $BuildDir --output-on-failure
exit $LASTEXITCODE
