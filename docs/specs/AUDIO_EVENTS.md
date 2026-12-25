# Spec: audio events, FMOD event projects, mixer and 3D rolloffs

| | |
| --- | --- |
| Spec ID | `SPEC-AUDIO-EVENTS` |
| Status | complete for Slice 2: FEV1 binary layout, disc census (34 projects, 1,093 events), vehicle/world/UI event triggers and parameter drivers, mixer snapshot matrix (39 snapshots, 9 groups, 21 categories base / 22 in v4), master compressor and saturator, global DSP filter, and 6-point 3D rolloffs confirmed from the executable and player files; several world-ambience and UI parameter scales probable |
| Written | 2026-11-21, specification role ([CLEAN_ROOM.md](../CLEAN_ROOM.md)) |
| Records | [audio findings](../../site/findings/audio.toml), groups "Audio engine", "Mixer and output", "Event projects" and "Speech and ambience banks" |
| Implements it | `shift-engine`, audio module (planned) |

## What it is

Every sound in Forza Horizon other than the car engine's direct FSB4 loop
player ([SPEC-ENGINE-SOUND](ENGINE_SOUND.md)) and the streaming radio
([SPEC-RADIO](RADIO.md)) is authored as an **FMOD Ex Event Project**
(`.fev`, magic `FEV1`) paired with one or more `.fsb` (FSB4) sample banks
under `media/audio/`. A single mixer pipeline combines the engine loops,
the radio and all event cues through category snapshot multipliers, a
per-car-bus parametric EQ, custom 3D rolloff curves and a master
compressor and soft saturator before output.

This spec gives a clean-room audio engine everything it needs to:

1. parse all 34 `.fev` files on the base disc into wavebanks, categories,
   event groups, events, parameters, layers, DSP envelopes and sound
   definitions pointing directly to FSB4 subsound indices;
2. fire the right events and feed each parameter from vehicle physics,
   collisions, surfaces, UI actions, countdowns and world ambience;
3. run the 9-group mixer snapshot matrix, `DynamicsData` triggers, master
   compressor (normal and TV profiles), master soft saturator,
   `GlobalDSPConfig.xml` car-bus EQ and 6-point 3D distance rolloffs.

Inputs, all from the player's files and the engine's own state:

- the 34 `.fev` event projects and their companion `.fsb` banks under
  `media/audio/` (plus the 6 backfire/burble `.fsb` banks under
  `media/audio/cars/Engines/Soundbanks/Burbles/`);
- `media/audio/AudioMixerSnapshots.xml` (v4 overrides with `RallyCoDriver`),
  `media/audio/AudioEngineConfig.xml` (v4 overrides `gameBackfire` and
  `backfireReverbWetSendOverride`), `media/audio/GlobalDSPConfig.xml`,
  `media/audio/GlobalRolloffs.xml` and `media/audio/GlobalRolloffsTraffic.xml`;
- `media/audio/cars/Tires/Tires.xml`,
  `media/audio/cars/Tires/SurfaceChanges.xml` (v4 adds rally surfaces),
  `media/audio/collisions/CollisionData.xml` (v4 adds rally surfaces),
  `media/audio/BackfireTimerConfig.xml`,
  `media/audio/BackfireVolumeConfig.xml`,
  `media/audio/321VolumeConfig.xml`,
  `media/audio/UI/ui4audio.xml`,
  `media/audio/tracks/colorado/Ribbon_00/ColoradoRibbon_00.xml`;
- `BackfireLevels` in the merged car database (`Data_Car`, upgrade levels
  for exhaust, camshaft, intake, transmission, turbo and supercharger);
- per-frame car physics state, wheel surface and slip state, collision
  contacts, active camera/FOV, game mode, location zone, time of day,
  profile audio options (`Main/SFXVolume`, `Main/RadioVolume`,
  `Main/PlaybackSystem`) and UI actions.

This spec quotes names, attribute names, counts and confirmed engine
constants only. Tuning tables, snapshot target gains, curves and event
authoring live in the player's files and are read at run time.

## Part 1: FMOD event projects (`.fev`, FEV1)

### Binary layout

Every `.fev` file on the disc is **little-endian**. Two FEV1 format
versions appear on the base disc: `0x00400000` (32 files) and `0x00370000`
(2 files: `cars/Engines/Damage/Damage.fev` and
`cars/ExhNoise/ExhNoise.fev`). Strings are stored as a 32-bit unsigned
byte length (including the trailing NUL byte) followed by that many
bytes.

```text
FEV1 file layout (little-endian, all integers unsigned unless noted)
--------------------------------------------------------------------
1. Header
   4B   magic = "FEV1"
   u32  version (0x00370000 or 0x00400000)
   u32  mem_size_a
   u32  mem_size_b
   [if version >= 0x00400000]:
     u32  meta_count (33 on disc)
     meta_count x (u32 key, u32 value)

2. Project name
   str  project_name

3. Wavebanks
   u32  wavebank_count
   wavebank_count x:
     u32  bank_type (streaming / load-into-memory / decompress flags)
     u32  max_streams
     [if version >= 0x00400000]: u64 hash
     str  bank_name  (resolves to <bank_name>.fsb in the same folder)

4. Category tree (recursive, root is "master")
   str  name
   f32  volume
   f32  pitch
   u32  max_playbacks
   u32  max_playbacks_behavior
   u32  subcategory_count
   subcategory_count x <Category>

5. Event group tree
   u32  top_group_count
   top_group_count x <EventGroup>:
     str  group_name
     u32  user_prop_count
     user_prop_count x <UserProperty>
     u32  subgroup_count
     u32  event_count
     subgroup_count x <EventGroup>
     event_count x <Event>

   <UserProperty>:
     str  prop_name
     u32  prop_type (0 = i32, 1 = f32, 2 = str)
     value (4B i32, 4B f32, or str)

   <Event>:
     u32  event_type (0x08 = complex, 0x10 = simple)
     str  event_name
     [if version >= 0x00400000]: 16B guid
     f32  volume
     f32  pitch
     f32  pitch_randomization
     f32  volume_randomization
     u32  priority
     u32  max_playbacks
     [if version >= 0x00400000]: u32 steal_priority
     u32  mode (bit 0x10 = 3D, bit 0x08 = 2D)
     25 x 4B fixed 3D/mix fields:
       min_distance (f32), max_distance (f32),
       6 x speaker_level (f32: FL, FR, C, LFE, RL, RR),
       cone_inside_angle (f32), cone_outside_angle (f32),
       cone_outside_volume (f32), max_playbacks_behavior (u32),
       doppler_factor (f32), reverb_dry_level (f32),
       reverb_wet_level (f32), speaker_spread (f32),
       fadein_ms (u32), fadeout_ms (u32),
       spawn_intensity (f32), pan_level (f32),
       position_randomization (u32), plus 4 remaining 4B flags/fields

     [if event_type == 0x10 (simple)]:
       u32  sound_instance_count
       sound_instance_count x <SoundInstance> (58 bytes each)
       u32  category_count
       category_count x str category_name

     [if event_type == 0x08 (complex)]:
       u32  layer_count
       layer_count x <Layer>:
         u16  signature (2)
         i16  priority
         u16  control_param_index
         u16  sound_instance_count
         u16  envelope_count
         sound_instance_count x <SoundInstance> (58 bytes each)
         envelope_count x <Envelope>
       u32  param_count
       param_count x <Parameter>:
         str  param_name
         f32  velocity
         f32  min_val
         f32  max_val
         u32  flags (bit 0x02 = primary; bit 0x04 = automatic distance)
         f32  seek_speed
         u32  loop_behavior
         u32  sustain_count
         sustain_count x f32 sustain_point
       u32  user_prop_count
       user_prop_count x <UserProperty>
       u32  category_count
       category_count x str category_name

   <SoundInstance> (58 bytes):
     u16  sound_def_index (into section 7)
     f32  start_pos, f32 length
     u32  start_mode, u32 loop_mode, i32 loop_count
     u32  autopitch_enabled, f32 autopitch_ref, f32 autopitch_min
     f32  fine_tune, f32 volume
     f32  fadein_len, f32 fadeout_len
     u32  fadein_type, u32 fadeout_type

   <Envelope>:
     i32  parent_index (-1 if none)
     str  dsp_name
     u32  dsp_param_index
     u32  flags
     [if version >= 0x00400000]: u32 ex_flags
     u32  point_count
     point_count x (f32 x, f32 y, u32 curve_shape)
     u32  param_index
     u32  mapping_flags

6. Sound-definition property templates
   u32  template_count
   template_count x fixed block:
     60 bytes when version == 0x00370000
     70 bytes when version == 0x00400000
   (play mode: sequential / random / shuffle / granular, spawn time,
    max spawned, volume/pitch/position randomization, recalc flags)

7. Sound definitions (maps sound_def_index -> FSB4 subsound index)
   u32  sound_def_count
   sound_def_count x:
     str  sound_def_name
     u32  template_index (into section 6)
     u32  entry_count
     entry_count x:
       u32  entry_type
       u32  weight
       [entry_type == 0, wavetable]:
         str  source_wav_path
         str  wavebank_name    (matches section 3 bank_name)
         u32  subsound_index   (0-based index into <wavebank_name>.fsb)
         u32  length_ms
       [entry_type == 1, oscillator]:
         u32  osc_type, f32 frequency
       [entry_type == 2, silence / don't play]: no extra fields
       [entry_type == 3, programmer sound]: no extra fields

8. Reverb definitions and trailing chunk
   u32  reverb_count (0 in all 34 disc files)
   tail chunk: u32 chunk_size + "comp" (8 bytes, or 24 bytes with
               "sett" subchunk holding two 1.0 floats)
```

