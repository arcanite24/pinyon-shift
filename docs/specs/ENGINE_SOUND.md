# Spec: engine sound for the M3 drive

| | |
| --- | --- |
| Spec ID | `SPEC-ENGINE-SOUND` |
| Status | complete for Slice 2: file chain, `VW_BORAVR6_03` fallback, bank format, `L0`-`L3` upgrade levels, `LOD1`-only disc banks, loop crossfade, pitch, parameter curves, `NegTorque` sign, `Lowpass`, `PEQ` + `audio_rpm_idle_gain_reset`, `LoadPEQ`, `Expander` pulse, `IntakeChuff`, 5.1 `SurroundPan` / `Pan3d` / zeroed LFE and master level chain confirmed; rpm map physics-range source, `drivetrain_spring`, `opencockpit` and 65 mono `ExhaustR` indices probable or open; no audio capture check yet |
| Written | 2026-11-20 (updated 2026-11-21), specification role ([CLEAN_ROOM.md](../CLEAN_ROOM.md)) |
| Records | [audio findings](../../site/findings/audio.toml), groups "Engine sound", "Audio engine", "Mixer and output" and "Event projects"; [content findings](../../site/findings/content.toml), group "Cars" ("a car's wheels and sound tuning by media name") |
| Implements it | `shift-engine`, `libs/audio` |

## What it is

Plan item M3 ([REIMPLEMENTATION_PLAN.md](../REIMPLEMENTATION_PLAN.md))
needs a car that sounds like itself while it is driven: its own recording,
following engine rpm, louder and brighter under load. This spec says where
a car's engine sound lives in the player's files, what a decoder must
handle, which loops play at a given rpm and how loud, and what the mix
adds. A bit-exact mix is not the goal. Where the exact rule was not traced,
the spec says so and gives a default.

A car's engine is not an FMOD event. The game reads a set of loops, each
recorded at one steady rpm, straight from an FSB4 bank and crossfades and
pitches them itself, every audio update. Turbo, supercharger, transmission
whine, exhaust noise, the engine's low-frequency channel, damage, active
aero, reflections, suspension, tyres, wind and the electric motor are FMOD
Ex event projects covered in [SPEC-AUDIO-EVENTS](AUDIO_EVENTS.md), along
with backfires and overrun burbles (6 FSB4 banks in
`Engines/Soundbanks/Burbles`), the category mixer snapshots, the master
compressor/saturator and 3D distance rolloffs. This spec covers the core
engine loop synthesizer, its harmonic DSP stages, `IntakeChuff`, and its
5.1 panning and level chain.

Inputs, all from data the engine already has:

- the car's `Data_Car.MediaName` (the merged database of
  [SPEC-CAR-PHYSICS](CAR_PHYSICS.md));
- the stock camshaft's `StallRPM` and `RedlineRPM` (SPEC-CAR-PHYSICS,
  "Engine");
- each step's engine rpm, throttle and engine load from the physics module;
- the camera view (chase, bumper or hood, cockpit).

Evidence comes from:

- the tuning files and banks, read-only, with `tools/re/engine-sound.py`
  over the disc, v4 and the 21 installed packages;
- the loader, the parameter evaluator and the loop update, read in Ghidra
  and in the translated code's data flow (findings group "Engine sound");
- RI-0.6's decode check (`tools/re/media-decode-check.py`) for the codec.

This spec quotes names, counts and measured scalars only. The loop tables
and curves are in the player's files and are read at run time.

## Where a car's engine sound lives (item 1)

### The chain

No database column names a car's engine sound. Everything follows from the
car's media name, matched without regard to case:

```text
Data_Car.MediaName
  |
  +--> audio/cars/Engines/EngineTuning.zip    <MediaName>_ET.xml    engine tuning
  |      EngineSettings: audio_rpm_idle, audio_rpm_redline, drivetrain spring, ...
  |      VolumeAdjustments, GlobalCarVolume, IntakeChuffVolume L0..L3
  |      EngineAmbient / EngineIntake / Exhaust: Upgrade L0 [L1 L2 L3] = harmonic tuning names
  |      HarmonicTunings: EmissionGroup0..2 DSP curves
  |
  +--> audio/cars/CarModelTuning.zip          <MediaName>_CMT.xml   model tuning
         Chassis: emitter positions and cones (EngineIntake, EngineAmbient, ExhaustL, ExhaustR, Transmission)
         Listener: Front / Follow / Cockpit / Default levels and 5.1 pans

harmonic tuning name
  --> audio/cars/Engines/HarmonicTuning.zip  <name>             (an _HT.xml)
        Soundbank name = "<bank>.fsb"
        EngineIntake | EngineAmbient | ExhaustL + ExhaustR : Loop records
        DSP: volume, peaking EQ, low-pass, expander, load EQs

<bank>.fsb
  --> audio/cars/Engines/Soundbanks/LOD1/<bank>.fsb             (loose FSB4 file)
```

