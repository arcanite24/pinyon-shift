---
title: Android
section: Playing
order: 2
description: Build Pinyon Shift for an Android handheld from the launcher and install it over Wi-Fi.
---

# Android

A developer alpha. The Android build is the unified TU4 (`v4`) recompiled game, cross-compiled for arm64 with Native ForzaTech (`libshift_forzatech_render.so` and `libshift_forzatech_audio.so`), AMD FidelityFX Vulkan, and bundled Mesa 27 Turnip Shift v1 (Adreno 7xx) + Turnip Shift Gen8 (Adreno 8xx) + Turnip Gen8 V37, all 16 KiB-page-aligned inside `pinyon-shift.apk`. It's built locally from your own disc and never published or shared.

## Requirements

- A Windows PC where the game is already built and plays.
- About 15 GB free on the PC's install drive. The launcher downloads the pinned Android SDK, NDK and JDK 17 when the PC has none, after you accept the Android SDK license. With Android Studio's SDK already installed, it adds the missing packages to that SDK with its own pinned command-line tools. When the release carries a prebuilt app shell (the app, runtime and renderer, nothing from the game), the launcher downloads only the shell, the NDK and platform-tools: no JDK, no SDK manager, and the PC compiles only the game code. The launcher aligns and signs the APK itself, with the same key as before.
- An arm64 device with an ARMv8.2 CPU (for example, Cortex-A55 or Cortex-A75), Android 13 or later and a Vulkan 1.3 driver, about 8.5 GB free for the extracted base disc and required Title Update v4 (`default.xexp`, facade `.xexp`s, and `media.zip`). A later phone release date alone does not establish the CPU's instruction support.
- Tuned for Snapdragon 8 Gen 2 or newer (Adreno 740 and up).
- **Mali, Tensor, Exynos and Dimensity GPUs** need an opt-in on the app's setup screen before the game starts: tick **Allow GPUs without vertex shader stores** (long-press the icon, **Get files from PC**, scroll to Experimental). The setup screen shows a hint when the device has no Qualcomm GPU driver. See [troubleshooting](#troubleshooting).

Tested chips: Snapdragon 8 Gen 2 (Adreno 740) and 8 Elite (Adreno 830) in the table below, a Pixel 7 Pro (Mali-G710, with the opt-in) at about 43 fps, and a Galaxy Tab S10 Ultra (Dimensity 9300+, Mali-G720 Immortalis MC12, with the opt-in). On the tablet the race route at the Android defaults with no frame limit runs at a median of 21.7-23.0 ms a frame (43-46 fps), limited by the GPU (21.3-22.3 ms of GPU time a frame), in two runs. Two defaults for Mali GPUs and large screens bring it to about 20 ms in the race's busiest stretch (frames over 33 ms from about 20 to 4-5 a run): a new setup on a Mali GPU starts at SCENE SHADING > COARSE, and on a screen larger than twice the game's output the image is presented at half the display's size and scaled up by the display hardware. Builds before ShiftGlue's two Mali fixes of 2026-11-01 (an oversized bindless set and a doubly ended occlusion query) crash there within a race. Every other chip, including Exynos, has not been tested.

