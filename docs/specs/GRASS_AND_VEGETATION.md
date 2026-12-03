# Spec: Procedural Grass, Vegetation Quads, Billboards and Tree Wind

| | |
| --- | --- |
| Spec ID | `SPEC-GRASS-AND-VEGETATION` |
| Status | complete for Colorado retail parity |
| Written | 2026-12-03, specification role ([CLEAN_ROOM.md](../CLEAN_ROOM.md)) |
| Records | [rendering.toml](../../site/findings/rendering.toml) (`Shaders, textures and models`), [files.toml](../../site/findings/files.toml) (`Track archives and world materials`), [world.toml](../../site/findings/world.toml) (`Placements and routes`) |
| Implements it | `shift-engine` (not yet) |

## What it is

Exhaustive census of all 173 track `.fxobj` shaders in
`media/tracks/colorado/bin.zip` and all 203 embedded shaders confirms that
**Forza Horizon 1 uses zero multi-layer grass-shell or fur-shell shaders**
(`confirmed`, negative result). Instead, world foliage and ground cover are
divided into three distinct subsystems:

1. **Ground grass, weeds, and low shrubs (`.pgeo` kind 2,
   `CProceduralVegetation`)**: deterministic triangle-scattered billboard quads
   packed into 16-byte GPU instance records and expanded on the GPU as
   `D3DPT_QUADLIST` primitives with hardware Alpha-to-Coverage and **no wind
   sway** (`confirmed`). Across Colorado, 3,199 kind-2 tiles produce 7,201
   batches and **8,376,010** grass quads across 3 LODs (100% screen-facing
   billboards, `vegType = 0`).
2. **Distant tree and prop impostor billboards (`.pgeo` kind 7,
   `CProceduralModels`)**: 40-byte `D3DPT_QUADLIST` instances supporting
   camera-facing, non-facing, and 4-sided azimuth-selecting sprites (`confirmed`;
   placement framing also documented in
   [WORLD_GEOMETRY.md](../formats/WORLD_GEOMETRY.md) and
   [WORLD_MATERIALS.md](../formats/WORLD_MATERIALS.md)).
3. **Near 3D trees and foliage**: track `.fxobj` shaders
   (`TREE_DIFF_OPAC_DIRLIGHT_2_2SD.fxobj` and `DIFF_TREEBEND_1.fxobj`, plus
   `_NOANIM` variants) that apply 4-harmonic Crysis-style procedural wind sway
   to 3D tree trunks and canopies (`confirmed`).

### Complete `.pgeo` resource kind census (`confirmed`)

Every `.pgeo` archive member begins with big-endian magic `OEGP` and a kind
enum at `+0x30`:

| Kind | Subsystem | Colorado Tile Count | Role |
| :---: | --- | ---: | --- |
| `0` | `CProceduralPoints` | `0` | Generic procedural point clouds |
| `1` | `CProceduralBillboards` | `0` | Generic procedural billboards |
| `2` | `CProceduralVegetation` | `3,199` | Ground grass, weeds, and low shrub scatter tiles |
| `3` | `CProceduralCharacters` | `1,783` | Trackside crowd spectator clusters |
| `4` | `CProceduralAnimatedObject` | `33` | Single animated world objects |
| `5` | `CProceduralAnimatedScene` | `202` | Multi-object animated trackside scenes |
| `6` | `CProceduralLightGlows` | `278` | World street-light and lamp glow sprites |
| `7` | `CProceduralModels` | `2,031` | Instanced 3D prop/tree meshes and tree billboards |
| `8` | `CProceduralLightMaps` | `444` | Procedural lightmap volumes |

## State

- **Per streamed kind-2 `.pgeo` tile**:
  - Tile bounding box `[LowPoint, LowPoint + ToTopPoint]` (`aabbMin`, `aabbMax`).
  - Three LOD quad buffers (`LOD 0`, `LOD 1`, `LOD 2`), each split into
    `cnt_batches` texture-atlas batches of 16-byte GPU instance records,
    synthesized deterministically on tile stream-in.
  - Authored `lodDists[3]` (metres) and `fadeBand` (metres).
- **Global vegetation tuning**:
  - Default LOD distances `(26.0, 75.0, 150.0) m` and default fade band
    `20.0 m` (overridden per tile when authored).
  - `SizeScale = 1.0` (uploaded to `SizeScale.x`).
  - `DensityScale = 1.0` (when `< 1.0`, reduces submitted quad count per batch
    proportionally).

