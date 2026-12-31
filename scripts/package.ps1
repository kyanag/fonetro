# Fonetro Windows reproducible release package (T4.2).
# Stages the CMake install layout, collects the frontend's runtime DLLs, runs a
# smoke check, and writes a deterministic ZIP (sorted entries, fixed timestamps).
#
# Usage:
#   .\scripts\package.ps1
#   .\scripts\package.ps1 -VcpkgRoot C:\path\to\vcpkg\installed\x64-windows
#   .\scripts\package.ps1 -SkipBuild -SkipSmoke
param(
    [string]$BuildDir = 'build',
    [string]$BuildType = 'Release',
    [string]$OutputDir = 'out/release',
    [string]$VcpkgRoot = $env:VCPKG_ROOT,
    [string]$VcpkgInstalled = '',
    [long]$SourceDateEpoch = 315532800,
    [switch]$SkipBuild,
    [switch]$SkipTests,
    [switch]$SkipSmoke
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

function Assert-Ok {
    if ($LASTEXITCODE -ne 0) { throw "Command failed with exit code $LASTEXITCODE" }
}

function Get-CMakeCacheValue([string]$key) {
    $cache = Join-Path $BuildDir 'CMakeCache.txt'
    if (-not (Test-Path $cache)) { return '' }
    $line = Get-Content $cache | Where-Object { $_ -like "$key=*" -or $_ -like "$key`:*=*" } | Select-Object -First 1
    if (-not $line) { return '' }
    return $line.Substring($line.IndexOf('=') + 1).Trim()
}

function Get-ProjectVersion {
    $text = Get-Content (Join-Path $root 'CMakeLists.txt') -Raw
    if ($text -match 'project\s*\(\s*Fonetro\s+VERSION\s+([0-9]+(?:\.[0-9]+)*)') {
        return $Matches[1]
    }
    throw 'Could not determine project version from CMakeLists.txt'
}

# Reads the PE import directory and returns referenced DLL names.
function Get-PEImports([string]$Path) {
    $bytes = [System.IO.File]::ReadAllBytes($Path)
    if ($bytes.Length -lt 0x40) { return @() }
    $pe = [BitConverter]::ToInt32($bytes, 0x3C)
    if ($pe -lt 0 -or ($pe + 24) -gt $bytes.Length) { return @() }
    if ($bytes[$pe] -ne 0x50 -or $bytes[$pe + 1] -ne 0x45) { return @() }
    $numSections = [BitConverter]::ToUInt16($bytes, $pe + 6)
    $optSize = [BitConverter]::ToUInt16($bytes, $pe + 20)
    $opt = $pe + 24
    $magic = [BitConverter]::ToUInt16($bytes, $opt)
    $dd = if ($magic -eq 0x20B) { $opt + 112 } else { $opt + 96 }
    if (($dd + 16) -gt $bytes.Length) { return @() }
    $importRva = [BitConverter]::ToUInt32($bytes, $dd + 8)
    $importSize = [BitConverter]::ToUInt32($bytes, $dd + 12)
    if ($importRva -eq 0 -or $importSize -eq 0) { return @() }

    $sections = @()
    $sec = $opt + $optSize
    for ($i = 0; $i -lt $numSections; $i++) {
        $o = $sec + $i * 40
        if (($o + 40) -gt $bytes.Length) { break }
        $sections += @{
            Va = [BitConverter]::ToUInt32($bytes, $o + 12)
            Vs = [BitConverter]::ToUInt32($bytes, $o + 8)
            Rp = [BitConverter]::ToUInt32($bytes, $o + 20)
            Rs = [BitConverter]::ToUInt32($bytes, $o + 16)
        }
    }
    function Convert-Rva([uint32]$rva) {
        foreach ($s in $sections) {
            $span = [Math]::Max($s.Vs, $s.Rs)
            if ($span -gt 0 -and $rva -ge $s.Va -and $rva -lt ($s.Va + $span)) {
                return [int]($s.Rp + ($rva - $s.Va))
            }
        }
        return -1
    }

    $names = New-Object 'System.Collections.Generic.List[string]'
    $seen = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::OrdinalIgnoreCase)
    $desc = Convert-Rva $importRva
    for ($p = $desc; $desc -ge 0 -and ($p + 20) -le $bytes.Length; $p += 20) {
        $nameRva = [BitConverter]::ToUInt32($bytes, $p + 12)
        if ($nameRva -eq 0) { break }
        $no = Convert-Rva $nameRva
        if ($no -lt 0) { continue }
        $end = $no
        while ($end -lt $bytes.Length -and $bytes[$end] -ne 0 -and ($end - $no) -lt 128) { $end++ }
        $name = [Text.Encoding]::ASCII.GetString($bytes, $no, $end - $no)
        if ($name -and $seen.Add($name)) { $names.Add($name) }
    }
    return $names.ToArray()
}

