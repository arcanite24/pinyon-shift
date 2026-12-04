[CmdletBinding()]
param(
    [Parameter(Mandatory, ParameterSetName = 'Iso')] [ValidateNotNullOrEmpty()] [string]$IsoPath,
    [Parameter(Mandatory, ParameterSetName = 'Extracted')] [Alias('GamePath', 'GameDir')]
    [ValidateNotNullOrEmpty()] [string]$ExtractedPath,
    [switch]$JsonEvents,
    [switch]$VerifyOnly
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if (Test-Path variable:PSNativeCommandUseErrorActionPreference) {
    $PSNativeCommandUseErrorActionPreference = $false
}

. (Join-Path $PSScriptRoot 'release-common.ps1')
$root = Get-PinyonRepoRoot
$logs = Resolve-PinyonLocalPath -RelativePath '.local/logs'
[void](New-Item -ItemType Directory -Force -Path $logs)
$errorPath = Join-Path $logs 'setup-error.json'
# A report from an earlier attempt must not be mistaken for this one.
if (Test-Path -LiteralPath $errorPath) { Remove-Item -LiteralPath $errorPath -Force }
# Set before the try: the catch below reads it, and under strict mode a
# failure before the extraction step otherwise ended as "The variable
# '$extraction' cannot be retrieved" instead of the real error (#1139).
$extraction = $null

try {
    $config = Get-PinyonReleaseToolchain
    $folderInput = $PSCmdlet.ParameterSetName -eq 'Extracted'
    $resolvedIso = if ($folderInput) { $null } else { (Resolve-Path -LiteralPath $IsoPath).Path }
    $resolvedSource = if ($folderInput) { (Resolve-Path -LiteralPath $ExtractedPath).Path } else { $resolvedIso }
    $gameRoot = Resolve-PinyonLocalPath -RelativePath '.local/game/base'
    $statePath = Resolve-PinyonLocalPath -RelativePath '.local/setup-state.json'
    if (-not [Environment]::Is64BitOperatingSystem) {
        throw 'Pinyon Shift requires 64-bit Windows.'
    }
    $windowsBuild = [Environment]::OSVersion.Version.Build
    if ($windowsBuild -lt [int]$config.minimum_windows_build) {
        throw "Pinyon Shift requires Windows build $($config.minimum_windows_build) or newer."
    }

    $runningPreview = @(Get-Process -Name 'pinyon_shift' -ErrorAction SilentlyContinue)
    if ($runningPreview.Count -gt 0) {
        throw 'Close every running Pinyon Shift preview before building. Windows locks the runtime files while the game is open.'
    }
    # Tools built beside the game (for example the archive extractor used
    # while preparing graphics) load the same runtime DLL.
    $buildTree = [IO.Path]::GetFullPath((Join-Path $root 'out/build')).TrimEnd('\', '/') +
        [IO.Path]::DirectorySeparatorChar
    $buildTreeProcesses = @(Get-Process -ErrorAction SilentlyContinue | Where-Object {
        $path = $null
        try { $path = $_.Path } catch { }
        $path -and $path.StartsWith($buildTree, [StringComparison]::OrdinalIgnoreCase)
    })
    if ($buildTreeProcesses.Count -gt 0) {
        $names = ($buildTreeProcesses | ForEach-Object { "$($_.ProcessName).exe (PID $($_.Id))" }) -join ', '
        throw "Close $names before building. It was started from the Pinyon Shift build folder and keeps its runtime files locked."
    }
    if (-not $VerifyOnly) {
        $firstBuild = -not (Test-Path -LiteralPath (Join-Path $root '.local/build.json') -PathType Leaf)
        # The fetched sysroot (TP-4) lives on the install drive with the tools.
        $buildToolsMissing = -not (Test-PinyonUseMsvcSysroot) -and
            [string]::IsNullOrWhiteSpace((Get-PinyonVisualStudioRoot -AllowMissing))
        Assert-PinyonFreeSpace -Root $root -FirstBuild:$firstBuild -BuildToolsMissing:$buildToolsMissing
    }
    # TP-7: the tool and kit downloads need nothing from the game, so they
    # run while it is checked; provisioning waits for them below.
    $prefetch = $null
    if (-not $VerifyOnly) {
        try {
            $prefetch = Start-Process -FilePath (Get-Process -Id $PID).Path -PassThru -WindowStyle Hidden `
                -RedirectStandardOutput (Join-Path $logs 'prefetch.log') `
                -RedirectStandardError (Join-Path $logs 'prefetch-error.log') `
                -ArgumentList @('-NoLogo', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File',
                    "`"$(Join-Path $PSScriptRoot 'prefetch-setup.ps1')`"")
        }
        catch { $prefetch = $null }
    }
    Write-PinyonEvent verify 2 'Reading your game source. Nothing is uploaded.' -JsonEvents:$JsonEvents
    $verification = if ($folderInput) {
        & (Join-Path $PSScriptRoot 'verify-extracted-game.ps1') -ExtractedRoot $resolvedSource -Json | ConvertFrom-Json
    } else {
        & (Join-Path $PSScriptRoot 'verify-game.ps1') -IsoPath $resolvedIso -Json | ConvertFrom-Json
    }
    # Another dump of the same disc (a trimmed XISO, another dumper's padding)
    # has a different image hash but the same files: such an image is
    # extracted and accepted when every file matches the supported
    # extracted-file catalog (#410).
    $contentCheck = -not $folderInput -and -not $verification.recognized
    # Checked before any field of a match is read: an unrecognized folder's
    # result has no iso_sha256, and strict mode failed on it with a bare
    # "property not found" instead of this message (#649).
    if (-not $verification.recognized -and ($folderInput -or $VerifyOnly)) {
        $mismatches = $verification.PSObject.Properties['mismatches']
        $detail = if ($mismatches) { @($mismatches.Value | Select-Object -First 3) -join '; ' } else { '' }
        throw ('This game source is not a supported, complete retail revision.' +
            $(if ($detail) { " First differences: $detail" } else { '' }))
    }
    $sourceIsoSha256 = if ($contentCheck) { $verification.sha256 } else { $verification.iso_sha256 }
    if ($contentCheck) {
        Write-PinyonEvent verify 15 'This disc image is not the reference dump; its files are checked after extraction.' -JsonEvents:$JsonEvents
    } else {
        Write-PinyonEvent verify 15 "Verified $($verification.serial) by exact SHA-256." -JsonEvents:$JsonEvents
    }
    if ($VerifyOnly) { return }

    if ($prefetch) {
        if (-not $prefetch.HasExited) {
            Write-PinyonEvent tools 17 'Finishing the tool downloads.' -JsonEvents:$JsonEvents
        }
        $prefetch.WaitForExit()
    }
    & (Join-Path $PSScriptRoot 'provision-toolchain.ps1') -JsonEvents:$JsonEvents | Out-Host
    Write-PinyonEvent extract 36 'Checking the local game extraction.' -JsonEvents:$JsonEvents
    $stagingRoot = Resolve-PinyonLocalPath -RelativePath '.local/game/base.extracting'
    $extractedValid = $false
    # A staging folder left behind means the last extraction never finished:
    # the game folder may hold only the executables.
    if ((Test-Path -LiteralPath (Join-Path $gameRoot 'default.xex') -PathType Leaf) -and
        -not (Test-Path -LiteralPath $stagingRoot)) {
        try {
            $check = if ($folderInput -or $contentCheck) {
                & (Join-Path $PSScriptRoot 'verify-extracted-game.ps1') -ExtractedRoot $gameRoot -Json | ConvertFrom-Json
            } else {
                & (Join-Path $PSScriptRoot 'verify-game.ps1') -IsoPath $resolvedIso -ExtractedRoot $gameRoot -Json | ConvertFrom-Json
            }
            $extractedValid = [bool]$check.recognized -and [bool]$check.extracted_executables_match
            if ($extractedValid -and $contentCheck) { $verification = $check }
        }
        catch { $extractedValid = $false }
    }
    if (-not $extractedValid) {
        $checkedGameRoot = [IO.Path]::GetFullPath($gameRoot).TrimEnd('\', '/')
        $intendedGameRoot = [IO.Path]::GetFullPath((Join-Path $root '.local/game/base')).TrimEnd('\', '/')
        if ($checkedGameRoot -ne $intendedGameRoot) { throw 'Unexpected local game destination.' }
        if ((Test-Path -LiteralPath $checkedGameRoot) -and
            ((Get-Item -LiteralPath $checkedGameRoot).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw 'The local game destination must not be a link or junction.'
        }
        if ($folderInput) {
            # GetFullPath expands 8.3 short names (C:\Users\RUNNER~1) as it did
            # for the destination; Resolve-Path keeps them, hiding the nesting.
            $sourcePrefix = [IO.Path]::GetFullPath($resolvedSource).TrimEnd('\', '/') + [IO.Path]::DirectorySeparatorChar
            $targetPrefix = $checkedGameRoot + [IO.Path]::DirectorySeparatorChar
            if ($sourcePrefix.StartsWith($targetPrefix, [StringComparison]::OrdinalIgnoreCase) -or
                $targetPrefix.StartsWith($sourcePrefix, [StringComparison]::OrdinalIgnoreCase)) {
                throw 'The extracted source must be separate from the local game destination.'
            }
        }
        if (Test-Path -LiteralPath $gameRoot) { Remove-Item -LiteralPath $checkedGameRoot -Recurse -Force }
        [void](New-Item -ItemType Directory -Force -Path $gameRoot)
        if (-not $folderInput) {
            # TP-7: the translation reads only the three executables, so they
            # come out first and extract-xiso copies the rest into a staging
            # folder while the kit is prepared and the game compiles; it is
            # checked and swapped in after the build.
            if (Test-Path -LiteralPath $stagingRoot) { Remove-Item -LiteralPath $stagingRoot -Recurse -Force }
            [void](New-Item -ItemType Directory -Force -Path $stagingRoot)
            $extractExe = Join-Path (Join-Path $root $config.extract_xiso.install_path) `
                $config.extract_xiso.executable
            Write-PinyonEvent extract 37 'Extracting your disc image in the background. The original file is not modified.' -JsonEvents:$JsonEvents
            $extraction = Start-Process -FilePath $extractExe -PassThru -WindowStyle Hidden `
                -RedirectStandardOutput (Join-Path $logs 'extract.log') `
                -RedirectStandardError (Join-Path $logs 'extract-error.log') `
                -ArgumentList @('-q', '-s', '-x', '-d', "`"$stagingRoot`"", "`"$resolvedIso`"")
            # Without the handle cached now, ExitCode reads empty after the exit.
            $null = $extraction.Handle
            Write-PinyonEvent extract 38 'Copying the game executables.' -JsonEvents:$JsonEvents
            $copyOutput = & (Get-PinyonPython) (Join-Path $PSScriptRoot 'copy-disc-executables.py') `
                --iso $resolvedIso --output $gameRoot 2>&1
            if ($LASTEXITCODE -ne 0) {
                throw "The game executables could not be read from the disc image. $($copyOutput -join ' ')"
            }
        }
        else {
            Write-PinyonEvent extract 37 'Copying verified game files locally. The source folder is not modified.' -JsonEvents:$JsonEvents
            foreach ($item in Get-ChildItem -LiteralPath $resolvedSource -Force) {
                if ($item.Name -ne '$SystemUpdate') {
                    Copy-Item -LiteralPath $item.FullName -Destination $gameRoot -Recurse
                }
            }
            $check = & (Join-Path $PSScriptRoot 'verify-extracted-game.ps1') -ExtractedRoot $gameRoot -Json | ConvertFrom-Json
        }
        if ($folderInput -and (-not $check.recognized -or -not $check.extracted_executables_match)) {
            throw 'Extracted game executables failed verification.'
        }
    }
    if (-not $extraction) {
        Write-PinyonEvent extract 40 'Local game files are verified and ready.' -JsonEvents:$JsonEvents
    }

    # TP-2/TP-3: a prebuilt ShiftGlue kit replaces the clone and the SDK build.
    Write-PinyonEvent tools 42 'Preparing the prebuilt ShiftGlue kit.' -JsonEvents:$JsonEvents
    if (-not (Install-PinyonShiftGlueKit)) {
        & (Join-Path $PSScriptRoot 'prepare-rexglue.ps1') -JsonEvents:$JsonEvents | Out-Host
    }

    & (Join-Path $PSScriptRoot 'build-preview.ps1') -JsonEvents:$JsonEvents | Out-Host
    if ($extraction) {
        if (-not $extraction.HasExited) {
            Write-PinyonEvent extract 96 'Finishing the disc image extraction.' -JsonEvents:$JsonEvents
        }
        $extraction.WaitForExit()
        if ($extraction.ExitCode -ne 0) { throw 'Disc-image extraction failed.' }
        # The event goes out before the assignment: with -JsonEvents it is
        # pipeline output and would land in $check beside the result (#462).
        if ($contentCheck) {
            Write-PinyonEvent extract 96 'Checking every extracted file against the supported retail disc.' -JsonEvents:$JsonEvents
        }
        $check = if ($contentCheck) {
            & (Join-Path $PSScriptRoot 'verify-extracted-game.ps1') -ExtractedRoot $stagingRoot -Json | ConvertFrom-Json
        } else {
            & (Join-Path $PSScriptRoot 'verify-game.ps1') -IsoPath $resolvedIso `
                -ExtractedRoot $stagingRoot -Json | ConvertFrom-Json
        }
        if ($contentCheck -and -not $check.recognized) {
            # Not this disc's files: leave nothing half-usable behind.
            Remove-Item -LiteralPath $stagingRoot -Recurse -Force
            Remove-Item -LiteralPath $gameRoot -Recurse -Force
            throw 'This disc image is not a supported revision: its files differ from the supported retail disc (Forza Horizon, USA, MS-2505). Other regions, demos and modified images are not supported.'
        }
        if (-not $check.recognized -or -not $check.extracted_executables_match) {
            throw 'Extracted game executables failed verification.'
        }
        if ($contentCheck) { $verification = $check }
        Remove-Item -LiteralPath $gameRoot -Recurse -Force
        Move-Item -LiteralPath $stagingRoot -Destination $gameRoot
        Write-PinyonEvent extract 97 'Local game files are verified and ready.' -JsonEvents:$JsonEvents
    }
    & (Join-Path $PSScriptRoot 'prepare-fh1-shaders.ps1') -GameRoot $gameRoot -JsonEvents:$JsonEvents | Out-Host
    $state = [ordered]@{
        schema_version = 1
        completed_utc = [DateTime]::UtcNow.ToString('o')
        dump_id = $verification.dump_id
        source_kind = if ($folderInput) { 'extracted' } else { 'iso' }
        iso_sha256 = $sourceIsoSha256
        verified_by = if ($contentCheck -or $folderInput) { 'extracted-file-catalog' } else { 'iso-sha256' }
        result = 'ready'
    }
    [IO.File]::WriteAllText($statePath, ($state | ConvertTo-Json) + [Environment]::NewLine,
        [Text.UTF8Encoding]::new($false))
    Write-PinyonEvent play 100 'Ready to play.' -JsonEvents:$JsonEvents
}
catch {
    if ($extraction -and -not $extraction.HasExited) {
        try { $extraction.Kill() } catch { }
    }
    # Report the failure as plain text and exit with a code. Write-Error under
    # $ErrorActionPreference = 'Stop' turns into a second, terminating error
    # whose position is the Write-Error line itself ("At ...:92 char:5"),
    # which hides the real step and its output.
    $failure = $_
    $errorRecord = $null
    try {
        $errorRecord = New-PinyonFailureRecord -ErrorRecord $failure
        $errorRecord.system = Get-PinyonSystemSummary -Root $root
        [IO.File]::WriteAllText($errorPath, ($errorRecord | ConvertTo-Json -Depth 4) + [Environment]::NewLine,
            [Text.UTF8Encoding]::new($false))
        foreach ($line in (Format-PinyonFailureRecord -Record $errorRecord)) { [Console]::Out.WriteLine($line) }
        [Console]::Out.WriteLine("Failure details: $errorPath")
    }
    catch {
        [Console]::Out.WriteLine("Setup failed: $($failure.Exception.Message)")
        [Console]::Out.WriteLine("The failure report could not be written: $($_.Exception.Message)")
    }
    [Console]::Out.Flush()
    [Console]::Error.WriteLine("Setup failed: $($failure.Exception.Message)")
    exit 1
}
