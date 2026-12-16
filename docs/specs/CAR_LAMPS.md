# Car lamps and cockpit animation

Clean-room specification of vehicle exterior lighting (brake, tail, reverse,
indicator, headlamp, daytime running, side-marker, fog, and number-plate
lamps), lamp glow sprites, projected road headlight beams, and cockpit
instrument animation (steering wheel, analog and digital gauges, gauge
backlighting, and mirrors).

Every rule states its evidence and confidence (`confirmed`, `probable`, or
`guess`). Quantitative disc counts exclude the unreleased DLC package
(`4D5309C900000729`) and cover the 240 official cars (`176` base + `64`
DLC-only).

## 1. Scope and data inputs

An engine reads all vehicle lighting and cockpit animation data from the
player's disc files:

| File | Role |
| :--- | :--- |
| Exterior `.carbin` (kind 5) | Emissive and passive lamp sub-sections (technique names); header lamp-point array (`32` bytes per point, `3,299` points across `240 / 240` official cars). |
| Cockpit `.carbin` | Animated `steering_wheel` (`222` cars), gauge needle pose parts (`_min`, `_mid`, `_max` for `tach` `209`, `speed` `204`, `fuel` `182`, `boost` `27`, `power` `2`), mirror surfaces (`mirrorL` `225`, `mirrorR` `210`), and emissive/digital gauge sub-sections. |
| `Shared/ShaderSettings/Normal.xml` | Global default colour and specular constants for every car shader technique. |
| Per-car `ShaderSettings.xml` | Optional per-vehicle overrides of emissive lamp colours and gauge emissive intensity (`176 / 176` base cars carry overrides). |
| `Shared/GlobalCarAttribs.xml` | Global cockpit animation scalars (`SteeringWheelAngleScale = 0.75`, `DriverHeadAngleScale = 0.40`). |
| `media/carlights/headlight_glow_1.xds` .. `headlight_glow_7.xds` | `128 x 128` 32-bit RGBA (`7` mip levels) additive glow sprite textures. |
| `media/carlights/headlight_beam_dip.xds` | `256 x 128` 32-bit RGBA (`1` mip level) projected low-beam headlight cookie texture. |

## 2. Lamp activation rules

Each vehicle maintains ten logical lighting channels updated every simulation
step and forwarded to the renderer as three pixel-shader four-component vectors
plus a 16-bit lamp-state bitfield (`confirmed` from simulation and render-sync
analysis).

### 2.1 Brake lamps

- **Input**: both the processed brake command and the driver service-brake
  pedal input (the brake channel of the vehicle input state). Handbrake input
  is evaluated independently for cockpit animation (against a `0.1` threshold)
  and **does not** activate brake lamps (`confirmed`).
- **Threshold**: strictly greater than `0.0` on **both** the processed brake
  command and the driver service-brake input (`brake_cmd > 0.0` and
  `brake_pedal > 0.0`). When satisfied, the brake-lamp amount is `1.0`;
  otherwise `0.0` (`confirmed`).
- **AI anti-flicker hold**: for non-player AI/traffic vehicles, a rising edge
  from `0` to `1` latches a `15`-tick minimum hold counter that forces the
  brake lamp on until the counter reaches `0`, preventing rapid strobing under
  AI brake modulation (`confirmed`). Player vehicles have no hold latch.

### 2.2 Reverse lamps

- **Input**: current transmission gear index (`confirmed`).
- **Rule**: active (`1.0`) when and only when `gear == 0` (Reverse); `0.0` in
  all forward gears (`confirmed`).

### 2.3 Turn indicators and hazards

- **Modes**: `0` (off), `1` (left), `2` (right), `3` (hazard / both)
  (`confirmed`).
- **Cadence**: while `mode != 0`, a per-vehicle blink timer accumulates frame
  delta time `dt` and wraps to `0.0` once `timer > t_on + t_off`, where
  `t_on = 0.36 s` and `t_off = 0.33 s` (`0.69 s` full cycle, ~`1.45 Hz`,
  `52.2%` duty cycle). The blink phase is `1.0` while `timer < t_on` and `0.0`
  otherwise (`confirmed`). When `mode == 0`, the timer resets to `0.0` and both
  left and right amounts are `0.0`.