### FEV1 envelope curves, frequency mapping, and sound-instance fades (confirmed)

1. **`Envelope` `curve_shape` (stored verbatim on-disk as a bitmask on the
   RIGHT endpoint `p1` of each segment `(x0, y0) -> (x1, y1)`, with
   `t = (x - x0) / (x1 - x0)` in `[0, 1]`)**:

| `curve_shape` | Name | Exact Formula | Base-disc point count |
| :---: | --- | --- | ---: |
| `0x01` | Cubic Bezier S-curve (Smoothstep) | `y0 + (y1 - y0) * (3*t^2 - 2*t^3)` | `5,525` |
| `0x02` | Linear | `y0 + t * (y1 - y0)` | `852` |
| `0x04` | Exponential (concave-up) | `y_base + \|y1 - y0\| * (1025^u - 1) / 1024` (`y_base = y0, u = t` if `y1 > y0`; else `y_base = y1, u = 1 - t`) | `148` |
| `0x08` | Inverted Cubic (fast edges) | `y_base + \|y1 - y0\| * (0.5 - 4*(u - 0.5)^3)` (`y_base = y0, u = 1 - t` if `y1 > y0`; else `y_base = y1, u = t`) | `0` |

2. **`Envelope` `mapping_flags`**:
   - `0` (Linear, `1,650` disc envelopes): `param = min + env_y * (max - min)`.
   - Non-zero (`1`, Exponential, `240` disc envelopes): for frequency DSP
     parameters (Lowpass, ITLowpass, Highpass, ParamEQ, LowpassSimple param 0,
     and SFXReverb params 12/14):
     `param = exp(ln(min) + env_y * (ln(max) - ln(min))) = min * (max / min)^env_y`.

3. **`SoundInstance` `fadein_type` and `fadeout_type` (`0..7`)**:
   Evaluated over normalized fade-in progress `t in [0, 1]` and fade-out
   progress `s in [0, 1]`. Exponential types `3..7` evaluate
   `g(u) = 1 - (b^u - 1) / (b - 1)` with `u = 1 - t` for fade-in and `u = s`
   for fade-out (note types `6` and `7` swap bases between fade-in and
   fade-out; all 34 base-disc `.fev` files use only types `0`, `1`, `2`, `4`):

| Type | Name (midpoint at `u = 0.5`) | Fade-In `g_in(t)` | Fade-Out `g_out(s)` | Disc count (in/out) |
| :---: | --- | --- | --- | :---: |
| `0` | Cubic Smoothstep (`0.500`) | `3*t^2 - 2*t^3` | `1 - (3*s^2 - 2*s^3)` | `66 / 66` |
| `1` | Linear (`0.500`) | `t` | `1 - s` | `22 / 22` |
| `2` | Sqrt equal-power (`0.7071`) | `sqrt(t)` | `sqrt(1 - s)` | `84 / 84` |
| `3` | Exp steep (`b = 361.0`, `0.950`) | `1 - (361^(1-t) - 1) / 360` | `1 - (361^s - 1) / 360` | `0 / 0` |
| `4` | Exp -3 dB (`b = 5.8284302`, `0.7071`) | `1 - (5.8284302^(1-t) - 1) / 4.8284302` | `1 - (5.8284302^s - 1) / 4.8284302` | `27 / 27` |
| `5` | Exp gentle (`b = 2.1512699`, `0.5946`) | `1 - (2.1512699^(1-t) - 1) / 1.1512699` | `1 - (2.1512699^s - 1) / 1.1512699` | `0 / 0` |
| `6` | Swapped (`b_in = 1.4515001`, `b_out = 31.996099`) | `1 - (1.4515001^(1-t) - 1) / 0.4515001` | `1 - (31.996099^s - 1) / 30.996099` | `0 / 0` |
| `7` | Swapped (`b_in = 31.996099`, `b_out = 1.4515001`) | `1 - (31.996099^(1-t) - 1) / 30.996099` | `1 - (1.4515001^s - 1) / 0.4515001` | `0 / 0` |

Event paths addressed by game code have the form
`<project>/<group>[/<subgroup>...]/<event>` (matched case-insensitively).
Parameter names must also be matched case-insensitively: several car
projects mix `IsFocus` and `isFocus` across events.

### Disc census (base disc, 34 `.fev` files)

Every `.fev` file on the base disc parses completely to the trailing
`comp` chunk:

- **Totals**: 34 `.fev` files (32 at `0x00400000`, 2 at `0x00370000`),
  **1,093 events** (418 complex, 675 simple), **1,032 sound definitions**,
  **4,342 sound-definition entries** (4,242 wavetable `type=0`, 96 silence
  `type=2`, 4 programmer sound `type=3` in `VO_*.fev`, 0 oscillators),
  and **0 embedded reverbs**.
- **FEV categories**: 5 paths across all projects (`master`,
  `master/LFE`, `master/Reverb`, `master/VO`, `master/music`).
- **DSP envelope units used across all 34 projects** (6 distinct unit
  names): `Speaker Level` (29 envelopes), `FMOD Tremolo` (24),
  `FMOD Lowpass Simple` (22), `FMOD Highpass` (15), `FMOD Lowpass` (7),
  `FMOD Flange` (3).
- **Audio codec**: 975 of the 984 `.fsb` banks on disc are XMA (decoded
  as in [SPEC-ENGINE-SOUND](ENGINE_SOUND.md)); 9 are MPEG (radio and VO
  banks, decoded as in [SPEC-RADIO](RADIO.md)).

