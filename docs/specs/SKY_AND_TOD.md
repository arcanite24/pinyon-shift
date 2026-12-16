# SPEC-SKY-AND-TOD: Real-Time Sky, 24-Hour Time-of-Day Cycle, Fog, and HDR Post-Processing

- **Status:** specification role, 2026-11-21
- **Scope:** 24-hour time-of-day (TOD) clock, curve evaluation, and preset
  selection; `realtimesky.zip` procedural sky dome, `Stars.bin` starfield,
  sun/moon disc swap, far and close lit cloud layers, and sky horizon fog;
  world distance/height/sun-scatter fog; HDR scene encoding, auto-exposure
  adaptation and 4-key piecewise EV curve, 5-level bloom pyramid with temporal
  persistence, filmic tone mapping, 16-cubed 3D colour-grading LUTs and
  `PostProcessingZones_Safe.xml` transitions, vignette, 3x4 colour matrix, and
  final composite order (engine question Q42); screen-space light rays; and
  night world lighting (`Light_Map`, staggered emissive props, and street-light
  glow sprites).
- **Related specs:** [CAR_LAMPS.md](CAR_LAMPS.md) (headlamp TOD window and
  projected beams), [VFX_AND_PARTICLES.md](VFX_AND_PARTICLES.md) (weather wind
  and `PostProcessingZones_Safe.xml` polygon layout),
  [WORLD_MATERIALS.md](../formats/WORLD_MATERIALS.md) (world shader lighting,
  cascaded shadows, and `Light_Map` slot bindings).
- **Clean-room notice:** derived from our own analysis of the player's disc
  assets and runtime behaviour; no disassembly, decompiled code, or copyrighted
  game data is reproduced here ([LEGAL.md](../LEGAL.md)).

## 1. Disc assets and configuration files

| Asset path | Contents and role | Confidence |
| :--- | :--- | :--- |
| `media/tracks/colorado/Ribbon_00/TimeOfDayA.xml` | Primary Colorado 24-hour TOD preset (`TOD version="2"`, `110` animation curves indexed in minutes `0..1439`). | confirmed |
| `media/tracks/colorado/Ribbon_00/TimeOfDayB.xml` | Alternate Colorado 24-hour TOD preset (`88` curves; missing curves fall back to `TimeOfDayA.xml` / defaults). | confirmed |
| `media/tracks/colorado/Ribbon_00/TimeOfDayNeutral.xml` | Neutral lighting preset (`77` curves, constant `TimeSpeed = 40.0`). | confirmed |
| `media/tracks/colorado/Ribbon_00/TimeOfDay.xml` | Base `<posteffects>` defaults (bloom, desaturation, tone-map delay, exposure range, adaptive exposure, filmic tone curve, vignette, light rays, brightness/contrast). | confirmed |
| `media/tracks/colorado/TrackSettings.xml` | Track-wide defaults (`Version="64"`): SH/hemisphere lighting, fog fallbacks, `ToneMapAdaptiveExposure`, `ToneMapCockpitExposure`, `ToneMapeDelay`, `CameraExposureRange`, day/night `filmicTone`, `ShadowEnds`, `RoadSpecular`, `TrackLightMapParams`. | confirmed |
| `media/tracks/colorado/ColorGradingLookup.dds` | Fallback daytime 16x16x16 3D volume LUT (`16,512` bytes, uncompressed `A8R8G8B8`, identity ramp). | confirmed |
| `media/tracks/colorado/ColorGradingLookup_Night.dds` | Fallback nighttime 16x16x16 3D volume LUT (`16,512` bytes, cool blue/desaturated night grade). | confirmed |
| `media/tracks/colorado/Ribbon_00/PostProcessingZones_Safe.xml` | `16` triangulated map zones (`152` triangles total) selecting per-region day/night LUTs, bloom, colour, fog, and top/bottom vignette templates with `LerpTime` in `15..30 s`. | confirmed |
| `media/dynamicpost.zip` | `22` 16x16x16 LUT `.dds` textures under `ColourGradingMaps/` (`16,512` bytes each) plus `Tracks/Colorado/{Bloom,ColorSettings,Fog,Vignette}_Templates.xml`. | confirmed |
| `media/realtimesky.zip` | `28` files: `CloudDefs.xml`, `Stars.bin` (`145,536` bytes), `Sun.xds`, `Moon0..4.xds`, `SkyDither.xds`, `FarCloudMask.xds`, `FarCloudMap{Front,Back}[Small]0.xds`, and `CloseCloud{AlphaDensity,Ambient,TopBottomAmbient}{Front,Back}[Small]0.xds`. | confirmed |

## 2. 24-hour time-of-day cycle

### 2.1 Clock state, wrapping, and race/free-roam rules

The world clock stores `tod_sec` in `[0.0, 86400.0)` (seconds since midnight,
corresponding to `tod_min = tod_sec / 60.0` in `[0.0, 1440.0)`) (`confirmed`):

```text
tod_sec_next = wrap(tod_sec + time_speed * dt, 0.0, 86400.0)
```

- **Free roam (unpaused):** advances every frame by `time_speed * dt`, wrapping
  modulo `86400.0` in both directions (`tod_sec >= 86400.0` subtracts
  `86400.0`; `tod_sec < 0.0` adds `86400.0`) (`confirmed`).
- **Fixed-TOD events and pause:** sets a paused flag that freezes `tod_sec`
  (`confirmed`).
- **Target-TOD transitions (races/cutscenes):** when a transition target window
  is active, `tod_sec` advances until it reaches the target upper bound, clamps
  to that target, and pauses the clock (`confirmed`).

### 2.2 Non-uniform `TimeSpeed` schedule (30.5-minute real day)

`TimeOfDayA.xml` and `TimeOfDayB.xml` intentionally compress night and stretch
golden hour and daylight through the piecewise-constant `TimeSpeed` curve
(game seconds per real second) (`confirmed`):

| Game time window | Curve minutes | `TimeSpeed` (game s / real s) | Game duration | Real duration |
| :--- | :--- | :---: | :---: | :---: |
| `00:00` - `06:29` | `0..389` | `220.0` | `6 h 30 m` | `106.4 s` (`1.77 m`) |
| `06:30` - `08:29` | `390..509` | `40.0` | `2 h 00 m` | `180.0 s` (`3.00 m`) |
| `08:30` - `16:59` | `510..1019` | `28.0` | `8 h 30 m` | `1,092.9 s` (`18.21 m`) |
| `17:00` - `19:29` | `1020..1169` | `24.0` | `2 h 30 m` | `375.0 s` (`6.25 m`) |
| `19:30` - `23:59` | `1170..1439` | `220.0` | `4 h 30 m` | `73.6 s` (`1.23 m`) |
| **Full 24-hour day** | `0..1439` | — | **`24 h 00 m`** | **`1,827.9 s` (`30.46 m`)** |