- **Outputs**: left amount receives the blink phase for modes `1` and `3`;
  right amount receives the blink phase for modes `2` and `3`. Two separate
  mode-active flags (`left_active`, `right_active`) remain `1.0` throughout the
  on and off halves of the blink cycle so combined brake/indicator lamps
  suppress the brake channel on the blinking side (`confirmed`).

### 2.4 Headlamps, running tail lamps, side markers, and number-plate lamps

- **Time-of-day window**: when automatic lighting is enabled (the default for
  every spawned vehicle), headlamps are requested whenever the world clock
  `tod_sec` (seconds since midnight in `[0, 86400)`) satisfies:

```text
tod_sec < 29400.0   (before 08:10:00)
  OR
tod_sec > 67800.0   (after  18:50:00)
```

  (`confirmed`). Notice that `18:50` matches the start of the `SwitchOnLights`
  ramp in `TimeOfDayA.xml` (`1130` minutes), while the morning cutoff sits `8`
  minutes past the end of the `SwitchOnLights` ramp (`08:02`, `482` minutes).
- **Staggered transition**: when the requested state differs from the vehicle's
  current headlamp state, a uniform random draw in `[0, 1)` is compared against
  `0.05` (`5%` per update tick) so traffic and AI cars switch over smoothly
  across several ticks rather than all on the same frame (`confirmed`).
- **Pop-up headlamp suppression**: if the vehicle has an active pop-up headlamp
  animation (clip name `lightsdown_to_lightsup`) whose normalized open progress
  is strictly less than `1.0`, the headlamp output is suppressed to `0.0` until
  the pods finish opening (`confirmed`).
- **Coupled channels**: when headlamps are on (requested and not suppressed by
  pop-up animation), the renderer sets `HeadLightAmount = 1.0` and also enables
  side markers (`side_lights = 1.0`). The same `HeadLightAmount` channel drives
  low-beam headlamps, running tail lamps, number-plate illumination, and
  cockpit gauge/needle backlighting (`confirmed`).

### 2.5 Daytime running lights (DRLs), full beam, and fog lights

- **DRLs**: initialized to `1.0` (always on) on vehicle construction and never
  cleared during normal gameplay (`confirmed`). Techniques of the switching DRL
  variant (`drlwhiteswitch`) attenuate themselves by `(1.0 - HeadLightAmount)`
  in the pixel shader so the DRL switches off automatically when headlamps turn
  on (`confirmed`).
- **Full beam and fog lights**: initialized to `0.0` in normal gameplay and
  only toggled via explicit lighting mode overrides (mode `0` auto, mode `1`
  forced low beam, mode `2` full beam, mode `3` fog lights) (`confirmed`).

### 2.6 Runtime shader control vectors

Every car draw receives three float4 pixel-shader constants populated from the
ten channels above (`confirmed`):

| Constant | `.x` | `.y` | `.z` | `.w` |
| :--- | :--- | :--- | :--- | :--- |
| `dynamicLightsAmount` | `BrakeLightAmount` (`0` or `1`) | `ReverseLightAmount` (`0` or `1`) | `IndicatorLeftAmount` (`0` or `1`) | `IndicatorRightAmount` (`0` or `1`) |
| `dynamicLights2` | `HeadLightAmount` (`0` or `1`) | `FullbeamOn` (`0` or `1`) | `DRLightAmount` (`0` or `1`, default `1`) | `FogLightOn` (`0` or `1`) |
| `dynamicLights3` | `LeftIndicatorModeActive` (`0` or `1`) | `RightIndicatorModeActive` (`0` or `1`) | `SideLightsOn` (`0` or `1`, mirrors headlamps) | `0.0` |

## 3. Emissive car shader techniques and parameters

Vehicle lamp assemblies consist of an **inner emissive reflector/bulb mesh**
behind an **outer tinted or clear cover mesh**. Only the inner lamp techniques
read `dynamicLightsAmount`, `dynamicLights2`, or `dynamicLights3`. Passive
outer covers (`detail_glass_red`, `detail_glass_amber`, `detail_glass_clear`,
`lights_glass`, `lights_gls_noemit`, `head_light`, `head_light2`, `reflector`,
`textured_reflector`, `red_glass`) **never** read any lamp control vector and
must **not** be made emissive on braking or headlamp activation (`confirmed`).
Instead, `detail_glass_*` draws in two passes: pass 0 multiplies the
underlying scene colour by the lens tint, and pass 1 adds Fresnel environment
reflection; inner emissive geometry shines through the tinted glass.