| Project (`.fev` under `media/audio/`) | Version | Events (Complex / Simple) | Sound defs | Wavebanks |
| --- | --- | --- | --- | --- |
| `cars/ActiveAero/ActiveAero.fev` | `0x00400000` | 4 (4 / 0) | 3 | `Active_Aero` |
| `cars/ElectricMotor/ElectricEngine.fev` | `0x00400000` | 1 (1 / 0) | 8 | `ElectricEngine` |
| `cars/EngineLFE/EngineLFE.fev` | `0x00400000` | 10 (9 / 1) | 5 | `EngineLFE` |
| `cars/Engines/Damage/Damage.fev` | `0x00370000` | 1 (1 / 0) | 3 | `Damage` |
| `cars/ExhNoise/ExhNoise.fev` | `0x00370000` | 1 (1 / 0) | 1 | `ExhNoise` |
| `cars/Horns/Horns.fev` | `0x00400000` | 12 (0 / 12) | 12 | `Horns` (unreferenced) |
| `cars/Reflections/Reflections.fev` | `0x00400000` | 1 (1 / 0) | 3 | `Reflections` |
| `cars/SuperChargers/SuperChargers.fev` | `0x00400000` | 6 (6 / 0) | 12 | `SuperChargers` |
| `cars/Suspension/Suspension.fev` | `0x00400000` | 1 (1 / 0) | 5 | `Suspension` |
| `cars/Tires/Tires.fev` | `0x00400000` | 62 (62 / 0) | 91 | `Tires` |
| `cars/Transmissions/Transmissions.fev` | `0x00400000` | 12 (12 / 0) | 9 | `Transmissions` |
| `cars/Turbos/Turbos.fev` | `0x00400000` | 25 (25 / 0) | 26 | `Turbos` |
| `cars/Wind/Wind.fev` | `0x00400000` | 1 (1 / 0) | 1 | `Wind` |
| `collisions/Collisions.fev` | `0x00400000` | 74 (74 / 0) | 58 | `Collisions`, `Collisions_HiRes` |
| `collisions/Glass.fev` | `0x00400000` | 5 (5 / 0) | 4 | `Glass` |
| `gamemodes/General.fev` | `0x00400000` | 3 (0 / 3) | 2 | `General` |
| `Placeholder/Placeholder.fev` | `0x00400000` | 1 (1 / 0) | 1 | `Placeholder` |
| `tracks/colorado/AMB_Default.fev` | `0x00400000` | 29 (29 / 0) | 29 | `AMB_Default` |
| `tracks/colorado/AMB_Festival_Ambience.fev` | `0x00400000` | 5 (5 / 0) | 5 | `AMB_Festival_Ambience` |
| `tracks/colorado/AMB_Quads.fev` | `0x00400000` | 6 (6 / 0) | 10 | `AMB_Quads_Stream` |
| `tracks/colorado/Colorado_Festival.fev` | `0x00400000` | 27 (27 / 0) | 24 | `Colorado_Festival` |
| `tracks/colorado/Triggerable_Events.fev` | `0x00400000` | 28 (28 / 0) | 30 | `Triggerable_Events` |
| `tracks/uiautoshow/AMB_FA_Autoshow.fev` | `0x00400000` | 4 (4 / 0) | 3 | `AMB_FA_Autoshow` |
| `tracks/uipaintshop/AMB_FA_Paintshop.fev` | `0x00400000` | 7 (7 / 0) | 6 | `AMB_FA_Paintshop` |
| `tracks/uiworkshop/AMB_FA_Workshop.fev` | `0x00400000` | 5 (5 / 0) | 4 | `AMB_FA_Workshop` |
| `UI/UIInGame/UIInGame.fev` | `0x00400000` | 394 (95 / 299) | 373 | `UIInGame`, `UIInGame_Streams` |
| `vo/SatNav_{BR,EN,FR,MX}.fev` (4 files) | `0x00400000` | 89 each (0 / 89) | 74 each | `SatNav_<lang>` |
| `vo/VO_{BR,EN,FR,MX}.fev` (4 files) | `0x00400000` | 3 each (2 / 1) | 2 each | `VO_<lang>_Stream` |

---

## Part 2: Event triggers and parameter drivers

### Tyres and surface changes (`Tires.fev`, `Tires.xml`, `SurfaceChanges.xml`)

- **Surface mapping (`cars/Tires/Tires.xml`)**: 42 `SurfaceMap` entries
  map each physics surface name (from `surfaceTypes.xml`,
  [FORMAT-COLLISION](../formats/COLLISION.md)) to a `LOD1` event group (5 groups:
  `OnRoad` 32, `OffRoad` 5, `Grass` 2, `Brick` 2, `Trackway` 1), a `LOD2`
  event group (5 groups; note the case variation
  `Tires/Tires/LOD2/Offroad` on `Grass` entries, so group lookup must be
  case-insensitive), and an integer `SurfaceIndex` (18 distinct values on
  disc: `0` to `8`, `11` to `13`, `15`, and `51` to `55` for `Leaf1` to
  `Leaf5`).
- **LOD1 (focus car)**: plays up to 4 per-wheel roll events
  (`Roll_LF`, `Roll_RF`, `Roll_LR`, `Roll_RR`) and 4 per-wheel skid
  events (`Skid_LF`, `Skid_RF`, `Skid_LR`, `Skid_RR`) in the wheel's
  mapped `LOD1` group, positioned at each wheel contact point. Parameters:
  - `SurfaceIndex` (`0..10` in FEV; fed from `Tires.xml`),
  - `TireRPM` (`0..3000`, wheel angular speed in rpm),
  - `SlipAngle` (`0..5`, absolute lateral slip angle in radians / scaled
    slip),
  - `SlipRatio` (`-5..5`, signed longitudinal slip ratio),
  - `Load` (`0..3`, wheel normal load normalized by static corner weight),
  - `TireTemperature` (`150..300`, Fahrenheit),
  - `Speed` (`0..200`, car speed in mph),
  - `CombinedSlip` (`0..5`, magnitude of longitudinal + lateral slip).
  - `HeavyBrakingLayer` exists as an event in `Tires.fev` but has zero
    sound instances on the base disc; do not expect audio from it.
- **LOD2 (opponent and traffic cars)**: plays a single `Roll` and single
  `Skid` event per car in the mapped `LOD2` group, driven by
  `CombinedSlip`, `SurfaceIndex`, `TireRPM`, `Speed` and `(distance)`.
- **Surface-change transients (`cars/Tires/SurfaceChanges.xml`)**: 581
  ordered pairs of `(Surface1, Surface2)` on the base disc (v4 adds
  `RallyGrass`, `Dirt2`, `Dirt3`, `RallyGravel` transitions to asphalt),
  with `<S1toS2 Event="..."/>` and `<S2toS1 Event="..."/>`. Five event
  names appear: `Silent` (242, no sound), `HardToHard` (742),
  `DirtToHard` (148), `Leaves_On` (15), `Leaves_Off` (15). When a wheel's
  ground surface changes from `prev` to `curr`, fire the mapped event in
  `Tires/Tires/SurfaceChanges` and set `TireVelocity` (`0..106`, wheel
  ground speed in mph).
- **Mix category**: `Tire`.

### Wind (`Wind.fev`)

- **Event**: `Wind/Wind/Wind` (continuous 3D loop on the focus car).
- **Parameters**:
  - `Speed` (`0..275`, `|vel_m_s| * 2.2369001` mph; drives Volume Env 0 and
    Pitch Env 1),
  - `TopSpeedPercent` (`0..1`, `Speed_mph / car_top_speed_mph`),
  - `BoostCarWindAudio` (`0` or `1`, set during high-speed / airborne
    boost states),
  - `3dpandist` (`0..110`, listener distance in metres),
  - `MusicActive` (`0` or `1`, `1` while radio music is playing so wind
    ducks slightly under music).
  - (`Drag` is updated in game code but has no consuming envelopes in
    `Wind.fev`.)
