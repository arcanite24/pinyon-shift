---
title: Settings and controls
section: Playing
order: 1
description: Keyboard shortcuts, graphics presets, language, controllers, saves and photos in Pinyon Shift.
---

# Settings and controls

Most settings live in the game, on <kbd>F6</kbd>, and apply at once. MSAA and the language are among the few that need a restart.

## Keys

| Key | Action |
| --- | --- |
| <kbd>F6</kbd> | Settings. Also **SETTINGS** in the pause menu |
| <kbd>F3</kbd> | Performance panel: the game's frame rate, the frames shown (real and generated with frame generation), render and output size, HDR and V-sync, the build line (version, commits, build time) to quote in a bug report, the live **Frame Profiler & Hitch Detector** (sticky last-hitch culprit, GPU pass ms breakdown, Native vs Xenos CPU ms budget, Windows per-thread CPU ms, **Trace Mode** toggle and **Dump Trace** button writing Perfetto/Chrome JSON traces to `logs\traces`), and—when the optional Native ForzaTech 3D renderer is enabled—its live VRAM, draw/cull, world-chunk, crowd, VFX and Time-of-Day telemetry. It grows with the window; `debug_overlay_scale` sets its size |
| <kbd>F7</kbd> / <kbd>F10</kbd> | [Cheats](#cheats): unified live menu for credits, fame, wristband, vehicle repair/boost, landmarks/barn finds, time, weather, AI, and camera (enabled by default, no restart) |
| <kbd>Shift</kbd>+<kbd>F7</kbd> | [Achievements](#achievements) (also in **F6 > ACHIEVEMENTS**) |
| <kbd>F2</kbd> | Hide or show the HUD (minimap, speedometer, banners), for screenshots. Menus and photo mode still draw |
| <kbd>F8</kbd> | Save the current frame as a PNG photo |
| <kbd>F11</kbd> | Fullscreen. Also <kbd>Alt</kbd>+<kbd>Enter</kbd> |

To quit, choose **QUIT GAME** at the bottom of <kbd>F6</kbd>, or close the window. Both finish a photo in progress and the save backup first.

On a Mac, where the F-keys are media keys, use <kbd>Cmd</kbd>+<kbd>,</kbd> for the settings, <kbd>Ctrl</kbd>+<kbd>Cmd</kbd>+<kbd>F</kbd> for fullscreen, <kbd>Cmd</kbd>+<kbd>Shift</kbd>+<kbd>P</kbd> for a photo, <kbd>Cmd</kbd>+<kbd>T</kbd> for cheats and <kbd>Cmd</kbd>+<kbd>Q</kbd> to quit.

Mac fullscreen uses a borderless window on the current desktop. If an older
build turns black when changing fullscreen, rebuild; the presenter now keeps
the Metal drawable at the window's swapchain size. The visible result still
needs checking on other Macs ([macOS qualification](platforms.md#macos-on-apple-silicon)).

On a controller, hold **Back + Start** together (View + Menu on a Steam Deck) to open the settings, and **LS + RS** for the performance panel; both chords can be changed in **F6 > CONTROLS > CONTROLLER**.

### Driving on a keyboard

| Key | Control |
| --- | --- |
| <kbd>W</kbd> / <kbd>S</kbd> | Throttle / brake |
| <kbd>A</kbd> <kbd>D</kbd> or <kbd>←</kbd> <kbd>→</kbd> | Steer. The arrows also move through menus |
| <kbd>Space</kbd> | Handbrake; accept in menus (also <kbd>Enter</kbd> or a left click) |
| <kbd>E</kbd> / <kbd>Q</kbd> | Shift up / down. <kbd>E</kbd> and <kbd>Backspace</kbd> are also B (back) |
| <kbd>R</kbd> | Rewind |
| <kbd>C</kbd> | Camera |
| <kbd>Z</kbd> | Clutch |
| <kbd>I</kbd> <kbd>J</kbd> <kbd>K</kbd> <kbd>L</kbd> | Look around |
| <kbd>Tab</kbd> or <kbd>M</kbd> / <kbd>Esc</kbd> | Back / Start (pause) |
| <kbd>Shift</kbd>+arrows | D-pad. The radio changes station on the D-pad, so use these (the keys behind them are `keybind_dpad_*` and can be rebound) |

Keys can be rebound in **F6 > CONTROLS**, and **RESET KEYS** returns to this layout. An install from before this layout keeps the keys it had until then.

When the game asks for text, for example a name on its on-screen keyboard, you can type it on the keyboard.

The mouse pointer hides over the game window after about three idle seconds and comes back when you move the mouse.

## Achievements

<kbd>F7</kbd> (or **ACHIEVEMENTS** in <kbd>F6</kbd>) opens the achievements screen. The header shows your gamerscore and the festival wristband it has reached: the bands go from Yellow at 5 % of the gamerscore you can earn offline to Gold at 90 %. The first tab, **ALL**, shows everything; the others split the achievements into Career, Racing, Fame, Explore, Festival and Online, with Rally and 1000 Club when those packages are installed.

Each tile shows the icon (grey while locked), the gamerscore and, where the save counts it, a progress bar: wristbands, discount signs and Festival Racers beaten. On **ALL**, the **ALMOST THERE** row lists the three locked ones nearest to unlocking. Online and Rivals achievements need Xbox Live, which is gone, so they are marked and left out of the tiers.

| Pad | Keyboard | Action |
| --- | --- | --- |
| LB / RB | <kbd>Q</kbd> / <kbd>E</kbd>, <kbd>Tab</kbd> | Previous / next tab |
| X | <kbd>R</kbd> | Change the sort: title order, nearest, locked first, recent, value |
| Y | <kbd>T</kbd> | Track the focused achievement, or stop tracking it |
| A / B | <kbd>Enter</kbd> / <kbd>Esc</kbd> | Details / back |

The mouse wheel and a swipe scroll, and a click opens a tile. A tracked achievement shows its name and progress on the free-roam HUD until it unlocks; the choice is kept in `achievements/pinyon-shift-ui.toml` beside the unlock records.

An unlock slides in with the icon, a count-up of the gamerscore and the game's own HUD reward sound (`pinyon_shift_achievement_sound`); 50 G achievements get a larger card, and finishing a category or reaching a new wristband adds a banner. `pinyon_shift_achievement_milestones` (off by default) also notifies at a quarter, half and three quarters of a counted achievement, at most once a minute; the tracked one always notifies.

## Graphics presets

| Preset | Resolution | MSAA | Output | Rate | Notes |
| --- | --- | --- | --- | ---: | --- |
| Ultra Low 30 | 1x | Off | Bilinear | 30 | For integrated graphics on 2 CPU cores, which the launcher recommends it for. As Low-spec 60 without the sun's shadows, with the car reflections updated at a quarter rate, the scene drawn in one pass and textures at most 256 texels across, at the console's own 30 fps. Choosing another preset turns these back on |
| Low-spec 60 | 1x | Off | Bilinear | 60 | The default for a new install. The game's own texture filtering, no FXAA. On Linux, models switch to their coarser versions at half the usual distance (fewer draws, no visible change in our captures). Needs 4 CPU cores and about 1.1 GB of graphics memory |
| Balanced 40 | 1x | Off | Bilinear | 40 | As Low-spec 60 at a third of the CPU work of 120. Paces evenly on 120 Hz and 40 Hz displays. Recommended below 4 CPU cores |
| Performance 120 | 1x | Off | FSR 1 | 120 | The default on a discrete GPU with 6 GB or more, 6 or more CPU threads and a 120 Hz display |
| Quality 60 | 2x | 4x (2x on a Mac) | Bilinear | 60 | On a Mac the game's 4x surfaces keep two samples each: 4x held 51 fps on an M4 Pro, 2x 60 |

**F6 > DISPLAY > FRAME RATE** sets the one rate the game simulates and draws at: 30, 40, 60, 120, 144 or 240, or **DISPLAY** for the display's refresh rate. 40 is a third of 120 Hz. No second limiter sits behind it, so no frame the game draws is dropped, and **VSYNC** only decides whether a frame waits for the display. At 240 on multivac (an RTX 4080), a free-roam route ran at a median 233 fps, and the game clock stayed within the route's real-time check (game time 1.06 times wall time; the check allows 0.95 to 1.08).

The lowest hardware tried so far, a 2017 laptop with an Intel i5-8250U and either an Intel UHD 620 or a GeForce 930MX, reached 20 fps on Ultra Low 30 and 10 fps or less with the 930MX ([numbers](performance.md#an-old-laptop)). Ultra Low 30 is a target there, not a promise.

On the M4 Pro Mac mini, full screen, a free-roam drive holds 120 fps at 1x
and 60 fps with QUALITY 60. Start with LOW-SPEC 60 and raise
scale or MSAA separately; [the measured matrix](platforms.md#macos-on-apple-silicon) gives
the limits of that test.

Where the sun's shadows are off (**SHADOWS > OFF BY DAY**, Ultra Low 30, and the Android presets that turn them off), the game still draws them from 18:50 to 08:02 game time: the same passes light the road in front of the headlights.

1x is the console's 1280 × 720; up to 4x is available (whole multiples only; the console's render targets are scaled in whole steps, so there is no 1.5x). On a 1080p screen that leaves two choices: 1x (720p) scaled up with FSR, XeSS or DLSS, or 2x (1440p) scaled down, which costs more GPU time. Output scaling is bilinear, CAS or FSR 1, plus **NATIVE TAA** (a built-in Karis-weighted temporal pass that runs on every Vulkan GPU without an external runtime), **FSR 2**, **FSR 3** and **FSR 4** (AMD FidelityFX SDK 2.4.0, including INT8/FP8 ML upscaling on supported RDNA GPUs), **Intel XeSS** (3.0.2 native Vulkan DP4a + XMX, cross-vendor), and **NVIDIA DLSS** (310.9.16 on Windows RTX GPUs with DLSS 4.5 automatic per-mode presets: K for DLAA/Quality/Balanced, M for Performance, L for Ultra Performance, configurable via **DLSS PRESET**). When the internal resolution equals the display's (for example 2x on a 1440p display or 3x on a 2160p one), DLSS runs as DLAA and FSR 2/3/4, XeSS or Native TAA as native anti-aliasing instead of scaling. Under Native ForzaTech, temporal upscaling automatically applies a negative texture mip LOD bias (`log2(render / output)`) and renders the Stage 4 Native HUD separately so the HUD stays crisp and free of upscaler or frame-generation trails. Setup provides them all: it downloads AMD's FidelityFX 2.4.0 runtime, Intel's XeSS 3.0.2 runtime and NVIDIA's DLSS runtime on Windows into `upscalers/` beside the game, and builds the FidelityFX library on Linux, macOS and Android. A newer DLL in its own `upscalers/<provider>/<version>/` folder is used first. An upscaler that is set but cannot run (DLSS without an RTX GPU, or on Linux and macOS) shows "(UNAVAILABLE)" and the game uses FSR 1, as the resolution line under the settings says. **SHARPENING** sets how much FSR sharpens. **SCENE RESOLUTION > 540P** has the game draw its scene at 960 × 540 instead of 1280 × 720, which is then scaled up (RESOLUTION SCALE multiplies either size). It saved 15.6 % of the GPU's frame on Intel UHD 620 graphics, for low-end GPUs that can't hold 60 fps at 720p. The sun glare is a little stronger than at 720p, and with SINGLE-PASS SCENE off the scene is also a little darker. It applies at the next start. Ultrawide displays get a wider field of view with the HUD kept at 16:9. Bloom, motion blur and depth of field are optional. **AMBIENT OCCLUSION** (LOW, MEDIUM or HIGH; off by default) adds the contact shade the game never had, under cars, along kerbs and in cockpits. It is worked out from the scene's depth at the end of the frame, so the sky and the HUD are not shaded, and it applies at once. Its cost on this game hasn't been measured. **TEXTURE GAMMA > FAST** makes terrain and foliage a little darker and saves about 8 % of the GPU's frame on a Mac; it makes no difference on a desktop GPU. On Linux and Android, **SCENE SHADING > COARSE** shades the scene once per 2 × 2 pixels: a little softer, and about 8 % of the GPU's frame saved on a Steam Deck and 10 % on a Galaxy Tab S10 Ultra (Mali). A new setup on a Mali GPU starts at COARSE. **HUD UPDATES > HALF** updates the HUD and the rest of the interface on every other frame, so gauges and counters move at half the frame rate while the minimap still draws every frame; on a Steam Deck it takes 0.5 to 0.7 ms of CPU off each frame, and it is the default on Linux.

**POST-PROCESS AA** (FXAA, FXAA EXTREME, or SMAA 1X) smooths the game world only, so HUD text stays sharp; **AA ON THE HUD** smooths everything, as before. **F6 > GRAPHICS** adapts live to **3D RENDERER** (**XENOS** or **NATIVE FORZATECH**, when `shift_forzatech_render.dll` is staged beside the executable), hiding controls that do not apply to the active renderer. When **NATIVE FORZATECH** is selected, **LIVE WORLD PREVIEW** opens directly in **SPLIT VIEW** by default so the crisp, unblurred 3D world renders live beside the left menu column (with a top-right live FPS / GPU ms pill and 100 ms hot-reload updates while tuning AO, weather, wetness, sky, lighting, and XB1 asset toggles); press **Y**, <kbd>Tab</kbd>, or <kbd>T</kbd> (or adjust the top **LIVE WORLD PREVIEW** row) to cycle **SPLIT VIEW → FULLSCREEN PEEK → OFF**, where **FULLSCREEN PEEK** leaves over 95% of the viewport unobstructed while letting you step settings with Left/Right and Up/Down. Below that, the page shows **QUALITY PRESET** (**RETAIL PURE** [default], LOW, MEDIUM, HIGH, ULTRA, **NEXT-GEN**, **RETAIL NEXT-GEN** — matching Retail Pure's base pass with Next-Gen upgrades and VB-GTAO — all also switchable live in <kbd>F3</kbd>, plus **CUSTOM**), followed directly by all 18 individual Next-Gen & XB1 HD Asset Pack toggles without needing to select **CUSTOM** first: **AMBIENT OCCLUSION** (OFF / LOW / MEDIUM / HIGH / ULTRA / **VB-GTAO (SOTA)**), **DYNAMIC WEATHER** (OFF / WETNESS ONLY / PUDDLES + SSR / FULL), **WEATHER PRESET** (DRY / DYNAMIC / OVERCAST / RAIN / STORM), **SURFACE WETNESS** (AUTO / 0%–100%, with indoor showrooms and Colorado tunnels suppressing rain and puddles automatically via live guest state), **ATMOSPHERE SKY**, **CLOUD SHADOWS**, **PBR / IBL UPGRADE**, **FOLIAGE SSS & WIND**, **HDR AA RESOLVE**, **BLOOM & GRADING**, **HEADLIGHT SHADOWS**, **WATER SHADING**, **HD CLIFFS & HILLSIDES** (XB1 2K BC7/BC5 cliff rock textures, extended 240–420 m hillside normals, and Spire blend-noise transitions), and five live XB1 HD Asset Pack toggles (**XB1 SKY, LUTS & LENS FLARE**, **XB1 HD CAR PBR & PARTICLES**, **XB1 HD WORLD TEXTURES**, **XB1 HIGH-POLY CAR MODELS**, and **XB1 HD WEATHER & TIRE AUDIO**, configurable via the launcher's **HD Pack** panel or `SHIFT_XB1_ASSETS_ROOT` / `pinyon_shift_xb1_assets_root`). Each toggle displays its true effective value for the active preset (leaving **RETAIL PURE** strictly untouched with all Next-Gen shaders and XB1 assets off); adjusting **WEATHER PRESET**, **SURFACE WETNESS**, or any **XB1** asset toggle applies live directly on **NEXT-GEN** and **RETAIL NEXT-GEN**, while adjusting any shader/AO toggle on a fixed preset auto-seeds **CUSTOM** from the active preset and applies the change in place. The page also offers **TONEMAPPER** (**HABLE (RETAIL)** / **AGX** / **GT FILMIC** / **PBR NEUTRAL**) and **MAX LOD** (**OFF** / **ON**)—directly visible and live-adjustable on **NEXT-GEN**, **RETAIL NEXT-GEN**, **CUSTOM**, and other non-Retail Native presets, while strictly locked to **HABLE (RETAIL)** / **OFF** on **RETAIL PURE**—alongside **MSAA** (1X / 2X / 4X), **RESOLUTION SCALE**, **SHADOW RESOLUTION** (1024 / 2048 / 4096), **SHADOW CASCADES** (2 / 3), **RAY TRACING** (OFF / HYBRID / PATH TRACE), **POST-PROCESS AA**, **COLOUR LUT**, **LUT STRENGTH**, **3D RENDERER COMPARE** (OFF / HALF-HALF / DIFF HEATMAP / SIDE-BY-SIDE, running Xenos and Native ForzaTech in lockstep on the same frame) and **COMPARE SPLIT** (25% / 50% / 75%, shown while compare is on), all hot-reloading between frames ([Native renderer](renderer.md#native-forzatech-3d-renderer)); **F6 > AUDIO > NATIVE AUDIO** (also in <kbd>F3</kbd>) toggles Shift Engine native driving audio against Retail FMOD. Under **XENOS**, **ANISOTROPIC FILTERING** and **TEXTURE DETAIL** apply to the world's textures. **TEXTURE SIZE** (1024, 512 or 256) loads large textures from a smaller level for graphics cards with little memory: the world is softer up close. It applies at the next start; the sun's shadows and the HUD keep the game's own filtering. **COLOUR LUT** gives the world a different look from a `.cube` colour table (17 or 33 points, as photo and video editors export) put in a `luts` folder you create in the state folder (`%LOCALAPPDATA%\PinyonShift\source\<version>\.local\preview\luts`); **LUT STRENGTH** blends it with the game's colours. The HUD keeps its colours, though translucent HUD panels show the game's colours behind them. These apply at once on the Vulkan renderer.

## Frame generation

**F6 > GRAPHICS > FRAME GENERATION** under Native ForzaTech (or **F6 > DISPLAY > FRAME GENERATION** under Xenos) lists only the frame generators that can actually run on your hardware and installed runtimes: **FSR 3** (AMD FidelityFX SDK 2.4.0 frame generation, using depth and camera motion), **DLSS** (NVIDIA RTX 40 and newer), and **LOSSLESS SCALING (LSFG)** (auto-detected at startup when [Lossless Scaling](https://store.steampowered.com/app/993090/Lossless_Scaling/) is installed in your Steam libraries and your GPU supports the required Vulkan 1.3 features, or via `present_lsfg_dll`, running native pre-compiled FP16 SPIR-V shaders when supported with live **LSFG MODE** and **LSFG FLOW SCALE** controls). Each generates an intermediate frame between real frames so the game renders at no more than half your display's refresh rate (for example 60 real + 60 generated on a 120 Hz display); it works best on 100 Hz+ displays. It applies at once, is off in menus, works with HDR, and composites the HUD and F3 panel cleanly on every frame so text stays sharp. The setting is offered on Windows, Linux and the Steam Deck; on Android and macOS it is left out of the menu.

### Lossless Scaling

If you own [Lossless Scaling](https://store.steampowered.com/app/993090/Lossless_Scaling/), you can run it over the game window on Windows:

1. Play in a window or in fullscreen (<kbd>F11</kbd>). Both are borderless windows, which Lossless Scaling can capture.
2. In **F6 > DISPLAY**, set **FRAME RATE** to half your display's refresh rate, for example 60 on a 120 Hz display.
3. In Lossless Scaling, set **Frame Generation** to LSFG 3 with a 2x multiplier, set **Scaling Type** to Off (the game already scales to your screen), then switch to the game and press the scale hotkey (<kbd>Ctrl</kbd>+<kbd>Alt</kbd>+<kbd>S</kbd> by default).

The generated frames include the HUD, so its text can smear when the camera moves fast. On an RTX 4080 with a 4K display, LSFG 3 kept about 16 % of the GPU's 3D engine busy with the game at 1x and 60 fps. On Linux and the Steam Deck, the community [lsfg-vk](https://lsfg-vk.dev) Vulkan layer does the same with the `Lossless.dll` from your own Lossless Scaling install. On a Steam Deck with the game limited to 30 fps it doubled the frames sent to the screen to 60 a second, and the GPU went from 14 % to about 65 % busy at the title screen.

## HUD

**F6 > DISPLAY > HUD** shows or hides the HUD (the same as <kbd>F2</kbd>), and sets **HUD SCALE** (80 to 120 %) and **SAFE ZONE**, a margin of up to 10 % on each side for TVs that crop the picture. Both scale the HUD around the centre of the screen while you drive; the map, the pause menu and other menus keep their size. Labels that follow the world, such as event banners and driver names, move with the HUD.

## HDR

On an HDR display, turn on HDR in the system first (on Windows, **Settings > Display > Use HDR**), then **F6 > DISPLAY > HDR**. On Windows, **F6 > DISPLAY > WINDOWS HDR** does both for you: it turns on the game's HDR and switches the game's display to HDR while the game runs, then back to SDR when the game closes. A display that was already in HDR stays in HDR. If the game crashes or is ended from Task Manager while it has HDR on, the next launch switches that display back. **HDR PAPER WHITE** sets the brightness of white menus and the HUD, **HDR HIGHLIGHTS** how far bright highlights reach, and **HDR CALIBRATION** provides paper-white and peak test patterns; HIGHLIGHTS controls how strongly scene highlights expand toward that peak. **HDR COMPARE** shows SDR and HDR side by side. Every HDR setting applies at once. HDR is tested on Windows and on Android (AYN Odin 2 Portal); on Linux and macOS it's offered when the driver provides an HDR output. On Android, keep brightness and the display mode fixed while calibrating. The Odin 2 Portal advertises about 420 nits; that is not a measurement of the current output. A tone-mapped path can keep the peak square visible at every setting: in that case keep the existing peak pending measurement. Astra calibration is still unqualified; see [Android HDR calibration](android.md#hdr-calibration). HDR COMPARE pauses while calibration patterns are shown and resumes afterwards.

## Camera editor

**F6 > DISPLAY > CAMERA EDITOR** adjusts both chase views while playing.
Height and distance are offsets in metres from the current car's camera
data. Field of view and stiffness are percentages; higher stiffness makes
the yaw and height springs react faster. DEFAULT keeps the loaded camera
values; RESET CAMERA EDITOR restores them and the normal driving view.
The separate FIELD OF VIEW row continues to affect all cameras.
DRIVING VIEW also offers the game's WHEEL and car-relative REPLAY cameras;
NORMAL returns to your previous player view. These controls are qualified
on the Windows disc and v4 builds with pinned saves; see the
[camera editor notes](https://github.com/arcanite24/pinyon-shift/blob/dev/docs/MODDING.md#camera-editor).

## Immersive camera

**F6 > DISPLAY > IMMERSIVE CAMERA** makes the camera react to the car: it is pushed back under acceleration and thrown forward under braking, jolts when the throttle or brake goes on, leans into corners, shakes a little at speed and under hard braking, and moves with slow breathing and head sway in the cockpit. The cockpit view gets the full effect, the hood view a little less, and the chase and bumper views only the G-forces. Choose OFF, SUBTLE, DEFAULT or STRONG, or set G-force, lean, speed shake and head motion on their own rows (CUSTOM). Changes apply at once and keep your own save. Disc and v4 use separate camera-data merges, qualified on Windows with pinned saves. On Android it comes with the mods the PC shares over Wi-Fi (not yet tried in a race there).

## Sound mix

**F6 > AUDIO** sets the level of each part of the game's sound against its own mix: **ENGINE** (your car), **OTHER CARS**, **TYRES**, **WIND**, **AMBIENCE** (crowds, traffic and the world) and **GAME MUSIC** (the radio), from 0 to 200 %. FH1's engines are quiet against the rest; raising ENGINE or lowering AMBIENCE brings them forward. **FULL DYNAMIC RANGE** turns off the game's output compressor, so loud moments keep their peaks; leave it off for TV speakers. These settings apply when the game next starts. At 100 % and with FULL DYNAMIC RANGE off the game plays its own mix unchanged. A mod that changes the same audio files is the one the settings apply to.

## Your music

**F6 > AUDIO > YOUR MUSIC** plays your own MP3 and WAV files instead of the game's radio once you are in the festival, as a soundtrack from the Xbox 360 dashboard did: the game silences its radio by itself and keeps its effects. The title screen keeps the game's own music. Put the files in the `music` folder of the install's state folder (`%LOCALAPPDATA%\PinyonShift\source\<version>\.local\preview\music`, created when you turn it on), in subfolders if you like; they play in name order or shuffled. The AUDIO page also has MUSIC VOLUME, SHUFFLE, NEXT TRACK and PREVIOUS TRACK and shows what is playing; <kbd>F9</kbd> and <kbd>Shift</kbd>+<kbd>F9</kbd> skip forward and back. On macOS and ARM builds only WAV files play for now.

## Custom radio stations

The launcher's **Radio** button turns your music into radio stations. Each one takes the place of Horizon Bass Arena, Pulse or Rocks, so you can have up to three. Give a station a name, add music folders or songs (any format FFmpeg reads), and optionally a PNG logo, which is fitted into 210 by 100 pixels for the station popup. **Keep the station's own songs too** adds your music to the station's playlist instead of replacing it. **Build stations** encodes the music and turns the stations on from the next start; the name shows in the game's radio options and loading tips in every language. Building needs [FFmpeg](https://ffmpeg.org/download.html) (on Windows, `winget install Gyan.FFmpeg`); **Locate FFmpeg** points the launcher at it. The stations copy the game's 680 MB radio bank, so they need that much disk space, and your music files are never changed. Deleting a station brings the original back after the next build. Android gets the stations the PC built through the Wi-Fi share.

## Mods

The launcher's **Mods** button installs mods from a ZIP or folder, shows each one's description and images, and switches them on and off. It also tells you when switching a mod moves you between your own save and the separate copy that mods which change your save play. See [Modding](modding.md#enabling).

## Language

The game runs in any of the disc's 18 languages. Press <kbd>F6</kbd>, open **Profile > Language** and choose a language and region with Left and Right, then restart the game. That changes the text and the string tables the game loads; this page does not say whether spoken lines change with it, so none is claimed. Only the USA disc (`MS-2505`) is accepted whatever its language; [other regions are refused](troubleshooting.md#the-iso-is-rejected).

## Controllers

Connect the controller before starting the game. XInput controllers work as they are; DirectInput devices use SDL's mappings. If one isn't recognized, or its buttons are in the wrong places, open **F6 > CONTROLS > MAP CONTROLLER**, choose it, then **MAP BUTTONS** and press each control it asks for; a control the controller lacks is skipped after a few seconds. Then try the controller: hold **Start** to save the mapping or **Back** to start over. It is kept in `config/controller_mappings.txt`, and **RESET TO DEFAULT MAPPING** removes it. If a controller doesn't show up at all, close Steam or other remapping software, reconnect it and relaunch.

### Racing wheels

A wheel drives through the same controller path: steering on the left stick, throttle on the right trigger and brake on the left trigger. Wheels that SDL knows are detected; for another, open **F6 > CONTROLS > MAP CONTROLLER**, map it, and set **RACING WHEEL** to **YES** on its page. **F6 > CONTROLS > RACING WHEEL** then shapes its input, since the game expects a thumbstick: **STEERING SATURATION** (full lock at that share of the wheel's rotation, so 50% on a 900-degree wheel locks at 225 degrees each way), **STEERING DEADZONE** (skips the game's stick deadzone), **STEERING CURVE** and **PEDAL DEADZONE**. Gamepads are not affected. This path has no force feedback, and the shaping has been tested with simulated input, not yet on a physical wheel.

**SEPARATE DEVICES** (experimental, [#337](https://github.com/arcanite24/pinyon-shift/issues/337)) is a second way in, tested on a Fanatec CSL DD with SimJack pedals on their own USB. The wheel base, the pedals and each button may come from different USB devices, so a separate pedal set, shifter, handbrake or button box needs no virtual joystick. The game sees an Xbox 360 force feedback wheel reporting 900 degrees, so it uses its own linear 900-degree steering (set the base to 900 degrees), and it drives the wheel with the force feedback it gave the Microsoft wheel: inertia, friction, damper, a spring that stiffens with speed and a steering force updated every frame, plus rumble. Bind it in the launcher: **Wheel** on its main screen (or **Settings > Configure Wheel**): it asks you to turn the wheel and press each pedal and button in the game's wheel layout (right paddle shifts up, left paddle down), then an H-shifter's gears (**Skip** at 1st gear without one; with one the game reads the gear from the shifter, and the paddles still shift), shows live what the game will read, and writes the `wheel_*` settings into `pinyon_shift.toml`, including each pedal's bottom and top dead zone and the force feedback device, strength and per-effect strengths, and the engine and road shares of the rumble (the game's engine rumble grows towards the limiter; road rumble is bumps, kerbs and impacts). Its force feedback **Test** pulls the wheel left, then right; if it pulls right first, tick **Reverse force direction**. Its Telemetry card turns telemetry out on and sets its format and target, saved as you change them. The Wheel screen is Windows only. **F6 > CONTROLS > RACING WHEEL** then turns force feedback on, to rumble only or off, sets its strength and direction (keep it low on a direct-drive base), and **RECORD FFB TRACE** writes every force feedback call the game makes, with your steering and pedals, to `ffb-trace-<time>.csv` beside the runtime log.

### Head tracking

**F6 > CONTROLS > HEAD TRACKING** turns and moves the cockpit and hood cameras with your head, from [OpenTrack](https://github.com/opentrack/opentrack)'s "UDP over network" output. OpenTrack takes input from TrackIR, webcams (its face trackers), phones and VR headsets.

To set it up:

1. In OpenTrack, choose **UDP over network** as the output, with address 127.0.0.1 and port 4242. If you change the port, pick the same one on the HEAD TRACKING page.
2. Turn **HEAD TRACKING** on.
3. Use OpenTrack's curves to set how far the view turns for a given head movement.

Pinyon Shift applies the pose one to one: yaw, pitch and roll in degrees, and movement in centimetres. The view can turn a full 90 degrees to the side. **REVERSE** flips yaw, pitch or roll for a tracker that reports them the other way. Large upward or sideways head movement can take the view through the roof or the door, so keep OpenTrack's position limits small.

If OpenTrack stops sending, the view holds for a second, then eases back to centre. It works through the built-in immersive camera mod, whose camera files for the base game and the v4 title update both carry the head layers. It was checked with fixed poses on the cockpit camera of the base game, not yet with a tracker or on v4.

### DualSense

A Sony DualSense or DualSense Edge is driven directly through SDL's PlayStation 5 driver, so it can do things the Xbox 360 game never asked for. **F6 > CONTROLS > DUALSENSE** is always listed; its options are greyed out until a DualSense is connected, and its status line says whether one is connected (USB or Bluetooth), none is, or Steam Input has it. Everything there is off until you turn it on, and applies at once:

- **ADAPTIVE TRIGGERS**: **BRAKE** gives the brake trigger a resistance that rises through its travel, a pulsing band while the car's ABS releases a wheel, and a buzz when a wheel locks. **FULL** also gives the throttle a light spring with a faint, steady buzz while the driven wheels spin. **GEAR CLICK** adds a short click on the throttle at each gear change. The effects come from the car's own physics (engine, gear, ABS and wheel slip, read from the game each frame). The triggers go slack in menus, on the pause map, in the F6 menu, when the game window loses focus, and when the game quits or crashes. **TRIGGER STRENGTH** scales all of it.
- **LIGHTBAR**: **PLAYER** keeps the colour of the controller's number, **RPM** runs from green through yellow to red as the engine nears its redline and flashes at the limiter, **OFF** turns it off. **PLAYER LIGHTS** turns the player number lights under the touchpad on or off.
- **TILT STEERING** adds the controller's tilt to the left stick, held like a wheel; **TILT SENSITIVITY** 100% reaches full lock at 45 degrees. Press the touchpad to make the current tilt the centre. It also works with a DualShock 4 or a Switch Pro Controller.

The settings menu and the mapping assistant show PlayStation button marks while a PlayStation controller is the one in your hands. The game's own on-screen prompts keep the Xbox buttons.

If Steam starts the game with Steam Input on, Steam hands the game a virtual Xbox controller instead, and none of this reaches the pad; the page then says **STEAM INPUT HAS THE CONTROLLER**. Turn Steam Input off for the game (**Properties > Controller > Disable Steam Input**) and restart. On Android only a controller on USB-C gets these features; over Bluetooth Android passes buttons and rumble only.

Tested controllers:

| Controller | System | Connection | Triggers | Lightbar | Tilt | Release on quit, focus loss, crash |
| --- | --- | --- | --- | --- | --- | --- |
| DualSense | Windows 11 | USB | Yes | Yes | Yes | Yes |
| DualSense | Windows 11 | Bluetooth | Not tested | Not tested | Not tested | Not tested |

Linux, the Steam Deck, macOS, Android and the DualSense Edge have not been tried yet.

## Gameplay switches

**F6 > GAMEPLAY** turns on four switches the game kept from its development builds. All are off by default and apply at once. **SKIP VOICE-OVERS WITH A** lets A close a dialog before its voice-over ends. **AUTOMATIC CAR RESET** off stops the game from putting the car back on the road when it strays too far. **REPLAY INTRO WHEN IDLE** off keeps the title screen from replaying the intro movie after about a minute without input. **PHOTO CAMERA THROUGH WALLS** lets the photo mode camera pass through walls and terrain, at once. For a higher, farther and more zoomed photo camera, turn on the **Photo mode limits** mod with the launcher's **Mods** button or on **F6 > MODS** (it keeps your save): the camera climbs to 30 m instead of 2 m, roams three times as far from the car and zooms further. **SKIP INTRO MOVIES** on ends the splash movies at boot and goes straight to Press Start; it applies at the next start. Even when off, pressing a button (controller A/B/X/Y/Start/Back or keyboard Space/Enter/Escape) skips any non-looping boot or story FMV cleanly. **SKIP COPYRIGHT SCREEN** (on by default) skips the boot legal disclaimer screen (`P_STA_Disclaimer.xds`) at the next start. **START IN SINGLE PLAYER** on presses through Press Start and SINGLE PLAYER for you, so the game loads straight into your career; with both on, boot goes from the launcher to free roam without a button. It only acts when a save exists (a first start still shows the menus) and stops if a screen doesn't follow as expected, leaving the menus to you. It applies at the next start. The HUD is hidden with <kbd>F2</kbd>.

Loading screens end when loading does. On the console a tip loading screen stayed up at least 1 s on the way into free roam and 3 s into and out of events, however fast the load was; `pinyon_shift_loading_screen_minimum = true` in `pinyon_shift.toml` brings that back.

### AI opponents

**F6 > GAMEPLAY > AI OPPONENTS** chooses how the other drivers race. It applies from the next event.

- **STOCK**: the game as shipped.
- **NO RUBBER-BANDING**: an AI driver that gets ahead of you no longer slows down to wait, and one that falls behind no longer drives better to catch up. It also stops the game from adjusting the AI's skill after each race according to your times.
- **HARD**: no rubber-banding, and every opponent difficulty races one level up. At the hardest difficulty every opponent gets the game's strongest skill and most aggressive passing.

The setting changes how the AI drives, not the game's files, so it plays your own profile. Two smaller boosts are kept by every choice: by our reading of the code, cars at the back of the grid get extra power for the first few hundred metres, and your rival can get extra power and skill. Neither has been measured yet.

### Festival pacing

The **Festival pacing** mod changes how fast the career goes. Turn it on with the launcher's **Mods** button, where its two settings are listed under its description, and start the game. **Prices** sets what cars, upgrades and rims cost, from a quarter to three times the usual. **Rewards** sets what you earn, from half to five times: credits for race finishes, event prizes and car-make loyalty bonuses, wristband points, and how quickly driver levels come. At the defaults everything costs half and pays twice. A change applies at the next start. With the mod off, or both at 1x, the game is unchanged. DLC cars and parts keep their usual prices. The mod is for the base game only for now: it has not been tried on the title update v4 build, so it stays off there. **F6 > MODS** turns it on and off too, with the settings it last had.

The mod changes the game's database, so it plays the separate modded profile. That profile starts as a copy of your save, and your own save is not changed. A save that already has XP keeps the driver level it had: the mod doesn't move it to the level the new curve would give.

## Traffic and showcase cars

Turn on **Hidden cars** with the launcher's **Mods** button (or **F6 > MODS > HIDDEN_CARS**) and restart to list the intro Corrado and showcase Mini Cooper S, 500 Abarth and Peugeot 205 T16 in the Autoshow. The traffic cars previously listed by this mod, including the tour bus, are excluded because they lack qualified player models. It plays a separate profile, so your own save is not changed. Existing traffic-car purchases remain there. If one blocks your garage, close the game and follow the [backed-up selection recovery](modding.md#enabling); it requests a starter Corrado without deleting the purchased car.

The four variants were bought, saved, reloaded and driven on the base Windows build. On v4 they are listed and shown in the showroom, but buying them there is not yet checked. Full garage and paint-shop checks are still pending; see the [audit and test limits](https://github.com/arcanite24/pinyon-shift/blob/dev/docs/HIDDEN_CARS.md).

## Saves

Saves are in the install's state folder, `%LOCALAPPDATA%\PinyonShift\source\<version>\.local\preview\user` (under `data` for a portable install).

Post-race gameplay replays cannot yet be saved and reopened after quitting,
or exported to video. F8 saves a single PNG. The replay persistence work and
its verification gates are described in the
[gameplay replay research](https://github.com/arcanite24/pinyon-shift/blob/dev/docs/GAMEPLAY_REPLAYS.md).

- **Where.** On Windows the folder above, and `data\source\<version>\.local\preview\user` for a portable install. On Android the same layout sits in the app's `files/state`. Linux installs under `~/.local/share/PinyonShift`. A launcher update leaves this folder alone.
- **Gamertag.** **F6 > PROFILE > GAMERTAG** edits the name one letter at a time; it applies after a restart and keeps the same save, since the profile's ID and save folder are fixed. No way to start a second, empty profile is documented, so none is described here.
- **Backups.** The save files are copied to `backups\saves` when a session starts, at most every 10 minutes after the game saves, and when the game closes. The last 10 are kept. A backup copies the whole save (about 24 MB on a finished one), so copying it after every autosave caused disk spikes and hitches; the copy now also runs at background disk priority on Windows. Restore one from **SETTINGS > PROFILE > SAVE BACKUPS**.
- **Save sync.** Point the game at a folder a sync app such as Syncthing, Dropbox or OneDrive keeps the same on your devices, and the save and achievements follow you between them: the launcher's **Save sync** button on Windows, `--pinyon_shift_sync_folder=<folder>` elsewhere, and `Android/media/studio.deimos.pinyonshift/sync` on Android, where it is always on. Each device publishes its own copy of the save. At the next start, a device loads a save that continued from its own, after backing up the one it replaces. When both devices played, **SETTINGS > PROFILE > SAVE SYNC** lets you choose which save to keep. A base build never loads a save from the v4 build, which the base game can't read. Nothing loads while you play. Details: [save sync](https://github.com/arcanite24/pinyon-shift/blob/dev/docs/SAVE_SYNC.md).
- **Photos.** <kbd>F8</kbd> writes PNGs to the `photos` folder in the state folder. Press <kbd>F2</kbd> first for a photo without the HUD.
- **A save from another install.** On Linux and macOS, the launcher's **Import a save** takes another Pinyon Shift install folder or a ZIP of one; the current save is backed up first, and a save from the cheats or mods tree stays in that tree. From a terminal on any system: `python3 tools/pinyon.py import-save <folder-or-zip>`.
- **Saves from Xenia.** A Xenia save is signed with its profile's XUID, so copying it over doesn't work. On Linux and macOS, **Import a save** has a Xenia option; on any system, `python3 tools/pinyon.py import-save --xenia <folder>` does it, or on Windows the tool from a repository checkout:

```powershell
.\tools\import-xenia-save.ps1 -StateRoot .local\preview -Source 'C:\Xenia\content\E030000012345678\4D5309C9'
```

The previous Pinyon Shift save is kept; `-Restore` switches back to it.

A save from Xenia running title update v4 needs the [v4 build](dlc.md#title-update-v4): the base build can't load it, and the game would ask for an update from Xbox Live. The import says so, and so does **Play** while the base build is chosen.

## Cheats

Cheats are enabled by default and apply **live** to your active profile with no restart or separate modded profile required (automatic **Save Backups** under **F6 > PROFILE > SAVE BACKUPS** continue protecting your saves). Open the unified **CHEATS** menu anytime with <kbd>F7</kbd>, <kbd>F10</kbd>, or **F6 > CHEATS**:

- **CHEATS ENABLED**: live master toggle (turns all cheats on or off immediately without restarting).
- **PLAYER & PROGRESSION**: set or add credits, award Popularity / Fame live, set Horizon Wristband Level (1–8) live, boost active skill chains, and toggle **ENDLESS SKILL CHAIN**.
- **VEHICLE & DRIVING**: **INSTANT REPAIR & WASH**, continuous **NO CAR DAMAGE**, **ALWAYS CLEAN CAR**, forward **SPEED BOOST** (+50 / +100 / +150 km/h), **INSTANT STOP**, **FLIP / UNSTICK CAR**, and **FREEZE CAR POSITION**.
- **TELEPORT & TRAVEL**: **FAST TRAVEL ANYWHERE**, **SHOW COLLECTIBLES**, **TREASURE MAP**, **TELEPORT / GPS TO LANDMARK** (10 verified Colorado landmarks), **BARN FINDS (ALL 9)** (teleport or set GPS directly to any of the 9 retail barn finds), and saved/last map road actions.
- **WORLD & WEATHER**: game speed (0.25x–2.0x), time of day, **STEP TIME ±1 HOUR**, **DAY LENGTH** (12 minutes to 24 hours, or PC clock), and live **WEATHER PRESET** / **SURFACE WETNESS** overrides on Native ForzaTech.
- **AI & RACE**: **ANY CAR IN ANY EVENT**, **FREEZE AI & TRAFFIC CARS**, and **AI OPPONENTS** difficulty.
- **CAMERA & VISUALS**: **FREE CAMERA**, **PHOTO CAMERA THROUGH WALLS**, post-processing toggles (bloom, motion blur, depth of field, trilinear filtering), **CPU PROFILER (SHIFT+F3)**, and file-open diagnostics.
- **RESET ALL CHEATS**: resets all active cheat toggles and overrides back to stock defaults in one click.

For map teleports (landmarks, barn finds, or saved roads), open the game's full map (A from the pause menu's MAP page) first so Colorado streams the target road cleanly; the request expires after ten seconds if the map cannot accept it. Confirm the title's travel dialog with A. Advanced users can also request one-shot routes with `cheat_gps_destination = "x,y,z"` or `cheat_teleport_destination = "x,y,z"`. Details are in [the research notes](https://github.com/arcanite24/pinyon-shift/blob/dev/docs/research/TRAVEL_DESTINATIONS.md).

## Telemetry out

**F6 > GAMEPLAY > TELEMETRY OUT (UDP)** sends the player car's telemetry over UDP in Forza Motorsport 7's Data Out "Dash" layout (311 bytes), which SimHub, dashboards and motion software read. It goes to `127.0.0.1:5300` unless `telemetry_udp_target = "host:port"` in `pinyon_shift.toml` says otherwise; point the tool at that port and choose its Forza Motorsport 7 profile. Each frame carries whether you're driving, engine RPM, idle and redline, speed, gear (reverse 0, neutral 11), throttle, brake, clutch, handbrake and steering (as the car receives them, after assists), and for each wheel its rotation speed, slip ratio, slip angle and combined slip (1 is peak grip), suspension travel in metres and normalised, and a surface rumble. Normalised travel is scaled to the range the car has shown since it spawned, since the game's travel limits are not traced. Surface rumble is the game's own low-frequency rumble motor (bumps, kerbs and impacts, 0 to 1, the same for every wheel; base game only), which bass shakers can play as road feel. The forward velocity carries the speed too, for tools that read it there. Menus and the pause screen send race off, as the game's own Data Out does, so shakers fall silent: the gameplay view is the first check, and a stopped simulation (engine, wheels and suspension holding exactly still for half a second) the second. `telemetry_udp_moving_only = true` also sends race off while the car stands still. `telemetry_udp_format = "horizon"` sends the Forza Horizon 4/5 layout instead (324 bytes) for a tool set to that game. Position, the other motion and lap fields are sent as 0 until the game's values for them are traced. **telemetry_probe = true** records candidate fields to `telemetry-probe-<time>.csv` beside the runtime log, for tracing the rest.

## Treasure Map

The Treasure Map add-on was sold through a service that no longer exists. It's included and on by default. Turn it off with **F6 > GAMEPLAY > TREASURE MAP** or in the launcher's **Settings**. Once a save's map is revealed it stays revealed.