### 3.1 Emissive exterior lamp techniques

The table lists every exterior lamp technique in `shaders_v16.fxobj` that reads
a dynamic lamp channel, its controlling channels, its shader colour parameter
name, its default value in `Shared/ShaderSettings/Normal.xml` (where specified
there; per-car `ShaderSettings.xml` overrides take precedence), and the number
of official cars (out of `240`) that reference it (`confirmed` from shader
microcode and disc census):

| Technique(s) | Cars / 240 | Control channel(s) | Colour parameter(s) | `Normal.xml` default RGB | Emission rule |
| :--- | :---: | :--- | :--- | :--- | :--- |
| `tail_light`, `tail_light_lod0`, `tail_light_s_lod0` | 172 / 146 | `BrakeLightAmount` | `BrakeColor` | `(2.0, 0.0, 0.0)` (`3.6` on `_s_lod0`) | Add `BrakeColor * BrakeLightAmount`. |
| `tail_light_on`, `tail_light2` | 6 / 1 | `BrakeLightAmount` | `BrakeColor` | `(3.6, 0.0, 0.0)` / `(0.6, 0.0, 0.0)` | Same; higher/lower preset intensity. |
| `lights_gls_tail_light` | 24 | `BrakeLightAmount` | `BrakeColor` | `(0.7, 0.0, 0.0)` | Glass-integrated brake emitter. |
| `white_brake` | 6 | `BrakeLightAmount` | `WhiteBrakeColor` | `(0.8, 0.0, 0.0)` | Step-switches to `WhiteBrakeColor` when `BrakeLightAmount > 0`. |
| `taillightst`, `lights_gls_taillightst` | 107 / 24 | `HeadLightAmount` | `TailLightColor` | `(1.0, 0.0, 0.0)` (`lights_gls_*`) | Running tail lamp on with headlamps. |
| `taillight2S`, `lights_gls_taillight2S` | 195 / 66 | `HeadLightAmount`, `BrakeLightAmount` | `TailLightColor`, `BrakeColor` | `(0.5, 0.0, 0.0)` / `(0.7, 0.0, 0.0)` (`lights_gls_*`) | Two-stage tail/brake: colour `lerp(TailLightColor, BrakeColor, brake)`, amount `clamp(head + brake, 0, 1)`. |
| `reverse_light`, `reverse_light_lod0`, `lights_gls_reverse_light` | 211 / 191 / 74 | `ReverseLightAmount` | `ReverseLightColor` | `(1.0, 1.0, 1.0)` (`0.6` on `lights_gls_*`) | Add `ReverseLightColor * ReverseLightAmount`. |
| `brkreverse` | 3 | `BrakeLightAmount`, `ReverseLightAmount` | `BrakeColor`, `ReverseLightColor` | — | Combined brake/reverse: colour `lerp(BrakeColor, ReverseLightColor, rev)`, amount `clamp(brake + rev, 0, 1)`. |
| `indicator_left`, `lights_gls_indicator_left` | 159 / 53 | `IndicatorLeftAmount` | `IndicatorLightColor` | `(1.0, 0.28, 0.0)` | Amber left turn signal. |
| `indicator_right`, `lights_gls_indicator_right` | 160 / 51 | `IndicatorRightAmount` | `IndicatorLightColor` | `(1.0, 0.28, 0.0)` | Amber right turn signal. |
| `linred`, `rinred` | 7 / 7 | `IndicatorLeftAmount` / `IndicatorRightAmount` | `IndicatorRedLightColor` | — (car override e.g. `(4.0, 0, 0)`) | Red US-spec turn signal. |
| `brinl`, `brinr` | 4 / 4 | `BrakeLightAmount`, `Indicator*Amount`, `*IndicatorModeActive` | `BrakeColor` | — | Shared brake/turn filament: uses indicator blink while that side's indicator mode is active, otherwise brake. |
| `lindtailside`, `rindtailside` | 17 / 18 | `HeadLightAmount`, `BrakeLightAmount`, `Indicator*Amount`, `*IndicatorModeActive` | `TailLightColor`, `BrakeColor`, `IndicatorRedLightColor` | — | Combined tail, brake, and red turn signal gated by `*IndicatorModeActive`. |
| `oldhead`, `lights_gls_oldhead` | 137 / 48 | `HeadLightAmount` | `OldHeadlightColor` | `(1.4, 0.9, 0.6)` (`1.0, 0.75, 0.5` on `lights_gls_*`) | Warm halogen low beam. |
| `xenonhead` | 96 | `HeadLightAmount` | `XenonHeadlightColor` | `(1.0, 1.0, 1.1)` | Cool white/blue xenon low beam. |
| `hidhead`, `lights_gls_hidhead` | 82 / 12 | `HeadLightAmount` | `HidHeadlightColor` | `(1.0, 0.8, 0.8)` (`1.0, 1.0, 1.0` on `lights_gls_*`) | HID low beam. |
| `fullbeam` | 86 | `FullbeamOn` | `FullbeamColor` | `(1.0, 0.8, 0.8)` | High-beam headlamp emitter. |
| `fogwhite`, `fogred` | 56 / 49 | `FogLightOn` | `FogWhiteColor`, `FogRedColor` | — (car overrides e.g. `(6, 5, 3)` / `(3, 0.4, 0)`) | Front white / rear red fog lamps. |
| `drlwhite`, `drlred`, `drlorange` | 58 / 4 / 5 | `DRLightAmount` | `DRLWhiteColor`, `DRLRedColor`, `DRLOrangeColor` | — (car overrides e.g. `(1, 1, 1)` / `(1.3, 0, 0)` / `(10, 1, 0)`) | Always-on daytime running light. |
| `drlwhiteswitch` | 4 | `DRLightAmount`, `HeadLightAmount` | `DRLWhiteColor` | — | Effective amount `DRLightAmount * (1.0 - HeadLightAmount)` (off when headlamps are on). |
| `drlbrakered`, `drlbrakeorange`, `drlinl*`, `drlinr*` | 2–6 each | `DRLightAmount`, `BrakeLightAmount` or `Indicator*Amount` | `DRLRedColor` / `DRLOrangeColor` | — | Dim DRL level boosted to full intensity when brake or matching indicator is active. |
| `slorange`, `slinlorange`, `slinrorange` | 75 / 43 / 44 | `SideLightsOn` (+ `Indicator*Amount` on `slinl*`/`slinr*`) | `SideLightsOrangeColor` | — (car override e.g. `(1.4, 0.7, 0)`) | Amber side marker lamps (with optional turn-signal modulation). |
| `numplate` | 107 | `HeadLightAmount` | `NumberPlateLightColor` | `(1.0, 1.0, 1.0)` | Rear licence-plate lamp. |