- **High-pass filter curve (confirmed)**: authored directly in `Wind.fev`
  Layer 0 Envelope 5 (`FMOD Highpass`, `Q = 1.0`, `10..22000 Hz`,
  `mapping_flags = 1` exponential `fc = 10.0 * 2200.0^env_y`), driven by
  `TopSpeedPercent`. Sweeps **exponentially down** from **`500.6 Hz`** at rest
  (`TopSpeedPercent = 0.0, y = 0.50852`) to **`54.8 Hz`** at high speed
  (`TopSpeedPercent = 0.97489, y = 0.22141`, linear segment in `y`), keeping
  low-speed wind thin while opening up deep low-frequency rumble near top
  speed.
- **Mix category**: `CarWind`.

### Transmission and shifts (`Transmissions.fev`)

- **Events**:
  - Continuous gear whine: `Transmissions/Transmissions/L0` through `L3`,
    selected by the car's transmission upgrade level (0 = stock, 1 =
    street, 2 = sport, 3 = race), scaled by `_ET.xml`
    `VolumeAdjustments/TransmissionVolume`.
  - Shift transients: `Transmissions/Transmissions/ShiftStart/L0..L3`
    fired on entering clutch-in / gear-change, and
    `Transmissions/Transmissions/ShiftComplete/L0..L3` fired when gear
    engagement finishes, scaled by `VolumeAdjustments/ShiftVolume`.
- **Parameters**: `TransmissionRPM` (`-6000..16000`, gearbox input shaft
  rpm, negative in reverse), `TorqueAtClutch` (`-4..4`, normalized clutch
  torque), `ClutchPos` (`0..1`, clutch disengagement), `GearRatio`
  (`0..6`), `EngineRPM` (`0..12000`), `Damage` (`0..1`, transmission
  damage), `IsFocus` / `isFocus` (`0` or `1`), `CockpitView` (`0` or `1`),
  `(distance)` (`0..150` m).
- **Mix category**: `Transmission`.

### Turbocharger and blow-off valve (`Turbos.fev`)

- **Events**:
  - Continuous spool/whine: `Turbos/Turbos/L<n> Group/L<n>` for turbo
    upgrade level `n` in `1..3` (silent when naturally aspirated), scaled
    by `_ET.xml` `VolumeAdjustments/TurboVolume`.
  - Blow-off valve (BOV):
    `Turbos/Turbos/L<n> Group/L<level>_BlowOff_<choice>_{Hi|Lo}`.
    `<level>` and `<choice>` (`1..5`) come from `_ET.xml`
    `EngineSettings` attributes `blowoffL1Level`/`blowoffL1Choice`
    through `blowoffL3Level`/`blowoffL3Choice`.
- **BOV trigger rule (confirmed)**: on the rising edge of the physics
  flag `TurboBlowoffValveOpen` (throttle lift while boosted), compare
  current boost `TurboPSI`:
  - `TurboPSI > 13.0`: fire the `_Hi` variant;
  - `4.5 < TurboPSI <= 13.0`: fire the `_Lo` variant;
  - `TurboPSI <= 4.5`: silent (do not fire).
- **Parameters**: `TurboNormRPM` (`0..1`, normalized compressor speed),
  `TurboAccel` (`-3000..3000`, compressor angular acceleration),
  `3dpandist` / `(distance)` (`0..110` m), `IsFocus` / `isFocus` (`0` or
  `1`).
- **Mix category**: `Turbo`.

### Supercharger (`SuperChargers.fev`)

- **Events**: `SuperChargers/SuperChargers/CSC/L1..L3` (centrifugal) or
  `SuperChargers/SuperChargers/Roots_TwinScrew/L1..L3` (positive
  displacement), chosen by the car's supercharger type and upgrade level
  (`1..3`), scaled by `_ET.xml` `VolumeAdjustments/SuperChargerVolume`.
- **Parameters**: `SuperChargerRPM` (`0..1.3`, normalized supercharger
  speed), `Throttle` (`0..1`), `3dpandist` (`0..110` m), `IsFocus` (`0`
  or `1`).
- **Mix category**: `SuperCharger`.

### Backfires and exhaust burbles (`BackfireLevels`, `BackfireTimerConfig.xml`, `BackfireVolumeConfig.xml`, `Burbles/*.fsb`)

- **Level selection (confirmed)**: query the merged database table
  `BackfireLevels` by `(ExhaustLevel, CamLevel)` (16 rows covering
  levels `0..3` × `0..3`). That returns `BackfireLevel` in `0..3`:
  - Stock `(ExhaustLevel = 0, CamLevel = 0)` returns `BackfireLevel = 0`
    (silent).
  - Non-zero levels index `<Backfire>` element `0..3` in
    `BackfireTimerConfig.xml` (per-level `MinTime`, `MaxTime`,
    `MinNormRPM`, `MaxNormRPM`, `SilenceWeighting` for off-throttle
    scheduling) and `BackfireVolumeConfig.xml` (per-level volume gain).
- **Samples and playback**:
  - Backfires and overrun burbles play directly from the 6 FSB4 banks in
    `media/audio/cars/Engines/Soundbanks/Burbles/` named by the exhaust
    harmonic tuning's `<Burble Wavebank="..."/>` element, choosing a
    random sample per pop, scaled by `_ET.xml`
    `VolumeAdjustments/BackfireVolume` or `BurbleVolume`, the view
    `OtherVolumes` multiplier, `GlobalCarVolume`, and the `Backfire`
    snapshot category.
  - Each pop on `ExhaustL` or `ExhaustR` triggers that exhaust group's
    `Expander` pulse ([SPEC-ENGINE-SOUND](ENGINE_SOUND.md)) and fires the
    accompanying low-frequency thump `EngineLFE/Backfire/IMPACT_LFE` on
    the focus car.
  - Reverb wet send on backfires is overridden by
    `AudioEngineConfig.xml` `backfireReverbWetSendOverride` (mB; `-60` on
    base disc, `-7000` in v4).
- **Mix category**: `Backfire`.

### Collisions and glass (`CollisionData.xml`, `Collisions.fev`, `Glass.fev`)

- **Pair lookup (`collisions/CollisionData.xml`)**: 615 `(Surface1,
  Surface2)` collision pairs on the base disc (v4 adds `Dirt2`, `Dirt3`,
  `RallyGrass` pairs) plus `BreakEvent` entries for smashable props.
  Each entry may name up to four event tags:
  - `Impact3D` (3D positional hit at contact point),
  - `ImpactLFE` (2D/LFE body thump, typically `Collisions/Collisions/LFE/IMPACT_LFE`),
  - `Scrape3D` (continuous scrape while sliding contact persists),
  - `Whoosh3D` (near-miss / flyby whoosh).
- **Rate limiting and units (confirmed)**:
  - `MSBetweenDiffCollisions` (`75` ms on disc) enforces a minimum
    interval between distinct impact triggers.
  - Impact speeds are converted from m/s to mph by multiplying by
    `2.2369` and clamped to `299` mph.