All paths are under `media/`. A package adds tuning members in its
`Media/DLCZips/<offer>_pri_<n>.zip` under `media/audio/cars/` and its banks
as loose files in `Media/DLCZips/<offer>_pri_<n>/Media/audio/cars/Engines/Soundbanks/LOD1/`.
v4's `media.zip` replaces four engine tunings (`audio/cars/engines/enginetuning/`).
Resolve members with v4 over the packages (by ascending priority) over the
disc. That order is assumed, not traced for these folders; it matters only
for v4's four engine tunings. The archives use the same
LZX and deflate members as the rest of the disc
([FORMAT-CARS](../formats/CARS.md)).

### Emission groups and upgrade levels

An engine sound has up to three **emission groups**, each a loop set from
one bank and its own emitter in the model tuning:

| Group | Engine tuning element | Harmonic tuning element | Bank suffix | Sample names |
| --- | --- | --- | --- | --- |
| 0, intake | `EngineIntake` | `EngineIntake` | `_Int.fsb` | `EngA_<rpm>` |
| 1, engine (ambient) | `EngineAmbient` | `EngineAmbient` | `_EngAmb.fsb` | `EngB_<rpm>` |
| 2 and 3, exhaust left and right | `Exhaust` | `ExhaustL` and `ExhaustR` | `_Exh.fsb` | `Exh0_<rpm>` |

The group numbers are the order the loader and the update keep them in
(probable for 0 and 1, by the model tuning's order; confirmed for the
exhaust). The sample name ends in the loop's recorded rpm, the same number
as its `rpm_sample`.

The engine tuning names a harmonic tuning per upgrade level as attributes
`L0` to `L3` of each group's `Upgrade` element; `EngineAmbient` has `L0`
only. Confirmed from the car-audio initializer: the intake upgrade level
(0 = stock, 1 = street, 2 = sport, 3 = race; clamped to `<= 3`) selects
`EngineIntake/Upgrade L0..L3` and `IntakeChuffVolume L0..L3`, and the
exhaust upgrade level (clamped to `<= 3`) selects `Exhaust/Upgrade L0..L3`.
**A stock car uses `L0`.**

**Bank LOD folder (`LOD1` vs `LOD2`).** The bank path builder checks a
per-car audio LOD flag (`1` -> `Soundbanks/LOD1/`, otherwise
`Soundbanks/LOD2/`), but **no `Soundbanks/LOD2/` folder ships on the base
disc or in any DLC package**: all 940 engine banks live under
`Soundbanks/LOD1/`. An engine should always resolve engine banks from
`Soundbanks/LOD1/` for both focus and opponent/traffic cars.

A harmonic tuning named `NA.xml` or `NA_<group>_HT.xml`, or a bank named
`NA.fsb`, means the group is silent; the loader sets its loop count to 0.

### Resolution over the player's files

From `tools/re/engine-sound.py census` (merged database: 250 `Data_Car`
rows, 240 distinct models; disc, v4 and 21 packages, the community UDLC
package left out):

| Hop | Resolves |
| --- | --- |
| Engine tuning `<MediaName>_ET.xml` | 239 of 240 models (missing: `VW_IECorrado_95`; `VW_Corrado_95` has one) |
| Model tuning `<MediaName>_CMT.xml` | 236 of 240 (missing: `TOY_RAV4Sport_04`, `VOL_XC70_12`, `KEN_T440_12`, `VW_IECorrado_95`) |
| Intake at `L0`: harmonic tuning, then bank | 228 tunings found (11 are `NA.xml`); 210 banks (18 `NA.fsb`) |
| Engine ambient at `L0` | 239 tunings; 224 banks (15 `NA.fsb`) |
| Exhaust at `L0` | 226 tunings found (13 are `NA.xml`); 222 banks (4 `NA.fsb`) |
| Cars with all three groups | 208 |
| Cars with one or two groups | 30: 14 engine ambient only (among them the 250 GTO, Cobra 427, Countach, Veyron Super Sport), 14 exhaust only (traffic models and economy cars, on `Traffic_` tunings), 2 intake and engine |
| Cars with no group | 1 (`NIS_Leaf_11`, electric; its sound is the ElectricMotor event project) |

A car with an engine tuning but missing groups plays the groups it has.
**Missing `_ET.xml` fallback (confirmed):** when `<MediaName>_ET.xml` is
missing (as on `VW_IECorrado_95`), the loader falls back to
`VW_BORAVR6_03` (`VW_BORAVR6_03_ET.xml` and `VW_BORAVR6_03_CMT.xml`) when
fallback is enabled, and otherwise leaves the car silent.

The four files with no model tuning have no emitter positions or view
levels: use the defaults below (or `VW_BORAVR6_03_CMT.xml` when using the
fallback).

`audio/cars/Engines/DSPTuning.zip` (399 files) is an older format that the
executable never names; ignore it (findings, negative).

## Audio format (item 2)