Night (`19:30` to `06:30`) lasts `3.0` real minutes in total, sunrise lasts
`3.0` real minutes, midday lasts `18.2` real minutes, and sunset lasts `6.25`
real minutes.

### 2.3 Preset A / B selection roll

Each time `tod_sec` crosses `72,000.0 s` (`20:00:00`) during free roam without
a forced preset override, the TOD controller draws a uniform random number in
`[0.0, 1.0)`. Draws strictly below `0.30` (`30%` chance) select
`TimeOfDayB.xml` for the next day cycle; draws at or above `0.30` (`70%`
chance) select `TimeOfDayA.xml` (`confirmed`).

### 2.4 Curve evaluation and Sun/Moon swap

- **Interpolation:** every scalar and vector curve in `TimeOfDay*.xml` is a
  sorted list of `<Key time="m" .../>` entries in `[0.0, 1439.0]` minutes,
  evaluated by piecewise-linear interpolation between the two bracketing keys
  `t0 <= tod_min <= t1`:

```text
v(t) = v0 + ((t - t0) / (t1 - t0)) * (v1 - v0)
```

  Keys outside `[first_time, last_time]` clamp to the nearest endpoint
  (`confirmed`).
- **Single directional body with Sun/Moon swap:** the world uses **one**
  directional light direction (`normalize(SunPos - SunTargetPos)`) and **one**
  sky disc direction (`normalize(SunObjectPos - SunObjectTargetPos)`), plus a
  dedicated haze direction (`normalize(HazeObjectPos - HazeObjectTargetPos)`).
  The scalar curve `SunObjectMoon` swaps the disc texture and lighting role
  between Moon (`1.0`) and Sun (`0.0`) (`confirmed`):
  - Moon active (`1.0`): `00:00` - `06:28` (`0..388` min) and `20:03` - `23:59`
    (`1203..1439` min).
  - Sun active (`0.0`): `06:29` - `20:02` (`389..1202` min).
- **Direct and ambient lighting curves:** `SunColor` multiplied by
  `SunColorMult` drives `sunColor`; `HLTopColour` and `HLBottomColour` drive
  world hemispherical ambient (`skyColor`, `groundColor`); `AmbientColour`
  drives prop ambient (`ambColor`); `CarHLColourTop` and `CarHLColourBottom`
  drive vehicle hemispherical lighting (`confirmed`). Note that at midnight
  `SunColor` is cool moonlight `(0.094, 0.136, 0.268)` scaled by
  `SunColorMult = 0.15`, while `ShadowIntensity` drops from `+1.0` during
  daylight (`07:50` - `19:09`) through `0.0` (`19:10`) to `-1.0` at night
  (`19:40` - `07:22`), softening/suppressing shadows under moonlight
  (`confirmed`).

### 2.5 Curve groups in `TimeOfDayA.xml` (`110` curves)

| Group | Count | Representative curves |
| :--- | :---: | :--- |
| Sun / Moon light & disc | 15 | `SunPos`, `SunTargetPos`, `SunColor`, `SunColorMult`, `SunObjectPos`, `SunObjectTargetPos`, `SunObjectColour`, `SunObjectSize`, `SunObjectMoon`, `SunObjectAlpha`, `CubeSunObjectColour`, `CubeSunObjectSize`, `ShadowIntensity`, `SunRot` (0 keys), `SunObjectRot` (0 keys) |
| Sky atmosphere & stars | 18 | `SkyGain`, `AtmosphereTopColour`, `AtmosphereBottomColour`, `AtmosphereColourPower`, `AtmosphereClampPower`, `AtmosphereBottomClampPower`, `AtmosphereHazeColour`, `AtmosphereHazePower`, `AtmosphereHazeIntensity`, `AtmosphereHazeEllipticalScale`, `AtmosphereHazeAlpha`, `CubeAtmosphereHaze*` (4), `HazeObjectPos`, `HazeObjectTargetPos`, `HazeObjectRot` (0 keys), `StarFade` |
| Close lit clouds (2 layers) | 27 | `CloseCloudTopColour`, `CloseCloudBottomColour[Back]`, `CloseCloudBackColour`, `CloseCloud{Dense,Thin}Colour[Back]`, `CloseCloud{Dense,Thin}ColourIntensity`, `CloseCloud{Back,Top,Bottom}Power[Back]`, `CloseCloud{Back,Top,Bottom}Intensity[Back]`, `CloseCloud{Top,Bottom}MaskPower`, `CloseCloud{Top,Bottom,Front,Back}Alpha`, `CloseCloudAlphaCurve`, `CloseCloud{Front,Back}Revs` |
| Far high clouds (2 layers) | 14 | `FarCloud[Back]{Dense,Thin}Colour`, `FarCloudThinIntensity`, `FarCloud[Back]{Centre,Edge}Alpha`, `FarCloudAlphaPower`, `FarCloud[Back]Coverage`, `FarCloudBackSpeed{X,Z}` |
| World & sky fog | 10 | `FogColour`, `FogDensity`, `FogStartDistance`, `FogSunScatterColour`, `FogSunScatterPower`, `FogHeightFadeAmount`, `FogHeightFadeStart`, `FogHeightFadeEnd`, `FogSkyHeightFadeStart`, `FogSkyHeightFadeEnd` |
| Hemisphere & IBL | 8 | `AmbientColour`, `HLTopColour`, `HLBottomColour`, `CarHLColourTop`, `CarHLColourBottom`, `IBLAmbientScale`, `IBLDirectScaleEnvironment`, `IBLDirectScaleCar` |
| Post-processing, rays, lights, clock | 18 | `TimeSpeed`, `SwitchOnLights`, `DayNightPostProcess`, `DayColorGradeAmount`, `NightColorGradeAmount`, `VignetteAmount`, `LightRaysColour`, `LightRaysIntensity`, `Bloom{Scale,Cutoff,LowerGradient,UpperGradient,Persist}Multiplier`, `Desat{Amount,Luminosity,PostMod}Multiplier`, `ContrastMultiplier` |

## 3. Procedural real-time sky (`realtimesky.zip`)

