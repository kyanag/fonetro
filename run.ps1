# One-key build & run for Fonetro (Windows / PowerShell).
# Usage:
#   .\run.ps1                 # build, seed embed_mrp system assets, launch tetris.mrp
#   .\run.ps1 -Frames 10      # auto-exit after 10 frames (clean regression run)
#   .\run.ps1 -Library        # launch the game library instead of a fixed content
#   .\run.ps1 -ListCores      # list discovered cores
#   .\run.ps1 -Scale 3        # integer game scale (default 2)
#   .\run.ps1 -InputProbe     # generic T9/keyboard input probe (runs until window closes)
param(
    [string]$CoresDir   = $(if ($env:EMBED_MRP_ROOT) { Join-Path $env:EMBED_MRP_ROOT 'build\libretro' } else { 'F:\projects\embed_mrp\build\libretro' }),
    [string]$Core       = 'embed_mrp',
    [string]$Content    = $(if ($env:EMBED_MRP_ROOT) { Join-Path $env:EMBED_MRP_ROOT 'ref\vmrp_win32\vmrp_win32_20220102\mythroad\tetris.mrp' } else { 'F:\projects\embed_mrp\ref\vmrp_win32\vmrp_win32_20220102\mythroad\tetris.mrp' }),
    [string]$EmbedMrpRef = $(if ($env:EMBED_MRP_ROOT) { Join-Path $env:EMBED_MRP_ROOT 'ref\vmrp_win32\vmrp_win32_20220102' } else { 'F:\projects\embed_mrp\ref\vmrp_win32\vmrp_win32_20220102' }),
    [string]$Data       = '',
    [string]$ContentDir = '',
    [int]$Frames        = 0,
    [int]$Scale         = 2,
    [switch]$Library,
    [switch]$ListCores,
    [switch]$InputProbe
)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
Set-Location $root

$vcpkg = if ($env:FONETRO_VCPKG_ROOT) { $env:FONETRO_VCPKG_ROOT } else { 'C:\Users\yk\scoop\apps\vcpkg\2026.06.24\installed\x64-windows' }
$env:PATH = "$vcpkg\bin;$env:PATH"
if (-not $Data) { $Data = Join-Path $root 'build\fonetro_ui_data' }

function Assert-LastExitCode {
    if ($LASTEXITCODE -ne 0) {
        throw "Command failed with exit code $LASTEXITCODE"
    }
}

# A running fonetro.exe locks the output binary and makes linking fail.
Get-Process fonetro -ErrorAction SilentlyContinue | Stop-Process -Force

# Configure once (or when the build graph is missing).
if (-not (Test-Path (Join-Path $root 'build\build.ninja'))) {
    cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=$vcpkg"
    Assert-LastExitCode
}
cmake --build build
Assert-LastExitCode

$exe = Join-Path $root 'build\bin\fonetro.exe'
if (-not (Test-Path $exe)) {
    throw "Frontend executable not found: $exe (SDL3 not available?)"
}

# Generic T9 + keyboard input probe mode: interactively verify what the host
# sends to a core, independent of any real game logic.
if ($InputProbe) {
    $probeContent = Join-Path $root 'build\input_probe.probe'
    if (-not (Test-Path $probeContent)) {
        Set-Content -Path $probeContent -Value 'input probe content' -NoNewline
    }
    $CoresDir = Join-Path $root 'build\cores'
    $Core = 'input_probe'
    $Content = $probeContent
}

# embed_mrp expects seed assets under <data>/system/embed_mrp/.
$sysDir = Join-Path $Data 'system\embed_mrp'
$fontDst = Join-Path $sysDir 'mythroad\system\gb16.uc2'
$cfuncDst = Join-Path $sysDir 'cfunction.ext'
if ($Core -eq 'embed_mrp' -and (Test-Path $EmbedMrpRef)) {
    New-Item -ItemType Directory -Force (Split-Path $fontDst) | Out-Null
    if (-not (Test-Path $cfuncDst)) {
        Copy-Item (Join-Path $EmbedMrpRef 'cfunction.ext') $cfuncDst
    }
    if (-not (Test-Path $fontDst)) {
        Copy-Item (Join-Path $EmbedMrpRef 'mythroad\system\gb16.uc2') $fontDst
    }
}

$runArgs = @('--cores-dir', $CoresDir, '--data', $Data, '--scale', "$Scale")
if ($ListCores) {
    $runArgs += '--list-cores'
} else {
    if (-not $Library) {
        $runArgs += @('--core', $Core, '--content', $Content)
    }
    if ($ContentDir) {
        $runArgs += @('--content-dir', $ContentDir)
    }
    if ($Frames -gt 0) {
        $runArgs += @('--frames', "$Frames")
    }
}

& $exe @runArgs
exit $LASTEXITCODE