In addition, brake discs (`rotor` technique) glow separately from lamp
channels using a per-wheel `rotorHeat` scalar mapped between `RotorGlowMin`
(`0.01`) and `RotorGlowMax` (`0.05`) (`confirmed`).

### 3.2 Passive cover and reflector techniques (not lit by lamp channels)

| Technique(s) | Cars / 240 | Behaviour |
| :--- | :---: | :--- |
| `detail_glass_red`, `detail_glass_clear`, `detail_glass_amber` | 187 / 214 / 113 | Two-pass tinted glass (`GlassColor`, `GlassMaxOpacity = 0.7`, Fresnel reflection); **never** emissive. |
| `lights_glass`, `lights_gls_noemit`, `red_glass` | 61 / 57 / 1 | Passive lens glass without dynamic lamp input. |
| `head_light`, `head_light2`, `reflector`, `textured_reflector` | 73 / — / 225 / 223 | Passive chrome/textured headlamp or taillamp reflectors without dynamic lamp input. |

## 4. Lamp glow sprites (`.carbin` lamp points)

In addition to emissive mesh materials, every exterior car model defines an
array of camera-facing additive glow sprites stored directly in the kind-5
exterior `.carbin` header (`confirmed`).

### 4.1 `.carbin` lamp-point record layout

