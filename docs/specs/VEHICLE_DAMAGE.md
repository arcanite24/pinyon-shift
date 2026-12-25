# Spec: Vehicle Damage, Deformation, Part Detachment and Mechanical Wear

| | |
| --- | --- |
| Spec ID | `SPEC-VEHICLE-DAMAGE` |
| Status | complete for base disc static parity |
| Written | 2026-12-03, specification role ([CLEAN_ROOM.md](../CLEAN_ROOM.md)) |
| Records | [content.toml](../../site/findings/content.toml) (`Game database`, `Cars`), [files.toml](../../site/findings/files.toml) (`Car models and textures`), [rendering.toml](../../site/findings/rendering.toml) (`Car rendering`, `Light glows`) |
| Implements it | `shift-engine` (not yet) |

## What it is

Forza Horizon 1 splits vehicle damage into two coupled pipelines governed by
the player's damage difficulty setting (`EDamageDifficulty`):

1. **Mechanical damage (physics)**: 21 damage/wear channels updated on
   collisions via 7 car-local 3D falloff boxes and `List_DamageModDef`
   probability/magnitude curves, plus continuous over-rev, bumpstop, clutch,
   and tyre friction wear. Disabled in `Cosmetic`, halved in severity in
   `Limited`, and full strength in `Simulation` (`confirmed`).
2. **Visual damage (rendering, detachment, glass shatter, lamps)**: active in
   all three difficulty modes (gated only by render-settings controls). Driven
   by a **`10 x 10 x 10` car-space voxel damage grid** (`32,000` bytes) sampled
   trilinearly in the car vertex shader to scale a per-vertex 4-byte
   `k_10_11_11` crush vector (from the `.carbin` damage tail) and drive a
   pixel-shader alpha-wipe over the car's static `damage*.xds` scrape atlas,
   plus an 8-family part-detachment whitelist, pre-fractured `.carbin` glass
   shatter shard meshes, lamp-point `crush_offset` tracking, and broken lamp
   lens masking (`confirmed`).

### Inputs

- **`media/db/gamedb.slt`**:
  - `List_DamageModDef` (`11` rows, `13` columns): per-subsystem mechanical
    impact curves and full-damage degradation multipliers (`GearBox`,
    `Driveline`, `Steering`, `BodyDrag`, `FrontDownforce`, `RearDownforce`,
    `Brakes`, `Tires`, `Suspension`, `Engine`, `Motor`). Queried directly by
    `DamageModName` (`List_UpgradeBrakes.DamageModDefID` and
    `List_UpgradeSpringDamper.*DamageModDefID` are unused at runtime).
  - `DamageDiffSettings` (`3` rows, `DamageDiff` `0..2`): `AllowRolloverHuman`
    and `AllowRolloverAI` (`1` on all rows; `AllowDetachWheel*` columns are
    unused).
  - Continuous wear tables: `List_TireCompound.FrictionWear` (`0.00021..0.00025`),
    `Combo_TireBrandCompound.WearScale` (`0.775..1.0`),
    `List_UpgradeEngineCamshaft.RedlineWearSpeed`.
- **`media/physics.zip`**:
  - `PhysicsSettings.ini`: `RevLimitEngineDamageAmount = 0.3`,
    `EngineDamageLevelStartSputter = 0.3`, `EngineDamageMaxSputtersPerSec = 1.0`,
    `CarObjDamageScale = 2.0`, `ClutchWearSpeed = 0.3`, bumpstop wear keys
    (`AmountIntoBumpstopsToCauseDamage`, `TimeInBumpstopsToCauseDamage`,
    `BumpstopDamagePerSec` — all `0.0` in base INI), and rollover damage ramp
    (`RollOverCarCosAngle0/1`, `RollOverPhysicsDamageScale0/1`).
  - `surfaceTypes.xml` / `NatalSurfaceTypes.xml` (`58` surfaces):
    `CarDamageScalar` (`1.0` on 53 surfaces, `1.6` on `CarAluminum`, `1.65` on
    `CarCarbonFiber`/`CarPartAluminum`/`CarPartCarbonFiber`, `2.0` on
    `GuardRail`).