Engine banks are FSB4 files, little-endian, with the header layout of the
findings record "FSB4 sample header layout": a 48-byte bank header, one
sample header per sample (an 80-byte base plus an extra block of 16 to 44
bytes on engine banks, a small table of 32-bit values, probably FMOD's XMA
seek table), then the sample data, each sample 32-byte aligned.

Measured over every engine bank (940 files, 12,845 samples, disc and
packages):

| Property | Value |
| --- | --- |
| Codec | XMA (mode bit `0x01000000`) for all 12,845; no MPEG or PCM |
| Channels | mono 10,198, stereo 2,647 (most exhaust banks) |
| Sample rate | 36,000 Hz for 12,267; 48,000 Hz for 482; 24,000 Hz for 49; 32 distinct rates in all (a few odd rates down to about 6.6 kHz) |
| Loop points | every sample loops over its whole length (loop start 0, loop end length − 1) |
| Samples per bank | up to 22; the banks stock cars use hold 3 to 17 |
| Banks used by the 239 stock cars | 306 |

So a decoder must:

- decode XMA2 at 1 or 2 channels and at the rate in the sample header;
- give exactly the declared number of frames, because the loop is the whole
  sample;
- need not seek: no sample loops over a sub-range, so the seek table can be
  ignored.

FFmpeg's `xma2` decoder meets this: RI-0.6 decoded 32 engine-bank samples
(mono and stereo, four banks) to their exact declared lengths, once each
sample is wrapped as RIFF WAVE with an XMA2WAVEFORMATEX header, as
`tools/re/media-decode-check.py` does. The SDK decoder used by Pinyon Shift
agrees with it on these samples (61 to 65 dB) once its output is aligned 384 frames later. **Bake
each sample once to PCM, loop the PCM, and pitch by resampling.** Check
the seam of a baked loop by ear and by the step at the wrap: the first and
last frames of an XMA decode can carry decoder priming. If a seam clicks,
use a crossfade of a few milliseconds at the wrap. That is not the game's
rule but is inaudible.

## Engine loops (item 3)

### What a group holds

Each `Loop` record of a harmonic tuning gives:

| Attribute | Meaning |
| --- | --- |
| `wavebankindex` | the bank sample, see below |
| `rpm_min`, `rpm_max` | the audio rpm range in which the loop sounds (integers, clamped to 0..32,000 on load) |
| `rpm_sample` | the rpm the loop was recorded at (integer) |
| `volume` | the loop's own level |
| `pitch`, `pitchMin`, `pitchMax` | pitch at `rpm_sample`, and the slope scales below and above it |

At most 16 loops a group are kept. Loops are in rising rpm, each range
overlapping its neighbours: the first starts near idle, and the last one's
`rpm_max` is far above any redline. There are no separate idle, limiter,
on-load or off-load samples. Idle is the lowest loop, the limiter is the
physics rpm bouncing on the top loop, and load changes the DSP stages, not
the choice of loop.

**Intake chuff (confirmed).** The intake bank usually holds one extra
sample (`IntakeChuff_*`) that no loop names. On each audio update, the
game fires it as a one-shot on a throttle snap-open from idle when all
four conditions hold:

1. the previous update's throttle was `0.0`;
2. the chuff voice is not already playing;
3. `throttle - prev_throttle` exceeds the snap threshold (about `0.1`);
4. normalized rpm `n < 0.425`.

Its level is `IntakeChuffVolume` for the car's intake upgrade level
(`L0..L3`) multiplied by the active view's `EngineIntake` level,
`GlobalCarVolume`, and the car's snapshot category gain. It is optional
for M3 and enabled in Slice 2.

**Loop index.** An index below the bank's sample count n is that sample.
Exhaust tunings list `ExhaustL` at indices 0 to n−1 and `ExhaustR` at n to
2n−1 over n stereo samples. An index i ≥ n plays channel i ÷ n (integer
division) of sample i mod n: the left channel for `ExhaustL` and the right
for `ExhaustR`. Of the stock records, 1,845 resolve that way (probable: the
census, not a trace). 65 records in six cars' `ExhaustR` point past a bank of
mono samples. For those, play sample i mod n (the same mono sample as
`ExhaustL`).

### Rpm map

The loops are chosen and pitched by an **audio rpm**, not the physics rpm.
Each audio update maps the engine rpm from physics, r, as

```text
n        = (r − idle) / (redline − idle)
r_audio  = audio_rpm_idle + (audio_rpm_redline − audio_rpm_idle) × n
```

where `audio_rpm_idle` and `audio_rpm_redline` are the engine tuning's
`EngineSettings` attributes (clamped to 32,000) and idle and redline are the
car's physics rpm range. The physics range is copied from the car's audio
descriptor when the car loads; that it holds the stock camshaft's
`StallRPM` and `RedlineRPM` is probable, not traced. n, unclamped, is also
the curves' RPM input (below). The two ranges are the same in 22 of the 239
engine tunings. On the R34 (car 445) they differ (physics 800 to 8,000, audio
800 to 7,800), so 4,000 physics rpm is 3,911 audio rpm.

