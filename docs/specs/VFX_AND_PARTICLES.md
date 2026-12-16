# Spec: particles, skidmarks, animated world and optical post-processing

| | |
| --- | --- |
| Spec ID | `SPEC-VFX-AND-PARTICLES` |
| Status | complete for Slice 4: particle effect XML schema (`media/effects.zip`, 261 XMLs + 72 `.xds`), `Ribbon_00/ParticleEmitters.xml` (2,367 entries), `surfaceTypes.xml` `SkidData`/`SmokeType`/`ShouldSpark`, `BackfireTimerConfig.xml`, `CSkidMarks` ring buffers, `animatedobjects.zip` (290 `.pgeo` + 361 `.xds`), `Spectators.zip` (119 files), `TrackSettings.xml` grass/wind/crowd/blur/DoF parameters, `blur_rim` wheel techniques, `PostProcessingZones_Safe.xml` (16 zones / 152 triangles), and `dynamicpost.zip` (22 3D LUTs + Colorado Bloom/ColorSettings/Fog/Vignette templates) confirmed from game archives and binary strings; per-particle shader math, `blur_rim` angular-velocity blend thresholds, and `.anim.bin`/`.skinbin` binary decoders open with interims |
| Written | 2026-11-22, specification role ([CLEAN_ROOM.md](../CLEAN_ROOM.md)) |
| Records | [world findings](../../site/findings/world.toml), groups "Collision and cameras" and "Placements and routes"; [rendering findings](../../site/findings/rendering.toml) |
| Implements it | `shift-engine` (not yet) |

## What it is

Visual effects and dynamic world polish in Colorado come from four
data-driven subsystems on the player's disc:

| Subsystem | Disc files | What it drives |
| --- | --- | --- |
| Particle effects | `media/effects.zip` (261 `.xml`, 72 `.xds`), `Ribbon_00/ParticleEmitters.xml` (2,367 entries), `Ribbon_00/SmashableEffects.xml` (15 pairs), `audio/BackfireTimerConfig.xml` | Tyre smoke, dirt/gravel/grass/dust plumes, scrape and crash sparks, exhaust backfire flames, smashable debris bursts, speed-camera flashes, blowing leaves, festival confetti, fireworks, campfires, smoke vents |
| Skidmarks and ruts | `media/physics.zip/surfaceTypes.xml` (`<SkidData>`), `TrackSettings.xml` (`<RoadSpecular>` `RoadSkid`/`RoadSkid2`) | Persistent/fading dark rubber strips on asphalt and pale tyre ruts on dirt/grass/gravel |
| Animated world and wheel blur | `media/animatedobjects.zip` (290 `.pgeo`, 361 `.xds`), `media/Spectators.zip` (119 files), `TrackSettings.xml` (wind, grass, crowds), car `blur_rim*` techniques | Animated crowds, balloons, aircraft, helicopters, windmills, flags, festival rigs, grass shells, spinning wheel blur |
| Regional and optical post-FX | `media/dynamicpost.zip` (22 `.dds` 3D LUTs, 8 template XMLs), `Ribbon_00/PostProcessingZones_Safe.xml` (16 zones), `TrackSettings.xml` | Per-region day/night colour-grading LUTs, bloom, fog, dual top/bottom vignette, motion blur and depth of field |

## State

- **Particle pools:** per-emitter particle ring buffers capped at each
  effect XML's `budget` (falling back to `lowerbudget` under dynamic
  particle-rate scaling). Each live particle stores position, velocity,
  age, lifetime, size `(x, y)`, spin angle and angular speed, flipbook
  frame, colour/alpha, and optional parent/child emitter handle.
- **Skidmark buffers:** per-car, per-wheel active ribbon state (previous
  contact point, surface index, texture index, continuous-strip flag)
  feeding global world skidmark strip ring buffers (`4,000` / `9,000` /
  `16,000` capacity constants in `CSkidMarks` initialization).
- **Backfire timer:** per-car countdown timer and exhaust upgrade tier
  (`0..3`) driving exhaust backfire bursts on off-throttle decel / shift.
- **Post-processing zone blend:** current zone index (from 2D XZ point-in-
  triangle test over `PostProcessingZones_Safe.xml`) and smooth blend state
  interpolating toward the active zone's templates over `LerpTime` seconds.
- **World animation clock:** simulation time (for animated props, crowds,
  wind phase, and `TimeOfDayData` emitter hour windows).

