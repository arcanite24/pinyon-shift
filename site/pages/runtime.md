---
title: Runtime and hooks
section: Internals
order: 3
description: Guest memory, the kernel, threads, waits, files and audio in ShiftGlue's runtime, and how Pinyon Shift hooks the game to add host features and run it above 30 fps.
---

# Runtime and hooks

The translated code expects an Xbox 360 around it: a 4 GB address space, the `xboxkrnl` and `xam` kernel exports, six hardware threads, a DVD drive, XMA audio and the Xenos GPU. ShiftGlue's runtime provides each of these on the host. Much of it derives from Xenia; this page covers how it is arranged and what had to change for this game.

## Guest memory

{{diagram:guest-memory-map|The guest address space. The three physical ranges are views of one 512 MB heap with different page sizes.}}

One file-backed mapping of 4.5 GB holds the 4 GB virtual view and the 512 MB physical heap. The physical heap appears three times, at `0xA0000000`, `0xC0000000` and `0xE0000000`, as the console's address decoding does. There is no TLB emulation: a guest address plus the base pointer is the host address.

The `0xE0000000` view starts 4 KB into the physical heap. Windows' classic `MapViewOfFileEx` can only place a view at a 64 KB file offset, so until October 2026 that view was mapped 4 KB short and every generated access at or above `0xE0000000` added `0x1000` back: a compare, a conditional set and a shift on 70 % of the game's memory accesses, about 14 % of all generated host instructions. The runtime now reserves each view as a placeholder (`VirtualAlloc2`) and maps it with `MapViewOfFile3`, which accepts any page-aligned offset, so on Windows a guest access is `base + address` and nothing else; a Windows older than 10 version 1803, which lacks those functions, is refused at start. x86-64 Linux kernels always use 4 KB pages, so the Linux and Android builds assume 4 KB too (`PINYON_SHIFT_PHYSICAL_HEAP_4K_PAGES`, on by default) and refuse to start on a 16 KB-page kernel, where a build with the option off reads the offset at run time as before. Apple silicon (16 KB pages) keeps the `0x1000` add.

The game's code section (14.7 MB of the image) is never read once the generated code runs, except for 258 `switch` jump tables the compiler placed inside it. On Linux and Android, `pinyon_shift_retire_guest_code=2` makes the rest no-access and releases its pages from the mapping: 14.4 MB, about 12 MB less guest memory on the Odin. Seven test routes ran with it and no access violation, but it stays off by default: a path that reads retired code would end the game, and the routes cannot cover every path. Measuring memory through `/proc/self/smaps` right after the release slowed the next six seconds of a race on the Odin; without that read, races ran as usual.

Writes to memory the GPU has cached are found with page protection: about 60–70 protect calls covering 830 pages per race frame. On hosts with 16 KB pages, one host page holds four guest pages, so its protection must be the union of the four; taking the first guest page's protection made a committed page next to an uncommitted one fault on macOS. The GPU-side tracking still works in 4 KB pages there: a fault reports the exact address, and GPU-written pages elsewhere in the host page stay valid.

## Kernel

The runtime implements the exports the game uses and stubs the rest:

| Module | Implemented | Stubbed |
| --- | ---: | ---: |
| `xboxkrnl` | 261 | 616 |
| `xam` | 181 | 1,530 |
| `xbdm` | 0 | 255 |

Implementations include threads, events, semaphores, timers, the file system, content and profiles, and the XAudio render client.

NT timestamps use 100 ns ticks from 1601. Calendar conversion keeps that precision when changing to the Unix epoch: Linux's native nanosecond `system_clock` cannot represent 1601. Both calendar directions retain a 100 ns time point; file metadata and kernel time queries already use integer NT ticks. The [clock conversion audit](https://github.com/arcanite24/pinyon-shift/blob/dev/docs/CLOCK_CONVERSIONS.md) describes the callers and regression coverage.

## Threads