Older devices remain unqualified. The [minimum-requirements audit](https://github.com/arcanite24/pinyon-shift/blob/dev/docs/android/MINIMUM_REQUIREMENTS.md) explains which CPU instructions, Android APIs and Vulkan features the build uses, and what must be tested before lowering these requirements.

## Install standalone or over Wi-Fi

Once `pinyon-shift.apk` is installed on the device, you can import your Forza Horizon (USA, `MS-2505`) base disc and required Title Update 4 (`v4`) completely standalone through the setup screen's **Choose file…** or **Choose folder…** buttons — or copy them from your PC over Wi-Fi:

- **Base disc:** raw Xbox 360 `.iso` (extracted directly on-device via built-in XDVDFS reader with SHA-256 verification of the executables, skipping `$SystemUpdate`), or an already-extracted disc folder (`default.xex`, facades, `media/`).
- **Title Update 4 (`v4`, required):** a `.zip` containing `tu00000001_00000000` (such as `Forza_Horizon_(World)_(v4)_(4000D145)_(Title_Update).zip` with `4D5309C9/000B0000/tu00000001_00000000`), a `.zip` of the four extracted TU4 files (`default.xexp`, `SpeechFacade_default.xexp`, `XMediaFacade_default.xexp`, `media.zip`), the raw STFS package `tu00000001_00000000`, or an extracted TU4 folder. You can select multiple files at once with **Choose file…** or pick a single folder holding both with **Choose folder…**.

Or copy from your PC over Wi-Fi:

1. In the launcher, choose **Android**, then **Build APK**. The first build takes 20 to 60 minutes.
2. Choose **Share on Wi-Fi**. Scan the QR code with the device's camera, download the app and open it. Android asks once to allow the browser to install apps; Windows asks once to allow the launcher on private networks.
3. The app finds the PC on the local network and asks for the six-digit code the launcher shows. It then lists what the PC offers: the game files (7.2 GB, required), title update v4 (required), imported DLC, the PC's enabled mods, custom radio stations and the XE mod, and your PC save. Then **Play**.

No USB debugging is needed. Your PC save is never copied unless you select it, and the device's own save is backed up first. An interrupted copy resumes where it stopped. To copy more later, long-press the app icon and choose **Get files from PC**. When the PC offers a newer build of the app, the setup screen says so and offers **Install update**; a base build is never offered to a device that has title update v4.

Mods, radio and XE copy together, because the patches the PC builds for them match exactly its set of enabled mods. Files the PC no longer has are moved to `backups` on the device. Native mods (a PC library) aren't shared, and XE isn't shared to a v4 app.

The launcher serves only while sharing is on, only to private network addresses, and only the files it listed. The pairing code changes each time sharing starts, and ten wrong codes stop the share. Nothing goes from the device to the PC.

## Install over USB

With USB debugging on, **Install over USB** in the launcher does the same with adb. From a repository checkout:

```bash
python tools/pinyon.py android build
python tools/pinyon.py android install
python tools/pinyon.py android push-data
```

`push-data` copies the extracted game into `Android/data/studio.deimos.pinyonshift/files/game/base` and resumes if interrupted. It also sends the list of free-roam pipelines the game builds behind the title (written from your disc and DLC on the first push), so new scenery doesn't stop a frame to compile; pass `--state-root` to take it from another PC state. Saves, settings, logs and mods live beside it in `files/state`, laid out as on the PC.

After the game has run once on a device, `python tools/pinyon.py android shader-pack` makes a shader pack for it: it starts the game to the title screen over adb, collects the SPIR-V of every shader the device's pipeline storage names, builds a pack and puts it in the state's shader cache. Later starts load the pack instead of translating those shaders: on the Odin 2 (Adreno 740), 711 shaders, shader translation at start 0.52 to 0.07 s and start to title 2.99 to 2.66 s. The pack belongs to the device and build it was made on; run the command again after updating. Stop the game first; the command refuses while it runs.

## Presets, upscaling, frame generation, and drivers

The Android app opens into a console-style, controller-navigable launcher (Play, Display/Graphics settings, Driver selection, Setup/Import, and in-game Return to Launcher / Exit). **SETTINGS > GRAPHICS** uses the same unified Native ForzaTech menu as the PC build, with smooth 60 fps hardware-tier defaults chosen on first launch (and a one-click **RECOMMENDED DEFAULTS** reset row). Native ForzaTech persists its Vulkan pipeline cache (`shift_forzatech_vk_cache.bin`), keeping warm startups near-instant (~113 ms init) and live quality preset switches stutter-free (0–36 ms):

| Hardware tier | Example GPUs | Default resolution & AA / upscaler | Quality preset |
| --- | --- | --- | --- |
| Android Flagship (8 Elite) | Adreno 830 / 840 | 1080p Native (100% scale, 2x MSAA, no upscaling) | Retail Pure (2048px shadows, 8x AF, VRS, 60 fps cap) |
| Android High (8 Gen 2 / 3) | Adreno 740 / 750, Immortalis-G720/G925 | 720p Native (100% scale, 2x MSAA, no upscaling) | Retail Pure (1024px shadows, 8x AF, VRS, 60 fps cap) |
| Android Balanced | Adreno 6xx, mid-range Mali | 720p + Qualcomm SGSR 2 (85% scale) | Low (1024px shadows, 2x AF, VRS, 60 fps cap) |

- **Anti-aliasing & upscaling:** **Qualcomm SGSR 2** (`sgsr2`, 2-pass FP16 mobile temporal AA + upscaler) is the recommended mobile replacement for 1x/2x MSAA, using Native ForzaTech depth, per-pixel motion vectors, and Halton jitter at 1x MSAA bandwidth. Measured side-by-side on the Odin 2 Portal (Adreno 740, `fh1-free-roam.fh1test`, 85% scale `1632x918 -> 1920x1080`), SGSR 2 runs **39% faster than Native TAA** and **5.3x faster than desktop FSR 3** (`1.10 ms` at full 680 MHz clock; `3.36 ms` vs `4.67 ms` TAA vs `17.97 ms` FSR 3 at idle 220 MHz clock) while keeping power lines, car creases, and foliage clean. **Qualcomm NPU SR (HTP)** (`qnn_sr`) runs double-buffered async 2x neural super-resolution with 3x3 YCoCg variance-clamped temporal motion-vector history accumulation on Qualcomm Hexagon HTP via zero-copy `AHardwareBuffer` DMA-BUF (`ahwb_mode=1`, `QNN v2.42.0`, `DCVS_V3` + `HMX_V2` + `250 µs` HMX power-collapse `async_eco`, non-Prime worker pinning); the APK bundles QNN HTP host libraries, `V73`–`V85` stubs, pre-compiled `O:3 + 8 MB VTCM` Hexagon V79 models (`quicksrnet_2x_v79_sr.qnn.bin`, `1200x752 -> 2400x1504`), and portable `.npuw` weight packs compiled once on-device via on-demand `libQnnHtpPrepare.so` + SoC-matched `Skel` into app-private storage (`getFilesDir()/npu/runtime`) for `V73`/`V75`/`V79`/`V81`/`V85`. Measured live on the RedMagic Astra (Snapdragon 8 Gen Elite / Hexagon V79 + `turnip-shift-gen8`, 3D freeroam driving), `qnn_sr` executes in `3.80–5.05 ms` steady-state (`avg 4.11–4.28 ms` in `async_eco`, `6.57 ms` first frame) and holds `98.7–99.7%` hardware OLED scanout lock at `16.59 ms` (`|dhw| p50/p95/p99 = 0.00 ms`, `margin_p05 = 7.73–8.57 ms`, `late = 0`). **Adreno Neural Fusion SR** (`anf_sr`, `libanf.so`) activates automatically on Adreno 840/845/850 with stock Qualcomm Vulkan + OpenCL and falls back cleanly to SGSR 2 on Adreno 830 / Turnip. **Native TAA**, **FSR 1**, **CAS**, **FSR 2 / FSR 3**, and spatial **SMAA 1X** / **FXAA** are also selectable in **SETTINGS > GRAPHICS**.
- **Frame generation:** **Motion-Vector FG (2X)** (`mvfg`, lightweight Vulkan compute motion-vector interpolation, ~0.4 ms at full clock / +1.38 ms at 220 MHz, 2x faster than FSR 3 FG on Adreno 740), **Qualcomm NPU FG (2X)** (`qnn_fg`, 2-frame motion-compensated Hexagon HTP disocclusion-fusion model `fg_fusion_v79_fg.qnn.bin` compiled with `O:3 + 8 MB VTCM` + `balanced` HMX voting, `1200x752x8 -> 1200x752x4`, plus portable `.npuw` on-device compile for `V73`–`V85`; set display refresh to 120 Hz for 2x scanout), **Adreno Neural Fusion FG** (`anf_fg`, Adreno 840+ stock Vulkan + OpenCL with automatic MVFG fallback), and **AMD FSR 3.1.3 FG** (`fsr3`) are available in **SETTINGS > GRAPHICS > FRAME GENERATION**, keeping the Native ForzaTech HUD crisp over generated frames.
- **Legacy Xenos presets:** Switching **3D RENDERER** to **XENOS** exposes the legacy `ULTRA LOW 30`, `SMOOTH 60`, and `QUALITY 30` Xenos presets.

On Adreno 7xx the bundled Mesa 27 **Turnip Shift v1** driver (SDK 35, Vulkan 1.4, `VK_KHR_fragment_shading_rate`, fast-locking `PROFILED` autotuner) is chosen automatically. On Adreno 8xx (`825`/`830`/`840`, Snapdragon 8 Elite) the bundled Mesa 27 **Turnip Shift Gen8** driver (`turnip-shift-gen8`, Android 16 AIMapper5/QCOM UBWC swapchain gralloc support + fast-locking `PROFILED` autotuner + `TUNE_SMALL`) is chosen automatically, with Turnip Gen8 V37 also bundled. On the Odin 2 Portal (Adreno 740, Native ForzaTech 1920x1080 Retail Pure, `fh1-free-roam.fh1test`), Turnip Shift v1 measures 8.18 ms median GPU time (122.2 fps GPU-equivalent, 9.25 ms / 108.1 fps presented, 0 present stalls) versus 8.84 ms GPU (9.96 ms / 100.4 fps presented) on Turnip Gen8 V37, and 7.82 ms GPU (8.75 ms / 114.3 fps presented) at 85% render scale with FSR 1. On the RedMagic Astra (Adreno 830, `2400x1504` 120 Hz OLED, Native ForzaTech with zero Xenos draws), Turnip Shift Gen8 measures `4.61–5.45 ms` median GPU (`p95 6.77–7.42 ms`, `59.85 fps`, `99.0–99.7%` OLED scanout lock, `0` queue lock stalls) at Q3 + SGSR 2 75%, `9.06 ms` median GPU (`59.82 fps`, `99.0–99.7%` scanout lock) at Q4 Retail Pure 100% native `2400x1504`, and `119.66 fps` effective output (`97.3–99.7%` at `8.30 ms`) with MVFG 2x at 120 Hz — versus `~28 ms` (`p95 36.07 ms`, `41.63 fps`, `470` queue locks) on the system Qualcomm driver and `8.32 ms` on Turnip Gen8 V37. Other GPUs use the system driver. **SETTINGS > GRAPHICS > GPU DRIVER** picks the driver for the next start. **IMPORT DRIVER (.ZIP)** adds an adrenotools package, including Qualcomm driver packages; the log's `Vulkan device` line shows which driver version runs. **GPU Turbo** (`android_gpu_turbo`, toggleable in both the Android launcher and **SETTINGS > GRAPHICS**) is enabled automatically on air-/fan-cooled gaming handhelds (AYN Odin 2/Portal, Retroid Pocket, AYANEO Pocket, RedMagic, or any device with a readable fan cooling node) and defaults to **Off (DVFS)** on passively cooled phones to avoid thermal clock cliffs.

Where a phone's fastest cores form their own cluster of two or more (the Snapdragon 8 Elite's two 4.32 GHz cores), the GPU command decoder thread is pinned to them. Left to the scheduler it spent whole stretches on the slower cores: in an in-run A/B on the Astra at the 60 fps limit, 25 % of frames took over 17.5 ms and the decoder 16.2 ms of CPU a frame, against 2 % and 10.2 ms pinned, with the same GPU time. Phones with a single fastest core, such as the 8 Gen 2 and 8 Gen 3, are left alone. The `android_thread_cores` setting overrides it (`NAME=CORES` entries separated by semicolons, `off` to disable).