- **`media/cars/Shared.zip`**:
  - `GlobalCarAttribs.xml` (`<DamageAttribs Version="2">`):
    `TextureDamageScale = 1.0`,
    `HoodViewAndCockpitViewTextureDamageScale = 0.03`,
    `MorphDamageScale = 6.0`,
    `HoodViewAndCockpitViewMorphDamageScale = 6.0`.
  - `ShaderSettings/Normal.xml`: `DamageSpecularKillAmount = 0.7`,
    `DamageEnvironmentKillAmount = 0.2`.
  - `glass_texture.xds`: shared `512 x 512` DXT5 cracked-glass texture.
- **`media/gametunablesettings.zip`**:
  - `GameTunableSettings.ini`: HUD alert thresholds
    `HUD\DamageCarThreshold = 0.01`, `HUD\DamageCarThreshold_Engine = 0.0001`.
- **Per-car `media/cars/<MediaName>.zip`**:
  - Exterior `.carbin`: 4-byte per-vertex `k_10_11_11` damage tail (`6,996`
    deformable sections across all 176 base cars), 28-byte part metadata with
    `mass` and `detach_damage_threshold` (`1,424` sections > 0), glass shatter
    shard geometry in `permutations` + `shorts` (`1,401` sections, `1,954,033`
    shard triangles), and 32-byte lamp points with `crush_offset`
    ([CAR_LAMPS.md](CAR_LAMPS.md)).
  - Per-car body scrape atlas (`damage_LOD0.xds` `2048 x 2048` DXT5 in 173/176
    base cars, `damage.xds` `1024 x 1024` DXT5 in 176/176) and damaged lamp
    mask (`damagelights_lod0.xds` / `damagelights.xds` in 176/176).

## State

- **Mechanical damage state (21 floats, serialized for rewind and telemetry)**:
  - 9 vehicle-wide channels in `[0, 1]`: `RearDownforce`, `BodyDrag`,
    `Driveline`, `Engine`/`Motor`, `FrontDownforce`, `GearBox`, `Steering`
    (plus locked lateral pull sign `±1`), `Clutch`, `Fuel`.
  - 4 wheels × 3 channels in `[0, 1]`: `TireWear`, `Brakes`, `Suspension`.
  - Per-channel active `modifier = lerp(ModZeroDamage, ModFullDamage_eff,
    clamp(damage, 0, 1))`.
- **Visual damage state**:
  - `10 x 10 x 10` car-space voxel cell grid (`1,000` cells × `8` corner
    floats = `32,000` bytes), covering exterior `[bbox_min, bbox_max]`, values
    in `[0, 1]`.
  - Per-part `part_dmg` (`[0, 1]`), `detached` flag, and `glass_broken` flag,
    plus `glassdamageAmount[40]` shader constant array.

## Rule

### 1. `EDamageDifficulty` gating matrix (`confirmed`)

There are exactly three difficulty modes:

| Enum | Mode | Visual Deformation, Scrapes, Glass, Detach | Mechanical Collision Damage | Severity Scale (`ModFullDamage_eff`) | Over-Rev Damage (`+150 RPM`) | Engine Sputter Max Rate | Bumpstop Wear |
| :---: | --- | :---: | :---: | :---: | :---: | :---: | :---: |
| `0` | `Cosmetic` | Enabled | Disabled (`cap = 0.0`) | `0.5` (unused) | Disabled | `0.0 / s` | Disabled |
| `1` | `Limited` | Enabled | Enabled (`cap = 1.0`) | **`0.5`** (`ModZero + 0.5 * (ModFull - ModZero)`) | Disabled | `0.5 / s` | Enabled |
| `2` | `Simulation` | Enabled | Enabled (`cap = 1.0`) | **`1.0`** (full `ModFullDamage`) | Enabled (`+0.3 / s`) | `1.0 / s` | Enabled |

`Limited` does **not** cap accumulated damage at `0.5`; instead it halves
`ModFullDamage` halfway toward `ModZeroDamage` at car init. Consequently, at
`100%` accumulated damage:

| Subsystem | Undamaged (`ModZero`) | `Limited` at `100%` | `Simulation` at `100%` | Runtime Physics Effect |
| --- | :---: | :---: | :---: | --- |
| `Engine` / `Motor` | `1.0` | `0.525` | `0.05` | Multiplies engine torque; sputters above `0.3` damage (`0.08 s` torque cut) |
| `FrontDownforce` / `RearDownforce` | `1.0` | `0.55` | `0.10` | Multiplies front / rear axle aero downforce |
| `Brakes` | `1.0` | `0.55` | `0.10` | Per-wheel brake torque multiplier |
| `Suspension` | `1.0` | `0.60` | `0.20` | Per-wheel suspension stiffness/damping multiplier |
| `BodyDrag` | `1.0` | `1.50` | `2.00` | Multiplies chassis aerodynamic drag |
| `GearBox` | `1.0` | `4.50` | `8.00` | Multiplies gear shift duration |
| `Driveline` | `1.0` | `4.50` | `8.00` | Scales driveline loss |
| `Steering` | `0.0 deg` | `±2.0 deg` | `±4.0 deg` | Signed alignment pull added to both front wheels (sign locked on first hit to `impact_local.x > 0 ? +1 : -1`) |
| `Tires` | `1.0` | `1.0` | `1.0` | `DamageMin = DamageMax = 0.0` on base disc; grip loss comes from continuous friction wear |

### 2. Mechanical collision zones and `List_DamageModDef` formula (`confirmed`)

All four `*Impact` columns in `List_DamageModDef` (`DamageMinImpact`,
`DamageMaxImpact`, `ProbabilityMinImpact`, `ProbabilityMaxImpact`) are stored
in **MPH** and converted to **m/s** (`* 0.44704`) at car init.

Every car constructs **7 axis-aligned 3D falloff boxes** in car-local physics
coordinates from its physics bounding box `(center = (cx, cy, cz), half = (hx,
hy, hz))`, bounding sphere radius `R`, and wheel longitudinal positions
(`wheelbase W = z_front - z_rear`):

| Zone | Target | Box Center | Inner Half-Extents | Outer Half-Extents | Mapped Subsystems |
| :---: | --- | --- | --- | --- | --- |
| `0` | Body / Center | `(0, 0, 0)` | `(2R, 2R, 2R)` | `(3R, 3R, 3R)` | `GearBox`, `Driveline`, `BodyDrag` |
| `1` | Front | `(cx, cy, cz + hz)` | `(hx + 1, hy + 1, 0.9*hz)` | `(hx + 2, hy + 2, 1.1*hz)` | `Steering`, `FrontDownforce`; plus `Engine`/`Motor` & `Clutch` if front-engined |
| `2` | Rear | `(cx, cy, cz - hz)` | `(hx + 1, hy + 1, 0.9*hz)` | `(hx + 2, hy + 2, 1.1*hz)` | `RearDownforce`; plus `Engine`/`Motor` & `Clutch` if mid/rear-engined |
| `3..6` | Wheels (`FL, FR, RR, RL`) | `(cx ± hx, cy - hy, z_wheel)` | `(0.9*hx, 1.25*hy, 0.45*W)` | `(1.1*hx, 1.50*hy, 0.55*W)` | Per-wheel `Brakes`, `Suspension`, `Tires` |

For a collision at car-local position `p_local` with effective impact speed
`v_imp = |J / m| * CarDamageScalar * rollover_scale` (m/s) and mode cap
`cap in {0.0, 1.0}`:

```text
// 1. Spatial zone weight (minimum across x, y, z)
d_a = abs(p_local[a] - center_k[a])    for a in {x, y, z}
w_a = clamp(1.0 - (d_a - inner_k[a]) / (outer_k[a] - inner_k[a]), 0.0, 1.0)
w_k = min(w_x, w_y, w_z)

// 2. Per-subsystem SDamageModDef roll (when cap > 0 and w_k > 0)
if v_imp < def.DamageMinImpact:
    return (no damage)

p = lerp_clamped(def.ProbabilityMin, def.ProbabilityMax,
                 (v_imp - def.ProbabilityMinImpact)
               / (def.ProbabilityMaxImpact - def.ProbabilityMinImpact))
if rand01() >= p:
    return (no damage)

v_eff = v_imp * rand_uniform(1.0 - def.RandomImpact, 1.0 + def.RandomImpact)
d_raw = lerp_clamped(def.DamageMin, def.DamageMax,
                     (v_eff - def.DamageMinImpact)
                   / (def.DamageMaxImpact - def.DamageMinImpact))
accum    = min(accum + d_raw * w_k * cap, cap)
modifier = lerp(def.ModZeroDamage, def.ModFullDamage_eff, clamp(accum, 0.0, 1.0))
```

Continuous mechanical wear:
- **Over-rev (`Simulation` only)**: holding engine speed above
  `redline + 15.708 rad/s` (`+150 RPM`, past the `0.04 s` rev-limiter cut) adds
  `0.3 * dt` to `Engine` damage.