When the engine tuning's `drivetrain_spring_enabled` is 1 (22 of 239
cars), the game first adds a drivetrain oscillation to r (two spring-damper
states from `drivetrain_springF1`, `drivetrain_damperR1`, `…F2`, `…R2`,
`drivetrain_scalar` and `drivetrain_clamp`). Leave it out for M3. The R34
has it off.

### Loop crossfade and pitch

For a group with loops 0 to k−1 and audio rpm R, loop i sounds while
`rpm_min`ᵢ ≤ R ≤ `rpm_max`ᵢ. Its crossfade gain is:

```text
rising edge   (R < rpm_max of loop i−1):   t = (R − rpm_minᵢ) / (rpm_max₍ᵢ₋₁₎ − rpm_minᵢ)
falling edge  (R > rpm_min of loop i+1):   t = (rpm_maxᵢ − R) / (rpm_maxᵢ − rpm_min₍ᵢ₊₁₎)
gainᵢ = log2(1 + t) on an edge, 1 elsewhere in the range
```

When both edge conditions hold (a loop narrower than its overlaps), the
rising edge wins. The first loop has no rising edge, and the last has no
falling edge (the
game uses 0 and 32,000 as the missing neighbour's edges). log2(1 + t)
rises from 0 to 1. At the middle of an overlap each loop has gain
log2 1.5 = 0.585: the pair sums to 1.17 in amplitude and 0.68 in power,
between a linear and an equal-power fade. This is confirmed from the translated loop update.

Pitch, as a playback-rate ratio:

```text
R ≤ rpm_sampleᵢ:  pitchᵢ + pitchMinᵢ × (R − rpm_sampleᵢ) / rpm_sampleᵢ
R ≥ rpm_sampleᵢ:  pitchᵢ + pitchMaxᵢ × (R − rpm_sampleᵢ) / rpm_sampleᵢ
```

With `pitch` = `pitchMin` = `pitchMax` = 1, which holds for 10,866 of the
10,869 loops stock cars use (3 have another `pitchMax`), this is
R / `rpm_sample`. The ratio applies on top of
the sample's own rate (36 kHz played at an output of 48 kHz is a further
36/48 resample).

The voice's volume is gainᵢ × `volume`ᵢ × the group gain (next section).
When R leaves a loop's range, the game multiplies the voice's volume by
0.2 each audio update and stops it below 0.001. At the game's update rate
of about 30 Hz that is silence in about 0.15 s; an engine should fade a
loop out over about 150 ms.

A voice is started once its volume exceeds 0.001. Whether the game aligns
the phases of neighbouring loops is not traced; the loops are independent
recordings, so starting each at its beginning or at a random offset is fine.

### Parameter curves (load and throttle)

Every gain, filter frequency, EQ gain and expander setting in the engine
and harmonic tunings is one **parameter**: a `PhysicsCoeff` element (RPM,
Throttle, PosTorque and NegTorque, each clamped to 0..1) and a
`ThreePointCurve` element (x0..x2 clamped to 0..1, y0..y2). Each update:

```text
x = RPM × n + Throttle × throttle + PosTorque × posTorque − NegTorque × negTorque
y = piecewise linear through (x0, y0), (x1, y1), (x2, y2); y0 below x0, y2 above x2
```

This is confirmed from the evaluator and from the game-thread car-audio
input builder. The exact inputs and ranges are **confirmed**:

- `RPM` (raw): `clamp(engine_rad_s * 9.5493, 0.0, 20000.0)`, normalized
  into `n` by the rpm map above;
- `throttle`: `clamp(engine_throttle, 0.0, 1.0)`; during automatic/manual
  (non-manual-clutch) upshift and downshift states, scaled by `0.75`;
- `posTorque`: `clamp(engine_load, 0.0, 1.0)` (positive driving load);
- **`negTorque`**: **`clamp(engine_load, -1.0, 0.0)`** (negative engine
  braking load, **not** a positive magnitude). Because the formula
  subtracts `NegTorque * negTorque`, a negative braking load yields
  `-NegTorque * negTorque = +NegTorque * |braking_load|`, **raising `x`
  on throttle lift-off / engine braking**. (If an implementation passes
  positive braking magnitude `|braking_load|` in `[0, 1]`, it must **add**
  `+NegTorque * |braking_load|` to `x`.)

### Harmonic and engine-tuning DSP stages (confirmed)

When an engine tuning provides a `HarmonicTunings/EmissionGroup<g>`
override for a DSP block, it overrides the harmonic tuning's `DSP` block
for that group (the engine tuning is loaded after the harmonic tuning).