## HDR calibration

Keep brightness and the display mode fixed, and turn adaptive brightness off
while calibrating. **SETTINGS > DISPLAY > HDR CALIBRATION** shows the selected
signal levels; Android and the display may tone-map them before they reach
the panel. If the peak square never disappears, keep the existing peak
pending a measured calibration. Patterns replace the guest image and HUD;
HDR COMPARE is suspended while they are shown and resumes when you leave calibration.

HDR10 and calibration chart visibility were checked on the Odin 2 Portal with SYSTEM and Turnip at fixed brightness and refresh. The captured paper-white chart is identical with compare on or off; this does not measure panel luminance. The RedMagic Astra's
calibration remains unqualified ([#566](https://github.com/arcanite24/pinyon-shift/issues/566));
there is no measured Astra preset. The reported luminance is not a panel
measurement. The [Android reference](https://github.com/arcanite24/pinyon-shift/blob/dev/docs/ANDROID.md#hdr-calibration)
describes the driver comparison, display diagnostics and measurements needed
to qualify it.

## Measured devices

| Device | SoC and GPU | Driver | Measured (Free Roam, 1080p) |
| --- | --- | --- | --- |
| AYN Odin 2 Portal | Snapdragon 8 Gen 2, Adreno 740 | Turnip Shift v1 (Mesa 27) | Native ForzaTech 1080p: 8.18 ms GPU (108 fps presented; 114 fps @ 85% FSR 1) |
| AYN Thor (Max) | Snapdragon 8 Gen 2, Adreno 740 | System Vulkan | About 60 fps (Xenos SMOOTH 60) |
| RedMagic Astra (nubia NP05J) | Snapdragon 8 Elite, Adreno 830 | Turnip Shift Gen8 (Mesa 27) | Native ForzaTech `2400x1504`: `5.45 ms` GPU (`59.85 fps`) @ Q3 SGSR 2 75%; `9.06 ms` (`59.82 fps`) @ Q4 Retail Pure; `119.7 fps` @ MVFG 2x 120 Hz |

The Thor row was measured before SMOOTH 60 moved from no MSAA to 2x. The RedMagic Astra row uses Native ForzaTech Stage 4 with zero-Xenos UI4 elision and `VK_GOOGLE_display_timing` hardware OLED pacing (`99.0–99.7%` within `15.8–17.5 ms`, `late = 0`).

## Controls

A built-in, Bluetooth or USB controller works as on the PC. On a touch screen, on-screen controls appear at the first touch and hide 20 seconds after the last one. Android's Back opens **SETTINGS**; inside the menus it steps back. Clicking both sticks shows the performance panel.

The touch controls follow the window and its display cutouts. Their on-screen
positions match their touch targets even when Android renders at a lower
resolution than the display.

## Troubleshooting

On older Linux kernels, including the Pixel 3 XL's reported 4.9.337 kernel,
the runtime now checks that a fixed allocation actually maps the requested
address. This prevents a relocated mapping from leaving a reused guest stack's
guard inaccessible. A native ARM64 probe on the Odin 2 Portal's 4 KB pages
reproduced the failure with old-kernel mapping behavior simulated and passed
with the fix. A current Pixel 3 XL launch is still needed to qualify that
device. The stack fault in issue #556
does not by itself show GPU memory exhaustion. The investigation is recorded
in [facade lifetime faults](https://github.com/arcanite24/pinyon-shift/blob/dev/docs/FACADE_LIFETIME_FAULTS.md).

| Symptom | Cause |
| --- | --- |
| Build APK reports `symbol-order-base.txt`, `symbol-order-v4.txt` or `camera_tuning_tests.cpp` missing | An older source ZIP omitted required build inputs. Update the launcher and its installed sources, then retry Build APK |
| Build APK stops at "Install the Android SDK packages" | The packages download from dl.google.com. The launcher retries a failed download three times; if it still fails, the log (`.local/logs/android-sdk-install.log`) shows the connection error, so try another network or a VPN and run Build APK again, which keeps what was installed. "Java version 17 or higher is required" meant an old Java on the PC; the launcher now ignores any JDK older than 17 or without `keytool` and downloads its own |
| Build APK stops at "Build the Android package" with "could not find git" | CMake fetches AMD's FidelityFX source with git. The launcher now puts the Git it already installed for the PC build on the path for that step |
| The app doesn't find the PC | Different networks, a network that blocks broadcasts, or Windows Firewall. Enter the address the launcher shows and allow the launcher on private networks |
| The app closes at once | The game files are missing. Open it from the app icon, or run `push-data` again |
| The game closes at start on a Mali GPU (Google Tensor, Exynos, Dimensity) | The GPU can't write memory from vertex shaders. Experimental: open the setup screen (long-press the icon, **Get files from PC**) and tick **Allow GPUs without vertex shader stores**. The game skips those writes; none were seen in FH1's censused scenes, and a Pixel 7 Pro (Mali-G710) ran at about 43 fps ([details](https://github.com/arcanite24/pinyon-shift/blob/dev/docs/ANDROID.md#troubleshooting)) |
| RESOLUTION SCALE offers only 1X | Higher scales need more shared memory than a phone has |
| No sound | No output device could be opened. The game runs silently instead of stopping |

The full Android reference, including DLC and title update v4 on Android, is in [docs/ANDROID.md](https://github.com/arcanite24/pinyon-shift/blob/dev/docs/ANDROID.md).