The sky renders into the linear HDR scene buffer (encoded as `sqrt(|linear|)`
on output, see Section 5.1) using **6 ordered sub-passes** with depth writes
disabled and depth testing set to pass only sky pixels (empty depth / far
plane) (`confirmed`):

1. Atmosphere gradient dome + elliptical sun haze
2. Starfield point sprites (`Stars.bin`)
3. Sun / Moon textured billboard disc
4. Far high-altitude clouds (2 scrolling layers)
5. Close lit dome clouds (2 scrolling layers)
6. Sky horizon fog skirt

The same procedural sky also renders into the dynamic reflection cubemap using
the `*Small0.xds` cloud maps and `CubeAtmosphereHaze*` / `CubeSunObject*`
curves (`confirmed`).

### 3.1 `realtimesky.zip` texture inventory (`28` files)

| File(s) | Dimensions | Format | Mips | Role |
| :--- | :--- | :--- | :---: | :--- |
| `CloseCloudAlphaDensity{Front,Back}0.xds` | `2048 x 512` | DXN/BC5 (`fmt 49`) | 1 | Close cloud alpha & optical density (`*Small0.xds`: `256 x 64`) |
| `CloseCloudAmbient{Front,Back}0.xds` | `2048 x 512` | DXN/BC5 (`fmt 49`) | 1 | Close cloud thin/dense ambient factor (`*Small0.xds`: `256 x 64`) |
| `CloseCloudTopBottomAmbient{Front,Back}0.xds` | `2048 x 512` | DXN/BC5 (`fmt 49`) | 1 | Close cloud top-rim & under-lit scatter masks (`*Small0.xds`: `256 x 64`) |
| `FarCloudMap{Front,Back}0.xds` | `1024 x 1024` | DXN/BC5 (`fmt 49`) | 7 | Far cirrus/alto cloud density maps (`*Small0.xds`: `128 x 128`) |
| `FarCloudMask.xds` | `128 x 128` | DXN/BC5 (`fmt 49`) | 7 | Scrolling breakup mask sampled twice per far layer |
| `Moon0.xds` .. `Moon4.xds` | `256 x 256` | DXT5 (`fmt 20`) | 1 | Five lunar phase disc textures |
| `Sun.xds` | `128 x 128` | RGBA8 (`fmt 6`) | 1 | Solar disc + soft corona |
| `SkyDither.xds` | `128 x 128` | RGBA8 (`fmt 6`) | 1 | Screen-space sky gradient dithering noise |
| `CloudDefs.xml` | `1,004` bytes | XML | — | Defines 1 `cloudSet="base"` with `5.0 s` transition time linking the 4 cloud texture layers |
| `Stars.bin` | `145,536` bytes | Binary | — | `9,096` star records (Section 3.3) |

### 3.2 Atmosphere gradient dome + elliptical haze

Given normalized view direction `V = (Vx, Vy, Vz)` (with `+Y` up), sun/haze
direction `S`, and horizontal tangent-plane normal `T` orthogonal to `S` in the
horizon plane (`confirmed`):

```text
h_t      = pow(clamp((Vy - clamp_lo) / (clamp_hi - clamp_lo), 0, 1), AtmosphereColourPower)
base_rgb = lerp(AtmosphereBottomColour, AtmosphereTopColour, h_t)

haze_dot = clamp(dot(V, S), 0, 1)
         * clamp(1.0 + (EllipticalScale - 1.0) * clamp(dot(V, T), 0, 1), 0, 1)
haze_t   = AtmosphereHazeIntensity * pow(haze_dot, AtmosphereHazePower)

lin_rgb  = clamp(lerp(base_rgb, AtmosphereHazeColour, haze_t), 0, 1) * SkyGain
out_rgb  = sqrt(abs(lin_rgb)) + (DitherMap(screen_uv) - 0.5) * dither_scale
out_a    = 1.0
```

`clamp_lo` and `clamp_hi` come from `AtmosphereBottomClampPower` and
`AtmosphereClampPower` (`0.06` and `0.50` in `TimeOfDayA.xml`).

### 3.3 `Stars.bin` binary format and starfield shader

`Stars.bin` is `145,536` bytes with **no file header**: exactly **`9,096`**
consecutive 16-byte big-endian `float4` records `(x, y, z, w)` (matching the
9,096 stars of the Yale Bright Star Catalog) (`confirmed`):

- `(x, y, z)`: unit direction vector on the celestial sphere (`sqrt(x^2 + y^2 +
  z^2) == 1.0000` verified across all `9,096 / 9,096` records).
- `w`: normalized visual brightness sorted monotonically in `[0.0, 1.0]`.

Each star renders as a small point sprite positioned at camera + `far_dist *
(x, y, z)` (with optional sidereal sky rotation) (`confirmed`):

```text
star_rgb   = (1.0, 1.0, 1.0)
star_alpha = StarFade * pow(clamp((w - 0.25) / (0.97 - 0.25), 0, 1), 7.0)
```

Exact runtime constants (`confirmed`): `StarPowers = (0.25, 0.97, 7.0,
StarFade)` (only `.w` is updated per frame from the `StarFade` TOD curve).
Stars render in the main scene pass only (skipped in cubemap passes) as
`D3DPT_POINTLIST` with default `1.0 px` point size at native 720p (no `oPts`
export and no `D3DRS_POINTSIZE` override). Sidereal rotation advances on
**real-time `dt`** at **`0.03 deg/real-second`** (`108 deg/real-hour`, one
full revolution per `12,000` real seconds) around the fixed horizontal XZ axis
`(cos 10 deg, 0, sin 10 deg) = (0.984808, 0, 0.173648)` (`az = 10 deg`,
`zen = 90 deg`).

`StarFade` is `1.0` from `20:58` to `06:02` and fades smoothly to `0.0` during
civil twilight (`06:02` - `07:18` and `20:02` - `20:58`) (`confirmed`).

### 3.4 Sun and Moon disc

A camera-facing billboard quad is placed along `SunObjectDir =
normalize(SunObjectPos - SunObjectTargetPos)` and scaled by `SunObjectSize`
(clamped/remapped with `TrackSettings.xml` `SunSize min="10" max="20"`). It
samples `Sun.xds` when `SunObjectMoon < 0.5` or **`Moon0.xds`** when
`SunObjectMoon >= 0.5` (`confirmed` negative finding: `Moon1.xds` through
`Moon4.xds` in `realtimesky.zip` are never loaded or bound in retail Forza
Horizon; the loader hardcodes index `0` and the dusk phase-advance expression
was constant-folded to `0` with `NUM_MOON_PHASES = 1`), outputting
(`confirmed`):

