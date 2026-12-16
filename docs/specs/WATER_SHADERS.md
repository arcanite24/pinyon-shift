# Spec: Water Shaders and Lake Animation (`LAKE_*`)

| | |
| --- | --- |
| Spec ID | `SPEC-WATER-SHADERS` |
| Status | complete for Colorado retail parity |
| Written | 2026-12-03, specification role ([CLEAN_ROOM.md](../CLEAN_ROOM.md)) |
| Records | [rendering.toml](../../site/findings/rendering.toml) (`Shaders, textures and models`), [files.toml](../../site/findings/files.toml) (`Track archives and world materials`), [world.toml](../../site/findings/world.toml) (`Track data and scenery visibility`) |
| Implements it | `shift-engine` (not yet) |

## What it is

Forza Horizon 1 renders all open-world lakes, reservoirs, ponds, and rivers in
Colorado through a single track material effect:
`LAKE_ANIM_NORM_OPAC_REFL_3.fxobj`. Exhaustive census across all 173 track
`.fxobj` files in `media/tracks/colorado/bin.zip` and all 203 embedded shaders
confirms no other lake or water effect exists in the title (`confirmed`).

Across Colorado, 34 render-model materials reference
`LAKE_ANIM_NORM_OPAC_REFL_3`. The effect combines:

- sinusoidal vertical vertex wave displacement driven by elapsed real time and
  masked/phased by vertex colour channels;
- two independently scrolling tangent-space normal maps combined with a
  Photoshop Overlay blend;
- Fresnel-weighted static environment cubemap reflection (no planar reflection
  target and no refraction pass);
- deep-to-shallow water body tint interpolation;
- a high-exponent Blinn-Phong sun specular glint;
- shoreline opacity derived purely from vertex colour alpha-boosted toward
  opaque at grazing Fresnel angles (no depth-buffer soft shoreline fade); and
- the standard track atmospheric fog and square-root gamma-2 HDR output encode
  ([WORLD_MATERIALS.md](../formats/WORLD_MATERIALS.md),
  [SKY_AND_TOD.md](SKY_AND_TOD.md)).

### Inputs

- **Mesh vertex stream (32 bytes/vertex, `confirmed`)**:

| Byte Offset | Semantic | Format | Role |
| :---: | --- | --- | --- |
| `+0` | `POSITION0` | `FLOAT3` | Local position decompressed via `pos * positionScale + positionOffset` |
| `+12` | `NORMAL0` | `2_10_10_10 SNORM` | Base water surface normal |
| `+16` | `TEXCOORD2` | `16_16` | Secondary UV (exported by VS, unused by main PS) |
| `+20` | `COLOR0` | `8_8_8_8 UNORM` | `.r` = wave vertical amplitude mask, `.g` = base shoreline opacity, `.a` = per-vertex wave phase offset |
| `+24` | `TEXCOORD0` | `16_16` | Base UV for scrolling wave normal maps A and B |
| `+28` | `TANGENT0` | `2_10_10_10 SNORM` | Surface tangent (binormal formed by cross product in VS) |

- **Samplers (`confirmed`)**:

| Slot | Sampler Name | Role |
| :---: | --- | --- |
| `s0` | `CubeMapSampler` | 6-face CAFF environment cubemap (world reflection) |
| `s1` | `NormalMapASampler` | Scrolling wave normal map layer A (`.xy` tangent channels) |
| `s2` | `NormalMapBSampler` | Scrolling wave normal map layer B (`.xy` tangent channels) |

  *(Material records also list a fourth slot index at `s7`, which the pixel
  shader never samples.)*

- **Material constants (stored per material in `.rmb.bin`, `confirmed`)**:

| Stage | Constant | Components | Typical Lake vs Calm Pond |
| --- | --- | --- | --- |
| VS | `vc360_3` | `(waveAmp, waveSpeed, 0, 0)` | Lake `(0.05, 1.0)`; calm pond `(0.0, 1.0)` |
| PS | `c360_0` | `(envGain, fresnelScale, reflStrength, specStrength)` | `(1.0, 0.6, 0.9, 1.0)` / `(1.0, 0.6, 0.8, 1.0)` |
| PS | `c360_1` | Deep / perpendicular water body tint `.rgb` | `(0.00121, 0.00121, 0.00182)` |
| PS | `c360_2` | Shallow / grazing water body tint `.rgb` | `(0.04971, 0.05448, 0.06480)` |
| PS | `c360_3` | `(specExpMult, velA.x, tileA, velA.y)` | Lake `(65.0, 0.1, 50.0, 0.01)`; pond `(65.0, 0.02, 50.0, 0.004)` |
| PS | `c360_4` | `(velB.x, tileB, velB.y, normalStrength)` | Lake `(0.1, 30.0, 0.015, 0.1)`; pond `(0.0, 30.0, 0.005, 0.03)` |

