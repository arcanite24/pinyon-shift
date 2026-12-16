# Spec: time rewind (`Mulligan`)

| | |
| --- | --- |
| Spec ID | `SPEC-REWIND` |
| Status | first draft for S1-Slice1: ring-buffer capacity, tunable intervals, first-keyframe skip rule, trigger/menu flow, resume settle delay, audio mixer/DSP/SFX cues, difficulty bonus (`+20%` OFF / `+0%` ON), and clean-lap invalidation confirmed from game tunables, UI/audio XML, profile schema, and static binary analysis; inner keyframe serialization payload, reverse-playback interpolation spring, exact camera blend curve, and live oracle frame-timing comparison open |
| Written | 2026-11-22, specification role ([CLEAN_ROOM.md](../CLEAN_ROOM.md)) |
| Records | [systems findings](../../site/findings/systems.toml), groups "Gameplay systems" ("rewind has unlimited uses", "rewind ring buffer and keyframe rules (`CMulliganComponent`)") and "Race rewards" ("rewind assist difficulty bonus (`ERewind`)"); [ui findings](../../site/findings/ui.toml), groups "HUD and map" ("rewind menu controller (`CMulliganMenu` / `921_I_REWIND`)") and "Input and system UI" ("rewind control"); [audio findings](../../site/findings/audio.toml), group "Mixer and output" ("rewind audio ducking, DSP filter and tape cue") |
| Implements it | `shift-engine`, rewind module (not yet) |

## What it is

In-gameplay time rewind (internally named **Mulligan**) continuously records a rolling window of game-state keyframes and replay packets during normal driving, pauses gameplay on demand to scrub backwards along the recorded stream to an earlier keyframe, and lets the player resume driving from that past state, rewind further back, cancel back to the point where rewind was triggered, or enter replay viewing.

Rewind is a difficulty assist with unlimited uses (`RewindCoolDown` only paces the first-career tutorial hint). Turning Rewind **ON** gives `+0%` difficulty credit bonus; turning Rewind **OFF** gives `+20%` difficulty bonus in eligible events.

Sources on the player's disc: `media/gametunablesettings.zip` (`GameTunableSettings.ini`, `GlobalRegistry.xml`), `media/profileschema/ForzaProfile.sch`, `media/audio/AudioMixerSnapshots.xml`, `media/audio/GlobalDSPConfig.xml`, `media/audio/UI/ui4audio.xml`, `media/audio/UI/UIInGame/UIInGame.fev`, `media/stringtables/EN.zip`, `media/gamemodes.zip`, `media/UI.zip` (`921_I_REWIND`), and `config/render-tests/fh1-rewind-sync.fh1test`.

## State

### Profile & Settings State (`ForzaProfile.sch`)

- `Main/Rewind` (`UInt8`, default `0`): career assist toggle (`0 = ON`, `1 = OFF`). [confirmed]
- `Options/Rewind` (`Int32`, default `1`): HUD option `"REWIND MESSAGE"` (`IDS_HudOption_Rewind`), toggling the on-screen `"PRESS [Y] TO REWIND"` hint. [confirmed]
- `ControllerOptions/RewindOnBack`, `WheelOptions/RewindOnBack`, `BristolOptions/RewindOnBack` (`Int32`, default `0`): per-device option remapping Rewind onto the `BACK` button (`0 = Off`, default `Y`; `1 = On`, `BACK` triggers Rewind). [confirmed]
- Note: `ForzaProfile.sch` contains no persistent `NumRewinds` counter. [confirmed]

### Runtime Buffer & Component State

