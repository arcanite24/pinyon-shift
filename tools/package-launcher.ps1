[CmdletBinding()]
param(
    [string]$Configuration = 'Release',
    [string]$RuntimeDir = '',
    [switch]$SkipLauncherBuild
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$artifacts = Join-Path $root '.artifacts/launcher'
$publish = Join-Path $artifacts 'publish'
$binOut = Join-Path $publish 'bin'
$releaseZip = Join-Path $root '.artifacts/PinyonShift-Launcher.zip'

if (-not $RuntimeDir) {
    $RuntimeDir = Join-Path $root 'out/build/win-amd64-release'
}
if (-not (Test-Path -LiteralPath $RuntimeDir -PathType Container)) {
    throw "Compiled runtime directory not found: $RuntimeDir"
}

Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
function New-DeterministicZip {
    param(
        [Parameter(Mandatory)] [string]$SourceDirectory,
        [Parameter(Mandatory)] [string]$DestinationPath
    )

    if (Test-Path -LiteralPath $DestinationPath) {
        Remove-Item -LiteralPath $DestinationPath -Force
    }
    $fixedTimestamp = [DateTimeOffset]::FromUnixTimeSeconds(1784764800)
    $archive = [IO.Compression.ZipFile]::Open(
        $DestinationPath, [IO.Compression.ZipArchiveMode]::Create)
    try {
        Get-ChildItem -LiteralPath $SourceDirectory -Recurse -File |
            Sort-Object { $_.FullName.Substring($SourceDirectory.Length).Replace([char]92, [char]47) } |
            ForEach-Object {
                $entryName = $_.FullName.Substring($SourceDirectory.Length).TrimStart([char]92, [char]47).Replace([char]92, [char]47)
                $entry = $archive.CreateEntry(
                    $entryName, [IO.Compression.CompressionLevel]::Optimal)
                $entry.LastWriteTime = $fixedTimestamp
                $sourceStream = [IO.File]::OpenRead($_.FullName)
                $entryStream = $entry.Open()
                try {
                    $sourceStream.CopyTo($entryStream)
                }
                finally {
                    $entryStream.Dispose()
                    $sourceStream.Dispose()
                }
            }
    }
    finally {
        $archive.Dispose()
    }
}

if (Test-Path -LiteralPath $publish) { Remove-Item -LiteralPath $publish -Recurse -Force }
[void](New-Item -ItemType Directory -Force -Path $publish)
[void](New-Item -ItemType Directory -Force -Path $binOut)

$release = Get-Content (Join-Path $root 'config/release.json') -Raw | ConvertFrom-Json
# Keep AssemblyVersion stable across updates while file/product metadata identifies this release.
$fileVersion = ($release.version -split '-', 2)[0] + '.0'

if (-not $SkipLauncherBuild) {
    if (-not (Test-Path -LiteralPath (Join-Path $root 'launcher/PinyonShift.Launcher/Wheel/Native/SDL3.dll'))) {
        & (Join-Path $root 'tools/wheel-setup/build-sdl.ps1')
        if ($LASTEXITCODE -ne 0) { throw 'Building SDL3.dll for the wheel screen failed.' }
    }
    & dotnet publish (Join-Path $root 'launcher/PinyonShift.Launcher/PinyonShift.Launcher.csproj') `
        -c $Configuration -r win-x64 --self-contained true -o $publish `
        "-p:BaseOutputPath=$(Join-Path $artifacts 'build')/" `
        "-p:Version=$($release.version)" "-p:FileVersion=$fileVersion"
    if ($LASTEXITCODE -ne 0) { throw 'Launcher publish failed.' }
}

# Required compiled runtime executables & DLLs (binary release payload).
$requiredRuntimeFiles = @(
    'pinyon_shift.exe',
    'pinyon_shift_SpeechFacade_default.dll',
    'pinyon_shift_XMediaFacade_default.dll',
    'rexgpu-fh1.dll',
    'rexruntime.dll',
    'shift_forzatech_render.dll',
    'shift_forzatech_audio.dll',
    'pinyon_shift_fh1_archive_extract.exe',
    'gamecontrollerdb.txt'
)
foreach ($name in $requiredRuntimeFiles) {
    $src = Join-Path $RuntimeDir $name
    if (-not (Test-Path -LiteralPath $src -PathType Leaf)) {
        throw "Required runtime file is missing: $src"
    }
    Copy-Item -LiteralPath $src -Destination (Join-Path $binOut $name) -Force
}

# Bundled MSVC C++ runtime DLLs when present alongside the build.
$msvcRuntimeFiles = @(
    'vcruntime140.dll',
    'vcruntime140_1.dll',
    'vcruntime140_threads.dll',
    'msvcp140.dll',
    'msvcp140_1.dll',
    'msvcp140_2.dll',
    'msvcp140_atomic_wait.dll',
    'msvcp140_codecvt_ids.dll',
    'concrt140.dll',
    'vccorlib140.dll'
)
foreach ($name in $msvcRuntimeFiles) {
    $src = Join-Path $RuntimeDir $name
    if (Test-Path -LiteralPath $src -PathType Leaf) {
        Copy-Item -LiteralPath $src -Destination (Join-Path $binOut $name) -Force
    }
}

# Bundled upscalers (FSR / FidelityFX + DLSS) with licenses.
$upscalersDir = Join-Path $RuntimeDir 'upscalers'
if (Test-Path -LiteralPath $upscalersDir -PathType Container) {
    $upscalersDst = Join-Path $binOut 'upscalers'
    Copy-Item -LiteralPath $upscalersDir -Destination $upscalersDst -Recurse -Force
}

# Bundled runtime verification catalogs & metadata under bin/config and root.
$configOut = Join-Path $publish 'config'
[void](New-Item -ItemType Directory -Force -Path $configOut)
$configFiles = @(
    'config/release.json',
    'config/supported-dumps.json',
    'config/supported-extracted-ms-2505.json',
    'config/supported-title-updates.json',
    'config/supported-dlc.json',
    'config/fh1-aot-pipelines.json'
)
foreach ($relative in $configFiles) {
    $src = Join-Path $root $relative
    if (-not (Test-Path -LiteralPath $src -PathType Leaf)) {
        throw "Required config file is missing: $relative"
    }
    Copy-Item -LiteralPath $src -Destination (Join-Path $publish $relative) -Force
}

# RecompLauncher & Quiver Launcher Easy Setup manifest at archive root.
$recompManifest = Join-Path $root 'config/recomplauncher.json'
if (-not (Test-Path -LiteralPath $recompManifest -PathType Leaf)) {
    throw "Required manifest missing: config/recomplauncher.json"
}
Copy-Item -LiteralPath $recompManifest -Destination (Join-Path $publish 'recomplauncher.json') -Force

# Portable default marker so all user data stays under {install}/data/.
[IO.File]::WriteAllText((Join-Path $publish 'portable.txt'), '', [Text.UTF8Encoding]::new($false))

# Record release provenance (no retail bytes, no source archive).
$git = Get-Command git.exe -ErrorAction Stop
$commit = @(& $git.Source -C $root rev-parse HEAD 2>$null | Select-Object -First 1)
if ($commit.Count -ne 1 -or $commit[0] -notmatch '^[0-9a-fA-F]{40}$') {
    throw 'Unable to record the Pinyon Shift commit for the binary release.'
}
$provenance = [ordered]@{
    schema_version = 2
    release_kind = 'binary'
    repository = 'https://github.com/arcanite24/pinyon-shift'
    version = $release.version
    commit = $commit[0].ToLowerInvariant()
    dirty = (@(& $git.Source -C $root status --porcelain).Count -ne 0)
}
[IO.File]::WriteAllText(
    (Join-Path $publish 'config/release-provenance.json'),
    ($provenance | ConvertTo-Json) + [Environment]::NewLine,
    [Text.UTF8Encoding]::new($false))

# Strict forbidden-content guard (retail discs/XEX, debug symbols, link libs, Android artifacts, user data).
$forbiddenExts = @('.iso', '.xex', '.pdb', '.obj', '.lib', '.so', '.apk', '.aab', '.idsig', '.keystore', '.jks', '.dex', '.dxil', '.pnsp')
Get-ChildItem -LiteralPath $publish -Recurse -File | Where-Object {
    $_.Extension.ToLowerInvariant() -in $forbiddenExts
} | ForEach-Object { throw "Forbidden file entered binary release package: $($_.FullName)" }

foreach ($badPath in @('data', '.local', 'pinyon-shift-source.zip')) {
    if (Test-Path -LiteralPath (Join-Path $publish $badPath)) {
        throw "Forbidden directory/archive entered binary release package: $badPath"
    }
}

New-DeterministicZip -SourceDirectory $publish -DestinationPath $releaseZip

$hash = (Get-FileHash -LiteralPath $releaseZip -Algorithm SHA256).Hash
[IO.File]::WriteAllText(
    "$releaseZip.sha256",
    "$($hash.ToLowerInvariant())  PinyonShift-Launcher.zip`n",
    [Text.UTF8Encoding]::new($false))

[pscustomobject]@{
    launcher = Join-Path $publish 'PinyonShiftLauncher.exe'
    runtime_dir = $binOut
    manifest = Join-Path $publish 'recomplauncher.json'
    release = $releaseZip
    release_sha256 = $hash
}