- **Parameters (confirmed)**:
  - `RelativeVelocity` (`0..300` mph, `|rel_vel_m_s| * 2.2369001`),
  - `CarSpeedMph` (`0..200` mph),
  - **`MomentumDiff` (`0..299` in physics units = `100 N·s`)**: **no
    audio-side divisor exists**. Car-vs-world collisions pass mean contact
    impulse `sum(J) / N` (or the larger cached `> 5 g` `m * dv` within
    `< 300 ms`), body-vs-body collisions pass total normal impulse `sum(J)`,
    and the audio handler clamps `|vec3|` directly to `[0.0, 299.0]`. Because
    FH1 physics stores mass in **`100 kg` units**, an SI-unit engine converts
    by exact **`/ 100.0`**:
    `MomentumDiff = clamp(|J_SI_Ns| / 100.0, 0.0, 299.0)`. Full-car events
    author `0..300`; the 8 events in `Collisions.fev` authored over `0..0.01`
    are exclusively light detached `CarPart*` debris (`0.1..0.5 kg`) striking
    `Asphalt` or `Dirt` (`0.2..1.0 N·s -> 0.002..0.01`).
  - `AIOnlyCollision` (`0` or `1`, `1` when neither colliding car is the
    focus car), `BreakState` (`0` or `1`, prop fracture state), `Time`
    (`0..5` s), `(distance)` (`0..120` m).
- **Glass breaks (`collisions/Glass.fev`)**: 5 events fired on vehicle
  glass fracture — `REARWINDOW_SHATTER`, `WINDSHIELD_SMASH`,
  `SIDEWINDOW_SHATTER`, `TAILLIGHT_SHATTER`, `LEXAN_SMASH` (single
  `param00` `0..1`).
- **Mix category**: `Collision`.

### Horns (`Horns.fev`) — negative finding

`media/audio/cars/Horns/Horns.fev` (12 simple events: `HornA_Short`
through `HornF_Long`) is **unused in Forza Horizon 1**. Neither
`default.xex` nor any XML or flow file on the base disc references
`Horns.fev` or its event names; the only horn strings in the executable
belong to unreachable Forza Motorsport 4 Autovista leftover UI code. An
engine need not wire a horn control.

### Suspension (`Suspension.fev`)

- **Event**: `Suspension/Suspension/BottomOut` (4 independent per-wheel
  cues at the wheel hubs).
- **Trigger and parameter (confirmed — not a force, zero divisor)**:
  despite the FMOD parameter name `Force`, this value is **raw suspension +
  tyre bottom-out penetration depth in metres** (excess travel past full bump
  plus max tyre deflection, clamped `[0.0, 1.0]` with zero scaling). It fires
  on a wheel whenever `penetration_m != 0.0` and that wheel's cue is not
  already playing; `Suspension.fev`'s `0..0.07` range corresponds to `0..7 cm`
  of bottom-out over-travel. Scaled by `_ET.xml`
  `VolumeAdjustments/SuspensionVolume`.
- **Mix category**: `Suspension`.

### Other vehicle event projects

| Project | Events | Driver and parameters | Mix category |
| --- | --- | --- | --- |
| `cars/ActiveAero/ActiveAero.fev` | 4 events (wing deploy/retract) | Active-aero deployment state; `Timer` (`0..1`) | `FocusCar` / `OppCar` |
| `cars/ElectricMotor/ElectricEngine.fev` | 1 event (used by `NIS_Leaf_11`) | `ElectricRPM` (`0..16000`), `Throttle` (`0..1`), `3dpandist` (`0..110` m); scaled by `ElectricMotorVolume` | `FocusCar` / `OppCar` |
| `cars/EngineLFE/EngineLFE.fev` | 9 `EngineLFE_<N>cyl` + `Backfire/IMPACT_LFE` | `num_cylinders` from `_ET.xml`; `RPM` (`0..16000`), `Throttle` (`0..1`); pitch follows octave offset from 4,000 rpm (`log2(RPM / 4000) * scale + offset`) | `FocusCar` (LFE bus) |
| `cars/Engines/Damage/Damage.fev` | 1 event (`0x00370000`) | Engine damage loop: `Damage` (`0..1`), `NormRPM` (`0..1`), `Throttle` (`0..1`) | `EngineDamage` |
| `cars/ExhNoise/ExhNoise.fev` | 1 event (`0x00370000`) | Exhaust air/hiss layer enabled by `_HT.xml` `ExhaustNoise`: `NormRPM` (`0..1`), `Throttle` (`0..1`) | `FocusCar` / `OppCar` |
| `cars/Reflections/Reflections.fev` | 1 event | Roadside/wall slap-back reflection layer modulated by `Engine_RPM` (`0..12000`) and `Speed` (`0..225` mph) | `FocusCar` |

### UI, rewind tape and countdowns (`ui4audio.xml`, `UIInGame.fev`, `General.fev`, `321VolumeConfig.xml`)

- **UI event map (`media/audio/UI/ui4audio.xml`)**: maps symbolic UI
  action names (`play="..."`) to `(group, cue)` pairs in `UIInGame.fev`
  (15 groups) and `gamemodes/General.fev` (`General/SpeedCamera`, 2
  events), plus optional `isLooping="true"` (14 entries: 5 non-Blank, 9
  Blank) and `duration` (141 entries). Contains `<defaults>` (757
  entries), `<overrides>` (3 named override blocks: `PostRace`, `Trophy`,
  `Showroom`, 5 entries), and `<scene_overrides>` binding those blocks to
  scenes `924_POST_RACE`, `244_C_CAL_EVENTRESULTS`, and
  `075_SHOWROOM_HOMESPACE` (762 `<event>` elements total).
- **Non-strict XML quirks (confirmed, required for clean-room parser)**:
  1. Ten leftover FM4 entries (`VO_SEASON_OUT_Amateur` through
     `VO_SEASON_OUT_Legends`) carry **duplicate `cue` attributes** on the
     same tag (`cue="Blank" cue="<Tier>"`). The first attribute
     (`cue="Blank"`) wins, making them silent. With that rule,
     **382 of 382 non-Blank entries resolve** to events in `UIInGame.fev`
     or `General.fev`, and the remaining 380 map to silent `Blank`.
  2. One entry (`VO_PopUp_OthersStorefront`, silent `Blank`) misspells
     `group` as `ggroup`. A tolerant reader must not reject the file.
- **Rewind (`Mulligan`)**: `ui4audio.xml` binds `Skip` to
  `UIInGame/UI/Mulligan/TapeStart`. While rewinding, the rewind audio
  controller updates continuous `Mulligan` parameters (`PlaybackSpeed`
  `0..1`, `Progress` `0..1`, `RadioIsPlaying` `0..1`) and activates the
  `Gameplay/Rewind` snapshot plus `RewindDSPConfig` (see Part 3 and
  [SPEC-REWIND](REWIND.md)).
- **Countdowns (`321VolumeConfig.xml`, `HorizonCountdowns`)**:
  - `UIInGame/UI/HorizonCountdowns` holds 8 race-start countdown cues
    (`321MomentStart*` for Festival, Showcase and Street races).
  - `321VolumeConfig.xml` defines per-category level multipliers during
    the 3-2-1 start sequence (1 `<Shot>` entry on disc with all 12
    multipliers set to `1.0`).
  - `GlobalDSPConfig.xml` `<ThreeTwoOneDSPConfig>` activates the car-bus
    EQ between `FilterStartTime` (`6.5` s) and `FilterEndTime` (`9.5` s)
    of the countdown sequence.
- **UIInGame parameters**: `RadioIsPlaying` (`0..1`), `PlaybackSpeed`
  (`0..1`), `Progress` (`0..1`), `Fame_Progress` (`0..1`), `Time`
  (`0..1`), `DamageLevel` (`0..20`), `ScreenIndex` (`0..10`),
  `UserMusicVolume` (`0..20`), `MultiplayerIndex` (`0..1`),
  `LoadingScreenIndex` (`0..11`), `param00` (`0..10`).