- **Keyframe ring (`8` slots)**: Fixed capacity of `8` keyframe slots (`20`-byte header per slot holding replay time/frame bounds and race-clock time, plus an allocated `143,360`-byte replay keyframe buffer per slot, `1,146,880` bytes total across 8 slots). [confirmed]
- **Slot count**: `0..8` active keyframes. Once `8` slots are full, capturing a new keyframe shifts slots left and overwrites the oldest slot (FIFO). [confirmed]
- **Next-capture timestamp**: Replay time at which the next periodic keyframe should be captured. [confirmed]
- **Target / initial rewind slot indices**: `0..7` while actively rewinding or stepped back, `8` (`idle`) when not targeting a slot. [confirmed]
- **Disable / lockout flag**: Controlled by flow-graph `CDisableMulligan` (`disable="true" | "false"`), mode rules, and vehicle reset/unrewindable flags. [confirmed]
- **HUD hint cooldown state**: Tracks `TimesToShowRewind` remaining, `RewindCoolDown` timer, and `RewindMessageTimout` visibility timer for the first-career prompt. [confirmed]
- **Rewind menu state**: Tracks active UI scene (`921_I_REWIND`), playback state (`REWINDING` / `LOOP_REWIND` / `STOP_REWIND`), post-resume `1.0` s settle timer, and whether rewind has been entered during the current lap/run. [confirmed]

## Rule

### 1. Recording, Skipping, and Clearing

- **Initialization at race/session start**: Allocates the `8` replay keyframe buffers (`143,360` bytes each) and schedules the first periodic keyframe at `current_replay_time + TimeAfterRaceStartForFirstKeyframe` (`10.0` s). [confirmed]
- **Periodic capture**: Whenever `current_replay_time >= next_capture_time` and capture is permitted, capture a keyframe slot and set `next_capture_time = current_replay_time + TimeBetweenMulliganKeyframes` (`2.5` s). [confirmed]
- **Capture suppression**: Keyframe capture is skipped if any local human player vehicle has its reset/unrewindable flag set or fails the active driving/grounded check. [confirmed]
- **History reset (`CResetMulliganHistory`)**: Clears all recorded slots (count `-> 0`, slot indices `-> 8`) on mode/scene transitions including: race encounters, barn finds, fast travel, gas stations, first-time career beats, missions, PR stunts, speed stunts, photoshoots, movies, and pause/UI resets. [confirmed]
- **Disable (`CDisableMulligan`)**: Flow states can explicitly disable (`disable="true"`) or re-enable (`disable="false"`) rewind (e.g., scripted sequences, cutscenes, or disallowed modes). [confirmed]

### 2. Trigger Eligibility & Input

- **Input button**: Default controller layouts map `Y` (`IDS_Mulligan`) to Rewind (alternative layouts map `Y` to camera unless `RewindOnBack` is enabled, in which case `BACK` triggers Rewind). [confirmed]
- **Trigger check**: Pressing Rewind enters `CMulliganMenu` only when rewind is enabled in profile/mode, rewind is not disabled by flow/lockout, and the keyframe buffer contains a valid rewindable history (slot count sufficient / not in replay-only lockout). [confirmed]
- **Unlimited uses**: There is no per-race or per-session charge limit; `FirstTimeCareer/RewindCoolDown` (`30.0` s) only throttles how often the tutorial hint message may reappear. [confirmed]

### 3. Entering Rewind & Stepping Back (`First-Keyframe Ignore` Rule)

- On entering rewind while actively driving:
  1. Captures the current end-state keyframe so `"Cancel"` can return to the exact trigger point, and trims/aligns the history tail. [confirmed]
  2. Determines how many keyframe slots to step back: if `count > 2` and `(current_replay_time - latest_slot_time) < TimeDiffToIgnoreTheFirstKeyframe` (`1.0` s), step **2 keyframes back** instead of 1 (preventing a trivially short rewind when `Y` is pressed immediately after a periodic capture); otherwise step **1 keyframe back**. [confirmed]
  3. Sets the replay manager playback speed to `-1.0x` (reverse) and unpauses playback so the world scrubs backwards toward the target slot's timestamp. [confirmed]
  4. Activates the rewind audio snapshot, DSP filter, `"TapeStart"` UI cue, and `921_I_REWIND` UI overlay (`REWINDING` / `LOOP_REWIND`). [confirmed]