| Stage | Where | Confirmed rule |
| --- | --- | --- |
| Overall engine level | `_ET.xml` `GlobalCarVolume` and `VolumeAdjustments/EngineVolume` | Multiply every engine emission group |
| Group gain | `DSP/Volume/Gain` | Linear gain curve evaluated each update |
| `Lowpass` | `DSP/Lowpass` (`Active`, `CutoffFrequency`, `Resonance`) | Standard 2nd-order low-pass filter (`CutoffFrequency` Hz, `Resonance` Q) when `Active = 1`. Distance attenuation further caps the cutoff to `min(curve_cutoff, max(min_cutoff, dist_cutoff))` |
| `PEQ` | `DSP/PEQ` (`Active`, `CenterFrequency`, `Bandwidth`, `Gain`) | Peaking EQ (`CenterFrequency` Hz, `Bandwidth` octaves, `Gain` linear in `0.05..3.0`) when `Active = 1`. **Idle gain reset (`audio_rpm_idle_gain_reset`):** on `ExhaustL` (group 2), while `r_audio` is between `audio_rpm_idle` and `audio_rpm_idle_gain_reset - 1`, `PEQ.Gain` blends linearly from `1.0` at `audio_rpm_idle` to the curve value at `audio_rpm_idle_gain_reset - 1` |
| `LoadPEQ` | `DSP/LoadPEQ` (`Active`, `PosLoad`, `NegLoad`) | Exhaust peaking EQ when `Active = 1`. Evaluates all three curves (`CenterFrequency`, `Bandwidth`, `Gain`) for both `PosLoad` and `NegLoad`, then linearly interpolates every parameter by `throttle`: `param = lerp(NegLoad, PosLoad, throttle)` |
| `Expander` | `DSP/Expander` (`MaxGain`, `Settings`: `AttackTime`, `HoldTime`, `ReleaseTime` in ms) | Per-exhaust-tailpipe (`ExhaustL`, `ExhaustR`) gain boost `group_gain *= 1.0 + state`. Triggered whenever an exhaust backfire or overrun burble plays on that tailpipe ([SPEC-AUDIO-EVENTS](AUDIO_EVENTS.md)). On trigger, `elapsed_ms = 0`, `state = 0`. Each update advances `elapsed_ms += dt * 1000` and evaluates `max_gain` from `MaxGain`: for `elapsed_ms < AttackTime`, `state` stays `0`; for `AttackTime <= elapsed_ms < AttackTime + HoldTime`, `state = max_gain`; for `AttackTime + HoldTime <= elapsed_ms < AttackTime + HoldTime + ReleaseTime`, `state` holds (clamped between `0` and `max_gain`); for `elapsed_ms >= AttackTime + HoldTime + ReleaseTime`, `state = 0` |
| `FocusPEQ`, `Distortion`, `TrashDSP`, `Compressor`, `ShiftVolumeScalar` | `_ET.xml` `HarmonicTunings` | Focus-car (`<car>` ChannelGroup -> `<car>Compressor` -> `AllCarsEmissionGroup`): `FocusPEQ` (peaking EQ), **`TrashDSP`** (iZotope Trash 3-band 1st-order bilinear IIR crossover + per-band waveshaper, followed by unclamped `DSPConnection::setMix(VolumeCompensate * 1.3 * 0.175)` on `<car>`), and per-car `Compressor` (∞:1 peak limiter on `<car>Compressor`; all 676 active `_ET.xml` files set `Threshold = 0 dB`, `Attack = 50 ms`, `Release = 50 ms`, `GainMakeup = 0 dB`, acting purely as a 0 dBFS safety limiter). Opponent cars omit `FocusPEQ`, `TrashDSP`, and `<car>Compressor` and instead run built-in `FMOD Distortion` (`k = level < 1 ? 2*level/(1-level) : 19994.682`, `y = x*(1+k)/(1+k*|x|)`) followed by `DSPConnection::setMix(VolumeCompensate * 1.3)`. `ShiftVolumeScalar` scales both `<car>` volume and `TrashDSP` Band 1–3 `outputgain` (in dB); `DSPScalar` adds `scalar * Max` offsets to `FocusPEQ`, `TrashDSP` band overdrives (`[0, 10]`), and `VolumeCompensate` (`[0, 1]`). |

### `TrashDSP` 3-band crossover and waveshaper (confirmed, resolves `Q372`)

`TrashDSP` is the statically linked "iZotope Trash for FMOD" 17-parameter DSP
(`Cutoff1` default `941 Hz`, `Cutoff2` default `4520 Hz` enforced `>= Cutoff1 +
10 Hz`, per-band `Effect` in `{0, 1, 2}`, `InputGain` `-30..20 dB`, `Overdrive`
`0..10`, `Mix` `0..100 %`, `OutputGain` `-40..10 dB`). Each channel is split
into three bands with 1st-order bilinear IIR filters (`LP1 + HP1 = 1`
unity-sum crossover, `K = 1 / (fs * tan(pi * fc / fs^2)) ≈ fs / (pi * fc)`):

```text
LP1(fc):  b0 =  1 / (K + 1),  b1 =  1 / (K + 1),  a1 = (1 - K) / (K + 1)
HP1(fc):  b0 =  K / (K + 1),  b1 = -K / (K + 1),  a1 = (1 - K) / (K + 1)
y[n] = b0 * x[n] + b1 * x[n-1] - a1 * y[n-1]

B1_in = LP1(Cutoff1)[ x ]
B2_in = HP1(Cutoff1)[ LP1(Cutoff2)[ x ] ]
B3_in = HP1(Cutoff2)[ x ]
```