- **Mix category**: `GameUI` (and `MenuMusic` for front-end loops).

### World ambience, festival, ribbon and homespace (`AMB_*.fev`, `Colorado_Festival.fev`, `Triggerable_Events.fev`, `ColoradoRibbon_00.xml`)

- **Colorado open-world banks**:
  - `AMB_Default.fev` (29 events): environmental beds (wind, insects,
    birds, water, traffic wash) driven by `(distance)` (`0..25`),
    `CurrentTime` (`0..86400` s since midnight), `CarSpeed` (`0..100`
    mph), `Speed` (`0..200`), `InRace` (`0..1`), `PreRaceAmbience`
    (`0..1`), `CameraType` (`0..1`), `RadioIsPlaying` (`0..1`),
    `Engine_RPM` (`0..12000`).
  - `AMB_Quads.fev` (6 quadraphonic streaming beds from
    `AMB_Quads_Stream.fsb`): driven by `(distance)` (`0..1`) and
    `CarSpeed` (`0..100`).
  - `AMB_Festival_Ambience.fev` (5 events) and `Colorado_Festival.fev`
    (27 events): festival crowd, PA, rides and stage ambience driven by
    `(distance)` (`0..400` m), `CarSpeed` / `Speed`, `InRace`,
    `PreRaceAmbience`, `Time` (`0..20`), `RadioIsPlaying`, plus crowd
    parameters (`CrowdExcitement`, `CrowdSize`, `Multiplayer`).
  - `Triggerable_Events.fev` (28 events): scripted flybys and showcase
    aircraft/helicopters driven by `(distance)` (`0..100`), `Speed`
    (`100..280`), `PhaseRate` (`0..20`), `ClimbAngle` (`-1..1`), `Bank`
    (`-1..1`), `Pitch` (`-1..1`), `PreRaceAmbience` (`0..1`).
  - `tracks/colorado/Ribbon_00/ColoradoRibbon_00.xml`: defines the ribbon
    audio zones and emitter spline regions for the Colorado world.
- **Homespace / UI interior banks**: `AMB_FA_Autoshow.fev` (4 events),
  `AMB_FA_Paintshop.fev` (7 events), `AMB_FA_Workshop.fev` (5 events),
  each driven by `(distance)` (`0..150` m).
- **Speech banks (`SatNav_<lang>.fev`, `VO_<lang>.fev`)**: 4 shipped
  languages (`EN`, `BR`, `FR`, `MX`; fallback to `EN` if a locale lacks a
  bank). `SatNav_<lang>.fev` holds 89 simple navigation cues (mix
  category `SatNav`); `VO_<lang>.fev` holds 3 events (4 programmer-sound
  entries streaming named dialogue clips, mix category `VO`).
- **Mix categories**: `AmbientStatic`, `AmbientDynamic`,
  `HomespaceAmbientDynamic`, `HomespaceMusic`.

---

## Part 3: Mixer, snapshots, master DSP and 3D rolloffs

### Category mix matrix (`AudioMixerSnapshots.xml`)

The mixer maintains a `9 × 21` matrix of linear category gains (`9 × 22`
in v4, which appends `RallyCoDriver`), initialized to `1.0` in every cell.

- **21 categories (base disc)**: `FocusCar`, `OppCar`, `Transmission`,
  `SuperCharger`, `Turbo`, `EngineDamage`, `Backfire`, `Suspension`,
  `CarWind`, `Tire`, `Collision`, `AmbientStatic`, `AmbientDynamic`,
  `GameMusic`, `HomespaceAmbientDynamic`, `HomespaceMusic`, `MenuMusic`,
  `GameUI`, `VO`, `SatNav`, `DJModifier` (+ `RallyCoDriver` in v4).
- **9 snapshot groups and 39 snapshots**:

| Group | Count | Snapshots | Default on startup |
| --- | --- | --- | --- |
| `Gameplay` | 17 | `FreeRoam`, `Race`, `UIExterior`, `UIInterior`, `Loading`, `PreEvent`, `Paused`, `PausedMultiplayer`, `Rewind`, `Video`, `FadeOut`, `FadeOutQuick`, `RaceEncounter`, `FadeOutWristbandReward`, `Barnfind`, `OpeningCutscene`, `OpeningCutsceneIntroCar` | `FreeRoam` |
| `Location` | 5 | `DefaultLocation`, `MainTown`, `Mountains`, `RedRock`, `Festival` | (neutral `1.0` until zone entered) |
| `Speed` | 2 | `TopSpeed`, `LowSpeed` | `LowSpeed` |
| `Impact` | 1 | `Crash` | (neutral `1.0`) |
| `SpeedZones` | 3 | `AverageSpeedEnter`, `AverageSpeedExit`, `SpeedCam` | `AverageSpeedExit` |
| `VO` | 4 | `VOPlaying`, `VONotPlaying`, `VOPlayingOnUIExterior`, `VOPlayingInstant` | `VONotPlaying` |
| `Reverb` | 2 | `InTunnel`, `NotInTunnel` | `NotInTunnel` |
| `Radio` | 3 | `RadioDJSpeaking`, `RadioFestivalUpdate`, `RadioNormal` | `RadioNormal` |
| `SatNav` | 2 | `SatNavPlaying`, `SatNavNotPlaying` | `SatNavNotPlaying` |

#### Blending, return and combination rules (confirmed)

Each snapshot element lists one child per category with attributes
`active` (`0` or `1`), `destvolume` (linear gain), `fadetime` (seconds),
`returntime` (seconds) and `returnfadetime` (seconds).

1. **Activating a snapshot in group `g`**:
   - For each category `c` with `active = 1`, set group `g`'s target for
     category `c` to `destvolume` and start a linear ramp from its current
     value over `fade_duration`:
     - when `fadetime > 0`, `fade_duration = fadetime`;
     - when `fadetime == 0`, if the previous snapshot in group `g` had
       `returnfadetime > 0`, use that `returnfadetime`; otherwise snap
       immediately to `destvolume`.
   - Categories with `active = 0` leave cell `(g, c)` untouched.
   - When `returntime > 0` (such as `Crash` or `SpeedCam`), hold the
     reached `destvolume` for `returntime` seconds, then linearly ramp
     cell `(g, c)` back to `1.0` over `returnfadetime` seconds.
2. **Priority and state overrides (confirmed)**:
   - Activating `VOPlaying` while `Gameplay` is `UIExterior` or `Paused`
     substitutes `VOPlayingOnUIExterior`.
   - Activating `SatNavPlaying` is ignored while `Radio` is
     `RadioDJSpeaking` or `RadioFestivalUpdate`.
   - While `Barnfind` or `VOPlayingInstant` is active, ordinary
     `VOPlaying` and `VONotPlaying` transitions are blocked.
   - Transient `Gameplay` states (`Paused`, `PausedMultiplayer`,
     `Loading`, `Rewind`) do not overwrite the saved "return-to" gameplay
     snapshot restored when exiting them.
3. **Final category gain (confirmed)**:

```text
gain(c) = clamp( product over g in 0..8 of matrix[g][c],  0.0,  1.0 )
```