$version = Get-ProjectVersion
$dllSearch = New-Object 'System.Collections.Generic.List[string]'
foreach ($key in @('SDL3_DIR', 'SDL3_image_DIR')) {
    $dirValue = Get-CMakeCacheValue $key
    if ($dirValue) {
        # <prefix>/share/<pkg> -> <prefix>/bin
        $share = Split-Path (Split-Path $dirValue -Parent) -Parent
        $candidate = Join-Path $share 'bin'
        if (Test-Path $candidate) { $dllSearch.Add($candidate) }
    }
}
if ($VcpkgInstalled -and (Test-Path (Join-Path $VcpkgInstalled 'bin'))) {
    $dllSearch.Add((Join-Path $VcpkgInstalled 'bin'))
} elseif ($VcpkgRoot) {
    foreach ($candidate in @((Join-Path $VcpkgRoot 'bin'), (Join-Path $VcpkgRoot 'installed/x64-windows/bin'))) {
        if (Test-Path $candidate) { $dllSearch.Add($candidate) }
    }
}
$searchDirs = @($dllSearch | Select-Object -Unique)

if (-not $SkipBuild) {
    if ($SkipTests) {
        & cmake --build $BuildDir
        Assert-Ok
    } else {
        $reg = @{ BuildDir = $BuildDir; BuildType = $BuildType }
        if ($VcpkgRoot) { $reg['VcpkgRoot'] = $VcpkgRoot }
        & (Join-Path $PSScriptRoot 'regression.ps1') @reg
        Assert-Ok
    }
}

$exe = Join-Path $BuildDir 'bin/fonetro.exe'
if (-not (Test-Path $exe)) {
    throw "Frontend executable not found: $exe (build with SDL3 enabled, not -NoSdl)"
}