### 4. Rewind Menu Loop & Controls (`CMulliganMenu` / `921_I_REWIND`)

- **During reverse scrub**: While `target_slot != 8`, the update loop advances reverse replay until `replay_time` reaches the target slot's timestamp, then pauses replay (`speed = 1.0`, `paused`), sets `target_slot = 8`, and switches `921_I_REWIND` to `STOP_REWIND` showing the action bar. [confirmed]
- **Player menu actions** (while paused at a target keyframe):
  - **Resume from here (`A`)**: Restores the full snapshot at the selected keyframe, resets vehicles, updates skill-chain state, schedules `next_capture_time = restored_time + 2.5` s, waits a `1.0` s settle delay (`timer >= 1.0`) while transitioning out, closes `CMulliganMenu`, restores `947_HUD`, restores normal audio mix, and resumes simulation. [confirmed]
  - **Rewind Further (`Y`)**: Decrements the target slot toward an earlier recorded keyframe (down to slot `0`, oldest remaining keyframe) and resumes reverse playback (`-1.0x`) to that earlier timestamp. [confirmed]
  - **Cancel (`B`)**: Aborts rewind and restores/returns to the captured pre-rewind state (end-of-history keyframe), closing the rewind menu. [probable]
  - **View Replay (`X`)**: Opens the replay viewer from the rewind menu context. [probable]
- **End-of-buffer behavior**: The player cannot rewind further back than the oldest retained slot (`slot 0`, up to ~`17.5–20` s of history at `8` slots × `2.5` s, or after `TimeAfterRaceStartForFirstKeyframe = 10` s post-start). Once at `slot 0`, `"Rewind Further"` has no earlier keyframe to step to. [probable]

### 5. Snapshot State Restored on Resume

When resuming at a keyframe:
- **Replay stream window**: Replay manager truncates future packets after the restored keyframe and replays/restores registered `CReplayStream` packet streams (time anchor, frame stream state). [confirmed]
- **Player and AI/traffic vehicles**: Restores vehicle transforms, physics/dynamics state, and resets active collision/vehicle states and vehicle audio state. [confirmed]
- **Skills & race certification**: Updates active skill-chain / feat manager state and marks the current race lap/run **uncertified** (`Main.str` `0xc0f5` dirty lap: rewind listed alongside off-track, collision, and drafting). [confirmed]
- **Note on inner packet payload**: Exact per-field binary layout of the `143,360`-byte keyframe payload and all `CReplayStream` packet handlers (exact handling of smashable props, debris particles, wheel/suspension internal accumulators, and checkpoint/clock internals) is recorded in Unknowns.

### 6. Audio Behavior

- **Mixer snapshot (`AudioMixerSnapshots.xml` `<Rewind group="Gameplay">`)**:
  - `FocusCar`, `OppCar`: fade to `0.175` over `0.2` s; return over `0.1` s. [confirmed]
  - `GameMusic`: fades to `0.25` over `0.2` s; returns over `0.1` s. [confirmed]
  - `Transmission`, `SuperCharger`, `Turbo`, `EngineDamage`, `Backfire`, `Suspension`, `CarWind`, `Tire`, `Collision`, `AmbientStatic`, `AmbientDynamic`, `HomespaceAmbientDynamic`, `HomespaceMusic`, `MenuMusic`: mute to `0.0` over `0.2` s; return over `0.1` s. [confirmed]
  - `GameUI`: `1.0` (`0.0` s fade, `0.1` s return). [confirmed]
  - `VO`, `SatNav`, `DJModifier`: `1.0` (`0.2` s fade, `0.0` s return). [confirmed]