4. **Profile master volume scaling**:
   - `Main/SFXVolume` (`0..1`, default `1.0`) scales all non-music SFX
     categories (`FocusCar`, `OppCar`, `Transmission`, `SuperCharger`,
     `Turbo`, `EngineDamage`, `Backfire`, `Suspension`, `CarWind`, `Tire`,
     `Collision`, `AmbientStatic`, `AmbientDynamic`,
     `HomespaceAmbientDynamic`, `GameUI`, `VO`, `SatNav`).
   - `Main/RadioVolume` (`0..1`, default `1.0`) scales the radio bus
     ([SPEC-RADIO](RADIO.md)).
   - The `game*` level attributes in `AudioEngineConfig.xml`
     (`gamePlayerEngine`, `gameTire`, `gameMusic`, etc.) have no audible
     effect in free roam and should not be multiplied on top of the
     snapshot matrix.

#### Automatic `DynamicsData` triggers (confirmed)

`AudioMixerSnapshots.xml` ends with a `<DynamicsData>` block read at
startup:

- **`CrashData` (`threshold`, `drop`)**: on each audio update (skipped while
  paused/muted), convert focus car speed `curr_mph = speed_m_s * 2.2369001`.
  When `prev_mph > threshold` (`50` mph) and `prev_mph - curr_mph > drop`
  (`10` mph in one update), fire the `Impact/Crash` snapshot and set the
  crash latch byte to `1`; when the latch byte is non-zero and
  `curr_mph > 5.0` mph, clear the latch byte to `0`. **Confirmed shipped
  bug**: the crash latch byte is never tested in the trigger guard before
  firing `Impact/Crash` (unlike `TopSpeedData`, whose latch byte is tested),
  so consecutive `> 10` mph per-tick drops while remaining above `50` mph can
  re-trigger `Impact/Crash`.
- **`TopSpeedData` (`threshold`)**: when
  `speed_mph > threshold * car_top_speed_mph` (`0.70` × top speed,
  defaulting to `140` mph when unknown), select `Speed/TopSpeed`;
  otherwise select `Speed/LowSpeed`.
- **`MusicHighpass` (`fadeinrate`, `fadeoutrate`, `zonefilterlevel`)**:
  drives a high-pass filter on music when entering speed zones (target
  cutoff `200.0` Hz, slew rates `3.0` in and `33.0` out).

### Master compressor and saturator (`AudioEngineConfig.xml`)

Two custom DSP units run in series on the 5.1 master bus at 48 kHz in
256-sample blocks (`5.333 ms` per block).

#### 1. Master RMS compressor (confirmed)

`Main/PlaybackSystem` in `ForzaProfile` selects between two parameter sets
in `AudioEngineConfig.xml`:
- **Home Theater / normal**: `compressorLevel`, `compressorThreshold`,
  `compressorAttack`, `compressorRelease`, `compressorRatio` (`0.25`),
  `compressorGainMakeup`.
- **TV speakers**: `compressorLevelTV`, `compressorThresholdTV`,
  `compressorAttackTV`, `compressorReleaseTV`, `compressorRatioTV`
  (`0.15`), `compressorGainMakeupTV`.

Per 256-sample block across all 6 channels:

1. **LFE bypass**: channel index 3 (LFE) passes through untouched and is
   excluded from RMS detection.
2. **Block processing**: for every non-LFE sample `x`, compute
   `scaled = x * level`, accumulate `scaled^2` into the block sum, and
   output `x * g_n * level * gainMakeup`, where `g_n` linearly ramps over
   the 256 samples from `prev_gain` to `target_gain`.
3. **12-block sliding RMS window (~64 ms at 48 kHz)**: store the block's
   mean squared energy in a 12-entry circular buffer and compute `rms` as
   the square root of the mean across all 12 entries.
4. **Gain computer and attack/release smoothing**:

```text
desired_gain = (threshold + (rms - threshold) * ratio) / rms   when rms > threshold
             = 1.0                                             when rms <= threshold

alpha        = exp(-256 / (48000 * time_constant))
               with time_constant = attack  when desired_gain < target_gain
                                  = release when desired_gain >= target_gain

next_target  = alpha * target_gain + (1 - alpha) * desired_gain
```

#### 2. Master soft saturator (confirmed)

Runs directly after the compressor using `saturatorLevel`,
`saturatorSaturation` and `saturatorGain` from `AudioEngineConfig.xml`:

```text
t      = 1.0 - saturatorSaturation          (0.10 on disc)
a      = |x| * saturatorLevel
shaped = a                                  when a <= t
       = a / (1.0 + a - t)                  when a > t
out    = sign(x) * saturatorGain * shaped
```

### Car-bus global parametric EQ (`GlobalDSPConfig.xml`)

- **Unused file (negative finding)**: standalone
  `media/audio/CockpitDSPConfig.xml` is **never opened or referenced** by
  the executable. Ignore it.
- **Active file (`GlobalDSPConfig.xml`)**: drives a single parametric EQ
  chain on `AllCarsEmissionGroup` (all vehicle sound buses) with three
  configuration blocks:
  - `RewindDSPConfig`: active during rewind (`Bypass = 0`; Gain `0.30`,
    Bandwidth `3.36` oct, Center `3772` Hz on disc).
  - `ThreeTwoOneDSPConfig`: active during the race-start countdown
    between `FilterStartTime` (`6.5` s) and `FilterEndTime` (`9.5` s)
    (`Bypass = 0`; Gain `0.10`, Bandwidth `3.36` oct, Center `3772` Hz).
  - `CockpitDSPConfig`: 4 bands (`Bypass` through `Bypass3`, all `1` =
    bypassed on disc), selected when in cockpit view and neither rewind
    nor countdown is active.
- **Parameter slewing (confirmed)**: on each audio update, the EQ's
  `Center` slews linearly toward its target at `44,000 Hz/s`, `Bandwidth`
  at `10 octaves/s`, and `Gain` at `6.0 /s`.

### 3D distance rolloffs and Doppler (`GlobalRolloffs.xml`, `GlobalRolloffsTraffic.xml`)

Both files define identical XML sections (`IntakeChuff`, `Burble`,
`Backfire`, and `Chassis` sub-emitters) with per-emitter distance
attributes (`minDist`, `maxDist`, `beginFadeToZeroDist`, `fadeToZeroDist`,
and `lockRolloffToCamFOV`): `GlobalRolloffs.xml` applies to player and
AI race cars, `GlobalRolloffsTraffic.xml` to traffic cars.

- **6-point piecewise-linear rolloff curve (confirmed)**: for distance
  `d >= 0` in metres and FOV scale `s`:

```text
Point  Distance                        Linear gain
-----  ------------------------------  -----------
  0    0                               1.00
  1    minDist * s                     1.00
  2    maxDist * s                     0.35
  3    beginFadeToZeroDist * s         0.10
  4    fadeToZeroDist * s              0.05
  5    fadeToZeroDist * s + 100.0      0.00
```

- **Replay camera FOV zoom scaling (confirmed)**: in replay cameras when
  `lockRolloffToCamFOV` is enabled, zooming in scales rolloff distances
  outward so distant cars remain audible:

```text
s = 1.0 + clamp((fov_rad - 0.78) * (-1.8867925), 0.0, 1.0) * listenerRolloffScalar
```

  where `fov_ref = 0.78 rad` (`44.69 deg`, **confirmed**),
  `listenerRolloffScalar` is `0.45` (for both focus and non-focus cars), and
  `-1.8867925` is `-1 / 0.53` rad⁻¹ (zooming from `0.78 rad` down to
  `0.25 rad` ramps `s` linearly from `1.0` to `1.45`). Outside replay (or
  when `lockRolloffToCamFOV = 0`), `s = 1.0`.