- **Engine sputter (`Limited` and `Simulation`)**: above `0.3` engine damage,
  misfire rate ramps linearly to `1.0 / s` (`Simulation`) or `0.5 / s`
  (`Limited`), each misfire cutting engine torque to `0` for `0.08 s`.
- **Bumpstop wear (`Limited` and `Simulation`)**: sustained compression past
  `AmountIntoBumpstopsToCauseDamage` for longer than
  `TimeInBumpstopsToCauseDamage` adds `BumpstopDamagePerSec * dt` (`0.0` in
  base `PhysicsSettings.ini`).

### 3. `.carbin` damage tail, part metadata, and glass shard meshes (`confirmed`)

1. **4-byte per-vertex damage tail (`6,996` base exterior sections)**:
   - Each non-empty damage block on the base disc has header
     `(u32 kind = 3, u32 vertex_count, u32 stride = 4, u32 buffer_flag = 1,
     u32 buffer_id)` followed by `vertex_count` big-endian `u32` words
     (note that `buffer_id` precedes the `vertex_count` words).
   - Format is Xbox 360 **`VertexFormat::k_10_11_11` signed normalized** on
     vertex fetch stream `morphStream`:

```text
sx = sign_extend(w & 0x7FF, 11)          dx = max(-1.0, sx / 1023.0)
sy = sign_extend((w >> 11) & 0x7FF, 11)  dy = max(-1.0, sy / 1023.0)
sz = sign_extend((w >> 22) & 0x3FF, 10)  dz = max(-1.0, sz / 511.0)
morph_delta_meters = 2.0 * (dx, dy, dz)  // car-space crush vector in [-2, +2] m
```

   - Wheel and tyre `.carbin` files reuse the same stream slot with
     `k_16_16_16_16_FLOAT` (`16` bytes = 2 sizing morph targets) instead of
     collision crush vectors ([CARS.md](../formats/CARS.md)).
2. **28-byte part metadata block (`unknown1` after the 9-float bounding box)**:
   - `+0..3` (`f32`): `mass` (kg, must be `> 0.0` to detach).
   - `+4..15` (`3 x f32`): local `center_of_mass`.
   - `+16..19` (`f32`): `detach_damage_threshold` in `[0, 1]` (`0.0` = fixed;
     non-zero on `1,424` base sections).
   - `+20..27` (`2 x u32`): flags (`1, 1` on base disc).
3. **Glass shatter shard meshes (`permutations` + `shorts`)**:
   - On glass parts (`1,401` base sections, `1,954,033` triangles):
     `permutations` holds `u32 vertex_count` followed by `vertex_count x
     float4(x, y, z, 1.0)` car-space shard vertices, and `shorts` holds `u32
     index_count` followed by `index_count x u16` triangle-list indices for
     pre-fractured glass shards spawned on break.

### 4. `10 x 10 x 10` voxel grid update, rewind inverse, detachment, glass, and lamps (`confirmed`)

1. **Impact curve and voxel accumulation**:
   - Convert impact position from physics `+Z` forward to `.carbin` `-Z`
     forward: `p_car = (p.x, p.y, -p.z)`.
   - Piecewise-linear impact speed (converted from MPH via `* 0.44704`) to
     `(radius R, amount A)` (clamped `A in [0, 0.95]`):
     - `0 MPH -> (0.0 m, 0.0)`
     - `60 MPH (26.82 m/s) -> (0.4 m, 0.2)`
     - `120 MPH (53.64 m/s) -> (1.0 m, 0.5)`
     - `180 MPH (80.47 m/s) -> (3.0 m, 1.0 -> 0.95)`
   - Secondary scrape impacts (flagged by caller adding `10000.0` to speed)
     ramp linearly from `30` to `60` up to `(R_sec = 0.5 m, A_sec = 0.9)`.
   - Cell indexing: `cell_index = 100 * cz + 10 * cy + cx` for `cx, cy, cz in
     [0, 9]`. Within each 32-byte cell, `f[0..3]` store the upper-Y face
     `(-0.5,+0.5,-0.5), (+0.5,+0.5,-0.5), (+0.5,+0.5,+0.5), (-0.5,+0.5,+0.5)`
     and `f[4..7]` store the lower-Y face at `-0.5` in Y in the same XZ order.
   - For every voxel corner within distance `d <= R` of `p_car` (Schlick bias
     `b = 0.5`, linear by default):