```text
out_rgb = sqrt(abs(tex.rgb * SunObjectColour.rgb))
out_a   = tex.a * SunObjectAlpha
```

Blended over the sky dome and stars with standard alpha blending (`SRC_ALPHA`,
`INV_SRC_ALPHA`).

### 3.5 Far high-altitude clouds (2 layers)

Two scrolling sky-plane layers (`Front` and `Back`, default speed `(9.0, 9.0)`
when TOD curves are absent; Colorado `TimeOfDayA.xml` supplies
`FarCloudBackSpeedX/Z`) advance on **real-time `dt` (seconds)** using divisor
**`1 / 3600`** (`confirmed`, UV cycles per real hour). Each layer maintains
three wrapped `[0, 1)` UV offsets:

- density map (`FarCloudMap{Front,Back}`): `uv * 5.0 + uv_diff`, advancing by
  `speed * 0.4 * dt_real / 3600`;
- mask tap 1 (`FarCloudMask`): `uv * 1.01 + uv_m1`, advancing by
  `speed * dt_real / 3600`;
- mask tap 2 (`FarCloudMask`): `uv * 3.20 + uv_m2`, advancing by
  `speed * dt_real / 3600`.

The pixel shader **averages** the two mask taps (`confirmed`, not multiplied)
with no `SkyGain` multiplier:

```text
for each layer L in {Back, Front}:
  m         = 0.5 * (mask_tap1 + mask_tap2)
  raw       = cloud_map_L.r * m
  density_L = clamp((raw - (1.0 - coverage_L)) * sharpness_L, 0, 1)
  alpha_L   = pow(density_L, FarCloudAlphaPower) * lerp(edge_alpha_L, centre_alpha_L, horizon_t)
  col_L     = lerp(ThinColour_L * FarCloudThinIntensity, DenseColour_L, density_L)

final_rgb = lerp(col_Back, col_Front, alpha_Front)
final_a   = alpha_Front + alpha_Back * (1.0 - alpha_Front)
out_rgb   = sqrt(abs(final_rgb))
```

### 3.6 Close lit clouds (2 layers)

Two rotating dome bands (`Front` and `Back`, `CloseCloudFrontRevs = 2.0` and
`CloseCloudBackRevs = -1.2686`) integrate **real-time `dt` (seconds)** with
divisor **`1 / 3600`** (**revolutions per real hour**, independent of
`TimeSpeed`, `confirmed`). Initial revolution phases are **Front = `0.5`** and
**Back = `0.0`**:

```text
phase_L = wrap_0_to_1(phase_L + (CloseCloudRevs_L / 3600.0) * dt_real)
u_L     = (1.0 - v_u) * UVScales.x + phase_L
```

At Colorado defaults (`+2.0`, `-1.2686`), front completes one revolution every
`30.0` real minutes and back counter-rotates once every `47.3` real minutes.
Each layer samples three two-channel maps: `AlphaDensityMap` (`alpha`,
`density`), `AmbientMap` (`amb`), and `TopBottomAmbientMap` (`top_mask`,
`bottom_mask`) (`confirmed`):

```text
sun_dot = clamp(dot(V, SunObjectDir), 0, 1)
for each layer L in {Back, Front}:
  base_L  = lerp(DenseAmbientLight_L, ThinAmbientLight_L, amb_L)
  back_L  = BackLight * pow(sun_dot, back_pow) * (1.0 - density_L)
  top_L   = TopLight * pow(sun_dot, top_pow) * pow(top_mask_L, top_mask_pow)
  bot_L   = BottomLight_L * pow(sun_dot, bot_pow_L) * pow(bottom_mask_L, bot_mask_pow)
  lit_L   = base_L + back_L + top_L + bot_L
  a_L     = alpha_L * layer_alpha_L

comp_rgb = lerp(lit_Back, lit_Front, a_Front)
comp_a   = (a_Front + a_Back * (1.0 - a_Front)) * horizon_fade(Vy)
out_rgb  = sqrt(abs(comp_rgb))
```

`horizon_fade(Vy)` smoothly fades close clouds out near the horizon using
`CloseCloudTopAlpha`, `CloseCloudBottomAlpha`, and `CloseCloudAlphaCurve`.

### 3.7 Sky horizon fog skirt

Drawn last in the sky sequence to blend the lower sky dome seamlessly into the
distant world fog (`confirmed`):

```text
t       = clamp((Vy - sky_fog_start) / (sky_fog_end - sky_fog_start), 0, 1)
fog_a   = (1.0 - t * t * (3.0 - 2.0 * t)) * sky_fog_density
scatter = pow(clamp(dot(V, SunDir), 0, 1), FogSunScatterPower)
fog_rgb = lerp(FogColour, FogSunScatterColour, scatter) * sky_fog_gain
out_rgb = sqrt(abs(fog_rgb))
out_a   = fog_a
```

## 4. World atmospheric fog (distance + height + sun scatter)

All opaque and alpha-blended world shaders compute atmospheric fog per vertex
in the vertex shader (`WORLD_FOG_VS`) and pass `(fog_inscatter.rgb,
transmittance)` to the pixel shader (`confirmed`):

```text
view_vec = world_pos - cam_pos
dist     = length(view_vec)
view_dir = view_vec / dist

# Exponential distance fog past FogStartDistance
# Exact CPU multiplier: fog_density_scale = FogDensity * zone_density * 0.01 (confirmed)
t_dist   = exp2(-max(0.0, dist - fog_start) * FogDensity * zone_density * 0.01)
fog_dist = 1.0 - t_dist

# Smoothstep altitude attenuation (reduces fog on high mountain peaks)
h_u      = clamp((world_pos.y - height_start) / (height_end - height_start), 0, 1)
h_smooth = h_u * h_u * (3.0 - 2.0 * h_u)
fog_amt  = fog_dist * (1.0 - h_smooth * height_fade_amount)

# Distance-ramped Mie-like sun in-scattering
sc_dist  = clamp((dist - scatter_start) / scatter_rampup, 0, 1)
sc_ang   = pow(clamp(dot(view_dir, sun_dir), 0, 1), scatter_power)
fog_col  = lerp(FogColour, FogSunScatterColour, sc_dist * sc_ang)

fog_out_rgb = fog_amt * fog_col
fog_out_w   = 1.0 - fog_amt
```

In the pixel shader, fog is applied in linear HDR space right before the
square-root scene encode (`confirmed`):

```text
lit_fogged = lit_linear * fog_out_w + fog_out_rgb
```