Each band `k in {1, 2, 3}` drives its signal by **`+4 dB` per overdrive unit
(up to `+40 dB`)** and blends wet/dry before summing `out = B1_out + B2_out +
B3_out`:

```text
g_in  = 10^(inputGain_dB  / 20.0)
g_out = 10^(outputGain_dB / 20.0)
drive = 10^(overdrive / 5.0)                     // +4 dB per overdrive unit (0..+40 dB)
wet   = mix_pct * 0.01
u     = x * g_in * drive

effecttype 0 (bypass):
  y = x

effecttype 1 (rational soft-clip; slope 1 at 0, peak 1.2071, asymptote ±1):
  f1(u) = u * (1.0 + |u|) / (1.0 + u * u)
  y     = g_out * (wet * f1(u) + (1.0 - wet) * x)

effecttype 2 (parabolic clip; small-signal slope 2x = +6 dB, hard clip ±1 for |u| >= 1):
  a     = min(|u|, 1.0)
  f2(u) = sign(u) * (1.0 - (1.0 - a)^2)
  y     = g_out * (wet * f2(u) + (1.0 - wet) * x)
```

**Why omitting `TrashDSP` causes the `Q372` 100–250 Hz punch gap:** Band 1
(`0..Cutoff1`, typically `400..941 Hz`) drives `100–250 Hz` fundamentals by
`+20..+40 dB` (plus `+6 dB` for `effecttype 2`) into saturation, heavily
compressing low-mid dynamics and adding odd harmonics, right before the `<car>`
DSP connection scales the bus down by `VolumeCompensate * 1.3 * 0.175`
(`* 0.2275`, ≈ `-13 dB`). Without `TrashDSP`, uncompressed loops sit `10–15 dB`
lower in RMS across `100–250 Hz`.

### `drivetrain_spring` oscillation and `IntakeChuff` threshold (confirmed)

- **`drivetrain_spring`**: two cascaded 1-DOF mass-spring-dampers driven by
  drivetrain torque delta (clamped `[-30, 30]`) from `_ET.xml`
  `drivetrain_springF{1,2}`, `drivetrain_damperR{1,2}`, `drivetrain_mass{1,2}`,
  `drivetrain_scalar`, `drivetrain_remote_scalar`, `drivetrain_clamp`, and
  `drivetrain_clutch_engage_point`:

```text
omega_i = max(2 * pi * F_i, 0.0)
k_i     = (omega_i * omega_i) / m_i
c_i     = (2.0 / m_i) * sqrt(k_i * m_i) * max(R_i, 0.0)

// Stepped twice per audio update with h = min(dt, 0.025) * 0.5 while clutch < clutch_engage_point
// (both spring states reset to 0 when clutch >= clutch_engage_point):
osc_raw = v2 * drivetrain_scalar * (1.0 - clutch) * (is_remote ? drivetrain_remote_scalar : 1.0)
osc     = clamp(osc_raw, -|drivetrain_clamp * flywheel_rpm|, +|drivetrain_clamp * flywheel_rpm|)
flywheel_rpm_out = flywheel_rpm + osc
engine_rpm_out   = engine_rpm + |gear_ratio| * osc
```

- **`IntakeChuff`**: exact throttle-delta threshold is **`0.05`** (not `0.1`),
  firing when `IntakeChuffVolume > 0`, `prev_throttle == 0.0`, chuff voice is
  idle, `throttle - prev_throttle > 0.05`, and `norm_rpm < 0.425`.

For an M3 minimal drive, `GlobalCarVolume`, `EngineVolume`, group gain and
`Lowpass` suffice; for Slice 2 full engine sound, add `PEQ` (with
`audio_rpm_idle_gain_reset`), `LoadPEQ`, `Expander` (coupled to burbles
and backfires) and `IntakeChuff`.

## Mix basics, 5.1 panning and master level (item 4)

- **Per view (confirmed).** The model tuning's `Listener/Basic` holds
  four views in fixed index order: `0 = Front` (bumper/hood),
  `1 = Follow` (chase, origin about 4 m behind the car), `2 = Cockpit`
  (interior), and `3 = Default` (opponent cars, traffic and external
  replay cameras). Each view defines `EmissionGroupVolumes`
  (`EngineIntake`, `EngineAmbient`, `ExhaustL`, `ExhaustR`),
  `OtherVolumes` (for the event-project car layers), and a 5.1 pan block
  per group (`SurroundPan<group>`: `Pan3d`, `Left`, `Right`, `Center`,
  `Lfe`, `LeftRear`, `RightRear`). Without a model tuning, use `1.0` for
  every group.