- **DSP filter (`GlobalDSPConfig.xml` `<RewindDSPConfig>`)**: `Bypass = 0`, `Gain = 0.300000`, `Bandwidth = 3.359995`, `Center = 3772.000000`. [confirmed]
- **Sound effects**:
  - UI cue `"Skip"` maps to `UIInGame/UI/Mulligan` cue `"TapeStart"` (`ui4audio.xml`). [confirmed]
  - Continuous rewind audio controller (`CReplayRewindAudio`) drives `"Mulligan"` FMOD parameters (min/max tracking and playback direction/speed) while scrubbing. [confirmed]
  - Vehicle audio components receive rewind enter/exit state transitions (`104` / `10` / `0` on entry; `1` on exit). [confirmed]

### 7. Difficulty Bonus & Rewards

- **Difficulty bonus (`CAssistDiffBonusDataSrc<ERewind>`)**:
  - `Rewind ON` (`0`): `+0%` (`0.0`). [confirmed]
  - `Rewind OFF` (`1`): `+20%` (`0.20`). [confirmed]
- Excluded in a specific non-standard/online session mode (`session` mode flag `3`). [confirmed]
- Using rewind while `Rewind ON` incurs **no** extra credit/XP penalty per use beyond selecting `Rewind ON` (`+0%` instead of `+20%`). [confirmed]

## Rates and timing

| Parameter / Timer | Value | Source | Confidence |
| --- | --- | --- | --- |
| Keyframe ring slot count | `8` slots | `CMulliganComponent` | confirmed |
| Keyframe buffer size per slot | `143,360` bytes (`1,146,880` B total) | `CMulliganComponent` init | confirmed |
| `TimeBetweenMulliganKeyframes` | `2.5` s | `GameTunableSettings.ini` | confirmed |
| `TimeDiffToIgnoreTheFirstKeyframe` | `1.0` s | `GameTunableSettings.ini` | confirmed |
| `TimeAfterRaceStartForFirstKeyframe` | `10` s | `GameTunableSettings.ini` | confirmed |
| `ReplayRecordKeyframeFrequency` | `20` | `GameTunableSettings.ini` | confirmed |
| Reverse playback rate | `-1.0x` | `CMulliganComponent` / `CReplayManager` | confirmed |
| Post-resume settle timer | `1.0` s | `CMulliganMenu` resume handler | confirmed |
| `FirstTimeCareer/RewindCoolDown` | `30.0` s (hint cooldown only) | `GlobalRegistry.xml` | confirmed |
| `FirstTimeCareer/RewindMessageTimout` | `5.0` s | `GlobalRegistry.xml` | confirmed |
| `FirstTimeCareer/TimesToShowRewind` | `10` | `GlobalRegistry.xml` | confirmed |
| `TutorialMessages/RewindTextTimerLimit` | `3.0` s | `GlobalRegistry.xml` | confirmed |
| `E3Demo/DisplayRewindTextTimer` | `60.0` s | `GlobalRegistry.xml` | confirmed |
| Mixer ducking fade-in / return-fade | `0.2` s / `0.1` s (`GameUI` `0.0` s / `0.1` s; `VO`/`SatNav`/`DJModifier` `0.2` s / `0.0` s) | `AudioMixerSnapshots.xml` | confirmed |

## Unknowns