Baseline Colorado `TimeOfDayA.xml` height parameters: `FogHeightFadeStart =
200.0 m`, `FogHeightFadeEnd = 4000.0 m`, `FogHeightFadeAmount = 0.90`,
`FogStartDistance = 700.0 m` (night) varying by TOD, `FogSunScatterPower =
5.0` (`confirmed`). Active `PostProcessingZones_Safe.xml` zones multiply or
blend fog density, colour, start distance, and scatter ramp-up
(`SunScatterStartDistance` `0..5000 m`, `SunScatterRampupDistance`
`2000..40000 m`) from `dynamicpost.zip/Tracks/Colorado/Fog_Templates.xml`
(`confirmed`).

## 5. HDR encoding and post-processing pipeline (closes Q42)

### 5.1 Square-root HDR buffer convention

On the Xbox 360 (`10:10:10` `7e3` EDRAM scene buffer), every world, vehicle,
sky, and particle shader writes `sqrt(abs(linear_rgb))` to the colour target.
Every post-processing pass that reads the scene or bloom buffer **squares**
the sampled RGB (`c * c`) to recover linear HDR radiance before filtering,
summing, or tone mapping, and writes `sqrt(abs(out))` back out when storing an
intermediate target (`confirmed`). A modern engine using a `RGBA16F` or
`R11G11B10F` linear HDR render target operates directly in linear radiance and
omits the intermediate `sqrt`/square round-trips; only the final display gamma
encode (`sqrt` or sRGB OETF) is needed at the end of Section 5.5.

### 5.2 Auto-exposure: luminance reduction, temporal adaptation, and 4-key EV curve

Auto-exposure runs in two stages (`confirmed`):

1. **Spatially weighted luminance reduction + temporal adaptation:**
   Downsamples the linear HDR scene over a `16 x 16` (`256`-tap) grid using
   Rec. 709 luminance weights `(0.2125, 0.7154, 0.0721)` and a smooth radial
   centre-weighting window (`tonemapWeightRange`, smoothstep `3 - 2*t`
   emphasizing the road ahead of the camera). The resulting frame average
   luminance `L_frame` blends toward the previous adapted luminance `L_prev`:

```text
L_adapted = L_frame                                             (when reset != 0)
L_adapted = L_prev + (L_frame - L_prev) * previousFrameAmount   (normal frames)
```

   Adaptation rate is governed by `ToneMapeDelay = 0.075` in
   `TrackSettings.xml` / `TimeOfDay.xml` (`confirmed`).

2. **4-key piecewise-linear EV lookup:**
   Evaluated in the bloom bright-pass and final composite vertex shaders from
   the 1x1 adapted luminance texture `L = L_adapted` and a 4-key table
   `K = (Key_ExtraDark, Key_Dark, Key_Light, Key_ExtraLight)` mapped to
   `E = (Exp_ExtraDark, Exp_Dark, Exp_Light, Exp_ExtraLight)`:

```text
# Locate bracketing segment [K_i, K_{i+1}] containing L (clamped to [K_0, K_3])
t          = clamp((L - K_i) / (K_{i+1} - K_i), 0, 1)
ev_curve   = E_i + t * (E_{i+1} - E_i)
ev_total   = clamp(ev_curve + filmic_exposure + ExposureBias, ev_min, ev_max)
exposure   = exp2(ev_total)
```

Colorado `TrackSettings.xml` defines separate exterior and cockpit tables
(`CameraExposureRange = [-2.0, 6.0]`, base `filmicTone.exposure = 0.31`)
(`confirmed`):

| Camera mode | `Key_ExtraDark` | `Key_Dark` | `Key_Light` | `Key_ExtraLight` | `Exp_ExtraDark` | `Exp_Dark` | `Exp_Light` | `Exp_ExtraLight` |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| Exterior (`ToneMapAdaptiveExposure`) | `0.0` | `4.0` | `13.0` | `65.0` | `+1.300` | `+0.437` | `+0.001` | `-0.800` |
| Cockpit (`ToneMapCockpitExposure`) | `0.0` | `9.0` | `50.0` | `65.0` | `+1.300` | `-0.400` | `-0.400` | `-0.800` |

Note the cockpit table holds `-0.400 EV` across `[9.0, 50.0]` so the dark
dashboard interior does not over-expose the sunlit windshield.

### 5.3 Bloom: bright-pass, temporal persistence, 5-level blur pyramid, and combine

1. **Bright-pass + temporal persistence:** operates on linear exposed scene
   radiance `C_exp = C_scene * exp2(ev_total)` (`confirmed`):

```text
lum        = dot(C_exp, (0.2125, 0.7154, 0.0721))
mapped_lum = max(lower_grad * lum, upper_grad * (lum - cutoff) + lower_grad * cutoff)
bright     = C_exp * (mapped_lum / max(lum, eps)) - cutoff_rgb
bloom_0    = max(0.0, bright + bloom_prev * bloom_persist) * bloom_scale
```

   Effective parameters multiply the zone template (`Bloom_Templates.xml`,
   base `TrackSettings.xml`: `cutoff = 1.0`, `scale = 1.0`, `persist = 0.001`,
   `lowerGradient = 1.0`, `upperGradient = 1.0`) by the TOD multiplier curves
   (`BloomCutoffMultiplier`, `BloomScaleMultiplier`,
   `BloomLowerGradientMultiplier`, `BloomUpperGradientMultiplier`,
   `BloomPersistMultiplier`) (`confirmed`).
2. **Separable Gaussian blur pyramid:** builds `5` downsampled mip levels
   (`layer0..layer4`) using separable 7-tap and 13-tap Gaussian blur passes in
   linear HDR space (`confirmed`).
3. **5-level weighted bloom combine:** sums all `5` linear mip levels using
   zone weights `Weight0..Weight4`:

```text
C_bloom = sum_{k=0}^{4} (bloom_mip_k * Weight_k)
```

   (`confirmed`; `Bloom_Templates.xml` specifies per-region weights such as
   `Reservoir`: `0.295, 0.395, 0.473, 0.596, 0.662` and `Foothills`: `1.4, 1.2,
   1.7, 1.8, 2.6`).

### 5.4 Screen-space sun light rays

Enabled via `<lightrays enabled="1" reducedRes="1" sunAnglePower="1.0"
intensity="0.5" lengthScale="0.5" depthMultiplier="90.0"/>` in `TimeOfDay.xml`
and driven by `LightRaysColour` and `LightRaysIntensity` in `TimeOfDayA.xml`
(peaking at `0.75` during sunrise `07:22` - `09:34` and sunset `16:00` -
`19:00`, dropping to `0.0` at noon, and `0.50` for moonlit nights)
(`confirmed`):