- **5.1 pan, zeroed LFE and stereo downmix (confirmed).** For the focus
  car in `Front`, `Follow` or `Cockpit` view, each group sets its 3D pan
  blend to `Pan3d` (`0` = pure 2D speaker mix, `1` = full 3D positional
  from the `Chassis` emitter). For mono groups (`EngineIntake`,
  `EngineAmbient`, or mono `ExhaustL`), the speaker mix is
  `(Left, Right, Center, LFE = 0, LeftRear, RightRear)`. For stereo
  exhaust (`ExhaustL` + `ExhaustR`), each of the 6 output speakers takes
  its `(ExhaustL, ExhaustR)` pair from the two `SurroundPan` blocks, with
  **speaker 3 (LFE) explicitly set to `(0.0, 0.0)`**: engine low-frequency
  rumble comes exclusively from `EngineLFE.fev`
  ([SPEC-AUDIO-EVENTS](AUDIO_EVENTS.md)), not the engine loop banks. When
  folding 5.1 to stereo output (matching FMOD Ex's stereo matrix), mix
  `L = FL + 0.707 * C + 0.707 * RL` and
  `R = FR + 0.707 * C + 0.707 * RR` (omitting LFE).
- **Emitters.** `Chassis` gives each group's position in the car frame
  (FORMAT-CARS axes: +z to the rear), an orientation and a cone
  (`innerAngle`, `outerAngle`, `outerVolume`). Outside cameras, opponents
  and replays use these with the 6-point distance rolloff in
  `GlobalRolloffs.xml` / `GlobalRolloffsTraffic.xml`
  ([SPEC-AUDIO-EVENTS](AUDIO_EVENTS.md)).
- **Complete master level chain (confirmed).** Each sounding loop voice's
  linear gain before 5.1 panning, 3D distance rolloff and the master RMS
  compressor/saturator is:

```text
voice_gain = loop_crossfade
             x loop.volume
             x group_gain                   (includes 1 + expander_state on exhaust)
             x view.EmissionGroupVolume
             x GlobalCarVolume
             x EngineVolume
             x snapshot_gain(FocusCar or OppCar)
             x Main/SFXVolume
```

  All nine snapshot groups multiply and clamp to `[0, 1]`
  ([SPEC-AUDIO-EVENTS](AUDIO_EVENTS.md)); the resulting mix feeds the
  `AllCarsEmissionGroup` EQ (`GlobalDSPConfig.xml`) and then the master
  RMS compressor and soft saturator (`AudioEngineConfig.xml`), so no
  separate ad-hoc master trim is needed once the full mixer chain is
  wired.
- **Cockpit filter and `opencockpit` (confirmed).** Standalone
  `CockpitDSPConfig.xml` is **unused**; the active car-bus EQ is
  `GlobalDSPConfig.xml` ([SPEC-AUDIO-EVENTS](AUDIO_EVENTS.md)), whose 4
  `CockpitDSPConfig` bands are all bypassed (`Bypass..Bypass3 = 1`) on the
  disc. The engine tuning's `opencockpit` flag (set on 30 of 239 cars,
  convertibles/open-top roadsters) disables cockpit muffling for the focus
  car: `bypass_cockpit_filter = (camera_view != 2) || (opencockpit != 0)`.
  When bypassed, the car-bus GlobalDSP Lowpass slews to neutral
  (`Cutoff = 22000 Hz` at `44000 Hz/s`, `Q = 5.0` at `10 /s`, `Gain = 1.0` at
  `6 /s`), keeping open-top cars unmuffled even in Cockpit view.
- **Voices.** `AudioEngineConfig.xml` caps voices per group
  (`maxEngineIntake`, `maxEngineAmbient` and others). With at most two
  loops sounding per group (three during a fast fade-out), one car needs
  about 8 to 12 voices.

## State

Per car: the resolved loop sets (up to four groups of at most 16 loops,
each with its baked PCM), per loop a voice (playing or not, volume, phase),
the parameters read for the car, and the view. Per update the inputs are
the physics rpm, throttle and load, and the view.

## Rates and timing