1. **Inner keyframe binary format (`143,360`-byte blocks & `CReplayStream` packet types)**: Exact serialized fields per subsystem (player car internal suspension/damage/dirt accumulators, AI/traffic car sub-packets, smashable props/debris state, and exact active skill-chain score restore vs cancellation). Meanwhile, snapshot full vehicle transforms, velocity/angular momentum, engine/drivetrain state, race clock, and AI/traffic poses.
2. **`ReplayRecordKeyframeFrequency = 20` unit & reverse frame interpolation**: Whether `20` means every 20 sim ticks (`60 / 20 = 3` Hz) or `20` Hz (`3` ticks at 60 Hz / `1.5` at 30 Hz), and whether `ReplayLinearInterp*` / `ReplayPosSpringK/D` tunables in `GameTunableSettings.ini` govern smooth reverse playback between recorded packets. Meanwhile, record pose/state deltas at 20 Hz and interpolate transforms linearly during `-1.0x` reverse scrub.
3. **Camera selection & transition**: Exact camera mode and blend curve used when entering rewind (`CameraGroups.xml` Replay group vs rewind orbital/trackside camera) and exact blend back to the player's driving camera on resume. Meanwhile, switch to a trackside/chase-frozen replay perspective during scrub and cut/blend back on resume.
4. **Exact crash / mid-air capture rule**: Exact semantic conditions for the vehicle unrewindable/reset flag and secondary lockout predicate (whether airborne, mid-crash, reversed-gear, or out-of-bounds suppresses keyframe capture, and whether rewind is permitted mid-air). Meanwhile, suppress capture only during explicit vehicle reset / Hand-of-God transitions.
5. **Skill chain & speed trap/zone exact behavior**: Exact effect on an active unbanked skill chain on resume (cancelled vs rolled back to keyframe value) and speed trap/zone triggers crossed before the target keyframe. Meanwhile, restore keyframe-recorded chain state or cancel unbanked chain cleanly on resume.
6. **Session mode bonus exclusion**: Exact mode enum value (`session` mode `3`) excluded from the Rewind difficulty bonus calculation (likely Online Multiplayer or Rivals). Meanwhile, apply the `+20%` OFF bonus in single-player career events.
7. **Live oracle measurement**: No live `fh1-rewind-sync` run was executed in this specification pass to measure exact frame counts, visual camera poses, or HUD element bounds in `921_I_REWIND`.

## Tolerances

- **Keyframe interval & skip threshold**: Periodic capture cadence within `±1` sim tick of `2.5` s; first-keyframe skip threshold `1.0` s (`±1` tick); initial post-start capture delay `10.0` s (`±1` tick).
- **Difficulty bonus**: Exact float `0.20` (`+20%`) when Rewind is OFF, `0.00` (`+0%`) when ON.
- **Audio mixer & DSP**: Exact snapshot target gains (`0.175`, `0.25`, `0.0`, `1.0`), fade durations (`0.2` s / `0.1` s), and `<RewindDSPConfig>` filter parameters (`Gain 0.30`, `Bandwidth 3.359995`, `Center 3772.0` Hz).
- **Resume settle time**: `1.0` s (`±1` frame) between confirming Resume and restoring full HUD/player input control.

## Tests

1. **Keyframe cadence & 8-slot wrap**: Start an event, drive past `10` s (`TimeAfterRaceStartForFirstKeyframe`), verify `0` keyframes before `10` s, then verify keyframe count grows by `1` every `2.5` s up to `8` slots and holds at `8` (overwriting oldest) past `30` s.
2. **First-keyframe ignore (`< 1.0` s)**: Press Rewind within `< 1.0` s after a periodic keyframe capture when `count > 2`; verify playback rewinds `2` keyframes back (`~2.5–3.5` s) rather than `< 1.0` s.
3. **Multi-step Rewind Further & end-of-buffer clamp**: Trigger Rewind, press `Y` (`Rewind Further`) repeatedly until reaching `slot 0`; verify playback stops at `slot 0` and cannot rewind before race start / buffer tail.
4. **Resume vs Cancel**: Trigger Rewind, scrub back, test `A` (Resume: car pose/velocity/RPM/clock restored, `1.0` s settle, HUD restored, lap marked uncertified) and `B` (Cancel: returns to trigger-point state).
5. **History clears & lockouts**: Trigger `CResetMulliganHistory` events (fast travel, barn find, race encounter, pause restart) and verify buffer clears; verify `Rewind OFF` blocks rewind and awards `+20%` difficulty bonus in race results.
6. **Audio & HUD verification**: Verify `921_I_REWIND` states (`REWINDING` / `LOOP_REWIND` / `STOP_REWIND`), `"TapeStart"` cue, `<Rewind>` mixer snapshot ducking, and `<RewindDSPConfig>` engagement/disengagement on resume.