- **Pass 1 (occlusion radial blur):** marches `8` taps per pixel from pixel UV
  toward projected screen-space sun position `lightRaySunPos.xy`, reading scene
  depth `d` and accumulating `clamp(1.0 - d * depthMultiplier, 0, 1) / 8.0`
  (sky = `1.0`, foreground geometry = `0.0`).
- **Pass 2 (second radial blur + additive composite):** marches another `8`
  taps over the Pass 1 buffer (`8 x 8 = 64` effective radial samples), scales
  by radial distance falloff `clamp(1.0 - dist_uv / max_radius, 0, 1) *
  intensity / 8.0`, and adds `ray * LightRaysColour.rgb` into the linear scene
  before final tone mapping (`confirmed`).

### 5.5 Final composite order (answers engine question Q42)

Every pixel of the final composite pass executes in this **exact** order
(`confirmed`):

1. **Linear scene + bloom sum:**
   ```text
   C_lin = C_scene_linear + C_bloom_linear
   ```
   (With optional DoF or motion-blur variants blending depth-of-field mip layers
   or velocity-blurred scene taps into `C_scene_linear` before this sum.)
2. **Exposure and Uncharted 2 / John Hable filmic tone mapping:**
   ```text
   x    = C_lin * exp2(ev_total)
   F(v) = ((v * (A * v + C * B) + D * E) / (v * (A * v + B) + D * F)) - (E / F)
   C_tm = F(x) / F(W)
   ```
   where the 7 curve parameters are linearly interpolated between the day and
   night presets in `TrackSettings.xml` by `DayNightPostProcess` (`0.0` = day
   `07:50` - `19:02`, `1.0` = night `20:06` - `06:50`) (`confirmed`):

   | Symbol | Parameter | Day (`TrackSettings.xml`) | Night (`TrackSettings.xml`) |
   | :---: | :--- | :---: | :---: |
   | `A` | `shoulderStrength` | `0.700` | `0.230` |
   | `B` | `linearStrength` | `0.038` | `0.100` |
   | `C` | `linearAngle` | `0.634` | `0.334` |
   | `D` | `toeStrength` | `0.220` | `0.320` |
   | `E` | `toeNumerator` | `0.003` | `0.003` |
   | `F` | `toeDenominator` | `0.107` | `0.107` |
   | `W` | `white` | `1.000` | `11.000` |

3. **16x16x16 3D colour-grading volume LUT:**
   When `colorGradingEnable > 0`, sample the active 3D LUT with trilinear
   filtering at texel-center coordinates:
   ```text
   lut_uvw = clamp(C_tm, 0, 1) * (15.0 / 16.0) + (1.0 / 32.0)
   C_lut   = sample3D(LUT, lut_uvw)
   ```
   The active 16x16x16 LUT is built/blended on the CPU from the current zone's
   day and night `.dds` LUTs in `dynamicpost.zip/ColourGradingMaps/` (or
   fallback `ColorGradingLookup[_Night].dds`) weighted by the TOD curves
   `DayColorGradeAmount` (active `08:34` - `18:06`, peaking `1.0` across
   `10:22` - `17:06`) and `NightColorGradeAmount` (active `18:54` - `07:46`,
   peaking `1.0` across `20:02` - `06:46`), fading to the identity LUT during
   golden hour when both curves are `0.0` (`confirmed`).
4. **Rotated elliptical vignette (when active):**
   Evaluated in gamma-2 (`sqrt`) space using the 2x2 rotated/scaled transform
   `vignetteTransform`, offset `vignettePosOffset`, radial power
   `vignettePower`, and `vignetteColor` (interpolating top/bottom zone
   templates scaled by `VignetteAmount`):
   ```text
   p        = vignetteTransform * (screen_uv + vignettePosOffset)
   vig_a    = clamp(pow(dot(p, p), vignettePower), 0, 1) * vignetteColor.a
   c_g2     = sqrt(abs(C_lut))
   target   = clamp(c_g2 - 1.0 + vignetteColor.rgb, 0, 1)
   c_vig_g2 = lerp(c_g2, target, vig_a)
   C_vig    = c_vig_g2 * c_vig_g2
   ```
   Note that `vignetteColor.rgb = (0, 0, 0)` darkens edges toward black, while
   a sky-tinted top vignette such as `Redrock` `(0.50, 0.81, 0.99)` applies a
   subtractive colour tint (`confirmed`).
5. **3x4 `colorTransform` matrix (desaturation, post-tint, brightness, contrast):**
   ```text
   C_mat = clamp(colorTransform * float4(C_vig, 1.0), 0, 1)
   ```
   Encodes `DesaturateAmount` (`0.90` baseline), `DesatLuminosity`
   `(0.2125, 0.7154, 0.0721)`, `DesatPostMod` `(1.04, 1.02, 1.00)`,
   `Brightness`, and `Contrast` from `TrackSettings.xml` /
   `ColorSettings_Templates.xml` multiplied by the TOD curves (`confirmed`).
6. **Display gamma encode:**
   ```text
   out_rgb = sqrt(C_mat)
   out_a   = 1.0
   ```
   (A modern PC renderer may convert `C_mat` with the standard sRGB transfer
   function or `pow(C_mat, 1 / 2.2)` when presenting to an sRGB swapchain;
   note the original console shader uses exact `sqrt` = gamma `2.0`,
   `confirmed`.)

### 5.6 Dynamic post-processing zones (`PostProcessingZones_Safe.xml`)

`PostProcessingZones_Safe.xml` partitions Colorado into `16` named regions
(`152` 2D triangles in world XZ; see [VFX_AND_PARTICLES.md](VFX_AND_PARTICLES.md)
for triangle geometry). Each zone selects:

- `ColorGradingMap` (day LUT in `dynamicpost.zip/ColourGradingMaps/`) and
  `ColorGradingMapNight` (night LUT, predominantly `RedRockNight.dds`).
- `BloomTemplate`, `ColorSettings`, `Fog`, `VignetteTop`, and `VignetteBottom`
  referencing `dynamicpost.zip/Tracks/Colorado/*_Templates.xml`.
- `LerpTime` (`15.0` to `30.0 s`): finite-duration **cubic Hermite smoothstep**
  `w = u^2 * (3 - 2*u)` (`u = clamp(timer / LerpTime, 0, 1)`) transition when
  entering a zone (`confirmed`). On mid-blend reversal, progress is preserved
  via `timer = (1 - u_old) * newLerpTime`.