## Rule

### 1. Kind-2 `.pgeo` binary format (`confirmed` on 3,199 / 3,199 tiles)

Following the common `.pgeo` header (`OEGP`, kind `2` at `+0x30`, tile name,
and texture reference ID list referenced via `+0x40` for grass atlases), the
big-endian payload contains two consecutive blocks:

1. **`CProceduralSurface` (16-byte aligned)**:
   - **64-byte header**: `aabbMin` (`4 x f32` at `+0x00`), `aabbMax` (`4 x f32`
     at `+0x10`), `numVerts` (`u32` at `+0x20`), `numIndices` (`u32` at
     `+0x24`), plus 4 pointer fixup slots (`+0x28..+0x34`).
   - **Packed vertices**: `numVerts * 12` bytes (`6 x u16` per vertex:
     quantized position + surface normal/attributes inside `[aabbMin, aabbMax]`).
   - **Triangle indices** (2-byte aligned): `numIndices * 2` bytes (`u16`).
   - **Triangle flags** (2-byte aligned): `(numIndices / 3) * 2` bytes (`u16`).
   - **Triangle extra data** (4-byte aligned): `(numIndices / 3) * 8` bytes.

2. **`CProceduralVegetation` (4-byte aligned)**:
   - **60-byte header**: `cnt_species` (`u32` at `+0x04`), `cnt_rules` (`u32`
     at `+0x0C`), `cnt_lists` (`u32` at `+0x14`), `cnt_batches` (`u32` at
     `+0x18`), `lodDists[3]` (`3 x f32` at `+0x2C..+0x34`), `fadeBand` (`f32`
     at `+0x38`).
   - **Index lists**: `cnt_lists * 8` bytes of `(count, ptr)` headers followed
     by each list's `count * 4` bytes (`u32[]`).
   - **Species table**: `cnt_species * 44` bytes (`11 x f32` per species:
     `minW`, `maxW`, `minH`, `maxH`, `uv0.x`, `uv0.y`, `uv1.x`, `uv1.y`, plus
     3 tint/scale floats).
   - **Scatter rule table**: `cnt_rules * 64` bytes per rule — `+0x00 seed`
     (`u32`), `+0x04 density` (`f32`), `+0x08 slopeMinDeg` (`f32`), `+0x0C
     slopeMaxDeg` (`f32`), `+0x10 weight` (`f32`), `+0x14..+0x1C lodWeights[3]`
     (`3 x f32`), `+0x20 speciesCount` (`u32`), `+0x24..+0x3C` fixed-16.16
     copies of weights/density/slopes — followed by each rule's `speciesCount *
     4` bytes (`u32[]` species indices).
   - **Batch descriptors**: `cnt_batches * 8` bytes of `(vegType, texRefIdx)`.
     Across all 3,199 Colorado tiles (7,201 batches), 100% have `vegType = 0`
     (screen-facing billboard; `vegType = 1` world-space 3-quad clump shaders
     exist in the binary but have 0 Colorado batches).
   - **3 LOD tables (`LOD 0`, `LOD 1`, `LOD 2`)**: each stores `cnt_batches *
     12` bytes of `(instanceCount, subCount, ptr)` headers followed by each
     batch's `subCount * 4` bytes (`u32[]` triangle/rule list indices).

Across Colorado, only 3 unique `(lodDists, fadeBand)` presets appear:
`(26, 75, 150) m` with `fadeBand = 20 m` (roadside grass), `(100, 300, 500) m`
with `fadeBand = 50 m` (medium shrubs/sagebrush), and `(200, 400, 800) m` with
`fadeBand = 50 m` (far ground cover).

### 2. Deterministic scatter and 16-byte GPU quad packing (`confirmed`)

On tile stream-in, the CPU generates each batch's GPU quad buffer
deterministically:

1. **PRNG**: classic POSIX linear congruential generator seeded per rule:

```text
s_{n+1} = (s_n * 1103515245 + 12345) mod 2^32
u_n     = ((s_{n+1} >> 16) & 0x7FFF) / 32767.0
```

2. **Surface area and slope attenuation**: unpack each `CProceduralSurface`
   triangle, compute its normal and area, and attenuate quad density across
   `[slopeMinDeg, slopeMaxDeg]` using fixed-16.16 weights to obtain the
   triangle's quad count.
3. **Uniform barycentric sampling**: for each quad, draw `r1, r2 in [0, 1]`,
   set `s = sqrt(r2)`, and interpolate surface position and normal with
   barycentric weights `(1 - s, s * (1 - r1), s * r1)`.
4. **16-byte GPU instance record** (expanded on GPU by `quadIdx = floor(vid / 4)`,
   `corner = vid % 4` under `D3DPT_QUADLIST`):

| Byte Offset | Format | Contents |
| :---: | --- | --- |
| `+0x00` | `10_11_11 UNORM` | Position quantized to `[0, 1]^3` inside `[LowPoint, LowPoint + ToTopPoint]` |
| `+0x04` | `2_10_10_10 SNORM` | Surface normal `xyz` (`[-1, 1]`) + per-quad brightness/AO `w` (`[-1, 1]`) |
| `+0x08` | `8_8_8_8 UNORM` | Atlas sprite UV rect `(u0, v0, u1, v1)` |
| `+0x0C` | `16_16 FLOAT` | Swizzled `(halfWidth, height)` in metres |

### 3. Grass billboard shader and render states (`confirmed`)

- **Render state**: two-sided (`CULL = NONE`), opaque (`BLEND = OFF`), hardware
  **Alpha-to-Coverage enabled** in the colour pass (alpha test disabled), and
  an explicit `clip(Diffuse.a * fade - 0.5)` discard in the depth prepass
  (`PROC_VEGETATION_DEPTH_PS`).
- **Per-LOD fade constants**: for each LOD `k in {0, 1, 2}`, upload
  `FadeValues = (lodDists[k] - fadeBand, lodDists[k])` (for example `(55, 75)`
  on LOD 1 and `(130, 150)` on LOD 2).
- **Vertex expansion and lighting (static — no wind sway)**:

```text
P     = LowPoint + pos_unorm * ToTopPoint
fade  = 1.0 - saturate((length(P - CamPos) - FadeValues.x) / (FadeValues.y - FadeValues.x))
alive = (fade > 0.0) ? 1.0 : 0.0
s     = SizeScale.x * alive                     // collapses quad to zero area past FadeValues.y