At header offset `340` (`u32` count `L`), `L` contiguous 32-byte records follow
(`3,299` total points across `240 / 240` official cars, `confirmed`):

| Offset | Type | Field | Decoding / meaning |
| :---: | :---: | :--- | :--- |
| `+0..11` | `3 x f32` | `position` | Local mount position `(x, y, z)` in body frame (`+Z` forward, opposite the `-Z` forward mesh convention). |
| `+12..17` | `3 x i16` | `direction` | Signed unit emission axis `(dx, dy, dz) / 32767.0`. |
| `+18` | `u8` | `sub_group` | Sub-lamp index (`0..5`, most commonly `0`, `1`, `2`). |
| `+19` | `u8` | `lamp_kind` | Lamp subtype (`0..4`; for headlamps `1` = halogen/old, `2` = xenon, `3` = HID, `4` = alternate). |
| `+20` | `u8` | `side_flags` | Bit `0x01` = left side (`1,652` points), bit `0x02` = right side (`1,643` points), bit `0x08` = extra flag (`4` points), bit `0x80` = force-on override flag. |
| `+21` | `u8` | `channel_mask` | Channel bitmask governing when the sprite lights (table below). |
| `+22..24` | `3 x u8` | `rgb` | Sprite RGB colour (`0..255`). If all three bytes are `0`, falls back to the per-channel default preset colour. |
| `+25` | `u8` | `size` | World-space sprite radius `size / 128.0` metres (`0.0078125` m/unit; e.g., `64` = `0.50 m`, `128` = `1.00 m`). If `0`, uses the channel preset radius. |
| `+26` | `u8` | `texture_index` | `1..7` selects `media/carlights/headlight_glow_<N>.xds`. If `0`, uses the channel preset texture index. |
| `+27..29` | `3 x i8` | `crush_offset` | Signed deformation vector scaled by body damage factor and `1 / 256.0` m/unit so the sprite tracks damaged bodywork. |
| `+30` | `u8` | `inner_cone_deg` | Full-brightness half-cone angle in degrees (converted by `pi / 180`), typically `30 deg`. Value `255` selects the channel preset default. |
| `+31` | `u8` | `outer_cone_deg` | Zero-brightness cutoff half-cone angle in degrees, typically `50..70 deg`. Value `255` selects the channel preset default. |

### 4.2 Channel bitmask (`+21`) activation

Each point's `channel_mask` is tested against the vehicle's active lamp state
every frame (`confirmed`):

| Bit | Disc count / 3,299 | Active condition |
| :---: | :---: | :--- |
| `0x01` | 1,700 | Front headlamp glow: active when `HeadLightAmount > 0`. |
| `0x02` | 738 | Rear running tail glow: active when `HeadLightAmount > 0`. |
| `0x04` | 592 | Brake glow: active when `BrakeLightAmount > 0`. |
| `0x08` | 74 | Turn indicator glow: active when `(side_flags & 0x01)` and `IndicatorLeftAmount > 0`, **or** `(side_flags & 0x02)` and `IndicatorRightAmount > 0`. |
| `0x10` | 195 | Reverse glow: active when `ReverseLightAmount > 0`. |

When active, the glow sprite target transitions on; when inactive, it fades out
smoothly (`confirmed` from the per-point fade-rate selector `-1.0` on vs `2.0`
off).

### 4.3 Glow sprite textures, blending, and depth testing

- **Textures**: `media/carlights/headlight_glow_1.xds` through
  `headlight_glow_7.xds` (`128 x 128`, 32-bit RGBA, `7` mips).
- **Geometry and shader**: camera-facing quads drawn in the main HDR scene pass
  after opaque world and vehicle geometry. The vertex shader biases each quad
  slightly toward the camera along the view ray, evaluates angular falloff
  between `inner_cone_deg` and `outer_cone_deg` against the transformed lamp
  direction, and passes colour/intensity to the pixel shader, which multiplies
  the sprite texture by a 1D colour/intensity ramp (`confirmed`).