- **Out-of-polygon fallback (`confirmed`)**: when the camera XZ lies outside
  all `152` triangles, the zone query returns sentinel `-1` (never nearest
  polygon). Exiting a zone into `-1` transitions over the **exiting zone's
  `LerpTime`** (snapping on startup when `prevZone == -1`). Sentinel `-1`
  resolves to identity fog multipliers (`1.0` colours/scalars,
  `SunScatterStartDistance = 2000.0`, `SunScatterRampupDistance = 2000.0`) and
  the base `TrackSettings.xml` post/bloom/vignette/`ColorGradingLookup[_Night].dds`
  defaults.

## 6. Night world lighting: `Light_Map`, emissive props, and street-light glows

Three coordinated mechanisms illuminate Colorado after dusk, all driven by
`SwitchOnLights` (`0.0` during daylight `08:02` - `18:50`, ramping smoothly to
`1.0` by `19:34`, holding `1.0` through the night, and ramping down `07:40` -
`08:02`) (`confirmed`):

1. **Baked night `Light_Map` (sampler slot 7 on `_LM` track/prop effects):**
   `Light_Map` textures are sRGB DXT1 atlases sampled at the lightmap UV
   (`TEXCOORD1` or unscaled `TEXCOORD2` on `_FU` / `H_ROAD` variants), storing
   warm night spill (streetlamp pools, festival glow, lit building facades).
   World pixel shaders add
   `Light_Map.rgb * max(EmissiveSwitchOnThreshold.y, c3.w)` into the **diffuse
   irradiance sum before multiplying by blended albedo** (and before fog and
   `sqrt`, `confirmed`; see [WORLD_MATERIALS.md](../formats/WORLD_MATERIALS.md)).
   During full daylight `EmissiveSwitchOnThreshold.y == 0.0`, so `Light_Map`
   contributes zero unless a material's constant `c3.w > 0` forces always-on
   interior or sign illumination. All-zero `Light_Map` slots (`9,661 / 17,386`)
   and missing/unbundled type-1 slots (which bind a solid black fallback) add
   zero at all hours.
2. **Staggered emissive building/prop windows (`EmissiveMapSampler`, slot 3):**
   Prop shaders with an emissive map compare the global `SwitchOnLights` ramp
   (`EmissiveSwitchOnThreshold.x`) against a per-instance threshold stored in
   `ModelData.x`:
   ```text
   lit_flag  = 1.0  when EmissiveSwitchOnThreshold.x >= ModelData.x, else 0.0
   emissive  = EmissiveMap.rgb * lit_flag * EmissiveSwitchOnThreshold.z
   ```
   Because each building instance carries a distinct `ModelData.x` in `(0, 1)`,
   windows and signs across towns switch on and off gradually over the
   `18:50` - `19:34` dusk and `07:40` - `08:02` dawn windows instead of all on
   one frame (`confirmed`).
3. **Street-light and lamp-post glow sprites:**
   World street lights and festival lamps render camera-aligned glow billboards
   (`GLOW_SPRITE_VS` / `GLOW_SPRITE_PS`) that perform the same per-lamp
   threshold test (`SwitchOnLights >= per_lamp_threshold`), modulate intensity
   by view-direction cone falloff (`abs(dot(view_dir, lamp_dir))` via
   `LookFadeValues`), sample `g_TextureSampler` multiplied by a 1D colour ramp
   (`g_GradientSampler`), discard low-alpha fragments, and write into the HDR
   scene buffer (additive when `IsNotAdditive == 0`, or alpha-blended with
   `sqrt` encode when `IsNotAdditive != 0`) (`confirmed`).

## 7. Rates and timing

- **TOD clock & curve evaluation:** updated once per frame using real `dt`
  (paused during pause menus and fixed-TOD events; clamped on target-TOD
  transitions).
- **Auto-exposure adaptation:** updated once per frame with `ToneMapeDelay =
  0.075` (instant snap on camera cut or teleport when `tonemapReset != 0`).
- **Cloud drift:** close clouds rotate continuously at `CloseCloudFrontRevs` /
  `CloseCloudBackRevs`; far clouds scroll at `FarCloudBackSpeedX/Z`; `CloudDefs.xml`
  layer blends run over `5.0 s`.
- **Post-processing zone blend:** interpolated over the entered zone's
  `LerpTime` (`15..30 s`) in real time.

## 8. Confirmed runtime constants and luminance parity contract

All six previously open runtime constants in this specification are now
**confirmed** directly from the retail executable and embedded shaders:

1. **Auto-exposure adaptation (`ToneMapeDelay = 0.075`) & `tonemapWeightRange`**:
   - **Zero CPU conversion**: `ToneMapeDelay = 0.075` is uploaded verbatim to
     `previousFrameAmount` with no `dt` scaling. In
     `MultiSampleAndAccumulate`, **`0.075` is the current-frame weight**
     (`L_adapt = 0.925 * L_prev + 0.075 * L_curr`, snapping to `L_curr` when
     `tonemapReset != 0`). At `30 fps`, this is a linear-space exponential
     time constant `tau = -1 / (30 * ln(1 - 0.075)) = 0.42725 s`; for
     arbitrary frame times, match retail with
     `alpha(dt) = 1 - (1 - 0.075)^(30 * dt)`.
   - **`tonemapWeightRange` is a 1D vertical band** across 16 vertical taps
     along `u = 0.5` on the `64 x 32` downsampled buffer (`d_i = 0.5 - |v_i -
     0.5|`, cubic Hermite over `[inner, outer]`):
     - **Exterior cameras**: `(0.0, 0.0)` -> uniform weight `1.0` across all
       16 taps.
     - **Cockpit camera**: `(0.25, 0.40)` -> weight `0.0` in top 25% (roof)
       and bottom 25% (dashboard), smooth ramp over `[0.25, 0.40]` and
       `[0.60, 0.75]`, weight `1.0` across the central 20% windshield band.
   - **Reduction chain & HDR clamp**:
     - The `2_10_10_10` UNORM scene resolve with exponent bias `-2` clamps
       scene linear HDR radiance at **`16.0`** (`sat(sqrt(C_lin) / 4)`).
     - Downsample passes run two 16-tap linear-average stages
       (`DownSample16XGammaCorrect`), one 4-tap **`sqrt`-space** average stage
       (`DownSampleBiased`, lowering high-contrast sky/horizon averages by
       Jensen's inequality), and the 16-tap linear arithmetic Rec.709
       luminance accumulation `(0.2125, 0.7154, 0.0721)` (not log-luminance).
     - XML exposure curve keys `(0, 4, 13, 65)` are scaled by exact **`1 / 255`**
       (`0.0, 0.015686, 0.050980, 0.254902`).

2. **Daytime / Dusk / Night luminance parity checklist (resolving `Q110`)**:
   To match retail Xbox 360 luminance across Noon, Dusk, and Night (eliminating
   the `-10%` to `-15%` dark ground / brighter sky gap):
   - **World ambient**: terrain uses pure `lerp(HLBottomColour, HLTopColour,
     0.5 + 0.5 * N_y)`; props use `ambColor = 0.7 * HLTopColour + 0.3 *
     HLBottomColour`. Never mix `AmbientColour` (`0.016`) into world or prop
     hemisphere ambient, and do not multiply `HLTopColour`/`HLBottomColour` by
     `IBLAmbientScale`.
   - **Shadows**: attenuate **only direct sun** (`sunColor * NdotL * shadow`),
     never dimming hemisphere ambient inside shadow.
   - **Post-FX**: retail has **no SSAO and no SSCS**; keep them disabled for
     parity checks.
   - **Fog**: use exact `fog_density_scale = FogDensity * zone_density * 0.01`
     (not `0.015`).
   - **Auto-exposure**: match uniform exterior weighting / cockpit `(0.25,
     0.40)` vertical band, `16.0` radiance clamp, `sqrt`-space downsample
     stage, `1 / 255` key scale, and linear-space EMA (`tau = 0.427 s`).
   - **Vignettes**: apply `vignetteColor.a` directly without multiplying by
     `max_intensity - min_intensity` (zones such as `Reservoir` and `Redrock`
     author `MinIntensity = MaxIntensity = 1.0`), and do not add a synthetic
     fallback corner darkening vignette when paired vignette is disabled.

| Item | Status | Confirmed retail rule |
| :--- | :--- | :--- |
| `StarPowers`, point size & sidereal rotation | **Confirmed** | `(0.25, 0.97, 7.0, StarFade)`, `1.0 px` at 720p, `0.03 deg/real-s` around `(cos 10 deg, 0, sin 10 deg)` |
| `CloseCloud*Revs` & `FarCloud*Speed*` | **Confirmed** | Real-time `dt`, divisor `1 / 3600` (rev/UV cycles per real hour); close init phases Front `0.5`, Back `0.0`; far mask taps averaged `0.5 * (m1 + m2)` |
| `Moon0..4.xds` lunar phase selection | **Confirmed** | Always `Moon0.xds` (`NUM_MOON_PHASES = 1` constant-folded; `Moon1..4.xds` unused) |
| `ToneMapeDelay` & `tonemapWeightRange` | **Confirmed** | `0.075` verbatim as current-frame weight (`tau = 0.42725 s`); 1D vertical band `(0.0, 0.0)` exterior, `(0.25, 0.40)` cockpit |
| `fog_density_scale` unit multiplier | **Confirmed** | Exact **`0.01`**: `exp2(-max(d - FogStart, 0) * FogDensity * zone_density * 0.01)` |
| `PostProcessingZones_Safe.xml` out-of-polygon fallback | **Confirmed** | Returns `-1` (never nearest polygon), Hermite smoothstep using exiting zone's `LerpTime`, resolves to identity fog (`1.0`) + `TrackSettings.xml` defaults |

## 9. Tolerances and verification tests

### 9.1 Acceptance tolerances

- **24-hour cycle timing:** full unpaused free-roam cycle completes in
  `1,827.9 s ± 1.0 s` (`30.46` real minutes), with night (`19:30` - `06:30`)
  lasting `180.0 s ± 0.5 s`.
- **Sun/Moon swap and twilight gates:** exact minute boundaries — Moon active
  on `[0, 388]` and `[1203, 1439]`; Sun active on `[389, 1202]`; `SwitchOnLights`
  starts rising at `18:50` (`1130` min) and reaches `0.0` by `08:02` (`482` min).
- **Post-processing order:** bloom is added in linear HDR **before** filmic
  tone mapping; LUT lookup operates on `[0, 1]` tone-mapped values with
  `15/16` scale + `1/32` offset; identity LUT (`ColorGradingLookup.dds`)
  reproduces tone-mapped output within `±1 / 255` per channel.
- **Auto-exposure stability:** no oscillation on static scenes; cockpit view
  remains at `-0.40 EV` under daylight luminance (`9..50`) without blowing out
  the sky through the windshield.

### 9.2 Verification tests

1. **Disc asset & XML census:** verify `TimeOfDayA.xml` (`110` curves),
   `TimeOfDayB.xml` (`88` curves), `TimeOfDayNeutral.xml` (`77` curves),
   `realtimesky.zip` (`28` files), `Stars.bin` (`145,536` bytes = `9,096` unit
   vectors with monotonic `w` in `[0, 1]`), `PostProcessingZones_Safe.xml`
   (`16` zones, `152` triangles), and `dynamicpost.zip` (`22` 16,512-byte LUTs).
2. **24-hour sweep test:** step `tod_sec` from `0` to `86400` in 1-minute steps
   and confirm: (a) integrated real duration equals `1,827.9 s`; (b) `Stars.bin`
   fades out between `06:02` and `07:18` and returns between `20:02` and
   `20:58`; (c) `SunObjectMoon` flips cleanly at `06:29` and `20:03`; (d)
   `DayColorGradeAmount` and `NightColorGradeAmount` both drop to `0.0` during
   golden hour (`07:46` - `08:34` and `18:06` - `18:54`).
3. **Filmic + LUT + bloom order check:** feed a synthetic linear HDR ramp
   `[0, 10]` with a bright `8.0` highlight into the post pipeline and verify
   that (a) bloom halation extends smoothly across the highlight boundary, (b)
   highlights compress monotonically to `1.0` at `x = W` under both Day
   (`W = 1.0`) and Night (`W = 11.0`) filmic presets, and (c) swapping in
   `ColorGradingLookup_Night.dds` shifts neutral mid-greys toward cool blue.
4. **Night world lighting check:** render a Colorado town scene at `13:00` and
   `22:00` and confirm that `Light_Map` and `EmissiveMap` contribute `0` at
   `13:00`, staggered building windows and street-light glow sprites turn on
   progressively across `18:50` - `19:34`, and sky/world fog colours match at
   the horizon seam.
