# One-key build & run for Fonetro (Windows / PowerShell).
# Usage:
#   $env:FONETRO_MRP_CONTENT = 'C:\games\tetris.mrp'
#   .\run.ps1                 # build, launch a fixed MRP content
#   .\run.ps1 -Library        # launch the game library instead of a fixed content
#   .\run.ps1 -ListCores      # list discovered cores
#   .\run.ps1 -Scale 3        # integer game scale (default 2)
#   .\run.ps1 -InputProbe     # generic T9/keyboard input probe (runs until window closes)
# The bundled MRP/J2ME cores are built from source into build\cores; runtime
# assets under assets\mrp are seeded by the frontend on startup.
param(
    [string]$Core       = 'mrp',
    [string]$Content    = $env:FONETRO_MRP_CONTENT,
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

$coresDir = Join-Path $root 'build\cores'

# Generic T9 + keyboard input probe mode: interactively verify what the host
# sends to a core, independent of any real game logic.
if ($InputProbe) {
    $probeContent = Join-Path $root 'build\input_probe.probe'
    if (-not (Test-Path $probeContent)) {
        Set-Content -Path $probeContent -Value 'input probe content' -NoNewline
    }
    $Core = 'input_probe'
    $Content = $probeContent
}

$runArgs = @('--cores-dir', $coresDir, '--data', $Data, '--scale', "$Scale")
if ($ListCores) {
    $runArgs += '--list-cores'
} else {
    if (-not $Library) {
        if (-not $Content) {
            throw "No content given. Pass -Content <file.mrp> or set FONETRO_MRP_CONTENT."
        }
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
