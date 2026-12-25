---
title: Linux and Steam Deck
section: Start
order: 3
description: Build and play Pinyon Shift natively on Linux and the Steam Deck, then add it to Steam.
---

# Linux and Steam Deck

A native Linux binary release, not Proton. Download the release archive, import your **Forza Horizon (USA)** ISO (or extracted disc) and **Title Update 4** (`tu00000001_00000000`), and play — no compiler toolchain required.

## Steam Deck

You need your ISO of the USA retail disc (`MS-2505`), Title Update 4 (`tu00000001_00000000`), and about 12 GB free.

1. Hold the power button and choose **Switch to Desktop**.
2. Copy your ISO and `tu00000001_00000000` onto the Deck (into one folder works for Easy Setup), from a USB drive, a microSD card or the network.
3. Download `PinyonShift-Launcher-linux-x86_64.tar.gz` from the [latest release](https://github.com/arcanite24/pinyon-shift/releases/latest).
4. In Dolphin, right-click it, choose **Extract → Extract archive here**, open `PinyonShift` and double-click `PinyonShiftLauncher`.
5. Choose your ISO and Title Update 4 (or the folder containing both), confirm ownership and choose **Import & Verify**.
6. Choose **Add to Steam**. Steam restarts with the entry and its artwork.
7. Return to Gaming Mode. Pinyon Shift is in your library under **Non-Steam**.

The archive includes `portable.txt` and `recomplauncher.json`, so all game files and saves stay in `data/` beside the launcher and work automatically with Quiver Launcher and RecompLauncher Easy Setup. SteamOS needs no unlocking, password or developer mode.

The race and free roam hold 60 fps at 1x within the Deck's default 15 W limit. Linux draws the scene's three tiles in one pass (**SINGLE-PASS SCENE** in the graphics settings, on in every preset but PERFORMANCE 120), which takes 2.5-3 ms of CPU a frame off the Deck in a race. Leave **Manual GPU Clock** off in the Performance settings: with it on, Steam can pin the GPU at 200 MHz and the game drops to about 10 fps.

## Linux PCs

- x86-64 with SSE4.1 (the build uses x86-64-v3 when the CPU has it), and a Vulkan 1.3 driver (RADV from Mesa 23 or newer, or NVIDIA's).
- glibc 2.31 or newer, `python3` 3.9 or newer, `git` and GLib.
- About 12 GB free for the extracted game and caches.

Extract the same archive, run `PinyonShiftLauncher` and follow the steps from step 5. The launcher also adds the game to your applications menu.

From a terminal, in the extracted source:

```bash
python3 tools/pinyon.py setup --iso ~/Downloads/forza-horizon.iso
python3 tools/pinyon.py launch
python3 tools/pinyon.py shortcuts add
```

The game and its FidelityFX library (FSR 2 and FSR 3) build with the pinned
LLVM compiler and Steam Runtime SDK; SteamOS needs no system GCC. The
FidelityFX build inherits the game's toolchain and flags, including when an
existing build is updated. If 0.6.0 stopped there with `crtbeginS.o` or
`-lgcc` missing, update to source containing the fix for #681 and retry
`python3 tools/pinyon.py setup --build-only`. A clean FidelityFX build and
retry passed on the Steam Deck LCD with SteamOS 3.7.19, LLVM 20.1.8 and Steam
Runtime SDK 3.0.20260805.254768. See [Linux troubleshooting](https://github.com/arcanite24/pinyon-shift/blob/dev/docs/LINUX.md#troubleshooting).

## DLC, title update and saves

The launcher's **DLC** panel imports your own DLC packages and the title update, as on Windows ([DLC and title update](dlc.md)); **Import a save** brings a save from another install or from Xenia. On a Steam Deck the 21 packages give the same 84 DLC cars as on Windows, and the v4 build runs the offline 1000 Club and reaches the Rally stage intro. The launcher also builds the Android app and shares it over Wi-Fi when the Android SDK command-line tools and a JDK 17 are installed.

More detail, including uninstalling and troubleshooting, is in [docs/LINUX.md](https://github.com/arcanite24/pinyon-shift/blob/dev/docs/LINUX.md).