Each guest thread is one host thread, named `Guest <start address>`. About 42 are alive in a race; the busy ones are the simulation and render threads, FMOD's mixer thread and 11 job workers. Guest CPU numbers rotate over six virtual hardware threads, and guest affinities are ignored by default: honouring them, with one host core per Xenon hardware thread, gave no consistent gain.

A session probe (`cs_session_mode`, `cs_session_path`) in experimental builds
(`REXGLUE_ENABLE_CS_PROBES=ON`, default OFF) records
clock, input, wait, file and callback results in separate streams keyed by
guest thread and sequence number. Round 2 fixed the original global-order
capture failure. The desktop still diverges at a shared job-state poll:
the worker's transition to completed state falls on a different side of
the render thread's read, despite replayed per-object lock grants. The
final repeat removes all memory observers and still expects a job lock
where replay makes another timebase read from the poll/work-selection path.
It verifies zero PM4 frames; an earlier iteration verified one. A useful session oracle must control execution between kernel calls,
including these ordinary shared-memory polls. It cannot rely on external
event playback alone. The probe changes critical-section bookkeeping and
object allocation only while enabled; it is not a performance build.
[The Round 2 evidence](https://github.com/arcanite24/pinyon-shift/blob/dev/docs/CLEAN_SLATE_STAGE0.md#cs-01-per-thread-replay-and-shared-memory-order)
records the capture gaps fixed, writer evidence and remaining limits.

A Windows-only scheduling experiment in probe builds admits guest threads
and service actors one at a time, with call budgets, explicit waits and
logical clocks. It still fails before racing: a native shader-prewarm
completion can deadlock schedule replay, and an unobserved repeat reaches
a different guest boot helper. No 60-second oracle is accepted. Its
trace-free desktop race costs 144.567 ms mean frame time versus 16.666 ms
normally (8.67x), with 157.381 versus 22.007 CPU ms per output frame.
Different cadence and draws/frame prevent treating the CPU ratio as pure
scheduler overhead. Default Release compiles these hooks out: 785 active
objects have zero probe symbols.
[The scheduling gate and cost controls](https://github.com/arcanite24/pinyon-shift/blob/dev/docs/CLEAN_SLATE_STAGE0.md#cs-1-deterministic-scheduling-probe)
record the prototype's native-completion gap, unresolved guest-path split,
CPU rate, route qualification and measurement limits.

The job workers run the game's jobs on XAPI fibers. The game's five fiber functions (`ConvertThreadToFiber`, `ConvertFiberToThread`, `CreateFiber`, `DeleteFiber`, `SwitchToFiber`) are served by the runtime's host fibers (Windows fibers; a stack switch of the runtime's own on Linux and Android; `ucontext` on macOS), so a guest fiber switch never leaves the host call chain. Before that mapping the switch went through the kernel's stack-switch call, and every generated function needed an entry for each return address ([why that mattered](recompiler.md#what-the-generator-emits)).

**The global critical region.** The console disables interrupts for short sections; the runtime turns that into one process-wide recursive mutex, also taken by the vblank interrupt and write-watch callbacks. Originally it was also taken for every guest event and wait handle lookup; moving `ObjectTable` onto its own leaf `std::shared_mutex` (unlocking before name-table removal and `XObject::Release`) and adding an acquire-fence lock-free fast path in `XObject::GetNativeObject` matching `StashHandle`'s release fence took handle lookups off the global lock completely. On a Windows desktop open-road drive (`spva-open-road-seed`, Ryzen 7 5800X + RTX 4080, 144 Hz native mode) steady-state critical-region contentions fell from 4.44 to 0.30 per frame (−93.2 %; cumulative session contentions 47,521 to 4,939). Earlier on Android it caused visible hitches ([#416](https://github.com/arcanite24/pinyon-shift/issues/416)): a hold log (`critical_region_hold_log_ms`) and a watchdog that names the holder, matched with `simpleperf`, showed file system path lookups and AAudio stream opens running under the lock, blocking the game's thread for up to 39 ms behind I/O. Most of the guest's interrupts-off sections only wrap one load-reserve/store-conditional pair, which the generated code already turns into a host compare-exchange; the generator marks those (1,001 of 1,062) and they run without the lock (`guest_reservation_sections_unlocked`). On the Odin race that took about 5,000 lock entries a frame off it, cut its contentions from 132-160 to 22-25 a frame and the render thread's CPU by 0.36 ms a frame.

| Long drive, Odin, warm | Before | After |
| --- | ---: | ---: |
| Frames over 17.5 ms | 2.3 % | 1.2–1.3 % |
| Worst frame | 186 ms | 45–48 ms |
| Lock wait, p99 | 39 ms | 8–9 ms |

The fixes moved file lookups and audio opens off the lock, reused stored pipelines, kept one readback buffer and allocated texture memory at start. Single `mprotect` calls of 6–12 ms under the lock were seen then; in October 2026, timing every write-watch protect in three Odin races found none over 2 ms (36–42 a frame, 0.25–0.29 ms a frame in all).

**Critical sections.** The guest's `RtlEnterCriticalSection` and `RtlTryEnterCriticalSection` are host functions that take the current thread from the guest's processor control region instead of a thread-local lookup: on the Odin race, lookups fell from 2,718 to 19 a frame.

## Waits and clocks

Small changes in how the host waits paid off more than most code generation work:

| Change | Measured |
| --- | --- |
| The game polled GPU fences in a loop; a hook now spins 20 µs, then blocks on the GPU's write signal for at most 1 ms | process CPU −15 % (186 to 159 s per run) |
| Lock-free guest clock reads; the timer queue thread blocks while empty instead of yield-spinning | process CPU 155 to 146 s; timer thread 4 to 0.4 s; vsync thread 1.4 to 0.03 s |
| Critical sections read before each compare-exchange and stop after 1,024 tries, not up to 65,280 | |
| The render thread's idle `SleepEx(0, TRUE)` spin became a host sleep (originally 200 µs; now defaults to 25 µs on desktop via a sub-quantum `_mm_pause()` poll of TU4's `sub_82CC9430`/`sub_82424B38` ready counters capped at 500 µs, avoiding Windows `SetWaitableTimer`'s ~542 µs floor) | Odin render thread 477–839 to 242–253 ms of CPU a second, p99 frame 38–40 to 33.6 ms; desktop p99 18.5 to 16.9 ms |
| The XHV2 voice-chat thread's tick is skipped while no voice session exists, and the thread waits 50 ms instead | Odin race, in-run: that thread 0.121 to 0.013 ms of CPU a frame, instructions −92 % |
| POSIX multi-object and alertable waits wake on signal instead of polling every 1 ms | Odin process CPU −6 to −9 %, audio thread −9 to −12 % |
| Vblank timing with high-resolution waitable timers and a spin tail | vblank lateness 43 µs mean |
| On Windows above 61 Hz, `WAIT_REG_MEM` yields 25 µs (down from 2 ms) before 100 µs high-resolution waitable timer sleeps, and `gpu_idle_spin_count` defaults to 20 | `spva-open-road-seed` 144 Hz native drive (RTX 4080): `gpu_decoder_cpu_ns` 3.74 to 1.38 ms (−63.2 %), p95 frame time 8.11 to 7.44 ms, 0 deadline misses |
| The tip loading screen's minimum time on screen (1 s from the title, 3 s into and out of events), which the main thread waited out however early loading finished, is cleared as soon as the screen is shown ([finding](game-threads.md)) | multivac: title to free roam 1.56 to 0.55 s, car select to race 4.62 to 1.66 s, retire to free roam 4.22 to 1.32 s |

Two host behaviours to watch for: Windows rounds a sub-millisecond `Sleep` to a yield, and a yield that returns at once can expose races the console's scheduler hid. The game's job producer gave up after 1,000 `NtYieldExecution` calls on Android; a hook now waits in host time there.

## Files, content and audio

- **File system and decompression.** Host path devices mount the extracted disc as `game:` and `d:`, the title update as `update:`, and a writable `cache:`. Lookups are case-insensitive. The tree has its own lock (the #416 fix). On Windows, read-only file handles open with `FILE_FLAG_RANDOM_ACCESS | FILE_FLAG_OVERLAPPED` and thread-local manual-reset `OVERLAPPED` events so concurrent VFS reads avoid kernel file-pointer lock contention. The native LZX block decoder (`lzx.decode`) hoists repeat offsets into host registers and uses SSE4.1 / ARM64 NEON 16-byte copy paths (557 calls, 12 verified with 0 mismatches, 492 µs native vs 1,096 µs original PPC on a Ryzen 7 5800X).
- **Platform performance policy & per-ms hitch profiling.** On Windows 11, startup disables EcoQoS (`ProcessPowerThrottling`), requests a 1 ms multimedia timer (`timeBeginPeriod(1)`), and embeds a `SegmentHeap` + `longPathAware` application manifest (`pinyon_shift_disable_eco_qos`, on by default). ShiftGlue's `perf_thread_cpu` and named-thread CPU sampler also run on Windows via cached `HANDLE` + `QueryThreadCycleTime` (calibrated against invariant TSC), feeding `src/diagnostics/frame_profiler.cpp` alongside Vulkan GPU pass timestamps (`native_scene_gpu_time_ns` and borrowed `VkQueryPool` passes) for automatic hitch classification (`perf.hitch` JSONL), Perfetto/Chrome JSON trace export (`pinyon_shift_perf_trace`, `pinyon_shift_hitch_threshold_ms`), and live <kbd>F3</kbd> per-ms CPU/GPU/thread attribution. On Android, startup configures Scudo `M_DECAY_TIME`, binds ADPF performance hint sessions when supported, pins latency-critical threads to big/prime cores, requests a 4-image FIFO swapchain (`vulkan_android_swapchain_images`), defaults Turnip to `TU_DEBUG=sysmem` (`android_gpu_driver_sysmem`) with a single-file Mesa shader cache, and keeps AYN Thor devices on the system Vulkan driver.
- **Selective pass culling and adaptive UI cadence.** Native scene culling adds opt-in per-pass shadow and reflection controls (`pinyon_shift_shadow_lod_scale`, `pinyon_shift_shadow_min_radius`, `pinyon_shift_shadow_max_distance`, `pinyon_shift_reflection_lod_scale`, `pinyon_shift_reflection_min_radius`, `pinyon_shift_shadow_cascade_amortize`) that leave the main view untouched. In in-run alternating A/Bs on the parked Gladstone Creek route (Ryzen 7 5800X + RTX 4080, 2x 4x MSAA, uncapped), clamping sun-shadow casters to 85 m cut 229 draws/frame (−5.7 %) and saved 0.22 ms median frame time (7.20 to 6.98 ms, −0.23 ms GPU, −0.08 ms title CPU over 5,019 steady frames), and alternating far shadow cascades saved 134 draws/frame (−3.3 %) and 0.10 ms median frame time (6.69 to 6.58 ms over 5,447 steady frames) with no visible near-field shadow loss. When `pinyon_shift_ui_update_interval` is 1, `pinyon_shift_ui_update_max_hz` (default 60 on desktop, 30 on Linux/Deck) caps high-FPS `CUserInterface4::Update` work while keeping the minimap updating every frame.
- **DLC.** Installing a package reads it through an STFS container device and extracts it to a folder; at run time each installed package mounts as a read-only host folder, with the license mask read from the header saved beside it. The game's marketplace mount appears as `DLCRoot<n>`.
- **Mods.** An overlay device layers mod files over the disc's, so a mod never edits game files.
- **Audio.** XMA is decoded with FFmpeg's `xmaframes` decoder. ShiftGlue added packet handles across buffers and assembly of frames split over up to four packets, ported from Xenia Canary. A context allocates its decoder state when it is first used, and decodes straight into its output instead of through a staging copy: on the Odin race the first saved 112 MB of native heap, the second 0.17 ms of the XMA thread's CPU a frame (instructions −21 to −41 %). Output goes through SDL3, or AAudio on Android. FMOD mixes in 5.1 by default and the runtime folds that to stereo; on Android and Linux (the Steam Deck) the game sets FMOD's speaker mode to stereo before it starts (`pinyon_shift_fmod_stereo`), so its effects run on two channels instead of six: on the Odin the FMOD mixer thread ran 45 % fewer instructions and about 1 ms less CPU a frame. On Windows and macOS, `pinyon_shift_fmod_stereo_auto` (on by default) queries the default SDL3 playback device and enables stereo automatically when the output has at most two channels (switching FMOD's mix ring from 6 channels / 49 KB to 2 channels / 16 KB), while keeping 5.1 on surround setups. While FMOD's output voice is the only XAudio2 voice playing, the runtime plays FMOD's mix ring itself (`pinyon_shift_native_audio_output`, on by default): it answers FMOD's voice-state polls with its own sample count and copies each 256-frame block straight from the ring, so the guest XAudio2 pass does not run. Any other voice starting, such as a movie's, hands the voice back to the guest at a ring boundary. A shadow mode that ran both paths matched the guest's output sample for sample. On the Odin race it removed the 0.49 ms XAudio2 pass and cut the audio worker from 0.35 to 0.12 ms a frame. On desktop builds with Shift Engine's symbol-isolated `shift_forzatech_audio.dll` (`pinyon_shift_native_audio=true`, on by default and hot-toggleable in **F6 > AUDIO > NATIVE AUDIO** or <kbd>F3</kbd> back to Retail FMOD), driving and pre-start race audio (engine, tyres with per-surface mapping, wind, chassis collision/landing impulses, AI cars with real `dyn + 324` RPM, `dyn + 448` idle RPM, `dyn + 3904` throttle, wheel slip and per-car bank diversity, radio, Colorado `.soundscape` reverb/tunnels, 3D festival PA emitters and ambient beds — including all 8 `bin.zip`-only Colorado biome `.fev`/`.fsb` banks mounted via virtual prefixes `"media/audio/ambience"` and `"media/audio/tracks/<dir>"` — staying active across Festival Race `mode == 3` and `mode == 18` pre-start grid flybys, `START RACE` grid cameras and 3-2-1-GO countdowns with a 4-frame engage gate) is rendered natively in 256-frame stereo blocks straight into `FmodFrameSource` with a 512-sample (10.6 ms) crossfade on entry/exit. Live 10-group `CAudioDynamics` snapshots (`+24428 + 4*g`) and `10 × 22` category gains (`+8 + g*88 + cat*4`) mirror into `shift_forzatech_audio.dll` (ABI v6 `shift_audio_sync_auth_mix`, alongside `shift_audio_set_ambience_state`, UI/VO/SatNav/homespace/freeroam stinger exports, and `pinyon_shift_audio_audit` diagnostics), and `tools/audit-fh1-audio-coverage.py` audits all 42 retail `.fev` projects (40/40 live projects wired end-to-end — including `Reflections.fev` acoustics wall proximity, `Damage.fev`, `ElectricEngine.fev`, `ActiveAero.fev`, `General.fev` SpeedZone/shutter cues, `Triggerable_Events.fev` Showcase/fireworks, and Autoshow/Paintshop/Workshop homespace ambience — plus 2 retail-dead assets `Horns.fev` and `Placeholder.fev`), 984 `.fsb` banks and 4,724 `.soundscape` entries offline. While native audio is active, `CAudioThread` mutes guest FMOD driving/music categories `0..16` via `CAudioDynamics::SetCategoryVolume` (`sub_82BAE4B0`) while leaving retail `17=GameUI` (3-2-1-GO countdowns and UI clicks), `18=VO` (Alice/Dak/Darius/announcer), `19=SatNav` and `20=DJModifier` unmuted so guest voice lines and countdowns mix additively underneath native driving audio with smooth `VOPlaying`/`PreEvent` ducking; on exit (Pause, World Map, Garage, Rewind or menus), categories `0..16` immediately restore from `CAudioDynamics`'s `10 × 22` gain matrix and Rewind hands audio back to Retail FMOD on Frame 0 so `TapeStart` + `RewindDSPConfig` play 1:1. Guest `CRadioSystem` station state (`*(CAudioEngine + 52) + 164`) mirrors 1:1 into native radio so saved stations, D-pad Left/Right switches, Pause-menu changes and custom music mute stay locked in sync while guest `CAudioThread` throttles `engine`/`CRadioSystem` to 1-in-8 and `car_models`/slot 52/slot 64 to 1-in-16 (with guest PPC I3DL2 reverb dry-bypassed during active native audio, async per-AI `EnginePlayer` banks loaded off-thread via `ShiftAudioOtherCar` ABI v5, firework detonation audio bridged from `ForzaTechWorldLife`, and TU4 `10 × 22` 88-byte gain-matrix stride support via `AuthMixMirror`). On an 8-second paired idle + acceleration + radio-switch capture (`spva-open-road-seed`, `verify_audio_ab.fh1test`), native audio measured within **−0.51 dB** integrated loudness of retail FMOD (**−1.66 dB** on radio-off acceleration, **+0.95 dB** on Bass Arena driving), **0.8623** 50 ms RMS envelope correlation, **1.64 dB** mean (**3.77 dB** max) octave-band delta and **0** discontinuities. Under guest FMOD playback, native ParamEQ uses bit-exact SSE4.1/AVX2/NEON multi-channel SIMD (`509 ns` vs `6,848 ns` for 6 ch × 256 frames in `fmod_dsp_test`, 0 ULP vs scalar) while room reverb keeps authentic guest I3DL2 by default (`pinyon_shift_fmod_reverb_mode=guest`, with opt-in `native_simd` and `off` modes).
- **Input.** SDL3 gamepads, XInput, and mouse and keyboard.
- **Saves.** Raw files under a fixed profile, written atomically and backed up at most every 10 minutes and at exit.
- **Game database.** The title links SQLite 3.6.19 and creates its views at every start. After each race v4 reads every restricted car through `Restrictions_Data_Car`, which that SQLite answered by rescanning three subqueries per car: 158-186 ms of one frame on multivac. When the database is opened, the runtime indexes the four columns the view joins on and recreates the view with plain joins that return the same rows (`pinyon_shift_game_db_indexes`); the frame took 49-55 ms after that ([Game content](game-content.md)).

## Hooks

Host code reaches into the game in three ways, all declared in configuration or source and all applied at code generation time. Guest memory is never patched while the game runs.

{{diagram:midasm-hook|A mid-asm hook is a direct call inserted into the generated function at a guest address.}}

**Mid-asm hooks.** A `[[midasm_hook]]` entry in the analysis TOML names a guest address, a host function and the registers it receives, or the whole context. The generator inserts a direct call at that point. Variants return from the guest function or jump to another address when the host function returns true or false. The base image has 130. Examples:

- The pause menu's MULTIPLAYER entry opens the host settings instead.
- The title's unchanged gamma ramp is skipped; it had been 17 % and 13 % of the render thread.
- The fence poll loop blocks on the GPU instead of spinning.
- Xenia Canary's patch file for this game is reproduced as setting-gated hooks that skip or replace instructions, such as the motion blur and depth of field switches.

**Whole-function replacement.** Defining the same `sub_` symbol in `src/guest_native/` replaces a generated function. Each replacement hashes the guest code it replaces before first use, has its own setting, and can check every Nth call against the original. The CRT's `memcpy`, `memmove` and `memset` run as host code this way; with atomic `stwcx.`, that cut 11–14 % of the simulation thread's cycles. Native `pow` and the LZX decoder are bit-identical over 10.9 million and 17,535 calls and about twice as fast. FMOD's ParamEQ effect runs as a native peaking-EQ biquad designed from the unit's parameters; it matches the translated filter within 60 dB on every call checked and takes 0.14 ± 0.05 ms a frame (5.7 %) off the Odin's FMOD mixer thread. The render thread's per-draw pass culling and the procedural models' instance culling (`pinyon_shift_native_scene_cull`, on by default on all platforms) are rewritten in host floats: they plan each draw's bucket pushes and depth ranges without side effects, then write them, and hand the call back to the game when a bucket would have to grow. A per-call check against the game's own code over a desktop race matched 15.7 million model calls and all but one of 10.6 million pass calls (a push decided differently on a float boundary), at 3.6 and 2.1 times the translated code's speed; on the v4 build it matched all 11.5 million calls. On the Deck LCD the render thread used 0.64 ± 0.37 and 0.35 ± 0.31 ms less a frame in two long in-run A/B races, against an A/A run of +0.18 ± 0.34 ms ([the records](game-rendering.md)).

**Audio logic at the console's rate.** Above 30 fps the audio thread runs the game's per-frame audio updates (the car audio models, the audio engine update and two others) more often than the console did. A gate at their four call thunks (`pinyon_shift_audio_update_interval`, 4 by default) runs each update on up to one frame in N for each object while keeping at least the console's 30 Hz rate (so 1 at 30 fps, 2 at 60 fps, 4 at 120–144 fps), adds the skipped frames' time to the next call, and lets one-off calls through the same thunks run. In a race at 60 fps it took 0.67 ± 0.09 ms a frame off the Steam Deck LCD's audio thread and 0.44-0.63 ms off the Odin 2's (in-run A/B, seven cycles a run), with route audio captures matching in loudness and in their 30 Hz envelope component.

**Symbols.** Addresses and structure offsets that host code and mods use have names in `config/mod/fh1-symbols.toml`. A generator merges them with every hook site into a header, and a test fails when the two disagree. Native mods look up symbols by name and never use literal addresses.

## Above 30 fps

The console runs the game at 30 fps. Here it runs at 30, 40, 60 or 120 at the same game speed.

The game waits for two vblanks per frame and steps its simulation once per two vblanks, so the runtime runs the guest vblank at twice the chosen limit. The old 60 fps cap was simply the vblank. Gameplay integrates a delta from a millisecond clock, so driving, physics and the clock run at the right speed at any rate; an optional host clock delta, capped at two ticks, is available behind settings.

The vblank paces the steps, but nothing pairs a step with a frame: the render thread draws whichever step finished last. When a frame takes longer than two vblanks, as at 2x and 120 fps in a busy race, the render thread skips steps, and a frame can also get no new step, so motion judders while the frame rate stays flat ([#381](https://github.com/arcanite24/pinyon-shift/issues/381)). The runtime holds the vblank's step signal while the simulation is two steps ahead of the frames the render thread has finished, and gives it at the render thread's next swap (`pinyon_shift_step_backpressure`, on by default). Steps that keep up stay on the vblank. On the race route at 2x and 120 fps (RTX 4080, in-run A/B), frames that advance the game by exactly one step went from 86-91 % to about 99 % on both the base and v4 builds, and from 83 % to 99.6 % in free roam. The base build's frame rate was unchanged; the v4 build showed 4 % fewer frames there, as many of them with new motion, since 6 % of its frames had repeated a step. 60 fps was already paced and stays so.

When `pinyon_shift_fh1_render_fps_limit=0` with VSync and `host_present_fps_limit=0`, the guest vblank now unlocks to 1000 Hz (500 fps ceiling) and enables `pinyon_shift_host_simulation_delta`. Two fixes removed artificial simulation/render serialization discovered with `RenderThreadProfile`: replacing the sub-500 µs `SetWaitableTimer` wait (`~542 µs` floor on Windows) with a `_mm_pause()` poll of TU4's `sub_82CC9430`/`sub_82424B38` queue-ready counters (waking in `< 1 µs`), and resetting step-gate lead to `0` on timeout (plus realigning when the TU4 render queue at `r31 + 2520` is empty while held) so the simulation thread no longer latches into a +1 ping-pong wait behind `VdSwap`. On unlocked native 4K (`3840×2160`) Retail Pure (RTX 4080, Windows 11, pinned seed, background 3D load disclosed in the renderer log), render-thread idle sleep fell from `3.02–3.59 ms` to `0.14–0.28 ms` (Drive) and `0.25–0.62 ms` (Race), lifting active median pacing from `179.28` to **`327.44 fps`** (`182.93 fps` 1% low, `gpu_thread_idle = 0.021 ms`) in Drive and pure 8-car Gauntlet racing from `171.47` to **`295.77 fps`** (`346 fps` downroad) with `0` stalls.

A few systems added a constant step per update instead. They were found by comparing guest memory snapshots taken at 30 and 120 fps (`tools/scan-guest-snapshots.py`), then trapping page writes to find the code that changed the value:

| System | Was | Now |
| --- | --- | --- |
| Purchase and reveal cameras | 1/30 s per update | real elapsed time |
| Trackside crowd animation | one frame per rendered frame | whole 30 Hz steps of real time, fraction carried over |

Over 60 rendered frames the crowd now advances 16 animation frames at 120 fps and 60 at 30 fps; before, it advanced 60 at both. The showroom orbit, a model presentation and the radio popup timer have the same pattern and are not hooked yet.

Gates for any change in this area: simulation time within 0.95–1.08 of real time over a scripted route, pose drift, and a hash of the save it writes.

## Continuous native audio ownership and Stage 4 elision

When `pinyon_shift_native_audio=true` and `shift_forzatech_audio.dll` (ABI v6) finishes mounting retail FMOD/XMA2 banks, the native audio engine retains ownership continuously across Free Roam, Races, Pause (`SHIFT_AUDIO_SNAP_PAUSED`), Rewind (`SHIFT_AUDIO_SNAP_REWIND` + `set_rewinding`), World Map/Fast-Travel (`SHIFT_AUDIO_SNAP_LOADING`), and Homespaces (`SHIFT_AUDIO_SNAP_UI_INTERIOR`), handing back to guest FMOD only when disabled, shutting down, or during native FMV playback. Live TU4 `CAudioDynamics` `10 × 22` category gains and 10 active group snapshot IDs drive `AuthMixMirror` directly via `shift_audio_sync_auth_mix` so host snapshot/ducking heuristics cannot stomp guest mix state. Driving categories (`0..16`, `20`) are isolated while guest `GameUI`/VO/SatNav categories (`17..19`) continue to pass through, eliminating fast-travel XMA hand-back stalls (`0` XMA stalls across all 5 parity suites and 4K soaks). In pure driving under Stage 4 bypass, direct D3D draw elision covers secondary draw emitters `2..8` (`0x8240DC70`, `0x82408B70`, `0x82460998`, `0x8240F4D8`, `0x829F7C70`, `0x824610C0`, `0x823FA0A8`) alongside `D3DDevice_RunCommandBuffer` (`0x82416A00` / v4 `0x824469B0`), while weak-symbol TU4 observers in `src/guest_native/scene_cull.cpp` (`sub_82DCDA80`, `sub_82EAC430`, `sub_82EABD18`) stream live `CParticleManagerComponent` particle pools into Native ForzaTech under `SHIFT_FRAME_FLAG_AUTH_PARTICLES` without mutating guest simulation state.