## Rule

### 1. Particle effect definitions (`media/effects.zip`)

`media/effects.zip` contains 333 files: 261 `.xml` effect definitions and
72 `.xds` particle textures/flipbooks (`183` `AMB_*` ambient world effects,
`17` `BI_*` breakable-impact bursts matching `SecondaryTypes.xml`, `10`
`S2S_*` surface-to-surface effects, `4` `CarDebris*`, and `29` core vehicle
and world effects including `Smoke.xml`, `SmokeRim0..3.xml`, `Dirt1.xml`,
`Dust1.xml`, `DustBumper.xml`, `DustClose.xml`, `GravelBits.xml`,
`Grass1.xml`, `Sparks1.xml`, `SparksCollision.xml`, `SmokeCollision.xml`,
`SmokeCollisionLinger.xml`, `Backfire.xml`, `EngineSmoke.xml`, `Glass1.xml`,
`Leaf1..5.xml`, `Litter.xml`, `DefaultTrack.xml`).

Every `<Effect>` XML (`Version="12"` to `"14"`) defines four sections
(the engine reads all numeric parameters directly from the player's XML):

1. **Header and time window:**
   - `budget` and `lowerbudget`: maximum live particles for the emitter.
   - `<TimeOfDayData startH startM endH endM>`: active 24-hour clock window
     (for example `0:00..24:00` for always-on effects, night-only hours for
     fireworks and festival flares).
2. **`<EmitterProperties>` (`type="SuperSpray"` or volume emitter):**
   - Cone emission angles `OffAxis` and `OffPlane` (each with `value` and
     `variation` in degrees), spawn rate `Quantity` (particles/s, with `var`),
     initial speed `Velocity` (with `variation`), `EmitTime` (`start`, `end`,
     `infinite`), `Life` (seconds, with `variation`), `Density`, and
     `RenderInMirror` (`0` or `1`).
   - `ParticleShaderType`: selects shader variant — `default`, `_soft`
     (depth-faded soft billboards), `_animated_soft`, `_animated_rowonly`,
     `_animated_rowonly_gradient` — paired with `<Animation rate numFramesX
     numFramesY>` and optional `<Gradient numGradientRows>`.
   - `<Size>`: initial `(valueX, valueY)` with variation, growth phase
     `(growforX/Y, growFrom -> maxValueX/Y)` and shrink phase
     `(shrinkforX/Y, shrinkTo -> endValueX/Y)` over normalized age `[0, 1]`.
   - `<SpinTime>`, `<SpinPhase>`, `<SpinAxis type="Random|DirectionOfTravel|PerpToDirOfTravel" alternate="0|1">`.
3. **`<Behavior>`:**
   - `<MotionInheritance influence multiplier offset variation>`: fraction of
     emitter velocity inherited at spawn.
   - `<Gravity strength decay>`: vertical acceleration (negative lifts smoke
     upward as in `Smoke.xml`; positive pulls dirt/sparks down).
   - `<Friction strength startFrom velocityKept>`: exponential air drag.
   - `<ParticleSpawn type="None|...">`: optional child sub-emitter spawn
     (used by multi-stage fireworks).
4. **`<Render><ParticleType>`:**
   - Geometry mode `BillboardedQuad` (camera-facing) or `Quad` (world/velocity
     aligned, as in `Backfire.xml`), `dynamic_lighting`, `zsort`,
     `max_screen_size` (caps screen-space quad extent to prevent fill-rate
     spikes close to the camera), `forceEdgeOnFadeOff`.
   - `<light_influence v.x v.y v.z v.w>`, `<specular_light_influence>`, and
     `<HeadLightPower>` (scales illumination from nearby car headlights so
     tyre smoke and dust catch headlight beams at night).
   - `<Texture>` and optional `<Texture2>` (`.xds` inside `effects.zip`).
   - `<Material>`: `BlendType` (`alpha` for smoke/dust/dirt/confetti;
     `additive` for backfire flames, sparks and flares); three-stop colour
     and alpha ramp `RGBStart` → `RGBMid` → `RGBEnd` driven by normalized
     age thresholds `FadeInTo`, `FadeOutFrom`, and camera-distance `NearFade`.

### 2. Vehicle particle triggers

- **Tyre smoke, dust, dirt, grass and gravel (confirmed data chain):** each
  grounded wheel reads its contact triangle's `SurfaceTypeIndex` in
  `physics.zip/surfaceTypes.xml` (`<SkidData><SmokeType>`):
  - `Smoke` weight (`1` on Asphalt and hard road surfaces): emits `Smoke.xml`
    (soft alpha-blended, dynamically lit, headlight-reactive, shadow-receiving
    billboards) proportional to tyre slip intensity above the slip threshold;
    rim-side plumes use `SmokeRim0..3.xml`.
  - `Dust` / `Dirt` / `Grass` / `GravelBits` weights (`Dirt` has `Dust=0.5,
    Dirt=1`; `Grass` has `Grass=1, Dirt=0.05`; `Gravel` has `GravelBits=1`):
    emit `Dust1.xml` / `DustBumper.xml` / `DustClose.xml`, `Dirt1.xml`,
    `Grass1.xml`, and `GravelBits.xml` scaled by wheel speed and slip even at
    moderate slip (matching `MinIntensity = 0.4` on off-road surfaces).
- **Collision and bottoming sparks (confirmed data flag):** surfaces with
  `<ShouldSpark value="true" />` (31 of 68 surfaces: Asphalt, GuardRail,
  ConcreteBarrier, RumbleStrip, metal surfaces) emit `Sparks1.xml` on
  continuous body/bottoming scrapes and `SparksCollision.xml` plus
  `SmokeCollision.xml` / `Glass1.xml` / `CarDebris*.xml` on car-to-car or
  car-to-world impacts.
- **Exhaust backfire flames (confirmed config):** `audio/BackfireTimerConfig.xml`
  defines four `<Backfire><Timer>` tiers (`0` = stock, `SilenceWeighting = 100`,
  disabled; `1..3` = Street/Sport/Race exhaust upgrades with decreasing
  `MinTime..MaxTime` windows `900..1800` / `700..1200` / `500..1000` ms,
  `MinNormRPM..MaxNormRPM` ranges `0.60..0.75` / `0.60..0.82` / `0.40..1.00`,
  and `SilenceWeighting` `95` / `90` / `80`). When a backfire triggers on
  off-throttle deceleration or upshift within the normalized RPM band, emit
  both the exhaust pop cue and a one-shot `Backfire.xml` burst (4×2 additive
  animated flame quad, `Life = 0.10 s`) at each exhaust tip node.
- **Smashable bursts (confirmed):** breaking a prop looks up its lower-case
  stem in `Ribbon_00/SmashableEffects.xml` (15 pairs) and spawns the named
  `BI_*.xml` burst at the prop's world transform.

### 3. World ambient emitters (`Ribbon_00/ParticleEmitters.xml`)

Colorado's `Ribbon_00/ParticleEmitters.xml` defines **2,367** entries across
three outer tags (`132` `SimpleEmitter`, `930` `TriggerZone`, `1,305`
`TriggerableEmitter`) and four emitter volumes (`Superspray` 597, `Sphere`
924, `Plane` 672, `Box` 169), referencing **48** distinct effects (house
vents, chimneys, flocking birds, falling leaves `AMB_Falling_Leaf_1..4`,
road dust, speed-camera flashes `AMB_Camera_Flash` bound by `GameplayID`,
campfires `_Composite_CampFire`, festival flares/fireworks/confetti, and
balloons). Each entry carries `<Position>`, `<Orientation>` (`XAxis`/`YAxis`/
`ZAxis`), optional `<GameplayID>`, and volume dimensions (`<Spray>`,
`<Sphere>`, `<Plane>`, `<Box>`). Respect each referenced effect's
`<TimeOfDayData>` hour window and skip composite `_Composite_*` names unless
expanded to their component sub-effects.

### 4. Skidmarks and tyre ruts (`CSkidMarks` and `surfaceTypes.xml`)

Each wheel queries `<SkidData>` on its contact surface:

- **Colour and alpha:** `(ColorRed, ColorGreen, ColorBlue, ColorAlpha)` in
  `0..255` (black alpha 200 on Asphalt and RumbleStrip; pale white alpha 125
  on Dirt, Grass, and Gravel; alpha 0 on non-marking surfaces such as
  GuardRail).
- **Texture selection (`TextureIndex`):** `0` selects the asphalt rubber
  skidmark texture (49 surfaces); `1` selects the off-road tyre-rut texture
  (9 surfaces: Dirt, Grass, Gravel, Sand, etc.).
- **Intensity rule:** compute wheel slip intensity `s` in `[0, 1]` from
  combined longitudinal and lateral tyre slip; clamp upward by `MinIntensity`
  (`0.0` on asphalt so marks appear only under slip/lockup; `0.4` on dirt,
  grass, and gravel so rolling tyres leave continuous ruts even without
  sliding). When final opacity `ColorAlpha * intensity` is non-zero and the
  wheel stays grounded on the same surface, append a terrain-conforming quad
  segment of width equal to the tyre section width, lifted slightly above
  the road polygon to avoid z-fighting. Break the strip when the wheel lifts
  off the ground, changes surface `TextureIndex`, or teleports/rewinds.
- **Persistence and fading:** segments persist in a fixed-capacity ring
  buffer (`CSkidMarks` initializes vertex/index capacities from `4,000` /
  `9,000` / `16,000` pool limits) and overwrite oldest segments FIFO with a
  smooth tail alpha fade. Road shaders modulate skidmark visibility via
  `TrackSettings.xml` `<RoadSpecular RoadSkid RoadSkid2>`.

### 5. Animated world props, crowds, grass, tree billboards and `blur_rim`

- **Animated props (`media/animatedobjects.zip`):** 651 files (`290` `.pgeo`
  animated objects + `361` `.xds` textures) covering festival crowd groups,
  hot-air balloons, biplanes, helicopters, cablecars, bungee rigs, combine
  harvesters, cows, confetti cannons, fireworks, main-stage lighting,
  autoshow lights, windmills, and flags.
- **Wind and waving flags (`TrackSettings.xml`):** vertex-animated foliage
  and flags (`ANIM_FLAG*`) read `<WindDirection>`, `<WindAmplitude>` (`0.20`),
  `<WindSpeed>` (`1.45`), `<WindGustinessStrength>` (`0.0`), and
  `<WindGustinessFrequency>` (`0.0`). **Data quirk (confirmed):** Colorado's
  retail `TrackSettings.xml` contains an uninitialized float in
  `<WindDirection z="-431602080.000000"/>` (`0xCDCDCDCD` pattern); sanitize
  any component with magnitude `> 100` to `0` before normalizing the wind
  direction vector.
- **Spectators and crowds (`media/Spectators.zip`):** 119 files (`56`
  `.anim.bin` animations: `Barrier_Idle_*`, `Barrier_Cheer_*`, `Gig_Cheer_*`,
  `Sit_Cheer_*`, etc.; `40` `.skinbin` character meshes; `21` `.xds`
  textures; `1` `.dds`; `1` `spectators.xml` specifying `numSpriteAngles="10"`,
  `spritesPerTex="9"`, and model-to-texture sets). Near spectators render as
  skinned 3D characters; distant spectators fall back to 10-angle sprite
  impostors (`TrackSettings.xml` `<Crowds>` dark/light colour tint and
  `Performance.CrowdSize="1024"`). `Colorado_track_00.crowd` is a 12-byte
  empty header in free roam; festival crowds are placed via
  `animatedobjects.zip` and event layouts.
- **Grass shells (`TrackSettings.xml`):** driven by `GrassHeightScale`
  (`1.3`), `GrassLODDist` (`4.0 m`), `GrassLODFadeRange` (`3.0 m`),
  `GrassMinNumShells` (`2`), `GrassFadeStartDistance` (`250 m`), and
  `GrassFadeEndDistance` (`280 m`).
- **Tree billboards:** near trees render as 3D `.rmb.bin` geometry; distant
  cells switch to alpha-tested cross-quad / camera-facing tree billboards
  (documented in [WORLD-MATERIALS](../formats/WORLD_MATERIALS.md)).
- **Spinning wheel blur (`blur_rim`):** car `.carbin` archives carry paired
  static rim geometry and `blur_rim` / `blur_rim_V2` / `chrome_blur_rim` /
  `chrome_blur_rim_V2` techniques with `BlurRimAlphaAdjustment` and four
  angular-blur samplers (`blurRimSampler1..4`). As wheel angular speed
  `|omega|` increases, crossfade from static rim spokes to progressively
  blurred radial rim layers.

### 6. Regional and optical post-processing (`dynamicpost.zip` and `PostProcessingZones_Safe.xml`)

- **Post-processing zones (confirmed):** `Ribbon_00/PostProcessingZones_Safe.xml`
  partitions Colorado into **16** named geographical zones defined by **152**
  2D XZ triangles (`Redrock`, `Steelmill`, `Maintown`, `North_Festival`,
  `Redstone`, `Brekenridge`, `Reservoir_Foothills`, `Plains`, `mountaintrans`,
  `Foothills`, etc.). Each frame, test camera `(x, z)` against the zone
  triangles; when entering a new zone, smoothly interpolate all post
  parameters toward the target zone over `LerpTime` seconds (`15..30 s`).
- **3D Colour-Grading LUTs (`media/dynamicpost.zip/ColourGradingMaps/`):**
  22 `.dds` files (`16,512` bytes each = `16×16×16` RGBA8 3D volume texture).
  Each zone specifies a day LUT (`ColorGradingMap`) and night LUT
  (`ColorGradingMapNight`), blended by the time-of-day day/night factor
  ([SPEC-SKY-AND-TOD](SKY_AND_TOD.md)).
- **Template XMLs (`media/dynamicpost.zip/Tracks/Colorado/`):**
  - `Bloom_Templates.xml` (7 templates): `Cutoff`, `Scale`, `Persist`, and
    4-mip weights `Weight1..4`.
  - `ColorSettings_Templates.xml` (4 templates): `DesatAmount`,
    `DesatLuminosityR/G/B`, `DesatPostModR/G/B`, `Contrast`, `Brightness`.
  - `Fog_Templates.xml` (6 templates): `ColorR/G/B`, `Density`,
    `StartDistance`, `SunScatterColorR/G/B`, `SunScatterPower`,
    `HeightFadeAmount`, `HeightFadeStart`, `HeightFadeEnd`.
  - `Vignette_Templates.xml` (14 templates — paired `VignetteTop` and
    `VignetteBottom`): independent rotated elliptical screen-space masks
    (`Angle`, `PosX`, `PosY`, `ScaleX`, `ScaleY`, `Power`, `ColorR/G/B/A`,
    `MinIntensity`, `MaxIntensity`).
- **Motion blur and Depth of Field (`TrackSettings.xml`):**
  - Motion blur (`CEnableMotionBlur`, `CDynamicRenderMotionBlurControl`):
    `TrackSettings.xml` carries `motionBlurAmount` (`0.0` baseline in free
    roam, modulated dynamically by speed/camera/cutscenes) plus
    `DetailBlurAmount1..3`, `DetailBlurContrastAmount1..3`,
    `DetailBlurIntensityAmount1..3`, `DetailBlurMPHForMaxBlur` (`60 mph`),
    and `DetailBlurScale`.
  - Depth of Field (`CEnableDepthOfField`, `CDynamicRenderDepthOfFieldControl`):
    `dofFocalDistance` (`4.0 m`), `dofFocalLength`, `dofFocalMaxBlur`
    (`0.0` in free roam; activated in Photo Mode, cutscenes, and 3D hubs).
- **God rays and lens flare (negative result):** the retail executable has no
  standalone `GodRay`, `LensFlare`, or `LensDirt` subsystem classes; sun
  halos and forward-scatter glare are produced by `Fog_Templates.xml`'s
  `SunScatterColor`/`SunScatterPower`, 4-mip `Bloom_Templates.xml`, and sky
  sun rendering ([SPEC-SKY-AND-TOD](SKY_AND_TOD.md)). Engines implementing
  screen-space god rays or lens flare as visual polish should drive them from
  the sky sun screen position, occlusion depth, and `SunScatterColor`.

## Rates and timing

- **Particle simulation, skidmark appending, zone blending, and wind phase:**
  stepped once per rendered frame (or fixed visual tick) using frame `dt`
  (frozen when `sim_paused` is active, and reversed/cleared cleanly on
  Rewind per [SPEC-REWIND](REWIND.md)).
- **Backfire timer:** stepped in simulation time (`dt`) when throttle is
  closed or on gear upshift within `[MinNormRPM, MaxNormRPM]`.
- **`PostProcessingZones_Safe.xml` transitions:** exponential or linear
  interpolation over each zone's `LerpTime` (`15..30 s`) in real gameplay
  time.

## Unknowns

| Unknown | Confidence | Engine default |
| --- | --- | --- |
| Exact `blur_rim` angular-velocity crossfade thresholds (`blurRimSampler1..4`) | techniques and 4 sampler names confirmed; exact rad/s thresholds not decoded | begin crossfade from static rim at `|omega| = 15 rad/s`, full blur by `45 rad/s`, stepping through `blurRimSampler1..4` linearly |
| Exact particle soft-depth fade thickness (`_soft`) and `light_influence` component mapping `(x, y, z, w)` | XML fields and `_soft` shader suffix confirmed; exact pixel-shader weights not decoded | depth-fade over `0.5 m` linear depth difference; interpret `light_influence` as `(ambient, sun_diffuse, sky_fill, shadow_strength)` |
| Binary layouts of `Spectators.zip` `.anim.bin` and `.skinbin` | file inventory and `spectators.xml` confirmed; skeletal binary headers not decoded | render crowds using static/impostor sprites or animated billboard quads until `.skinbin`/`.anim.bin` are decoded in Slice 9 |
| Exact dynamic camera/object motion-blur velocity scaling during free-roam driving | `motionBlurAmount`, `DetailBlur*`, and `CEnableMotionBlur` confirmed; per-mode runtime scale open | apply subtle radial/per-pixel camera velocity blur scaling above `DetailBlurMPHForMaxBlur` (`60 mph`), disabled when `motionBlurAmount == 0` or turned off in settings |
| Exact `CSkidMarks` width bias and slip-to-intensity curve | `surfaceTypes.xml` `<SkidData>` (`ColorRGBA`, `TextureIndex`, `MinIntensity`) and ring buffer confirmed; slip curve open | map combined normalized slip `[0.6, 1.5]` linearly to `[0, 1]`, take `max(slip_intensity, MinIntensity)`, multiply by `ColorAlpha / 255` |

## Tolerances

- **Skidmarks:** asphalt produces dark rubber marks (`TextureIndex = 0`)
  only during slip/braking (`MinIntensity = 0.0`); dirt/grass/gravel produce
  continuous pale ruts (`TextureIndex = 1`, `MinIntensity = 0.4`) even while
  rolling straight; GuardRail produces zero marks (`ColorAlpha = 0`).
- **Particles:** drifting on asphalt emits visible depth-faded smoke plumes
  (`Smoke.xml`); sliding on dirt/gravel emits dust and gravel bursts
  (`Dust1.xml`/`Dirt1.xml`/`GravelBits.xml`); scraping a `ShouldSpark` wall
  emits sparks (`Sparks1.xml`); breaking a smashable listed in
  `SmashableEffects.xml` emits its mapped `BI_*.xml` burst.
- **Post-FX zones:** driving across any of the 16 zones in
  `PostProcessingZones_Safe.xml` transitions day/night LUTs, bloom, fog, and
  vignette smoothly over `LerpTime` without single-frame pops.

## Tests

Counts over the player's base Colorado disc:

- `media/effects.zip` contains `333` files (`261` `.xml`, `72` `.xds`),
  including `183` `AMB_*`, `17` `BI_*`, `10` `S2S_*`, `Smoke.xml`,
  `Dirt1.xml`, `Dust1.xml`, `GravelBits.xml`, `Grass1.xml`, `Sparks1.xml`,
  and `Backfire.xml`.
- `Ribbon_00/ParticleEmitters.xml` parses `2,367` entries (`132`
  `SimpleEmitter`, `930` `TriggerZone`, `1,305` `TriggerableEmitter`) across
  `48` distinct effect names.
- `physics.zip/surfaceTypes.xml` has `68` surfaces (`49` with
  `TextureIndex = 0`, `9` with `TextureIndex = 1`, `31` with
  `ShouldSpark = true`).
- `audio/BackfireTimerConfig.xml` has `4` `<Backfire>` tiers (`0` silent,
  `1..3` active).
- `media/animatedobjects.zip` has `651` files (`290` `.pgeo`, `361` `.xds`);
  `media/Spectators.zip` has `119` files (`56` `.anim.bin`, `40` `.skinbin`,
  `21` `.xds`, `1` `.dds`, `1` `spectators.xml`).
- `Ribbon_00/PostProcessingZones_Safe.xml` has `16` zones and `152`
  triangles; `media/dynamicpost.zip` has `22` 16,512-byte LUT `.dds` files
  and Colorado template XMLs with `7` Bloom, `4` ColorSettings, `6` Fog, and
  `14` Vignette templates.
- `TrackSettings.xml` wind vector sanitization rejects the retail
  `z = -431602080.0` uninitialized component and yields a unit horizontal
  wind direction.