$archiveName = "fonetro-$version-win64.zip"
$stageName = "fonetro-$version-win64"
$stage = Join-Path $OutputDir "stage/$stageName"
if (Test-Path $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
New-Item -ItemType Directory -Force $stage | Out-Null
$zipPath = Join-Path $OutputDir $archiveName
if (Test-Path $zipPath) { Remove-Item -LiteralPath $zipPath -Force }

& cmake --install $BuildDir --prefix $stage
Assert-Ok
$stagedExe = Join-Path $stage 'fonetro.exe'
if (-not (Test-Path $stagedExe)) { throw "cmake --install did not produce $stagedExe" }

# Transitively collect runtime DLLs referenced by the executable (PE imports).
$needed = New-Object 'System.Collections.Generic.SortedDictionary[string,string]' ([StringComparer]::OrdinalIgnoreCase)
$queue = [System.Collections.Generic.Queue[string]]::new()
$queue.Enqueue($stagedExe)
# SDL3_image may be delay/optionally loaded; include it when available.
foreach ($dir in $searchDirs) {
    $img = Join-Path $dir 'SDL3_image.dll'
    if (Test-Path $img) { $queue.Enqueue($img); break }
}
while ($queue.Count -gt 0) {
    foreach ($import in Get-PEImports ($queue.Dequeue())) {
        if ($needed.ContainsKey($import)) { continue }
        $found = $null
        foreach ($dir in $searchDirs) {
            $candidate = Join-Path $dir $import
            if (Test-Path $candidate) { $found = $candidate; break }
        }
        if ($found) {
            $needed[$import] = $found
            $queue.Enqueue($found)
        }
    }
}
foreach ($entry in $needed.GetEnumerator()) {
    Copy-Item -LiteralPath $entry.Value -Destination (Join-Path $stage $entry.Key) -Force
}

$generator = Get-CMakeCacheValue 'CMAKE_GENERATOR'
$hasSdl3Image = if ($needed.ContainsKey('SDL3_image.dll')) { 'ON' } else { 'OFF' }
$info = @(
    'Fonetro release build'
    "version=$version"
    'platform=win64'
    "build_type=$BuildType"
    "generator=$generator"
    'sdl3=ON'
    "sdl3_image=$hasSdl3Image"
    "source_date_epoch=$SourceDateEpoch"
    "fonetro_exe_sha256=$((Get-FileHash $stagedExe -Algorithm SHA256).Hash.ToLowerInvariant())"
) -join "`n"
[System.IO.File]::WriteAllText((Join-Path $stage 'BUILD_INFO.txt'), $info + "`n", [Text.UTF8Encoding]::new($false))

$notice = @(
    '# Third-party notices',
    '',
    '- Dear ImGui 1.92.8 (MIT) - third_party/imgui/LICENSE.txt',
    '- Noto Sans SC / NotoSansSC-VF.ttf (SIL OFL 1.1) - assets/fonts/README.md',
    '- SDL3 / SDL3_image (zlib license) - https://www.libsdl.org/',
    '- embed_mrp libretro core (GPL-3.0) - extracted to cores/ with LICENSE.embed_mrp.txt;',
    '  runtime assets cfunction.ext/gb16.uc2 come from the MRP reference runtime and are',
    '  seeded to <data>/system/embed_mrp/ on startup.'
) -join "`n"
[System.IO.File]::WriteAllText((Join-Path $stage 'THIRD_PARTY_NOTICES.md'), $notice + "`n", [Text.UTF8Encoding]::new($false))

New-Item -ItemType Directory -Force (Join-Path $stage 'cores') | Out-Null
$coresNote = @(
    'Drop additional libretro v1 cores here as *_libretro.dll (with optional *.info).',
    'Fonetro discovers cores from this directory at startup (--cores-dir to override).',
    'A bundled MRP core (embed_mrp_libretro.dll) ships with this package.'
) -join "`n"
[System.IO.File]::WriteAllText((Join-Path $stage 'cores/README.txt'), $coresNote + "`n", [Text.UTF8Encoding]::new($false))

# Bundled real cores (at least MRP for testing-stage releases). Kept in-repo
# under cores/bundled/win64 so packaging stays reproducible without relying on
# an external build directory.
$bundledCoreDir = Join-Path $root 'cores/bundled/win64'
if (-not (Test-Path (Join-Path $bundledCoreDir 'embed_mrp_libretro.dll'))) {
    throw "Bundled core missing: $bundledCoreDir/embed_mrp_libretro.dll"
}
foreach ($coreFile in Get-ChildItem -LiteralPath $bundledCoreDir -File) {
    Copy-Item -LiteralPath $coreFile.FullName -Destination (Join-Path $stage "cores/$($coreFile.Name)") -Force
}

if (-not $SkipSmoke) {
    $smokeData = Join-Path ([IO.Path]::GetTempPath()) "fonetro-release-smoke-$PID"
    New-Item -ItemType Directory -Force $smokeData | Out-Null
    $oldDriver = $env:SDL_VIDEODRIVER
    $env:SDL_VIDEODRIVER = 'dummy'
    $oldErrorAction = $ErrorActionPreference
    $ErrorActionPreference = 'Continue' # native stderr (SDL log lines) is not a failure
    try {
        & $stagedExe --cores-dir (Join-Path $stage 'cores') --data $smokeData --frames 2 2>&1 |
            ForEach-Object { Write-Host $_ }
    } finally {
        $ErrorActionPreference = $oldErrorAction
        if ($null -eq $oldDriver) { Remove-Item Env:SDL_VIDEODRIVER -ErrorAction SilentlyContinue }
        else { $env:SDL_VIDEODRIVER = $oldDriver }
        Remove-Item -LiteralPath $smokeData -Recurse -Force -ErrorAction SilentlyContinue
    }
    Assert-Ok
}

# Deterministic ZIP: sorted entries, fixed DOS timestamp, no host metadata.
Add-Type -AssemblyName System.IO.Compression
$fixedTime = [DateTimeOffset]::new(1980, 1, 1, 0, 0, 0, [TimeSpan]::Zero)
$stageAbs = (Resolve-Path -LiteralPath $stage).Path
$entryMap = New-Object 'System.Collections.Generic.SortedDictionary[string,string]' ([StringComparer]::Ordinal)
foreach ($f in Get-ChildItem -LiteralPath $stage -Recurse -File) {
    $rel = $f.FullName.Substring($stageAbs.Length + 1).Replace('\', '/')
    $entryMap[$rel] = $f.FullName
}

$fs = [System.IO.File]::Open($zipPath, [System.IO.FileMode]::CreateNew)
$zip = [System.IO.Compression.ZipArchive]::new($fs, [System.IO.Compression.ZipArchiveMode]::Create, $false)
try {
    foreach ($e in $entryMap.GetEnumerator()) {
        $entry = $zip.CreateEntry($e.Key, [System.IO.Compression.CompressionLevel]::Optimal)
        $entry.LastWriteTime = $fixedTime
        $dst = $entry.Open()
        $src = [System.IO.File]::OpenRead($e.Value)
        try { $src.CopyTo($dst) } finally { $src.Dispose(); $dst.Dispose() }
    }
} finally {
    $zip.Dispose()
    $fs.Dispose()
}

$hash = (Get-FileHash $zipPath -Algorithm SHA256).Hash.ToLowerInvariant()
$sumPath = Join-Path $OutputDir 'SHA256SUMS.txt'
[System.IO.File]::WriteAllText($sumPath, "$hash  $archiveName`n", [Text.UTF8Encoding]::new($false))
Write-Host "[package] $zipPath"
Write-Host "[package] sha256=$hash"
Write-Host "[package] runtime dlls: $(($needed.Keys | Sort-Object) -join ', ')"