- **Per-frame global world uniforms (`confirmed`)**:

| Constant | Components | Daytime Freeroam Reference |
| --- | --- | --- |
| `TimeGain` | `.x` = elapsed real time (s); `.w` = sun specular gain | `(t_sec, 0, 0, 8.0)` |
| `sunDir` | Unit vector toward sun | `(0.38481, 0.87538, 0.29263)` |
| `sunColor` | `.rgb` = linear sun irradiance; `.w` = base Blinn-Phong shininess | `(0.9695, 0.8358, 0.5840, 20.0)` |
| `ambColor` | Hemisphere ambient tint (`0.7 * HLTop + 0.3 * HLBottom`) | `(0.1717, 0.2079, 0.2229)` |
| `V2LightmapColor2` | Global lightmap tint `.rgb` | `(1.0, 1.0, 1.0)` |
| `RoadSpecularParams2` | `.z` = sun glint start, `.w` = sun glint end | `(24.0, 24.0, 0.49, 0.93)` |
| `SunGainScale` | `.w` = sun glint minimum gate (left `0.0` by frame uploader) | `(0, 0, 0, 0)` |
| `FogConsts` / `FogConsts2` / `FogColor` / `FogColor2` | Shared track atmospheric fog constants | See [SKY_AND_TOD.md](SKY_AND_TOD.md) |

## State

Water has no persistent per-body simulation state. Animation is a pure function
of the frame's scalar elapsed time `TimeGain.x` (seconds), uploaded once per
frame from the track view render data alongside the time-of-day lighting and
fog constants.

## Rule

### Render and blend state (`confirmed`)

Lake meshes render in the main translucent pass after opaque terrain with:

- **Depth test**: enabled, reversed-Z `GREATER_EQUAL`.
- **Depth write**: **enabled** (`Z-write ON`).
- **Alpha blending**: enabled, `SRC_ALPHA` / `ADD` / `INV_SRC_ALPHA` for both
  RGB and alpha.
- **Alpha test / Alpha-to-Coverage**: disabled.
- **Face culling**: back-face culling enabled.
- **Colour write mask**: RGB enabled, destination alpha write disabled.
- **Reflection / depth passes**: use the companion position-only wave vertex
  shader so reflection and depth passes match the displaced water surface.

### Vertex wave displacement (`confirmed`)

After decompressing local position `localPos = pos * positionScale + positionOffset`:

```text
phase      = wrap_minus_pi_to_pi(10.0 * COLOR0.a - 5.0 + vc360_3.y * TimeGain.x)
localPos.y = localPos.y + vc360_3.x * COLOR0.r * sin(phase)
```

Clip position, world position, camera-relative view vector
`V_raw = camPos - worldPos`, world-space TBN basis, and the standard track
height + distance + sun-scatter fog (`fog.rgb`, `fog.w`) are then computed
using the displaced position ([WORLD_MATERIALS.md](../formats/WORLD_MATERIALS.md)).

### Pixel shading (`confirmed`)

1. **Dual normal-map scroll and Photoshop Overlay blend**:

```text
uvA = UV0 * c360_3.z + TimeGain.x * vec2(c360_3.y, c360_3.w)
uvB = UV0 * c360_4.y + TimeGain.x * vec2(c360_4.x, c360_4.z)
a   = tex2D(NormalMapA, uvA).xy
b   = tex2D(NormalMapB, uvB).xy

// Per-component Photoshop Overlay (implemented branchlessly in shader):
m   = (b < 0.5) ? (2.0 * a * b) : (1.0 - 2.0 * (1.0 - a) * (1.0 - b))

t.xy = 2.0 * m - 1.0
t.z  = sqrt(abs(1.0 - t.x * t.x - t.y * t.y))
N_ts = t.x * (-T_hat) + t.y * B_hat + t.z * N_vert
N    = normalize(lerp(N_vert, N_ts, c360_4.w))
```