R_hat = normalize(cross(N, CamLook))
// Corners offset horizontally by ±(halfWidth * s) * R_hat,
// and top corners vertically by +(height * s) * (0, 1, 0) (world +Y up).

I_vert = saturate(dot(N, sunDir)) * sunColor.rgb + ambColor.rgb
tint   = 0.5 + 0.5 * N.w
```

- **Pixel shading (`PROC_VEGETATION_PS` day / `PROC_VEGETATION_NIGHT_PS` night)**:
  - Day pass modulates vertex lighting by screen-space sun shadow
    `ShadowMaskSamp.r`:

```text
I_lit = lerp(ambColor.rgb, I_vert, ShadowMaskSamp.r)
```

  - Night pass adds log-encoded deferred headlights `I_hl` from
    `ShadowMaskSamp.gba` (same `bEnableDeferredLightContribution` equation as
    [WORLD_MATERIALS.md](../formats/WORLD_MATERIALS.md)) without sun-shadow
    lerp:

```text
I_lit = I_vert + I_hl
```

  - Final colour and A2C coverage alpha:

```text
C       = (Diffuse.rgb * c360_0.z * tint) * I_lit
out.rgb = sqrt(abs(C * fog.w + fog.rgb))
out.a   = Diffuse.a * fade
```

### 4. Kind-7 `CProceduralModels` tree billboards (`confirmed`)

Kind-7 `.pgeo` tiles drive both instanced 3D props/trees (LOD distances and
crossfade in [WORLD_GEOMETRY.md](../formats/WORLD_GEOMETRY.md)) and 40-byte
`D3DPT_QUADLIST` impostor billboards through 27 embedded
`PROC_MODEL_BILLBOARD*` shaders (`{FACING, NONFACING, 4SIDED} x {MAIN, DEPTH,
SHADOW, CUBE, NORMAL}`):

- Each 40-byte instance packs position, up vector, normal, multi-view UV rects,
  width/height, per-instance fade offsets, and tint/emissive.
- `4SIDED` shaders compare the horizontal camera-to-billboard direction against
  cardinal axes using `±0.707` dot thresholds to select the matching 4-view
  atlas quadrant.
- Render state matches grass: `CULL = NONE` and hardware Alpha-to-Coverage,
  with `MinNDotLAndShadowPower = (0.4, 1.0, 0.0, 0.75)` on facing billboards
  and `(0.0, 1.0, 0.0, 0.75)` on non-facing billboards.

### 5. 3D tree wind sway (`confirmed`)

3D tree meshes use track shaders `DIFF_TREEBEND_1.fxobj` (trunk/branch bend)
and `TREE_DIFF_OPAC_DIRLIGHT_2_2SD.fxobj` (canopy bend + leaf flutter), plus
`_NOANIM` static variants. Both synthesize four smooth harmonic waves from
`TimeGain.x`:

```text
f = (0.375, 0.193, 0.793, 1.975)
t = TimeGain.x * f + phase(worldPos.x + worldPos.z)
s = abs(2.0 * frac(t) - 1.0)
w = s * s * (3.0 - 2.0 * s)                     // cubic Hermite triangle-wave smoothing
```

- **`DIFF_TREEBEND_1`**: displaces vertices along the horizontal projection of
  `-sunDir` (used as wind direction) scaled by `vc360_3.x * (pos.y / vc360_3.z)`
  and `FadeValues.w`, then **renormalizes distance from the trunk pivot**
  (`normalize(displaced) * origLen`) to prevent stretching.
- **`TREE_DIFF_OPAC_DIRLIGHT_2_2SD`**: combines primary branch sway (`vc360_7`)
  with high-frequency leaf-edge flutter (`vc360_8.xyz`) weighted by vertex
  colour `COLOR0.rgb` along the vertex normal and `+Y`; renders two-sided with
  A2C and explicit alpha clip thresholds (`0.75` in depth prepass, `0.1` in
  shadow pass).

## Rates and timing

- Kind-2 grass quad buffers are generated once when a tile streams in and
  reused until evicted.
- Per-tile frustum/distance culling and LOD fade constants update once per
  frame; grass quads have no per-frame wind animation.
- 3D tree wind advances continuously in real-time seconds via `TimeGain.x`.

## Unknowns

- **Exact 16-bit packed vertex bit-field layout inside `CProceduralSurface`
  (`6 x u16`)**: total size (`12` B/vertex) and triangle unpack call chain are
  confirmed across all 3,199 tiles; per-bit normal quantization beyond the
  position `[aabbMin, aabbMax]` box is probable (standard 3×u16 unorm position
  + 3×s16/u16 normal). A clean-room engine that computes smooth normals from
  the unpacked surface triangles reproduces the same grass anchor normal within
  a few degrees.

## Tolerances

- **Kind-2 `.pgeo` parse**: exact byte-for-byte parse across all `3,199`
  Colorado tiles (`0` trailing bytes, `7,201` batches, `8,376,010` quads).
- **Distance culling**: zero-area collapse exact at `length(P - CamPos) >=
  FadeValues.y`.
- **Tree wind phase**: matches harmonic frequencies `(0.375, 0.193, 0.793,
  1.975)` within `1e-4`.

## Tests

1. **Colorado kind-2 census**: verify `3,199` kind-2 `.pgeo` tiles, `7,201`
   batches (all `vegType = 0`), `8,376,010` quads (`4,317,785` LOD 0,
   `3,210,599` LOD 1, `847,626` LOD 2), and exactly 3 `(lodDists, fadeBand)`
   presets: `(26, 75, 150) / 20`, `(100, 300, 500) / 50`, and
   `(200, 400, 800) / 50`.
2. **Shader census**: confirm `0` grass-shell / fur-shell `.fxobj` or embedded
   shaders; `9` `PROC_VEGETATION*` / `PROC_WORLD_VEGETATION*` embedded shaders;
   and `27` `PROC_MODEL_BILLBOARD*` embedded shaders.
3. **Synthetic scatter & fade test**: verify the POSIX LCG produces
   deterministic `u_0 = ((seed * 1103515245 + 12345) >> 16 & 0x7FFF) / 32767.0`,
   barycentric weights sum to `1.0`, and `fade` ramps linearly from `1.0` at
   `FadeValues.x` to `0.0` (with `alive = 0`) at `FadeValues.y`.