- **Blend and depth state**: additive blending (`SRC_ALPHA` / `ONE`), depth
  writes disabled, depth test enabled with `GREATER_EQUAL` against reversed
  scene depth (an engine using standard depth uses `LESS_EQUAL`). The original
  console draw stream left a subset of glow batches with depth function
  `ALWAYS`, causing headlights to bleed through car A-pillars and terrain; a
  clean-room engine should depth-test **all** lamp glow sprites against the
  populated scene depth buffer (`confirmed`).

## 5. Projected road headlight beam

Headlamps project illumination onto the road and nearby world surfaces via a
deferred projection pass (`confirmed`):

- **Selection and budget**: up to `24` active vehicles with headlamps enabled
  (`HeadLightAmount > 0`) are collected and prioritized by proximity to the
  camera (`confirmed`).
- **Origin and colour**: each vehicle projects a single combined low-beam
  frustum centered at the midpoint of its left and right headlamp mounts
  (`0.5 * (left_mount + right_mount)`). The beam colour is chosen from four
  preset RGB tints keyed by the highest-priority `lamp_kind` among that car's
  `0x01` headlamp points (priority order: kind `2` xenon `(0.60, 0.70, 1.20)` >
  kind `1` halogen `(1.00, 1.00, 0.80)` > kind `3` warm/HID `(1.00, 0.85, 0.40)`
  > default `(1.00, 1.00, 1.00)`) (`confirmed`).
- **Cookie texture**: `media/carlights/headlight_beam_dip.xds` (`256 x 128`,
  32-bit RGBA, `1` mip) modulates the projected beam pattern across the road
  surface (`confirmed`).
- **Daylight gating**: projected road beams scale smoothly by a night/day
  factor derived from the time-of-day lighting state and are disabled completely
  during full daylight (`confirmed`).
- **Shadows**: in the original renderer, the deferred headlight projection pass
  shares depth/shadow buffers with the shadow pass; a clean-room engine
  projecting a cookie spotlight onto the road should evaluate the projected
  texture in world space and optionally modulate by the vehicle's headlight
  shadow map or scene depth (`probable`).

## 6. HDR intensity, blend, and exposure interaction

- **Scene colour space**: car emissive geometry and additive glow sprites both
  render into the linear HDR main scene buffer (on Xbox 360, a `10:10:10`
  `7e3` floating-point EDRAM target whose post-resolve range clamps at `4.0`,
  feeding the `320 x 192` bloom bright-pass before filmic tone mapping)
  (`confirmed`).
- **Emissive brightness vs bloom**: default emissive colours already exceed
  `1.0` (`BrakeColor` `2.0..3.6`, `OldHeadlightColor` `1.4`, `ReverseLightColor`
  `1.0..1.5`), and per-car `ShaderSettings.xml` overrides push values to
  `3.0..10.0` (for example `DRLOrangeColor` `10.0`, `FogWhiteColor` `6.0`,
  `IndicatorRedLightColor` `4.0`). Because the bloom bright-pass cutoff is
  `1.0` (see `SKY_AND_TOD.md`), lit lamps naturally trigger soft bloom halation
  on top of the explicit additive glow sprites (`confirmed`).
- **Auto-exposure interaction**: because emissive lamp materials and additive
  glow sprites both write linear HDR radiance prior to luminance reduction and
  exposure adaptation, lamps appear bright and crisp at night (high camera
  exposure) and subtler in noon sunlight (low camera exposure) without needing
  separate day/night emissive multipliers (`confirmed`). The showroom/Autoshow
  keeps all dynamic lamp channels at `0.0`; visible headlamp highlights there
  are specular/Fresnel reflections on the cover glass spread by bloom
  (`confirmed`).

## 7. Cockpit animation

### 7.1 Steering wheel rotation

The cockpit `steering_wheel` part (`222 / 240` official cars) rotates around
its authored pivot axis driven by a rate-limited steering angle (`confirmed`):

```text
mult(v)    = lerp(mult_min, mult_max, clamp((v - v_min) / (v_max - v_min), 0, 1))
target_rad = road_wheel_angle_rad * mult(v) * SteeringWheelAngleScale
delta_rad  = clamp((target_rad - wheel_rad) * gain * dt, -max_rate_rad * dt, +max_rate_rad * dt)
wheel_rad  = wheel_rad + delta_rad
```

- `road_wheel_angle_rad` is the front steered road-wheel angle from vehicle
  dynamics.
