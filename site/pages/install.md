---
title: Install on Windows
section: Start
order: 2
description: Download the binary release, import your Forza Horizon (USA) ISO and Title Update 4, and play on Windows.
---

# Install on Windows

Pinyon Shift ships as a ready-to-run binary release. No compilers, CMake, LLVM, or Visual Studio Build Tools are required.

## Steps

1. Download `PinyonShift-Launcher.zip` from the [latest release](https://github.com/arcanite24/pinyon-shift/releases/latest).
2. Extract the entire archive to a writable folder (keep `PinyonShiftLauncher.exe`, `bin/`, `config/`, `recomplauncher.json`, and `portable.txt` together).
3. Run `PinyonShiftLauncher.exe`.
4. Drop your **Forza Horizon (USA)** ISO (or extracted disc folder) and **Title Update 4** (`tu00000001_00000000`) onto the launcher, or pick a single folder containing both.
5. Confirm ownership and click **Import & Verify**. The launcher checks SHA-256 hashes and extracts into `data/game/base/` and `data/title-update-v4/` in seconds.
6. Click **Play**. Press <kbd>F6</kbd> in game for live settings.

![The launcher, ready to play](img/launcher-ready.png)

Title Update 4 (`v4`) is required. Verification runs locally and your game files never leave your machine.

## Easy Setup with Quiver Launcher or RecompLauncher

Each release includes `recomplauncher.json` at the archive root for automatic **Easy Setup / Easy Install** support in **Quiver Launcher** and **RecompLauncher**:

1. Add `arcanite24/pinyon-shift` in Quiver Launcher or RecompLauncher.
2. When prompted, select a single folder holding both your **Forza Horizon (USA)** ISO (or extracted disc) and **Title Update 4** (`tu00000001_00000000`).
3. The launcher runs `PinyonShiftLauncher.exe --recomplauncher-prepare "<folder>"` once, waits for `data/game/base/default.xex` and `data/title-update-v4/media.zip`, and launches with `--play`.
4. Display Mode, VSync, Target Resolution, Native Quality Preset, Renderer, Upscaler, FPS Limit, and Native Audio are editable directly in the launcher UI.

## Verify the download

The launcher is not code-signed yet, so SmartScreen may warn on first run. Download only from this repository's releases and compare SHA-256 against the attached `.sha256` file:

```powershell
Get-FileHash .\PinyonShift-Launcher.zip -Algorithm SHA256
```

## Updating

Choose **Update to <version>** in the footer when it appears. The launcher downloads the new binary release from GitHub, verifies its SHA-256, replaces the launcher and `bin/` runtime, and restarts. Saves, settings, extracted game files, TU4, mods, and caches inside `data/` stay untouched. Downloading a newer `PinyonShift-Launcher.zip` and extracting over the launcher works too.

## Use an extracted folder

You can point the launcher (or `--recomplauncher-prepare`) at an extracted disc folder holding `default.xex`, the two facade executables, and `media/` alongside `tu00000001_00000000`. Files are verified against the supported disc and TU4 catalogs before play, and the source folder is never modified.

## Portable layout

Releases include `portable.txt` beside `PinyonShiftLauncher.exe` so every file stays self-contained in one folder:

```text
PinyonShift/
  PinyonShiftLauncher.exe
  recomplauncher.json
  portable.txt
  bin/                  compiled executable, DLLs, upscalers, archive extractor
  config/               verification catalogs and release metadata
  data/
    game/base/          verified Forza Horizon (USA) disc
    title-update-v4/    verified Title Update 4 (required)
    user/               saves, ForzaProfile, screenshots, backups
    config/             pinyon_shift.toml
    mods/               installed mods
    cache/              shader caches
```

Extract to a writable folder such as `D:\Games\PinyonShift` (not Program Files). Nothing is written to `%LOCALAPPDATA%\PinyonShift` or the registry.

## Launcher settings

![The launcher's Settings panel](img/launcher-settings.png)

**Settings** configures the default **Native ForzaTech** Vulkan 1.3 renderer and writes to `data/config/pinyon_shift.toml`:

- **Display Mode:** Borderless (default), Fullscreen, or Windowed
- **VSync:** On (default) or Off
- **Target Resolution:** Desktop Native (default), 1920x1080, 2560x1440, or 3840x2160
- **Native Quality Preset:** Retail Pure (default), Low, Medium, High, or Ultra
- **Renderer:** Native ForzaTech (default) or Xenos Legacy
- **Upscaler:** Bilinear, CAS, FSR 1, FSR 2, FSR 3, or DLSS
- **FPS Limit:** Unlocked (default), 60, 120, or 144 FPS
- **Native Audio:** On (default) or Off

Everything else is available in the [in-game settings](playing.md).

## Uninstall

Close the launcher and game, then delete the Pinyon Shift folder. Nothing is registered as a service or startup entry.