2. **Fresnel and environment cubemap reflection**:

```text
V_hat  = normalize(V_raw)
F      = saturate(c360_0.y * (1.0 - abs(dot(V_hat, N))))
R      = -V_raw - 2.0 * dot(N, -V_raw) * N
C_cube = texCUBE(CubeMapSampler, R).rgb
```

3. **Water body tint, reflected light, and sun specular glint**:

```text
E_lit  = saturate(ambColor.rgb + sunColor.rgb)
C_body = lerp(c360_1.rgb, c360_2.rgb, F)
C_base = E_lit * (C_body + C_cube * F * c360_0.z)

H      = normalize(V_hat + sunDir)
t_gate = min(1.0, saturate((1.0 - RoadSpecularParams2.z)
                         / (RoadSpecularParams2.w - RoadSpecularParams2.z)))
g_sun  = lerp(SunGainScale.w, 1.0, t_gate)
spec_p = c360_3.x * sunColor.w
C_spec = sunColor.rgb * pow(saturate(dot(N, H)), spec_p)
       * max(0.0, 0.2 * F * c360_0.w * g_sun) * TimeGain.w
```

  Because `RoadSpecularParams2.zw = (0.49, 0.93)` gives `t_gate = 1.0` and
  `SunGainScale.w = 0.0`, `g_sun` evaluates to `1.0` during normal gameplay,
  and the effective specular exponent is `65.0 * 20.0 = 1300.0`.

4. **Fog, HDR square-root encode, and Fresnel-boosted shoreline alpha**:

```text
C_lit    = (V2LightmapColor2.rgb * c360_0.x) * C_base + C_spec
C_fogged = C_lit * fog.w + fog.rgb
out.rgb  = sqrt(abs(C_fogged))
out.a    = lerp(COLOR0.g, 1.0, F)
```

## Rates and timing

- `TimeGain.x` advances continuously in real-time seconds once per rendered
  frame (independent of `TimeSpeed`).
- Lighting constants (`sunDir`, `sunColor`, `ambColor`, `Fog*`) update once per
  frame from the time-of-day evaluator ([SKY_AND_TOD.md](SKY_AND_TOD.md)).

## Unknowns

- **Water floor reset trigger**: Water volumes also pair with collision/trigger
  planes that reset the car when submerged (recorded in `world.toml`); those
  are collision triggers rather than shader behaviour.
- **Unused `s7` slot in `.rmb.bin` lake materials**: Present in material
  metadata but never fetched by `LAKE_ANIM_NORM_OPAC_REFL_3`; implementations
  should ignore slot `s7` on lake materials.

## Tolerances

- **Overlay normal blend & Fresnel**: exact IEEE-754 float match within `1e-5`
  against the closed-form equations above.
- **Wave displacement**: vertical vertex offset within `1e-4 m` at matching
  `TimeGain.x`.
- **Rendered pixel parity**: within `±2 / 255` per channel against a reference
  frame at matching `TimeGain.x`, camera pose, and TOD lighting.

## Tests

1. **Disc shader & material census**: confirm exactly `1` `LAKE_*` effect
   (`LAKE_ANIM_NORM_OPAC_REFL_3.fxobj`) in `media/tracks/colorado/bin.zip` and
   `34` Colorado `.rmb.bin` materials referencing it.
2. **Synthetic Overlay normal check**: verify `(a = 0.5, b = 0.5) -> m = 0.5`
   (flat tangent normal `(0, 0, 1)`), `(a = 0.25, b = 0.25) -> m = 0.125`, and
   `(a = 0.75, b = 0.75) -> m = 0.875`.
3. **Synthetic Fresnel & shoreline alpha check**: with `c360_0.y = 0.6` and
   `COLOR0.g = 0.0` (shore edge), verify `dot(V, N) = 1.0 -> F = 0.0, alpha = 0.0`
   (fully transparent) and `dot(V, N) = 0.0 -> F = 0.6, alpha = 0.6` (grazing
   reflection opacity).
4. **Wave mask check**: verify `vc360_3.x = 0.0` (calm pond) or `COLOR0.r = 0.0`
   (pinned shoreline vertex) produces exactly `0.0 m` vertical displacement for
   all `TimeGain.x`.