- `SteeringWheelAngleScale` is read from `Shared/GlobalCarAttribs.xml`
  (`0.750000`, `confirmed`).
- `max_rate_rad` is stored in degrees per second and converted by `pi / 180`
  (`confirmed`). An additive force-feedback / kerb kick offset is summed with
  `wheel_rad` before submission to the presentation layer (`confirmed`).

### 7.2 Analog gauge needles

Five analog gauge channels are computed every frame and normalized into
`[0, 1]` (clamped to `[-1, 1]` when negative ranges exist) via per-car
piecewise-linear calibration tables (`confirmed`):

| Slot | Gauge | Current input | Range `[min, max]` | Cockpit pose parts (cars / 240) |
| :---: | :--- | :--- | :--- | :--- |
| 0 | Speedometer | Forward speed (`m/s`) | `[0, max_speed]` | `speed_min`, `speed_mid`, `speed_max` (`204`) |
| 1 | Tachometer | Engine speed (`RPM`) | `[0, redline_or_dial_max_rpm]` | `tach_min`, `tach_mid`, `tach_max` (`209`) |
| 2 | Fuel | Remaining fuel | `[0, max_fuel]` | `fuel_min`, `fuel_mid`, `fuel_max` (`182`) |
| 3 | Boost / turbo | `boost_psi - 14.7` (`0` if naturally aspirated) | `[-14.7, max_boost_psi - 14.7]` | `boost_min`, `boost_mid`, `boost_max` (`27`) |
| 4 | Power | Rate-limited `power_W * 0.1341022` | `[min_power * 0.1341022, max_power * 0.1341022]` | `power_min`, `power_mid`, `power_max` (`2`) |

- **Piecewise calibration**: if a gauge has no calibration points, normalized
  position is `(val - min_val) / (max_val - min_val)`. If `N` calibration pairs
  `(pos_i, val_i)` are present, the evaluator locates the bracketing segment
  between implicit endpoints `(0.0, min_val)` and `(1.0, max_val)`, clamps the
  segment fraction `t = clamp((val - v0) / (v1 - v0), 0, 1)`, clamps each
  endpoint position to `[-1, 1]`, and returns `pos0 + t * (pos1 - pos0)`
  (`confirmed`).
- **Pose interpolation**: cockpit `.carbin` models store needle transforms at
  `*_min`, `*_mid` (`0.5`), and `*_max` (`1.0`); the needle interpolates
  between `_min -> _mid` on `[0, 0.5]` and `_mid -> _max` on `[0.5, 1.0]`
  (`probable`).

### 7.3 Gauge backlighting and digital displays

- **Backlit analog dials and needles**: techniques `gauge_emissive` (`213`
  cars), `z_gauge_emissive_alpha` (`154`), `gauge_emissive_alpha` (`7`),
  `cockpit_gauge_emissive*`, `gauge_needle` (`75`), and `cockpit_gauge_needle`
  sample `CockpitGaugeEmissiveSampler` (slot 2), multiply by
  `CockpitGaugesEmissive` (or `GaugeEmissiveScale`: `3.0` on `gauge_emissive`,
  `1.0` on `gauge_needle`, `0.003`–`0.009` on `cockpit_gauge_*`), and modulate
  by `HeadLightAmount` (`dynamicLights2.x`) so dashboard backlighting turns on
  and off with the vehicle headlamps (`confirmed`).
- **Digital gauges**: `digital_gauge` (`138` cars) and `cockpit_digital_gauge`
  sample `digitalGaugeSampler` (slot 1) scaled by `DigitalGaugeScale` (`0.09`
  in `Normal.xml`) (`confirmed`).

### 7.4 Rear-view mirrors

Cockpit mirror geometry uses `mirrorLeft` (`203` cars), `mirrorMiddle` (`204`),
and `mirrorRight` (`191`) (`confirmed`):

- **Shared rear-view target**: while driving, a single rear-facing camera
  renders a panoramic rear-view texture (`mirrorSamplerDefault`, slot 1;
  updated at half frame rate when `HalfRateMirror` is enabled) (`probable`). In
  showroom/Autoshow views the mirror texture is blank (`32 x 32` zeros).
