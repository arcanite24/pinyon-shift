---
title: Overview
section: Start
order: 1
description: Documentation for Pinyon Shift, the Xbox 360 release of Forza Horizon recompiled to run natively on Windows, Linux, the Steam Deck and Apple silicon Macs, with an Android alpha.
---

# Pinyon Shift

The Xbox 360 release of *Forza Horizon*, recompiled ahead of time into native code for Windows, Linux, the Steam Deck and Apple silicon Macs, with an Android alpha. Download the ready-to-run binary release, import your USA disc and Title Update 4, and play.

{{release}}

The download bundles the launcher and compiled runtime without any game files. Import your **Forza Horizon (USA)** ISO (or extracted folder) and **Title Update 4** (`tu00000001_00000000`), and the launcher verifies and extracts them locally in seconds — no compilers needed. Start with [Install on Windows](install.md), [Linux and Steam Deck](linux.md) or [macOS](macos.md). [Features](features.md) compares it with the original game and between platforms.

## Requirements

| | |
| --- | --- |
| Game | USA retail disc of *Forza Horizon*, serial `MS-2505`, title ID `4D5309C9`, as an ISO or an [extracted folder](install.md#use-an-extracted-folder), plus **Title Update 4** (`tu00000001_00000000`, required) |
| System | Windows 10 or 11, x64; x86-64 Linux or SteamOS; macOS 13.3 or newer on Apple silicon (Intel Macs experimental) |
| GPU | Vulkan 1.3. NVIDIA is tested; AMD and Intel are not qualified yet. On Windows, a GPU with only Direct3D 11 (feature level 11_0) runs the [experimental Direct3D 11 backend](renderer.md#direct3d-11), 1x only |
| CPU | 4 cores recommended |
| Disk | About 12 GB free for the extracted game and caches (no build toolchain needed) |

Android needs the game built on a PC first; see [Android](android.md).

## Status

A playable preview. Expect some rendering bugs and slowdowns. Vulkan is the only supported graphics API.

| Area | State |
| --- | --- |
| Code | The game's PowerPC code is translated to C++ and compiled. Nothing is interpreted or JIT-compiled while you play |
| Frame rate | 60 or 120 fps at the correct game speed (the console runs at 30) |
| Resolution | 1x to 4x internal resolution, FSR 1 output scaling, ultrawide with a 16:9 HUD |
| In game | Settings on <kbd>F6</kbd>, unified live cheats (<kbd>F7</kbd>/<kbd>F10</kbd>), photo export, achievements, save backups, 18 languages |
| DLC | Your own Xbox 360 packages, verified and imported. Title Update 4 (`v4`) is required and includes Rally and 1000 Club support |
| Mods | Asset, database, texture, Vulkan shader and native mods; see [Modding](modding.md) |
| Android | Developer alpha. About 60 fps on Snapdragon 8 Gen 2 handhelds |

## What's in the repository

The launcher, host code, build scripts and configuration. It does **not** contain the game, its assets, generated translations or retail disc bytes. Compiled binaries are published on GitHub Releases alongside `recomplauncher.json` for Easy Setup in Quiver Launcher and RecompLauncher. See [Legal](legal.md).

## Getting help

- Something went wrong: [Troubleshooting](troubleshooting.md).
- Found a bug: keep the launcher open while playing. If the game crashes, the launcher prepares a sanitized diagnostic ZIP and opens a prefilled [GitHub issue](https://github.com/arcanite24/pinyon-shift/issues). For other bugs, use **Report a problem** in the launcher.