- **3D attribute clamps and Doppler (confirmed)**: every 3D emitter
  clamps its world-space position components to `[-20000, 20000]` m and
  velocity components to `[-300, 300]` m/s before passing them to the 3D
  panner and Doppler calculation (using each event's `doppler_factor`).
  The console's 3D world uses standard metres, speed of sound `340 m/s`.

## State

- **Event projects**: parsed tables for the loaded `.fev` files and their
  FSB4 banks; active event instances (playback handle, parameter values,
  3D position/velocity, fade state).
- **Mixer**: `9 × 21` (or `9 × 22` for v4) current gain matrix, per-cell
  target/ramp rate/hold timer/return-fade state, active snapshot per
  group, saved return-to `Gameplay` snapshot, `CrashData` latch flag,
  previous focus-car speed (mph), music high-pass cutoff state.
- **Global car-bus EQ**: current slewed `Center`, `Bandwidth`, `Gain` and
  bypass state.
- **Master DSP**: 12-block RMS ring buffer, previous and target
  compressor gains, active normal/TV profile flag.
- **Per-car event state**: per-wheel surface ID and active roll/skid
  cues, per-wheel suspension cue playing state, previous BOV flag,
  backfire timer countdown, active scrape contacts and last-impact
  timestamp (`75` ms gate).

## Rates and timing

- Game audio logic (`CAudioEngine::Update`, snapshots, event triggers,
  parameter updates, `DynamicsData`, car-bus EQ slewing) runs once per
  audio tick at about **30 Hz** on the console (about 28–30 updates/s in
  a race; snapshot fade times, `returntime`, EQ slew rates and the `75` ms
  collision gate all use **real time in seconds**, not frame counts).
- The FMOD mixer, master RMS compressor and master saturator run on
  **48 kHz** output in **256-sample blocks** (`5.333 ms` per block).
- A clean-room engine may tick event/mixer logic at its frame or physics
  rate as long as all fades, slews, timers and the compressor's
  `alpha = exp(-block_samples / (sample_rate * time_constant))` use
  elapsed real time.

## Unknowns

| Unknown | Confidence of the rule given | Do meanwhile |
| --- | --- | --- |
| Exact `ColoradoRibbon_00.xml` runtime emitter-placement algorithm for distant ambient splines | open | place nearest point on each ribbon spline within emitter `maxDist` |
| Exact `UIInGame` parameter feeds for `Fame_Progress`, `ScreenIndex`, `LoadingScreenIndex` | probable from names | pass `0..1` progress and 0-based screen index |
| `AudioEngineConfig.xml` `game*` levels outside free roam (menus / split-screen) | negative in free roam, untested in menus | omit from the free-roam and race mix |

*(Previously open `SoundInstance` fade curves, `Envelope` `curve_shape` /
`mapping_flags`, `CollisionData` `MomentumDiff` units, `Suspension` `Force`
penetration depth, `CrashData` `> 5` mph re-arm latch bug, `Wind.fev` HPF
curve, and replay `fov_ref = 0.78 rad` are now confirmed above.)*

## Tolerances

- **FEV1 parsing**: exact byte-for-byte parse to the trailing `comp`
  chunk across all 34 base-disc `.fev` files (0 bytes skipped, 0 errors).
- **XML resolution**: exact counts over the player's disc (`ui4audio.xml`
  382/382 non-Blank resolved, `Tires.xml` 42 surfaces,
  `SurfaceChanges.xml` 581 pairs, `CollisionData.xml` 615 pairs,
  `AudioMixerSnapshots.xml` 39 snapshots / 9 groups / 21 categories).
- **Mixer snapshot math**: final category gains within `1e-5` of the
  clamped 9-group product; fade ramps within `1 ms` of `fadetime`.
- **Master compressor & saturator**: gain envelope within `0.1 dB` of the
  12-block RMS and soft-saturation formulas on synthetic step signals;
  LFE channel bit-exact pass-through before saturator.
- **3D rolloff curve**: piecewise-linear gain within `1e-5` at all 6
  control distances.

## Tests

**Disc census checks** (against the player's base disc under
`media/audio/`):

- Parse all 34 `.fev` files to EOF: 32 version `0x00400000`, 2 version
  `0x00370000` (`Damage.fev`, `ExhNoise.fev`); 1,093 events (418 complex,
  675 simple); 1,032 sound definitions; 4,342 sound-def entries (4,242
  wavetable, 96 silence, 4 programmer sound); 0 embedded reverbs.
- Resolve `ui4audio.xml` with duplicate-attribute (first wins) and
  `ggroup` tolerance: 762 `<event>` entries (757 defaults, 5 in 3
  overrides), 382 non-Blank entries resolving 100 % to `UIInGame.fev` or
  `General.fev`, 380 Blank (including the 10 `VO_SEASON_OUT_*` entries).
- Parse `AudioMixerSnapshots.xml`: 39 snapshots in 9 groups across 21
  categories (22 in v4 with `RallyCoDriver`), plus `DynamicsData`
  (`CrashData` threshold `50` / drop `10`, `TopSpeedData` threshold
  `0.70`, `MusicHighpass` `3.0` / `33.0` / `200.0`).
- Parse `Tires.xml` (42 `SurfaceMap` entries, 5 `LOD1` groups, 5 `LOD2`
  groups, 18 `SurfaceIndex` values), `SurfaceChanges.xml` (581 pairs),
  `CollisionData.xml` (615 pairs), `BackfireLevels` SQLite table (16
  rows, stock `(0, 0)` = level `0`).

**Synthetic rule checks** (no game data):

- **Snapshot multiplication and clamp**: group `Gameplay` sets `FocusCar`
  to `0.8`, group `Radio` (`RadioDJSpeaking`) sets `FocusCar` to `0.4`,
  group `VO` (`VOPlaying`) sets `FocusCar` to `0.5`, all other groups
  `1.0` -> final `FocusCar` gain = `0.8 * 0.4 * 0.5 = 0.16`.
- **Snapshot `active = 0` and return**: activating a snapshot with
  `active = 0` on `GameUI` leaves `GameUI` unchanged; activating a
  snapshot with `destvolume = 0.2`, `fadetime = 0.1 s`, `returntime =
  0.5 s`, `returnfadetime = 0.4 s` reaches `0.2` at `t = 0.1 s`, holds
  `0.2` until `t = 0.6 s`, and returns linearly to `1.0` at `t = 1.0 s`.
- **Snapshot override rules**: triggering `VOPlaying` while `Gameplay` is
  `Paused` activates `VOPlayingOnUIExterior`; triggering `SatNavPlaying`
  while `RadioDJSpeaking` is active is ignored.
- **BOV thresholds**: rising edge of `TurboBlowoffValveOpen` at `4.5 PSI`
  fires nothing, at `8.0 PSI` fires `_Lo`, at `15.0 PSI` fires `_Hi`.
- **CrashData latch**: speed drops `60 -> 45 mph` in one update -> fires
  `Impact/Crash`; further drop `45 -> 30 mph` -> does not re-fire; speed
  falls to `0` and climbs to `6 mph` -> latch clears.
- **Master compressor & saturator**: steady sine above `threshold` on
  L/R with `0.5` sine on LFE -> L/R compress to
  `(threshold + (rms - threshold) * ratio) / rms` after settling across
  12 blocks while LFE passes compressor unchanged; sample with
  `|x| * level = 0.5` and `saturation = 0.9` (`t = 0.1`) saturates to
  `sign(x) * gain * 0.5 / 1.4 = sign(x) * gain * 0.35714`.
- **6-point 3D rolloff**: with `minDist = 10`, `maxDist = 50`,
  `beginFadeToZeroDist = 100`, `fadeToZeroDist = 200`, `s = 1.0`:
  distances `0, 10, 30, 50, 100, 200, 250, 300 m` give gains
  `1.0, 1.0, 0.675, 0.35, 0.10, 0.05, 0.025, 0.0`.