- **Horizontal UV slicing**: each mirror technique maps its quad's `u`
  coordinate into a sub-band `lerp(mirror*MinX, mirror*MaxX, u)` of the shared
  texture (`confirmed`). Confirmed bands: `mirrorMiddle` `[0.0, 1.0]`,
  `mirrorRight` `[0.7, 1.0]`, and `mirrorLeft` `MaxX = 0.3` (hence `[0.0, 0.3]`,
  `probable`).

## 8. Unknowns and engine defaults

| Item | Status | Recommended engine default |
| :--- | :--- | :--- |
| Glow-sprite 1D colour ramp and exact preset table (8 presets) | Unconfirmed (runtime `.data` table) | Linear radial falloff from sprite alpha, preset size `0.35 m`, inner/outer cone `30 deg` / `65 deg`, default colours white `(255, 250, 235)` headlamps, red `(255, 20, 10)` tail/brake, amber `(255, 140, 0)` indicator, white `(255, 255, 255)` reverse. |
| Projected headlight frustum FOV, pitch, and range | Unconfirmed (runtime `.data` constants) | Horizontal FOV `75 deg`, vertical FOV `35 deg`, pitch `-6 deg`, range `55 m` (low beam) / `95 m` (full beam). |
| Steering-wheel speed multiplier table (`v_min`, `v_max`, `mult_min`, `mult_max`, `gain`, `max_rate`) | Unconfirmed (per-car/global tuning struct) | Map full road-wheel lock linearly to `±270 deg` steering wheel rotation (`mult = 12.0` at low speed tapering to `6.0` at `50 m/s`, `SteeringWheelAngleScale = 0.75`, slew limit `720 deg/s`). |
| `mirrorLeftMinX` exact constant | `mirrorLeftMaxX = 0.3` observed; `MinX` inferred | `[0.0, 0.3]` horizontal UV strip matching `[0.7, 1.0]` on the right mirror. |

## 9. Tolerances and verification tests

### 9.1 Acceptance tolerances

- **Lamp logic**: exact (`0` mismatch) on brake, reverse, indicator, DRL, and
  TOD headlamp window `[08:10, 18:50]` transitions.
- **Emissive material selection**: `0` passive `detail_glass_*`, `reflector`,
  or `head_light` sub-sections lit when braking or switching headlamps on.
- **Glow sprite placement**: world position within `1 cm` of the `.carbin`
  lamp point transformed by the car world matrix (with `+Z` forward sign flip
  relative to mesh vertices).
- **Gauge needle error**: within `±2%` of full dial sweep against linear
  interpolation when no calibration table override is present.

### 9.2 Verification tests

1. **Disc lamp-point census**: parse all `240` official exterior `.carbin`
   files (excluding `4D5309C900000729`) and confirm `240 / 240` carry at least
   one 32-byte lamp point (`3,299` total), every `channel_mask` uses only bits
   `0x01`, `0x02`, `0x04`, `0x08`, `0x10`, and every non-zero `texture_index`
   resolves to `headlight_glow_1..7.xds`.
2. **Brake vs handbrake test**: apply service brake (`> 0.0`) and verify
   `tail_light*`, `taillight2S`, `lights_gls_tail_light`, `lights_gls_taillight2S`,
   and `0x04` glow points light while `detail_glass_red` stays passive; release
   service brake and apply handbrake (`1.0`) and verify brake lamps stay off.
3. **Reverse and TOD sweep**: select gear `0` (Reverse) and verify
   `reverse_light*` and `0x10` glow points light; sweep world clock across
   `08:09 -> 08:11` and `18:49 -> 18:51` and verify headlamps, running tail
   lamps (`taillightst`, `taillight2S`), `numplate`, `slorange`, `0x01`/`0x02`
   glows, projected road beam, and cockpit `gauge_emissive*` backlights toggle
   together while `drlwhiteswitch` inverts and `drlwhite` stays on.
4. **Cockpit animation check**: steer left/right at `0` and `30 m/s` and verify
   `steering_wheel` tracks road-wheel angle smoothly without snap; sweep speed
   and RPM from `0` to redline and verify `speed_*` and `tach_*` needles sweep
   monotonically from `_min` through `_mid` to `_max`.
