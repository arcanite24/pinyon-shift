# Installing and setup

Pinyon Shift ships as a ready-to-run binary release on GitHub Releases. No
compilers, CMake, LLVM, or Visual Studio Build Tools are required.

## Quick start (Download -> Import ISO + TU4 -> Play)

1. Download `PinyonShift-Launcher.zip` from the
   [latest release](https://github.com/arcanite24/pinyon-shift/releases/latest)
   and verify its SHA-256 against the published `.sha256` sidecar file.
2. Extract the full archive to a writable folder (keep `PinyonShiftLauncher.exe`,
   `bin/`, `config/`, `recomplauncher.json`, and `portable.txt` together).
3. Launch `PinyonShiftLauncher.exe`.
4. Drag and drop or browse for your legally dumped **Forza Horizon (USA)** ISO
   (or extracted disc folder) and **Title Update 4** (`tu00000001_00000000`),
   or choose a single folder containing both.
5. Confirm ownership and click **Import & Verify**. The launcher verifies SHA-256
   hashes and extracts the game files into `data/game/base/` and
   `data/title-update-v4/` in seconds.
6. Click **Play**. Press **F6** in game for live settings.

Title Update 4 (`v4`) is required for Pinyon Shift. The launcher verifies the
disc and TU4 locally; your game files never leave your machine.

## Easy Setup in Quiver Launcher and RecompLauncher

The release archive includes `recomplauncher.json` at the root for automatic
**Easy Setup / Easy Install** discovery in both **Quiver Launcher** and
**RecompLauncher**:

1. Add `arcanite24/pinyon-shift` (or import the extracted release folder).
2. When prompted, select a single folder containing both your **Forza Horizon
   (USA)** ISO (or extracted disc) and **Title Update 4**
   (`tu00000001_00000000`).
3. RecompLauncher / Quiver runs:
   `PinyonShiftLauncher.exe --recomplauncher-prepare "<folder>"`
   which extracts and verifies into `data/game/base/default.xex` and
   `data/title-update-v4/media.zip`.
4. After setup completes, both launchers expose Display Mode, VSync, Target
   Resolution, Native Quality Preset, Renderer, Upscaler, FPS Limit, and Native
   Audio directly in their settings UI and launch via `--play`.

## Launcher settings

The **Settings** panel configures the promoted **Native ForzaTech** Vulkan 1.3
renderer and writes to `data/config/pinyon_shift.toml`:

- **Display Mode:** Borderless (default), Fullscreen, or Windowed
- **VSync:** On (default) or Off
- **Target Resolution:** Desktop Native (default), 1920x1080, 2560x1440, or 3840x2160
- **Native Quality Preset:** Retail Pure (default), Low, Medium, High, or Ultra
- **Renderer:** Native ForzaTech (default) or Xenos Legacy
- **Upscaler:** Bilinear, CAS, FSR 1, FSR 2, FSR 3, or DLSS
- **FPS Limit:** Unlocked (default), 60, 120, or 144 FPS
- **Native Audio:** On (default) or Off

## Game language

Press **F6** at the title screen or during play, open **Profile -> Language**,
choose a language and region, and restart the game to apply it.

## Updating

When a newer release is published on GitHub, the launcher shows **Update to
<version>** in its footer. It downloads the new binary release archive, verifies
its SHA-256 digest, swaps the launcher and `bin/` runtime files, and restarts.
Your saves, settings, extracted disc, TU4 files, mods, and caches in `data/`
are preserved across updates. Set `PINYON_SHIFT_UPDATE_CHECK=0` to disable
startup update checks.

## Portable layout

Releases ship with an empty `portable.txt` beside `PinyonShiftLauncher.exe` so
everything stays self-contained:

```text
PinyonShift/
  PinyonShiftLauncher.exe
  recomplauncher.json
  portable.txt
  bin/                  compiled game executable, DLLs, upscalers, extractor
  config/               supported disc/TU4/DLC catalogs and release metadata
  data/
    game/base/          verified extracted Forza Horizon (USA) disc
    title-update-v4/    verified Title Update 4 (required)
    user/               saves, ForzaProfile, screenshots, backups
    config/             pinyon_shift.toml
    mods/               installed mods
    cache/              shader caches
```

Extract into a writable location (not Program Files). Nothing is written to
`%LOCALAPPDATA%\PinyonShift` or the registry when `portable.txt` is present.