```text
t       = 1.0 - d / R
falloff = t / ((1.0 / b - 2.0) * (1.0 - t) + 1.0)
delta   = falloff * A

// Forward apply:
val_new = val_old + (1.0 - val_old) * delta

// Rewind exact algebraic inverse (values < 0.01 snap to 0.0):
val_new = (val_old - delta) / (1.0 - delta)
```

2. **Part detachment (8-family whitelist)**:
   - At load, `detach_damage_threshold` is zeroed on all parts except normalized
     base names in `{bumperF, bumperR, mirrorL, mirrorR, wing, exhaust,
     exhaustL, exhaustR}`.
   - Whenever primary impact radius `R > 0.5 m`, every intact part whose
     bounding sphere intersects `(p_car, R)` accumulates:

```text
delta_p  = (1.0 - |part_center - p_car| / (part_radius + R)) * A
part_dmg = part_dmg + (1.0 - part_dmg) * delta_p
```

   - When `part_dmg >= detach_damage_threshold` (with `mass > 0` and positive
     box extents), the part detaches, emits a part-detach event to spawn a
     debris rigid body, and cascades detachment to up to 2 linked child parts.

3. **Glass cracking and shattering**:
   - Triggered when a glass part's `part_dmg > 0.005`. Front windshields
     (`glassF`, `lexanF`, category `8`) remain mounted with cracked-glass
     overlay via `DamageGlassSampler`; side/rear/top glass (category `7`)
     shatters, spawning shard particles from `permutations` + `shorts` and
     triggering the glass-break audio event.

4. **Lamp `crush_offset` tracking**:
   - For every `.carbin` 32-byte lamp point with non-zero signed `crush_offset`
     ([CAR_LAMPS.md](CAR_LAMPS.md)), the CPU runs an exact mirror of the vertex
     shader's `10 x 10 x 10` trilinear voxel lookup scaled by
     `MorphDamageScale (= 6.0)` into `morph_t in [0, 1]`, displacing the lamp
     anchor by `lamp_pos + morph_t * (crush_offset / 256.0)`.

### 5. Car vertex and pixel shader damage equations (`confirmed`)

1. **Vertex shader deformation (`shaders_v16.fxobj`)**:

```text
pos   = (in_pos.xyz * (in_pos.w * pack_partPosition.w)) + pack_partPosition.xyz
morph = (vsUseMorph.x != 0.0) ? (2.0 * fetch_k10_11_11_snorm(morphStream, vid)) : (0, 0, 0)

g     = (pos - boundingBoxOffset.xyz) * (boundingBoxScale.xyz * 10.0)
cell  = clamp(floor(g), (0, 0, 0), (9, 9, 9))
frac  = g - floor(g)
index = int(cell.z * 100 + cell.y * 10 + cell.x)

c_hi   = fetch_f32x4(damageStream, index, offset = 0)  // (0,1,0),(1,1,0),(1,1,1),(0,1,1)
c_lo   = fetch_f32x4(damageStream, index, offset = 4)  // (0,0,0),(1,0,0),(1,0,1),(0,0,1)
y_lerp = lerp(c_lo.xywz, c_hi.xywz, frac.y)            // (x0z0, x1z0, x0z1, x1z1)
z_lerp = lerp(y_lerp.xy, y_lerp.zw, frac.z)            // (x0, x1)
dmg    = saturate(lerp(z_lerp.x, z_lerp.y, frac.x))

d_clamped    = clamp(dmg, damageClamps.x, damageClamps.y)
morph_t      = saturate(d_clamped * damageClamps.w)    // MorphDamageScale = 6.0
tex_t        = saturate(d_clamped * damageClamps.z)    // 1.0 ext, 0.03 hood/cockpit
deformed_pos = pos + morph_t * morph                   // vertex normals are NOT deformed
out_tex_dmg  = tex_t                                   // passed to PS in normal.w
```

2. **Pixel shader paint scrape wipe (`damageSampler` = static `damage*.xds`, UV0)**:

```text
dmg_tex  = tex2D(damageSampler, uv0)
a_dmg    = dmg_tex.a
dmg_rgb  = dmg_tex.rgb * a_dmg
clean_w  = saturate(((1.0 - tex_t) - (a_dmg - DamageAlphaScale)) / DamageAlphaScale)
albedo   = lerp(dmg_rgb, clean_paint_rgb, clean_w)

spec_mult = saturate(1.0 - tex_t * DamageSpecularKillAmount * a_dmg)
env_mult  = saturate(1.0 - tex_t * DamageEnvironmentKillAmount)
          * saturate(1.0 - tex_t * DamageAlphaEnvironmentKillAmount * a_dmg)
```