The game updates the car's engine sound once per audio update on its audio
thread, about 28 to 30 times a second in a race (findings
"CAudioEngine::Update"). Gains and pitch change in steps at that rate, and
FMOD's mixer smooths volume over each 256-sample block. An engine may update
at its frame or physics rate. It should smooth gain and pitch over a few
milliseconds to avoid zipper noise, and fade a loop that left its range
over about 150 ms (the game's × 0.2 per update).

## Unknowns

| Unknown | Confidence of the rule given | Do meanwhile |
| --- | --- | --- |
| The physics rpm range of the rpm map (`StallRPM`, `RedlineRPM`) | probable | use them; the capture check below settles it |
| Group order 0 and 1 (intake, ambient) | probable | as in the table; both use the same rule |
| How the game plays the 65 out-of-range `ExhaustR` indices on mono banks | not traced | reuse the mono sample (`i mod n`) |

*(Previously open `TrashDSP` waveshaping curves, `drivetrain_spring` discrete
two-spring update, `opencockpit` cockpit-filter bypass, and `IntakeChuff`
`0.05` throttle-delta threshold are now confirmed above.)*

## Tolerances

- Loop choice and crossfade gains: exact (they are a rule on file values).
- Pitch: the ratio within 0.1 % (a tenth of the step the ear notices).
- Levels: by ear in the play test; the game's absolute levels come from
  three multiplied sources, so only relative levels across rpm matter for M3.
- Against a capture (when one exists): the firing frequency of the engine
  loop within 2 % of the oracle at the same physics rpm.

## Tests

**Counts** (`tools/re/engine-sound.py census`, merged database, disc, v4 and
21 packages):

- 240 car models; 239 resolve an engine tuning, 236 a model tuning.
- At `L0`: intake 210 banks, engine ambient 224, exhaust 222; 208 cars with
  all three groups, 30 with one or two, 1 with none.
- Silent markers at `L0`: intake 11 `NA.xml` and 18 `NA.fsb`, engine
  ambient 15 `NA.fsb`, exhaust 13 `NA.xml` and 4 `NA.fsb`.
- 940 engine banks, 12,845 samples, all XMA, all whole-sample loops; 10,198
  mono, 2,647 stereo; 306 banks used by stock cars.
- Loop sets used by stock cars: 3 to 16 loops; 1,845 loop indices on a
  second channel, 65 past a mono bank.

**Synthetic rule checks** (no game data):

- Two loops with ranges 1,000 to 2,200 and 2,000 to 3,000 rpm: at 2,100 rpm
  t = 0.5 for both, so each has gain 0.585. At 1,500 the first plays alone
  at gain 1. At 2,000 the second's gain is 0 and the first's 1.
- A loop with `rpm_sample` 3,000 and `pitch` = `pitchMin` = `pitchMax` = 1
  plays at ratio 1.2 at 3,600 rpm and 0.8 at 2,400. With `pitchMax` 0.5
  it plays at 1.1 at 3,600.
- A parameter with coefficients (RPM 0.5, Throttle 0.5, 0, 0) and points
  (0, 0.2), (0.5, 0.5), (1, 1): at n = 0.4 and throttle 1, x = 0.7 and
  y = 0.7.
- A parameter with `NegTorque` = 1.0 (all others 0) and points (0, 0.2),
  (0.5, 0.6), (1, 1.0): under engine braking (`engine_load = -0.5`, so
  `negTorque = -0.5`), `x = -(-0.5) * 1.0 = +0.5` and `y = 0.6` (braking
  raises `x`).
- `LoadPEQ` with `PosLoad` gain `1.8` and `NegLoad` gain `0.8`: at
  `throttle = 0.5`, the interpolated PEQ gain is `1.3`.
- `Expander` with `AttackTime = 20 ms`, `HoldTime = 100 ms`,
  `ReleaseTime = 80 ms`, `MaxGain = 0.5`: after trigger at `t = 0`,
  `state = 0` at `t = 10 ms`, `0.5` at `t = 50 ms` and `t = 150 ms`, and
  `0` at `t = 200 ms`.

**The R34 at 4,000 rpm, full load** (car 445, stock, `L0`;
`tools/re/engine-sound.py loops --car 445 --rpm 4000`). These rows assume
the rpm map's physics range is `StallRPM` to `RedlineRPM` (probable, see
Unknowns); they change if it is not:

| Group | Loops sounding (of the set) | Crossfade gain | Pitch ratio |
| --- | --- | --- | --- |
| Intake (13 loops) | 5 and 6 | 0.596 and 0.574 | 1.111 and 0.908 |
| Engine ambient (12) | 5 alone | 1 | 1.025 |
| Exhaust left and right (12 each) | 5 alone | 1 | 1.025 |

The audio rpm there is 3,911. Without the rpm map (audio rpm = physics rpm)
the exhaust and engine would instead crossfade loops 5 and 6 at 0.880
and 0.214. So this case also tells whether an implementation applies the
map. At 7,000 physics rpm (audio 6,828, under the same assumption) the engine
and exhaust crossfade loops 10 and 11 at 0.523 and 0.644, and the intake
plays loop 11 alone.

**Pending, measured check** (needs a game run). The map is pinned at its
ends: physics idle gives `audio_rpm_idle` and physics redline gives
`audio_rpm_redline`. Steady tones there settle the physics range without
aligning a trace. With every mix category but the engine at 0 and
`audiocapture`:

- hold the R34 on the limiter in neutral or first gear. Its exhaust
  fundamental (the RB26 fires three times a revolution, so rpm / 20 Hz)
  should sit at the audio redline, 7,800 / 20 = 390 Hz, under the map,
  against 400 Hz if the game used the physics rpm;
- let a car idle whose `audio_rpm_idle` differs from its `StallRPM`
  (106 of the 239 cars; car 365 differs by 450 rpm) and compare the
  idle tone the same way.

A full-throttle sweep cannot decide it: at 4,000 rpm the two readings
differ by 2.2 %, about the tolerance.