3. **Pixel shader cracked glass (`DamageGlassSampler` = `Shared/glass_texture.xds`)**:

```text
g_dmg = glassdamageAmount[int(glassdamageAmountIndex.x)].x
if g_dmg > 0.0:
    crack       = tex2D(DamageGlassSampler, uv0)
    glass_rgb   = glass_rgb + crack.rgb * g_dmg
    lum         = (crack.r + crack.g + crack.b) / 3.0
    glass_alpha = (glass_alpha + g_dmg * lum) * crack.a
glass_alpha = clamp(glass_alpha, 0.0, GlassMaxOpacity)
```

4. **Pixel shader broken lamp mask (`DamageLightsSampler` = `damagelights*.xds`)**:
   Whenever interpolated `tex_t > 0.0`, lamp housing alpha switches from `1.0`
   to `DamageLightsSampler.a`, masking shattered lenses.

## Rates and timing

- Mechanical collision damage and visual voxel/part/glass updates trigger
  synchronously on physics collision events.
- Continuous over-rev, engine sputter, clutch slip, bumpstop, and tyre friction
  wear tick at the physics rate (`60 Hz` / `360 Hz` sub-steps).
- Visual rewind restores voxel corners and `part_dmg` either via snapshot or
  via the exact algebraic inverse `(old - delta) / (1 - delta)`.

## Unknowns

| Item | Confidence | Recommended engine default |
| --- | --- | --- |
| `DamageAlphaScale` and `DamageAlphaEnvironmentKillAmount` baked `.fxobj` defaults (not overridden in `Normal.xml`) | shader formula confirmed; baked default floats open | `DamageAlphaScale = 0.25`, `DamageAlphaEnvironmentKillAmount = 0.5` |
| Exact `psTailLightDamageFlags` bitmask per lamp channel | `DamageLightsSampler.a` masking on `tex_t > 0` confirmed; bit-to-channel map open | Mask lamp lens by `DamageLightsSampler.a` when `tex_t > 0.0`; optionally extinguish broken corner lamp emitters when that side's lamp glass shatters |
| Detached debris rigid-body despawn timer and damping | part `mass`, `center_of_mass`, AABB confirmed; despawn timeout open | Inherit car linear/angular velocity + outward impulse; despawn after `10 s` or `100 m` from camera |

## Tolerances

- **Mechanical modifiers**: exact match within `1e-5` of `List_DamageModDef`
  formulas for `Cosmetic` (`0.0`), `Limited` (`0.5` scale), and `Simulation`
  (`1.0` scale).
- **Voxel & morph displacement**: vertex displacement within `0.1 mm` of
  trilinear `10 x 10 x 10` lookup + `2.0 * k_10_11_11`; rewind inverse exact to
  `1e-5` (snap to `0` below `0.01`).

## Tests

1. **Base disc census**: confirm `11` rows in `List_DamageModDef`, `3` rows in
   `DamageDiffSettings`, `58` surfaces in `surfaceTypes.xml`, `176/176` base
   cars with `damage.xds` and `damagelights.xds`, `6,996` deformable exterior
   sections with `k_10_11_11` damage tails, `1,424` sections with
   `detach_damage_threshold > 0`, and `1,401` glass sections (`1,954,033` shard
   triangles).
2. **Synthetic difficulty test**: at `accum = 1.0`, verify `Engine` modifier is
   `1.0` (`Cosmetic`), `0.525` (`Limited`), and `0.05` (`Simulation`), and
   `Steering` pull is `0.0 deg`, `±2.0 deg`, and `±4.0 deg`.
3. **Synthetic voxel & rewind inverse test**: apply `A = 0.5, falloff = 0.6`
   (`delta = 0.3`) to initial corner `0.2` -> `val_new = 0.44`; apply rewind
   inverse `(0.44 - 0.3) / (1 - 0.3) -> 0.200000` exact.
4. **Synthetic `k_10_11_11` unpack test**: verify `0x00000000 -> (0, 0, 0)`,
   `0x7FDFFBFF -> (+1.0, +1.0, +1.0) -> (+2.0, +2.0, +2.0) m`, and
   `0x80200400 -> (-1.0, -1.0, -1.0) -> (-2.0, -2.0, -2.0) m`.
