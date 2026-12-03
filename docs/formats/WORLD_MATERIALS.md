# World materials: Colorado vertices, materials and textures

Status: specification role, 2026-11-20. Our own reading of the player's
files and of the RI-0.4 free-roam frame dump; no disassembly, decompiled
code or game data is reproduced here ([LEGAL.md](../LEGAL.md)). It
continues [WORLD_GEOMETRY.md](WORLD_GEOMETRY.md), which covers the
render models' positions, index lists and placements. The reader is
[`tools/re/world-materials.py`](../../tools/re/world-materials.py).

## Summary

What an engine can draw from this page: every Colorado render model
with its own textures. Each step below is checked over all 14,291 render
models of `bin.zip` and against the draws of one free-roam frame.

- **Vertex.** A mesh object's vertex is its effect's vertex declaration
  packed in order: position three f32, then 4 bytes for each normal,
  texture coordinate, tangent or colour. That gives the stride in all
  48,052 submeshes that have a material. In the frame, the vertex
  fetches of all 667 colour draws whose shader the dump kept read
  exactly those offsets and formats.
- **UV.** Texture coordinates are 16-bit fractions scaled per submesh by
  one constant (`uvOffsetScale`, vertex constant c0) stored in the
  model's command section: UV = offset + scale × raw / 65535. The model
  holds one per submesh for 14,193 of 14,291 models. In the frame, the
  game set exactly that constant in 759 of 761 colour draws.
- **Material.** A model lists its materials after the meshes: an effect
  (shader) path, vertex and pixel constants, and one value per texture
  slot. The value indexes the model's texture list in the ribbon's
  `Colorado_00.pvs`, which names a texture record, whose ID is the
  texture's file name `_0x<ID>`. In the frame, 1,678 of the 2,102
  sampled slots that list a texture with a file are bound to that
  texture's bytes; nearly all the others are bound at a streaming
  size (below).
- **Texture.** `_0x<ID>.bix` (header and mip chain) with `_0x<ID>_B.bix`
  (the base level), or a CAFF `_0x<ID>.bin`, hold DXT1, DXT3, DXT5 or DXN
  blocks in the console's tiled layout: the `.xds` rules of
  [CARS.md](CARS.md) with one change to the size of the last region.
  Every one of the 5,234 `.bix` pairs and 2,962 of the 2,965 CAFF
  textures fits the layout to the byte, and decoded levels are
  recognisable pictures whose mips agree.
- **Small textures.** The `.bundle` members hold the textures of 16 × 16
  texels or less, per streaming region: the low levels the game binds
  while a file streams in, and the only copy of the record types 1 and 3,
  which have no file. Most of those are one colour: white `AO`, black
  `Light_Map`, and a dark grey (33, 34, 33) on the power-line cables
  ([Small textures](#small-textures-bundle)).
- **Slot roles.** The effect's sampler names give each slot's role.
  Slot 0 is the main diffuse (`Diffuse_Texture` or `Blend_A`) in every
  effect but the lake; `Light_Map` is always slot 7.

- **First pass.** [Minimal recipe](#minimal-recipe-first-pass) gives
  a drawable shading rule (albedo × AO × sun and sky, the frame's blend
  state per family) and [Reference frame](#reference-frame) a capture
  with its matrix to compare against.

Open: the material constants' meaning beyond names, what the 98 models
without a UV constant use, and the game's exact shading formulas.

## Vertex layout

### The rule

Each material names an effect (`shaders\track\<name>.fx`; the compiled
effect is `shaders/track/<NAME>.fxobj` in `bin.zip`). Each vertex
shader in the effect carries a vertex declaration: a list of
(usage, usage index) pairs. The vertex is that declaration packed in
its stored order, with these sizes and formats:

| Usage | Size | Format | Decode |
| --- | --- | --- | --- |
| POSITION | 12 | three big-endian f32 | x, y, z in the model's space (WORLD_GEOMETRY) |
| NORMAL | 4 | 2_10_10_10, signed normalised | one big-endian u32: x bits 0-9, y bits 10-19, z bits 20-29, each a two's-complement 10-bit value / 511; bits 30-31 unused |
| TANGENT | 4 | 2_10_10_10, signed normalised | as NORMAL |
| TEXCOORD n | 4 | 16_16, unsigned normalised | two big-endian u16, u first, then v; dequantise with the submesh's `uvOffsetScale` (below) |
| COLOR | 4 | 8_8_8_8, unsigned normalised | four bytes, in memory order A, R, G, B; the shader's COLOR is (R, G, B, A) = (stored byte 1, byte 2, byte 3, byte 0) / 255 (see [Colour byte order](#colour-byte-order)) |

Pick the declaration whose packed size equals the object's stride
(effects also hold position-only shaders for depth and shadow passes,
which are not used for the layout). Confidence: confirmed.

- Over all 48,052 submeshes with a material, exactly one packed size of
  the effect's declarations equals the stride every time.
- In the frame, 667 colour-pass draws (draws whose pixel shader is one
  of the material's effect) kept their vertex shader in the dump, and
  every vertex fetch they make from the model's buffer reads the
  offset and format the packed declaration gives. A shader may skip an
  element (84 draws of stride 20 read only position and the texture
  coordinate at 16); the offsets do not move.
- Normal x in the low bits: the decoded normal agrees with the face
  normal of the submesh's triangles to a mean |cos| of 0.98 to 1.0 on
  six sampled road, terrain and building submeshes (a one-off probe, not
  in the reader), against 0.76 to 0.99 with the components reversed. u first: the last texture coordinate of
  lightmapped effects lands in [0, 1] (below) only read that way.

The common layouts per stride (offsets in bytes):

| Stride | Layout | Effects (submeshes) |
| --- | --- | --- |
| 16 | position 0, TEXCOORD0 12 | trees' leaf cards (`TREE_DIFF_OPAC_DIRLIGHT*`; 74), 7 others |
| 20 | position 0, NORMAL 12, TEXCOORD0 16 | buildings and props (`H_DIFF_*`; 8,193), 80 others |
| 24 | position 0, NORMAL 12, TEXCOORD0 16, TEXCOORD1 20 | `H_DIFF_*` with AO or lightmap (6,958), flagpoles (72) |
| 28 | position 0, NORMAL 12, TEXCOORD0 16, TEXCOORD1 20, COLOR 24 | terrain blends `H_BLND1/2/2B/3` (8,449), `H_VBLND` (1,634), 125 others |
| 32 | position 0, NORMAL 12, TEXCOORD0 16, TEXCOORD1 20, TEXCOORD2 24, COLOR 28 | roads `H_ROAD` (5,143), `H_VBLND` (6,088), `H_BLND3` (2,262) |
| 36 | position 0, NORMAL 12, TEXCOORD0 16, TEXCOORD1 20, TEXCOORD2 24, TANGENT 28, COLOR 32 | roads with a normal map (`H_ROAD_*NORM*`; 8,374), `H_VBLND` (378) |

The packed rule, not this table, decides: some effects order their
elements differently at the same stride.

| Effect | Stride | Packed layout |
| --- | --- | --- |
| `ADD_DIFF_OPAC_RGBA` (30 submeshes) | 24 | position, COLOR 12, TEXCOORD0 16, TEXCOORD1 20 |
| `BUNTING_*` (30 at stride 24) | 24 | position, NORMAL 12, TEXCOORD0 16, COLOR 20 |
| `TREE_DIFF_OPAC_DIRLIGHT_2_2SD` (7 at stride 24) | 24 | position, TEXCOORD0 12, NORMAL 16, COLOR 20 |
| `ANIM_FLAG_*` (75 at stride 32) | 32 | position, TEXCOORD0 12, COLOR 16, TANGENT 20, TEXCOORD1 24, TEXCOORD2 28 |
| `LAKE_*` (34) | 32 | position, NORMAL 12, TEXCOORD2 16, COLOR 20, TEXCOORD0 24, TANGENT 28 |
| `DIFF_GLOW_1` (1) | 28 | position, NORMAL 12, TEXCOORD0 16, TEXCOORD2 20, COLOR 24 |

Reading the declaration needs the effect container's vertex shader
metadata; [the shader corpus tool](../../tools/extract-fh1-shader-corpus.py)
documents that layout. An engine that does not want to read `.fxobj`
files can use the stride table plus the exceptions above, keyed by
effect name.

### Colour byte order

Engine question Q38, settled 2026-11-20 (confirmed for the frame). A
colour element's four stored bytes are A, R, G, B, and every world
shader sees them as COLOR = (R, G, B, A), that is COLOR.x is the
**second** stored byte and COLOR.w the **first**:

- The console reads an 8_8_8_8 element as one 32-bit word with the
  byte swap of its fetch constant; all 1,773 8_8_8_8 vertex fetches of the frame
  use the 8-in-32 swap, so the element's x is the last stored byte, y
  the third, z the second and w the first.
- All 493 colour fetches among the 1,367 tied world draws (every `H_VBLND`,
  `H_BLND*` and `H_ROAD` family the frame drew) put the fetched
  components into the shader register in the order z, y, x, w, which
  makes the register (byte 1, byte 2, byte 3, byte 0).
- The data agree: on the frame's `H_VBLND` submeshes byte 0 stays
  between 152 and 255 (5 distinct values), while byte 1, the terrain
  layer weight, spans 0 to 255.

Which component a family uses:

| Family | Uses | Stored byte |
| --- | --- | --- |
| `H_VBLND` (not `DECAL`) | layer weight from COLOR.x | 1 (R) |
| `H_VBLND_DECAL_*` | opacity from COLOR.w; its RGB is multiplied by a constant that is 0 in the frame | 0 (A) |

So an engine that found the decals right only with the first stored
byte was right about the byte; the recipe below now names it as
COLOR.w.

### UV dequantisation: `uvOffsetScale`

All texture coordinates of a submesh are dequantised with one
four-float constant, (offset u, offset v, scale u, scale v):

```text
u = offset_u + scale_u × raw_u / 65535
v = offset_v + scale_v × raw_v / 65535
```

The vertex shaders name vertex constant c0 `uvOffsetScale`; c1 is
`positionScale` (1, 1, 1, 1 in every draw seen) and c2
`positionOffset` (zero), so positions need no dequantising.

**Where it is stored.** After the shader path list (below) a model holds
a command section: pre-built GPU register writes for its draws. Among
them is a write of 16 or 32 dwords to the vertex constants from c0,
whose first four floats are the `uvOffsetScale` and whose next four are
(1, 1, 1, 1). These writes come one per submesh, in file order (object
by object, submesh by submesh), and the whole run repeats once per
render pass with the same values; take the first n for n submeshes.
The PM4 packet framing is the console's public one; the exact header
words are in `site/findings` and the reader (`uv_constants`).

| Measure | Count |
| --- | --- |
| Models with at least one write per submesh | 14,193 of 14,291 |
| Models with no such write at all | 98: 79 `H_ROAD` decal models (`MT_Area02_Decals*` and similar), 18 tree models, 1 other |
| Colour-pass draws of the frame whose c0 equals the submesh's value | 759 of 761 |

Confidence: confirmed for the dequantisation and for the per-submesh
value (the frame); probable for the "first n in file order" reading
(the two misses are one road model, `coloradoout.09271`, where two of
its five submeshes take each other's value, so the order is not always
file order). For the 98 models without a write the value is open;
offset (0, 0) and scale (1, 1) is the engine's choice.

**Lightmap coordinates.** In effects whose name ends in `_LM`, the last
texture coordinate of the declaration (TEXCOORD1, or TEXCOORD2 on
roads) lands in [0, 1] after dequantisation for 20,352 of 22,432
submeshes (all vertices, within 0.01, up to 500 vertices a submesh).
That is the lightmap's (and the per-model AO map's) coordinate:
probable. TEXCOORD0 is the tiling surface coordinate (road and terrain
values run to the hundreds).

## Materials

### Material records

After the last mesh object (WORLD_GEOMETRY.md, "After the objects"), all
values big-endian:

| Field | Size | Meaning | Confidence |
| --- | --- | --- | --- |
| tags | 4 × u32 | 1, 1, 1, 1 | constant (all models) |
| material count | u32 | | confirmed |
| materials | | see below, one per material | confirmed |
| tag | u32 | 1 | constant |
| shader count | u32 | | confirmed |
| shader paths | count × (u32 length, bytes) | `shaders\track\h_road_diff3_norm1_noise_ao_lm.fx` and similar; strip trailing NULs | confirmed |
| command section | to the end | pre-built register writes for the draws (holds `uvOffsetScale`, above) | partly decoded |

One material:

| Field | Size | Meaning | Confidence |
| --- | --- | --- | --- |
| tag | u32 | 3 | constant |
| effect | u32 | index into the shader path list | confirmed: in the frame every colour draw's pixel shader is one of that effect's |
| zero | u32 | 0 | constant |
| tag, n | 2 × u32 | 1, number of vertex constants | confirmed |
| vertex constants | n × 4 × f32 | effect parameters for the vertex shader (n is 0 in most materials) | probable |
| tag, n | 2 × u32 | 1, number of pixel constants | confirmed |
| pixel constants | n × 4 × f32 | effect parameters: in the frame they are the pixel shader's float constants from its first material parameter on, in order | confirmed (values), meaning per effect not decoded |
| tag, n | 2 × u32 | 1, number of texture slots (8) | confirmed |
| texture slots | n × i32 | per fetch slot 0..n−1: an index into the model's texture list, or −2 (no texture; 110,038 slots) or −1 (bound at run time; 2,178) | confirmed |

A submesh's material is its header's material index (WORLD_GEOMETRY.md).
Counts: all 14,291 models parse; 47,749 materials for 48,053 submeshes
(230 models share a material between submeshes). One submesh, in
`coloradoout.10531`, has material index all ones and the material name
`ErrorShader`: skip it.

Pixel constants seen on terrain and roads look like per-layer UV tiling
and tints: (1, 1, 1, 1), (4, 4, 2, 2), (1.1, 1.1, 1, 1), (5, 3, 1.5,
0.5). Their names come from the effect's constant table (for example
`Blend_A` tiling); this page does not decode them, and the minimal
recipe below does not need them.

### From a texture slot to a file

`Ribbon_00/Colorado_00.pvs` holds, besides the object table
(WORLD_GEOMETRY.md), two tables that link materials to files:

**Texture records.** At offset 0xAF (175) a u32 count, 19,613, then that
many 28-byte records, unaligned:

| Offset | Size | Field | Confidence |
| --- | --- | --- | --- |
| 0 | u32 | texture ID: the file is `_0x%08X.bix` (with `_0x%08X_B.bix`) or `_0x%08X.bin`, upper-case hex | confirmed |
| 4 | u32 | record index (the value the per-model lists hold) | confirmed |
| 8 | 2 × f32 | 1.0, 1.0 | constant |
| 16 | 10 bytes | zero | constant |
| 26 | u8 | flag: 1, or 0 for 75 records | probable (see below) |
| 27 | u8 | type: 4 a `.bix` pair (5,234), 0 a CAFF `.bin` (2,965), 1 no file (11,409), 3 no file (5); types 1 and 3 live only in the `.bundle` members ([Small textures](#small-textures-bundle)) | confirmed (the counts match the files one to one) |

**Per-model texture lists.** After the object table: a u32 count, 14,560,
then three u32 (2, 0, 1), then 14,560 lists. List j belongs to render
model member j + 1 (`coloradoout.%05d` with that number):

| Field | Size | Meaning | Confidence |
| --- | --- | --- | --- |
| k | u32 | | confirmed |
| effects | k × u32 | indices into the `.pvs` shader name list (0-172): the model's effects | probable |
| box | 15 × f32 | an oriented box: a 3×3 rotation, a centre, half extents | probable |
| t | u32 | | confirmed |
| textures | t × u32 | texture record indices; a material's slot value i means entry i | confirmed |

The lists end at a fixed point followed by data not decoded. Earlier
these lists were read as "clusters" (WORLD_GEOMETRY.md, Ruled out);
they are per-model resource lists.

So: slot s of a material holds value i ≥ 0 → entry i of the model's
list → texture record → texture ID → file.

| Slot values over all materials | Count |
| --- | --- |
| a record of type 4 whose `.bix` pair exists | 161,392 |
| a record of type 0 whose `.bin` exists | 27,537 |
| a record of type 1 (no file) | 13,232 |
| a record of type 3 (no file) | 214 |
| −2, no texture | 110,038 |
| −1, set at run time | 2,178 |
| past the end of the model's list | 2 |

**Checked against the frame.** For every texture slot a colour-pass draw
samples (from the pixel shader's texture fetches):

| Outcome | Slots |
| --- | --- |
| bound at the listed texture's size, bytes equal to its file | 1,479 |
| bound at the listed texture's size, both all zero (lightmaps, slot 7) | 90 |
| bound at half size from the listed texture's mip chain alone, bytes equal (the base level not loaded yet) | 95, plus 14 all-zero lightmaps |
| bound at a small size (16 × 16 for most, down to 8 × 1): the listed texture's low levels while it streams in, from the `.bundle` members (a later `check-dump` pass with the depth check's members: 181 such bindings equal the record's bundle entry byte for byte, 3 are not identified) | 414 |
| one of the 3 CAFF textures not decoded (below), bound at 256 × 256 | 6 |
| record type 1 or 3: a 4 × 4 texture is bound, the record's bundle entry (in the later pass 80 of 80 such bindings equal it byte for byte) | 22 |
| animated flags: another texture of the flag set is bound | 4 |
| list value −1: a runtime texture (4 × 4 to 256 × 256) | 55 |
| slots 8 and up (shadow map, shadow mask; not in the material) | 633 |

Apart from the animated flags, no slot shows another texture in full
than the listed one. Confidence: confirmed. Flag-0 records: in an earlier pass with
a different matching rule some flag-0 records were bound to another
texture with the same content; the engine can ignore the flag.

### Slot roles

The effect's pixel shader constant table names its samplers. Over the
173 track effects:

- slot 0 is `Diffuse_Texture` (buildings, props, trees, flags) or
  `Blend_A` (roads and terrain), in every effect except `LAKE_*` (a
  cube map, normal maps A and B) and one effect with no sampler;
- slot 7 is `Light_Map` whenever the effect has one;
- `AO` (roads, terrain) sits in slot 4, 5 or 6 and `AOMap` (props) in
  slot 5, depending on the effect; `Splat` (terrain blend weights) is
  slot 2 on `H_BLND*`, where roads have `Noise`;
- `NormalMap` is slot 1 on `H_DIFF_*NORM*` and slot 3 on roads and
  terrain; DXN normal maps hold x and y only.

`world-materials.py samplers` lists every layout (82 distinct slot sets,
and one effect without samplers).
Slot uses with a file, by sampler (all materials):

| Sampler | Slot uses | Note |
| --- | --- | --- |
| `Blend_A`, `Blend_B`, `Blend_C` | 32,156, 28,957, 17,967 | road and terrain layers, DXT1 sRGB |
| `Diffuse_Texture` | 14,557 | DXT1 or DXT5 sRGB |
| `AO` / `AOMap` | 22,718 / 4,188 | per-model, DXT1 linear, mostly CAFF `.bin` |
| `Light_Map` | 17,386 | per-model, DXT1 sRGB; **9,661 of the uses are all-zero textures** |
| `Noise`, `Modulate`, `Splat` | 12,713, 9,451, 10,606 | |
| `NormalMap` (A, B) | 9,409 | DXN |
| `SpecularMap` | 7,419 | |

## Texture payloads

### The format word

Both containers carry the texture's Direct3D format word (the console's
`D3DFORMAT`). Its fields, by the console's published fetch layout:

| Bits | Field | Values seen |
| --- | --- | --- |
| 0-5 | texel format | 18 DXT1 (BC1), 19 DXT2/3 (BC2), 20 DXT4/5 (BC3), 49 DXN (BC5, two channels) |
| 6-7 | endian | 1: swap the bytes of each 16-bit word |
| 8 | tiled | 1 in every texture |
| 9-14 | sign of x, y, z (two bits each) | 0 linear, or 3 on all three: gamma (sample as sRGB) |

| Container | Format | Gamma | Linear |
| --- | --- | --- | --- |
| `.bix` | DXT1 | 3,717 | 1,369 |
| `.bix` | DXT5 | 92 | 13 |
| `.bix` | DXT3 | 2 | 0 |
| `.bix` | DXN | 0 | 41 |
| CAFF `.bin` | DXT1 | 778 | 2,175 |
| CAFF `.bin` | DXT5 | 9 | 0 |

The gamma reading is probable: colour textures (diffuse, layers,
lightmaps) carry it, data textures (normal maps, AO, noise, splat
weights, specular) do not. The console's gamma curve is a piecewise
approximation of 2.2; sRGB is close enough for a first pass.

### `.bix` and its `_B` twin

`_0x<ID>.bix`, big-endian header of 28 bytes:

| Offset | Size | Field |
| --- | --- | --- |
| 0 | 4 bytes | `BIX1` |
| 4 | u32 | width |
| 8 | u32 | height |
| 12 | u32 | level count (base included) |
| 16 | u32 | format word (above) |
| 20 | u32 | total payload size (base + chain) |
| 24 | u32 | base level size |

After the header: the mip chain (levels 1 and up, then the packed tail),
total − base bytes. `_0x<ID>_B.bix` is the base level alone, no header,
exactly the base size. Confidence: confirmed (all 5,234: file sizes
equal the header's, and the layout below gives both sizes).

The game streams the two halves separately: in the frame, 109 slots
were bound at half size from the `.bix` chain alone (its level 1 is the
first thing in the file), while the `_B` base was not yet resident.

### CAFF `.bin`

`_0x<ID>.bin` starts with `CAFF` and a version string; a `.data`
section at 0x190 holds the type string `texture`, its own version
string, then the format word (u32 at 0x1A8), a resource kind (u32 at
0x1AC), width and height (u16 each at 0x1B4 and 0x1B6), the level count
(u8 at 0x1C0) and the size B of the block that follows (u32 at 0x1C4).
At 0x1C4 + B is the length L of the source-path string the texture was
built from, and the string itself (with its terminating zero) starts
8 bytes later. 0x40 bytes follow the string, unaligned; one of them,
the u32 at string end + 0x1A, is the texel size. The texels (`.gpu`)
start at the next 4-byte boundary after those 0x40 bytes and run to the
end of the file, base level first:

| | Colorado | ColoradoDirt (Rally) |
| --- | --- | --- |
| path length L (2D texture) | 100 | 118 |
| texels start | 0x2B0 (688) | 0x2C4 (708) |

The offset is not fixed: it moves with the path. Every Colorado path is
100 bytes long, which is why a fixed 0x2B0 reads Colorado; the Rally
expansion's textures were built in another source branch with an
18-byte longer path, so their texels start 20 bytes later, and a
reader with a fixed 0x2B0 sees 20 extra bytes at the end and every
block 20 bytes off. The version strings, format words and layout are
otherwise the same: ColoradoDirt has no other CAFF variant. With the
offset taken from the path length, the texel size field equals the
bytes to the end of the file in all 4,789 CAFF files of both tracks
(2,965 and 1,824), and 2,962 and 1,821 payloads equal the 2D layout.

The other 3 of each track (Colorado `_0x00000D9D`, `_0x00001A09`,
`_0x00002A9D`; ColoradoDirt `_0x000001A3`, `_0x00000793`,
`_0x0000192A`) have resource kind 2 (kind 0 for all the others), a
block size B 4 smaller (0x3C), 256 x 256, one level, DXT1 and 196,608
texel bytes: six times the 32,768 of one 256 x 256 DXT1 level. They
are probably cube maps (six faces, one 32,768-byte region each, in
face order); the frame bound them at 256 x 256 (below). Face order and
untiling are not verified, so they are not decoded.

Confidence: confirmed for the offset rule and the sizes (all 4,789
files); probable for the six-face reading.

### Layout and untiling

The `.xds` rules of [CARS.md](CARS.md) ("`.xds`: textures") apply, with
these differences:

- Every `.bix` texture is a power of two on each side (8 to 1,024).
  Twelve Colorado CAFF textures are not: ten are 768 wide (768 × 256 or
  768 × 128), `_0x000010F2` is 255 × 256 and `_0x00004578` is 7 × 256.
  These are the stored sizes, not misreads: the level counts (10 for
  the 768-wide ones, 9 for the other two) are those of the stated
  largest side, the payloads fit the layout with a pitch of whole
  32-block tiles, and `_0x000010F2` decodes to a coherent picture with
  its last column. Decode ceil(width / 4) blocks per row and crop. All
  have the packed-tail layout; the header pitch is not stored: use the
  width.
  ColoradoDirt has 13 such: eleven 768 wide (`_0x00000B64` is 768 x
  128, the other ten 768 x 256), `_0x00000399` 255 x 256 and
  `_0x000032BF` 7 x 256, with the same level counts. With the texel
  offset of [CAFF `.bin`](#caff-bin) all 13 fit the layout to the byte:
  a reader that fails only these mishandles the width, not the file.
- **The last region is trimmed.** Each level up to the tail gets a
  region of whole 32 × 32-block tiles rounded to 4,096 bytes, as for
  `.xds`; but the last region (the packed tail, or the last level when
  the chain stops before the tail) is only as large as the tiled bytes
  its levels touch, rounded up to 4,096. A square DXT1 or DXT5 tail is
  4,096 bytes, a 2:1 DXT5 tail 8,192.
- A `.bix` base level is the `_B` file, whatever its size: a base under
  32 blocks tall can be smaller than a full tile row (a 128 × 32 DXT1
  base is 4,096 bytes).
- A CAFF texture whose levels are all in the tail is one full region.

Each 8- or 16-byte block sits at the console's standard 2D tiled offset
inside its region (`tiled_offset` in the reader, as in the `.xds`
decoder) and has the 16-bit byte swap of its endian field. After
untiling and swapping, the blocks are ordinary BC1, BC2, BC3 and BC5
blocks: an engine can upload them as such (or decode them with the
`.xds` decoder's block code, which is the same).

Confidence: confirmed for the sizes (5,234 of 5,234 `.bix`, 2,962 CAFF)
and for decoding: road, normal (DXN), AO, lightmap and building
textures decode to plausible images, and levels 1, 5 (in the tail), 6
and 8 of a 512 × 512 DXT1 average to the same colour as the base
(within 4 of 255 per channel). The texels the frame bound are byte for
byte the files' (above), so the files need no conversion beyond this.

### Small textures (`.bundle`)

Engine question Q44(a), answered 2026-11-20. The 146 `_0x1NNNNNNN.bundle`
members of `bin.zip` hold small textures, keyed by **texture record
index** (the record's +4 field, not its texture ID). All values are
big-endian:

| Field | Size | Meaning | Confidence |
| --- | --- | --- | --- |
| count | u32 | number of entries | confirmed (every bundle parses to its last byte) |
| per entry: record | u32 | texture record index | confirmed |
| width, height | 2 × u32 | texels, 16 or less on each side (4 × 4 in 47,648 entries) | confirmed |
| levels | u32 | mip levels | confirmed |
| format | u32 | the D3DFORMAT word, as in [The format word](#the-format-word) | confirmed |
| marker | u32 | all ones | constant |
| size | u32 | payload bytes: 1,024 (17,550 distinct entries), 2,048 (109) or 4,096 (526) | confirmed |
| payload | size bytes | the texture as the console holds it: every level in one packed-tail region | confirmed |

The 146 bundles hold 174,187 entries for 18,185 distinct records; a
record that appears in several bundles has the same payload in all of
them, so an engine can take any one. By record type: 10,082 of type 1,
all 5 of type 3, 5,148 of type 4 and 2,950 of type 0. For a record with
a file the entry is its low levels, which the game binds while the file
streams in (the small bindings of the table above). For type 1 and 3 it
is the only copy: the reference to "no file" in the record table means
"bundle only".

**Decoding.** Read the payload with the CAFF rules of
[Layout and untiling](#layout-and-untiling) for a texture whose levels
are all in the packed tail: blocks at the tiled offsets of the tail
region, 16-bit byte swap per the endian field. For the common 4 × 4
DXT1 entry with three levels the levels are single blocks at byte
offsets 256 (level 0), 32 (level 1) and 8 (level 2) of the payload, and
the rest of the 1,024 bytes is zero. The payload stops at the last byte
the levels touch, rounded up to 1,024 or a larger size; 18,161 of the
18,185 distinct entries fit their payload this way, and 24 read past it
with these rules and are open.

**What the type-1 and type-3 textures hold.** Over all material slots
that name one (`world-materials.py bundles`), by the slot's sampler and
the entry's level-0 texels:

| Sampler | Slot uses | Level-0 texels |
| --- | --- | --- |
| `AO` | 5,161 | white (255, 255, 255) in 5,104; 57 other |
| `Light_Map` | 4,677 | black (0, 0, 0) in all |
| `AOMap` | 1,593 | white in 1,590 |
| `Diffuse_Texture` | 963 | one colour per record: (33, 34, 33) in 925 (see below), others such as (181, 181, 181), (239, 16, 16), (17, 132, 239); 13 black or transparent black |
| `SpecularMap`, `NormalMap`, `Blend_C`, `Modulate`, `Cube_Map`, others | 386 | one colour each, except 7 transparent-black `Blend_A` |
| any, record in no bundle | 666 (`Light_Map` 298, `AO` 287, `AOMap` 81) | no data |

10,084 of the 10,087 type-1 and type-3 entries are a single colour (the
three others mix a colour and transparent texels). All five type-3
records are magenta (255, 0, 255), four linear and one gamma; in the
frame they sit in mask and AO slots of `H_VBLND_NORM_MASK*` and
`H_DIFF_SPEC_OPAC_2` materials. Whether magenta there is data (R and B
on, G off) or a placeholder colour is open; bind it as stored.

**The power-line cables** (`coloradoout.05367` to `05468`, `H_DIFF_1`):
all 102 cable materials name record 4,203 (`_0x0000108E`, type 1) in
slot 0. Its entry is a 4 × 4 DXT1 gamma texture with 3 levels whose
level-0 texels are all (33, 34, 33) and levels 1 and 2 (33, 33, 33),
alpha 255, in sRGB: a near-black grey, about 0.015 linear. The same
record is slot 0 of 925 materials in all (913 `H_DIFF_1`, 12
`H_DIFF_1_LM`). The cables' material pixel constant is (1, 1, 1, 0) on
100 of them and (4, 4, 1, 0) on 2: with a one-colour texture the UV
does not matter. In a day frame at the GuardRail spot of
[COLLISION.md](COLLISION.md#bare-guardrail-walls-engine-question-q44)
(2026-11-20) the six cable colour draws bind exactly this entry, draw
opaque with no alpha test and no alpha to coverage, and the cables show
as thin near-black lines against the sky. Confidence: confirmed (the
bound texture equals the bundle entry byte for byte for those 6 draws
and for 80 of 80 type-1 and type-3 bindings in the free-roam frame).

**Engine rule.** Read type-1 and type-3 slots from the bundles. For the
666 slot uses whose record is in no bundle (all `AO`, `AOMap` and
`Light_Map`), use white for `AO` and `AOMap` and black for `Light_Map`,
as 99 % of the bundled entries in those roles are (interim; what the game
binds for them was not observed).

## Minimal recipe (first pass)

A recipe to draw Colorado recognisably, not the game's shading. Each
step says how sure it is; "engine's choice" marks where the game's rule
is not known and any reasonable choice will do for now.

1. **Geometry and UVs.** Decode the vertex with the packed declaration;
   dequantise every TEXCOORD with the submesh's `uvOffsetScale`
   (confirmed). Call TEXCOORD0 the surface UV and the last TEXCOORD of
   an `_LM` or `_AO` effect the lightmap UV (probable).
2. **Albedo.** Sample slot 0 (`Diffuse_Texture` or `Blend_A`) at the
   surface UV, as sRGB when its format word says gamma (confirmed slot
   and texture; probable that slot 0 alone uses the plain surface UV).
   Roads and terrain blend two or three layers (`Blend_A`, `Blend_B`,
   `Blend_C`), each tiled by the material's pixel constants; the
   terrain rules (UVs, tilings, `Splat` at TEXCOORD1, vertex-colour
   weights on `H_VBLND`) are in
   [Terrain shading](#terrain-shading). The road weights (vertex
   colour R, G, B, which sum to 255 on many road vertices) are still a
   guess.
3. **Ambient occlusion.** `AO` or `AOMap` (linear) at the lightmap UV
   (per-model textures, unit UVs, white where open). On the terrain
   effects it scales the light by 0.05 + 0.95 × AO (see
   [Terrain shading](#terrain-shading)); multiplying the albedo by it is
   the simpler stand-in. Its slot follows from the sampler names, which
   the engine can read from the `.fxobj` constant table: `AOMap` is
   always slot 5; `AO` is slot 5, or 6 when slot 5 is `Blend_C` (17
   effects), or 4 when slots 5 and 6 are `Blend_C` and `Modulate`
   (4 road effects, `H_ROAD_DIFF3_*NOISE_MODULATE_AO*`); 89 of the 172
   effects with samplers have neither. `world-materials.py samplers
   --verbose` lists every effect's slots.
4. **Lighting.** The effects are lit by a sun and a two-colour sky. The
   frame's values (daytime, read from the constants of the colour draws
   checked; the census did not compare them across all 761):

   | Constant | Value |
   | --- | --- |
   | `sunDir` | (0.3848, 0.8754, 0.2926) in the game frame; (0.3848, 0.8754, −0.2926) in the file frame |
   | `sunColor` | (0.9695, 0.8358, 0.584), w 20 |
   | `skyColor` | (0.1687, 0.2229, 0.2746) |
   | `groundColor` | (0.1788, 0.1729, 0.1024) |
   | `ambColor` (props) | (0.1717, 0.2079, 0.2229) |
   | fog | `FogColor` (0.091, 0.1374, 0.1446), `FogColor2` (0.2233, 0.2232, 0.2232); `FogConsts2` (200, 4,000, 0.9, 4.9949) |

   `sunDir` is in the game frame: at a world-space draw the track
   vertex shader's world matrix (and its inverse transpose) is the z
   negation, so normals reach the pixel shader in the game frame. For
   the file frame, negate `sunDir`'s z; a local-space model's normals
   also take its placement's rotation (WORLD_GEOMETRY.md). A plausible first pass (engine's choice):
   colour = albedo × AO × (sunColor × max(0, N·sunDir) + mix(groundColor,
   skyColor, 0.5 + 0.5 N·up)), then the engine's own exposure. "Unlit",
   albedo × AO, is also fine for a first frame.
5. **Lightmap.** Do not multiply by `Light_Map`. 9,661 of its 17,386
   uses name an all-zero texture, and every lightmap the frame bound
   from its file (104 slots) was all zero, while the surfaces they sit
   on are lit; 105 more were bound at a 16 × 16 streaming size. The
   non-zero ones decoded (8, on `_EMISSIVE_` and `_AO_` effects) are
   gamma DXT1 atlases, mostly black (mean 5 to 35 of 255, 6 to 37 % of
   texels above near-black) with bright patches such as rows of
   windows: light to add, not an occlusion term to multiply. The pixel
   shaders that sample it also read `EmissiveSwitchOnThreshold` and
   `TimeGain`, so it is light added at night (lamps, windows):
   probable. Leave it out by day.
6. **Transparency.** In the frame no scenery draw used the alpha test;
   these did not write opaquely (blend source alpha, one minus source
   alpha): road decals (`H_ROAD_*_BLEND_*`, 15 draws), `H_VBLND_DECAL_*`
   (18) and the lake (5). Trees (18 draws) and most props (297) drew
   opaque with alpha to coverage (the multisampled scene pass; see
   Rendering, "alpha to coverage and late depth", on the docs site).
   Their diffuse textures carry the cut-out in alpha: decoded
   `TREE_DIFF_OPAC` diffuses are DXT1 with 76 to 81 % transparent
   texels, `OPAC` prop diffuses DXT5 or DXT1 with shaped alpha. That
   the shader's output alpha is the diffuse alpha is probable. An
   engine without multisampling can alpha-test at 0.5 the draws whose
   slot-0 texture has alpha (DXT3, DXT5, or DXT1 with transparent
   texels), and draw the rest opaque (engine's choice). The
   `H_VBLND_DECAL*` alpha is the diffuse (`Blend_A`) alpha times a
   vertex-colour fade broken up by noise:
   saturate(0.5 + c4.x × (COLOR.w − 0.5) − c4.y × (N − 0.5)), where
   COLOR.w is the first stored colour byte
   ([Colour byte order](#colour-byte-order)), N is the alpha of
   `Noise_Sampler` (slot 2) at TEXCOORD0 × c1.zw, and c4 is the
   material's pixel vec4 4 (3.5 and 8 on the frame's decal), by our
   reading of the shader (probable). On the frame's decal vertices the
   first byte runs from 178 to 255, so the fade is soft at the edges. `H_ROAD_*_BLEND_*` samples `Blend_A` without its
   alpha and has no c4: its alpha comes from interpolated vertex data
   (the vertex colour's alpha is the likely source; form not settled).
   `ADD_DIFF_OPAC_RGBA` (not drawn in this frame, so its blend state was
   not seen) writes colour only, from a diffuse texture scrolled with
   time, an `opacity` texture and a sun tint; additive (one, one) is a
   guess from its name and the missing alpha output.
7. **Glow beacons (`DIFF_GLOW_1`), engine question 2026-11-20.** The
   effect has one model, `coloradoout.06509` (mesh `Glow_01`: a column
   6 m wide and 17.7 m tall in local space, one diffuse texture). It is
   placed 105 times, every placement a flag-1 `.pvsz` record named
   after a `GameObjs.xml` gameplay object (event starts such as
   `CO_Z10_FR2` and `MAIN_SRT_001`, `GASSTATION_*` and their
   `_DISCOVERY` twins, `festival_*`, `workshop_04`, `e3_reset_*`), with
   route list 0 and draw distances 40, 100 and 200 m. **The game did
   not draw it near one placement** (probable): no colour draw with a
   `DIFF_GLOW_1` pixel shader in four night frames (22:00, looking
   forward, back, left and right) 8.5 m from the `CO_Z10_FR2`
   placement, where the forward and back frames show the event's flag
   and smoke flare beside the road but no column, nor in four day
   (13:00) and four night frames about 65 m from it (reference seed,
   pinned copy). That the column's spot was in view is probable, not
   checked by projection. So the route-list rule of WORLD-GEOMETRY Q4
   is not enough for these placements. Two readings remain: their
   gameplay object decides (the activity's own state, such as an
   undiscovered location; not traced), or the beacon draws only from
   farther away than 100 m, as a far marker. **Engine rule: do not draw
   `coloradoout.06509` placements** until one of them is settled. Its blend, depth and cull state were therefore not
   observed. If an engine draws it, use additive blending (one, one),
   depth test on, depth write off, both faces (guess, from the name and
   the beacon's use; the effect's pixel shader reads `TimeGain` and
   `SunGainScale`, so its brightness follows the time of day: probable).
   A day-or-night flag was not found: the placement was hidden at
   13:00 and at 22:00 alike.

The blend state per family is from `check-dump` (confirmed for the
frame); the formulas in 2 to 4 are not.

## Terrain, far scenery, trees and sky

Measured 2026-11-20 on the same free-roam frame: which draws cover which
part of the reference image, and how the terrain effects shade. The
shading below is our reading of the effects' pixel shaders (their
constant tables name the inputs; the order of operations is read from
the shader code and not yet tested against pixels), so it is probable
unless a line says otherwise.

### What draws the hills

A depth-tested raster of the 73 world-space models the frame drew, with
`clip_from_world` at 320 × 180, owns the upper 42 % of the image
(the hills and the sky line) as follows: about 9 % is no geometry
(sky), and nearly all the rest is terrain, mostly
`TERR_CLRD_ZONE02_AREA3_MIDDIST_*` and `TERR_CLRD_ZONE02_AREA6_*`
models with effect `H_VBLND_NORM_AO_LM` (600 m to 1.4 km away), then
near `Redstone_Area01_Terrain_*` and `TERR_*_PATCH_*` models
(`H_BLND2B`/`H_BLND3`, under 700 m), and two `UberLOD23_LOD00` and
`UberLOD24_LOD00` models (`H_BLND1_SPEC`, 5.8 and 7.4 km) for the far
snowy peaks.

| Kind of model | Drawn in the main view | Not drawn (all views) |
| --- | --- | --- |
| `*_MIDDIST_*` terrain | 17 (all within 3 km, a mix of `_NoLOD`, `_LOD01` and `_LOD02`) | 316 |
| `UberLOD*` (not `_CAGE`) | 2 | 65 |
| `*_CAGE_*` | 0 | 24 |
| `TERR_CUBE_*` | 0; 4 models drew 96 draws with other matrices (cube-map or reflection views) | 1,524 |

So the `_CAGE` walls do not draw at all in this frame, and `TERR_CUBE`
models draw only into the other views; an engine leaves both out of the
main view (confirmed for this frame). Which `MIDDIST` level and which
`UberLOD` patch the game picks for a camera is not known (WORLD_GEOMETRY
open question 3): within 3 km the frame drew 17 of the 73 `MIDDIST`
objects, and it drew different LOD suffixes side by side, so a nearest
level by distance is an engine choice, not the game's rule.

The far `H_DIFF_1` objects (`Zone2_Area3_6_middistance_*`, the `UberLOD`
patches and the `_CAGE` walls) all list a slot-0 texture with a file: all
58 such materials name a type-4 record whose `.bix` pair exists
(checked for all 58). One chain to compare against:
`coloradoout.06760.rmb.bin` (`Zone2_Area3_6_middistance_Area3`),
slot-0 value 0 → list 6,759 (member 6,760) entry 0 → record 11,177
(type 4, flag 1) → `_0x00002CA9.bix` and `_0x00002CA9_B.bix`. That
texture is the placeholder of [Placeholder models](#placeholder-models-engine-question-q44d):
these objects are not drawn.

### Terrain shading

All the terrain effects take the material's pixel constants as tilings
(`c360_0` to `c360_5` in their constant tables are the material's pixel
vec4s 0 to 5) and sample `AO` and `Light_Map` at TEXCOORD2, the unit
lightmap coordinate:

| Effect family | Layers and their UVs | Layer weights |
| --- | --- | --- |
| `H_VBLND*` (middle-distance hills, verges) | `Blend_A` at TEXCOORD0 × c0.xy, `Blend_B` at TEXCOORD0 × c0.zw | lerp(A, B, w), w = saturate((COLOR.x − 0.5) × c4.x + 0.5); c4.x is 1 on the hills, so w is the colour channel itself |
| `H_BLND2*`, `H_BLND3*` (near terrain) | `Blend_A` at TEXCOORD0 × c0.xy, `Blend_B` at TEXCOORD0 × c0.zw, `Blend_C` at TEXCOORD0 × c1.xy, `Splat` at TEXCOORD1 × c1.zw | lerp(A, B, Splat.R), then `Blend_C` over that with a weight that involves `Blend_C`'s alpha (form not settled) |
| `H_BLND1_SPEC` (`UberLOD`) | `Blend_A` at TEXCOORD0 × c0.xy (c0.xy is 1: an atlas laid out for the patch) | one layer |

(COLOR.x is the second stored colour byte, R: see
[Colour byte order](#colour-byte-order).) The middle-distance textures are aerial forest
photographs: `Blend_A` `_0x000036A0` (256², luma median 18 of 255) and
`Blend_B` `_0x000036A1` (512², median 28) on most `MIDDIST` materials,
with tilings 0.3 to 0.5. **The distant tree cover is in these textures**:
the hills carry no tree geometry past the billboards below.

Lighting in these shaders, with the frame's literal constants
(c254 = (1/256, 0.05, 0, 1/3), c255 = (0.5, 0.95, 0.1, 1)):

```text
ambient = mix(groundColor, skyColor, 0.5 + 0.5 * N.y) * (0.05 + 0.95 * AO)
sun     = sunColor * saturate(dot(N, sunDir)) * shadow * (0.05 + 0.95 * AO)
colour  = albedo * (ambient + sun) + specular
        + Light_Map * max(EmissiveSwitchOnThreshold.y, c3.w)
colour  = colour * fog.w + fog.rgb        (fog from the vertex shader)
output  = sqrt(colour)
```

- N and sunDir are in the game frame; `shadow` is the screen-space
  shadow mask (sampler 13), 1 for a first pass.
- AO scales the light through 0.05 + 0.95 × AO. On the `MIDDIST`
  hills the `AO` and `Light_Map` slots name type-1 records. **Their AO
  is white (AO = 1) and their lightmap black**: the bundle entries
  ([Small textures](#small-textures-bundle)) hold one colour, white in
  all 40 `MIDDIST` `AO` uses and black in all 24 `Light_Map` uses
  (confirmed). An earlier reading of this page said the frame bound
  them all zero: it read the first block of the texture's memory, which
  is padding; level 0 of a 4 × 4 entry sits 256 bytes in. So the hills
  are lit in full and the earlier "something brightens the far terrain"
  is explained. The game's pixels average 78 (of 255) on `MIDDIST`
  hills and 90 on near `H_BLND3` terrain, with layer textures several
  times darker: the brightness comes from the light and the post chain
  (exposure and grading are not covered here).
- `EmissiveSwitchOnThreshold.y` is 0 by day, so `Light_Map` drops out
  (this settles the recipe's lightmap reading for these effects).
- Specular: sunColor × saturate(N·H)^sunColor.w (w = 20), scaled by
  `TimeGain.w` (8 in the frame), the shadow and a mask from the blended
  layers' luminance × c5; it can be left out of a first pass.
- The shader writes √colour: the colour target holds gamma-2 values,
  decoded by later passes (exposure and grading are not covered here).
  The layer textures are dark in sRGB (luma medians 18 to 28 on the
  forest textures, 54 to 91 on the near layers): the brightness of the
  game's image comes from the light and those later passes, not from the
  albedo.

Colour spread of the near-terrain layers the engine asked about
(record index → texture, decoded base level, sRGB 0-255):

| Record | Texture | Size | Mean RGB | Luma 5th / 50th / 95th |
| --- | --- | --- | --- | --- |
| 11,180 | `_0x00002CAC` | 512² DXT1 gamma | (66, 63, 34) olive grass and litter | 25 / 54 / 84 |
| 4,314 | `_0x000010FE` | 512² DXT1 gamma | (90, 84, 76) grey-brown rock | 28 / 87 / 125 |
| 11,408 | `_0x00002D95` | 512² DXT1 gamma | (109, 94, 72) sand and dirt | 68 / 91 / 116 |
| (UberLOD) | `_0x00004767` | 512² DXT1 gamma | (68, 70, 63) atlas of rock and snow patches | 10 / 29 / 232 |

### Far slopes by day (engine question Q44c)

Measured 2026-11-20 on a second free-roam frame, chosen near the
engine's cruise at about 36 s (between its gathers at (2143.5, 817.7)
at 21 s and (2296.4, 688.7) at 40 s, game frame). Pose: hidden run on
the pinned reference seed, 13:00, the cheat teleport to the road
nearest (2265, 117, 715), camera at (2243.8, 119.8, 706.9) game frame
(z −706.9 in the file frame), looking along the road with forested
hills on both sides and a snowy peak at the top left. The frame is
written as a second reference,
`.local/re/world/reference/hill-2244-707.json` and `.png` (same
conventions as [Reference frame](#reference-frame), 68 world-space
members; local only).

A depth-tested raster of every draw tied to a render model (320 × 180,
world and local models) gives the owner of each pixel. In the upper
part of the image, the hills are `MIDDIST` and `AREA6` terrain of
effect `H_VBLND_NORM_AO_LM` from 415 m to 1.3 km, near slopes are
`TERR_*_PATCH_*` models (`H_BLND2*`, `H_BLND3*`) under 200 m, and the peak
is `UberLOD23` (`H_BLND1_SPEC`) at 6.8 km. Per material (texture means
are the decoded level nearest 64 texels, sRGB; game means are the
capture's pixels, which include the post chain):

| Model, material | Distance | `Blend_A`, `Blend_B` (mean RGB) | c0 (tilings) | Weight byte R: 10th / 50th / 90th | Game mean RGB |
| --- | --- | --- | --- | --- | --- |
| `MIDDIST_16`, 0 | 616 m | `_0x000036A0` (21, 24, 13), `_0x000036A1` (36, 36, 25) | 0.5, 0.5, 0.4, 0.4 | 0 / 2 / 255 | (56, 44, 27) |
| `MIDDIST_10_LOD01`, 1 | 577 m | the same | 1, 1, 1, 1 | 0 / 0 / 255 | (86, 61, 31) |
| `MIDDIST_06`, 1 | 469 m | the same | 1, 1, 1, 1 | 0 / 0 / 255 | (76, 57, 33) |
| `MIDDIST_06`, 3 | 415 m | `_0x000036A0`, `_0x00002CAC` (70, 66, 36) | 2, 2, 2, 2 | 0 / 0 / 11 | (91, 69, 38) |
| `AREA6_NoLOD_01`, 2 | 672 m | `_0x000036A0`, `_0x000036A1` | 0.5, 0.5, 0.4, 0.4 | 0 / 109 / 255 | (63, 50, 31) |
| `AREA6_NoLOD_02`, 0 | 1,319 m | the same | 0.5, 0.5, 0.4, 0.4 | 0 / 0 / 255 | (31, 24, 15) |
| `MIDDIST_17`, 1 | 1,067 m | `_0x000036A0`, `_0x00003ABE` (58, 52, 33) | 0.3, 0.3, 0.3, 0.3 | 0 / 0 / 255 | (47, 37, 24) |
| `UberLOD23`, 0 | 6,821 m | `_0x00004767` (72, 74, 66), one layer | 1, 1 | (255 everywhere) | (71, 70, 57) |

What this settles for an engine:

- **The layer choice is per vertex and nearly binary.** On these
  materials the weight byte (R, the second stored colour byte) is 0
  or 255 on most vertices and the G and B bytes are 0; c4.x is 1, so a
  vertex shows `Blend_A` or `Blend_B` and only the triangles between
  them blend. There is no third layer, detail texture or tint on
  `H_VBLND_NORM_AO_LM`: its samplers are `Blend_A`, `Blend_B`, `AO`
  (slot 5) and `Light_Map` (slot 7) besides the shadow ones, and both of
  those are one-colour bundle textures on the hills (white, black).
  Confirmed (sampler table, bundle entries, vertex data).
- **The game's far slopes are not grey at this pose.** Of the upper
  image's pixels beyond 100 m that are grey (channel spread under 30,
  mean over 70), 815 belong to the `UberLOD23` peak and 419 to the sky;
  the `MIDDIST` hills give 49 in all (35 of them on one model's edge).
  The hills are dark warm browns and olives, (31, 24, 15) to (91, 69,
  38); their layers are dark aerial forest photographs whose means are
  under (70, 66, 36). Grey belongs to the snow-and-rock atlas of the
  far `UberLOD` patches.
- **Both layers render warm; `Blend_B` is the brighter one on most
  hills.** For every hill pixel of the raster beyond 300 m, the weight
  was interpolated from the three vertices' R bytes and the game pixel
  read (sRGB, after the post chain):

  | Model, material | w under 0.1 (`Blend_A`) | between | w over 0.9 (`Blend_B`) |
  | --- | --- | --- | --- |
  | all hill pixels | (58, 45, 26), 6,039 px | (60, 46, 27), 7,996 | (66, 52, 32), 2,701 |
  | `MIDDIST_15`, 3 | (38, 29, 17), 986 | (53, 41, 24), 1,447 | (63, 49, 28), 579 |
  | `MIDDIST_16`, 0 | (50, 40, 23), 861 | (60, 48, 29), 1,057 | (68, 54, 33), 597 |
  | `MIDDIST_17`, 1 | (29, 23, 14), 52 | (40, 31, 20), 224 | (72, 57, 38), 107 |
  | `MIDDIST_06`, 1 | (77, 58, 31), 467 | (76, 58, 33), 791 | (74, 59, 35), 216 |
  | `AREA6_NoLOD_03`, 2 | (24, 19, 11), 706 | (29, 22, 14), 899 | (28, 22, 15), 176 |

  In every material both groups are warm, red about twice blue, and
  none is grey. How much brighter `Blend_B` comes out varies from none
  to about 2.5 times, so there is no single ratio to match. Where
  `Blend_B` is `_0x000036A1` its texture mean is a neutral (36, 36, 25),
  so the warm cast
  most likely comes from the lighting (`sunColor` is warm) and the post
  chain (probable: the weight also follows slope, sun angle and tree
  cover, so the brightness gap is not the texture's alone). Confirmed
  for this frame as measured. The raster ties render models only: the
  billboard trees in front of the hills are not in it, so some pixels
  counted as hill may be tree.
- **Distance haze is not measured.** The vertex shaders carry fog
  (`FogConsts2` (200, 4,000, 0.9, …), `FogColor2` a neutral grey
  0.2233; [Minimal recipe](#minimal-recipe-first-pass), step 4); the
  ramp's form was not read. The `UberLOD` peak's pixels are close to
  its atlas mean, so the haze is weak by day at this pose (probable).

**Engine rule (interim, probable).** Draw `H_VBLND*` hills as
lerp(`Blend_A`, `Blend_B`, R byte / 255) with AO 1 and no lightmap by
day, and light them with the same warm sun as the near terrain
(`sunColor` (0.97, 0.84, 0.58), [Minimal recipe](#minimal-recipe-first-pass), step 4), not a
neutral gain. Check it by hue, not brightness: at this pose the pixels
of `Blend_B` vertices must stay warm (red about twice blue, never a
neutral grey), like the `Blend_A` ones. The engine frame
`out/pop/a_02000.png` (`shift-engine`, 2026-11-20) shows pale grey-beige
patches in bands on the hill ahead. Their shape matches the per-vertex
layer choice, so they are most likely the `Blend_B` vertices
(`_0x000036A1`, texture mean (36, 36, 25)) lit without the warm cast; this was not
checked against the engine's draws. If the patches are not on
`Blend_B` vertices, check their record chain against the table above
(a fallback, a layer from another LOD or zone model, or the `UberLOD`
atlas drawn nearer than the game draws it).

### Placeholder models (engine question Q44d)

Asked 2026-11-21: `coloradoout.06765` (`Zone2_Area3_patch06`) draws as
solid yellow blobs on the hills of the engine's hill-2244-707 frame,
where the game shows yellow aspens.

- **It is not foliage: it is placeholder geometry.** Its one submesh is
  named `Placeholder001`, effect `H_DIFF_1`, and slot 0 resolves to
  `_0x00002CA9` (256² DXT1, 9 levels). That texture is the tool chain's
  missing-material marker: flat yellow with a magenta caption across
  it saying the object has no game material (decoded with
  `world-materials.py texture`). 53 models list it in slot 0, all
  `H_DIFF_1`: rough terrain blockouts (`Area01` to `Area006`,
  `Zone2_Area3_patch01` to `07`, `Zone2_Area3_6_middistance_*`,
  `*FarTerrain*`, `Zone3_Area2`, the `TERR_Zone1_Area1_*` set), shadow
  stand-ins (`FT02_ShadowCaster_*`, `SHADOWBOX_MOUNTAINS_*`,
  `Shadow_Terrain_Area04_*`), `TUNNEL_01` to `05` and two `UberLOD`
  `_CAGE` walls. Confirmed (data).
- **Its shape is a coarse terrain shell, not a canopy.** Its vertices
  coincide with the far ring `Zone2_Area3_6_middistance_Area3`
  (`coloradoout.06760`, the "far-ring copy", same texture) where they
  overlap, and where the drawn `MIDDIST` and `PATCH` terrain covers the
  same ground it lies 55 to 115 m below that terrain (median about
  80 m), so it is an older or simplified ground surface, not a layer
  over the trees. Confirmed (vertex comparison).
- **No coverage alpha exists for it.** `_0x00002CA9` has no alpha, the
  material has no other slot, and the vertex colour is constant. The
  game's `H_DIFF_1` draws seen (the cables, above) are opaque with no
  alpha test and no alpha to coverage; a "coverage" blend for this
  material is the engine's own assumption. Confirmed for the cables;
  moot here, since the game does not draw the model.
- **The game does not draw it.** Not in the hill-2244-707 frame
  (searched among 7,229 candidate models, its whole mesh inside the
  view frustum, no draw tied) nor in the RI-0.4 free-roam frame (none
  of the 53 placeholder models tied to any of its 3,974 draws, in any
  view, shadow passes included). So it is not a distance band or LOD
  level: it is left out at those two poses (confirmed), and the
  likely rule is that the game never loads or draws these models
  (probable). The aspens in the game image are the hills' tree
  billboards ([Trees](#trees)) over `MIDDIST` terrain (probable).

**Engine rule.** Skip every material whose slot 0 resolves to
`_0x00002CA9`: do not draw it in any pass. If the shadow stand-ins turn
out to cast shadows in the game, that is an open question for the
shadow pass, not for the colour pass.

**The hole at pixel (530, 207) (Q44e, 2026-11-21).** In the
hill-2244-707 frame (1280 × 720) the scenery draw nearest the camera at
that pixel and across the 60 × 20 px around it is terrain:
`TERR_CLRD_ZONE02_AREA3_MIDDIST_06_LOD00` (`coloradoout.12436`, effect
`H_VBLND_NORM_AO_LM`, submeshes 5, 1 and 3), 353 to 377 m away. It is
one of the 17 `MIDDIST` objects the game drew in that frame, an
ordinary hill model, not a `_CAGE`, `TERR_CUBE`, occluder or
placeholder model. Its other two levels, `_LOD01` (12,437) and `_LOD02`
(12,438), also cover all three test pixels at the same depth (within
5 m), so whichever level an engine picks, a hole there means
`MIDDIST_06` was not drawn. Its box is about 314 m from the camera at
its nearest. The yellow aspens are billboards in front of that terrain,
not the only cover. Confirmed (the frame's raster of tied draws, and
each level's triangles projected with the frame's matrix).

### Trees

Two systems, both found in the frame:

- **Near trees** are render models with `TREE_DIFF_OPAC_*` and
  `DIFF_TREEBEND_*` effects, placed through the kind-7 `.pgeo` tiles
  (WORLD_GEOMETRY), drawn with alpha to coverage (above).
- **Mid and far trees are billboards.** The frame has 3 × 167
  non-indexed quad-list draws (one set per main-pass band, 10,610 quads
  per set), plus grass and other vegetation sets drawn with related
  shaders. Each tree quad is one 40-byte record of a kind-7 `.pgeo`
  tile, read with a 40-byte stride, and its texture is a sprite atlas
  named by the tile. The atlases are texture records at the end of the
  record table, in no model's texture list. See
  [Tree billboards](#tree-billboards-engine-question-q38) for the
  record, the quad and the atlas choice.

#### Tree billboards (engine question Q38)

Answered 2026-11-20 from the frame dump (the draws' vertex fetches and
constants, the tree vertex shader run on sampled quads) and the
player's files. Confidence: confirmed for the position, frame,
batching and atlas choice (checks below); probable for the corner and
fade rules (read from the shader and checked on sampled quads).

**Frame and matrix.** There is no per-instance matrix. A tree draw's
matrix is the scene's clip-from-world matrix with the tile's origin
folded in: a point given in the tile's own frame, which is the game
frame (z = − file z) shifted so that the tile's box minimum (header
+0x10) is the origin, maps to clip space exactly as the world point
(minimum + point, then z negated) does under the scene matrix (checked
to 0.0002 on four points). The draw also gets the camera in that tile
frame and the tile box's size (header +0x20 minus +0x10).

**The record** (big-endian words; field offsets in bytes):

| Offset | Format | Meaning |
| --- | --- | --- |
| +0 | 10_11_11, unsigned normalised | base point: bits 0-10 / 2047 × box size x is X, bits 11-21 / 2047 × box size z is Z, bits 22-31 / 1023 × box size y is the height Y, in the tile frame. The two 11-bit fields are the horizontal axes and the 10-bit field the height, so the stored order is X, Z, Y, not X, Y, Z |
| +4 | 10_11_11, signed normalised | the trunk axis U: two's-complement fields of 11, 11 and 10 bits over 1023, 1023 and 511, in the order x, y, z (y up; unlike the position, not swapped); about (0, 1, 0) with a few degrees of lean |
| +8 | — | not read by the tree shader (the other vegetation shaders read it as a second signed vector) |
| +12 | 2_10_10_10, signed normalised | normal for the sprite's lighting, laid out as NORMAL |
| +16 | 10_11_11, unsigned normalised | bits 11-21 / 2047 is u1, bits 22-31 / 1023 is v1 (bottom edge); bits 0-10 are not read by the tree shader |
| +20 | 10_11_11, unsigned normalised | bits 0-10 / 2047 is u0, bits 11-21 / 2047 is v0 (top edge); bits 22-31 are 0 |
| +24 | four half floats, in stored order | half width w, height h (metres), near and far distance (metres) |
| +32 | 8_8_8_8, stored A, R, G, B | tint: 2 × (R, G, B) / 255 when A is above 127 (A is 255 in 370,664 of 401,498 records); otherwise the same times a per-frame colour (white in the frame) |
| +36 | 8_8_8_8, stored A, R, G, B | an extra light colour, squared and scaled by a per-frame factor (0 in the frame); zero in 400,771 records |

Decoded this way, all 361 records of `__R00G07021.pgeo` sit on the
frame's terrain mesh (the render models the depth check used): the
base point is 0.08 m below the ground at the median, and every record
is within 1 m (5th to 95th percentile −0.18 to +0.04 m). Over the five
kind-7 tiles inside the camera's 1 km sector, 1,298 of 1,298 records
are within 1 m. Quantisation is about 0.15 m across and 0.14 m in
height for a tile of this size. The engine's earlier test failed
because it read the third field as Z instead of the height.

**The quad.** Record k feeds vertices 4k to 4k + 3. With B the base
point, U the trunk axis, d the distance from the camera to B, and R the
unit vector at right angles to U and to the direction to the camera,
pointing to the viewer's right:

| Corner | Position | UV |
| --- | --- | --- |
| 0 | B − w R | (u0, v1) |
| 1 | B + w R | (u1, v1) |
| 2 | B + w R + h U | (u1, v0) |
| 3 | B − w R + h U | (u0, v0) |

That is bottom left, bottom right, top right, top left on screen
(checked by projecting six sampled quads in front of the camera with
the reference matrix). The quad is drawn when near − 100 < d ≤ far
and collapses to a point otherwise (100 m is a per-frame constant of
the draw; the switch is sharp, with no scaling in between). The pixel
shader multiplies the atlas colour by the tint and a per-vertex light
(a sky-to-ground gradient up the quad plus sun on the record's
normal; not decoded in detail), applies the fog and writes the square
root like the terrain; its alpha is the atlas alpha. Cut the sprites
out by that alpha (the draws' render state was not read).

**Batches and generated records.** A tile's groups (WORLD_GEOMETRY,
`.pgeo` tiles) hold its records in group order. Consecutive groups
that share the reference key and three other group words are one
draw. The draw's buffer holds those groups' file records, then one
record per placed model instance in the same groups, built at run time.
So the trees drawn as models up close also become sprites further
away. A generated record holds the instance's translation, quantised
the same way. Its near distance is the group's first distance (the
point where the model stops), and its far distance and sprite are the
group's. Checked: the buffer size is (records + instances) × 40 for
519 of 519 main-pass tree draws whose first record is in a tile, and
3,906 of 3,912 generated records lie within 0.15 m of one of their
batch's instances. Thirty draws start with a generated record and were
not tied.

**The atlas.** The group's reference key indexes the tile's reference
list (WORLD_GEOMETRY header +0x40), whose values are texture record
indices. The record's ID names the file `_0x<ID>`. For all 519 tied
draws the bound texture is the one this chain names; the frame binds
`_0x00005010` to `_0x00005013` and `_0x00005015`. The cell is not a
fixed grid: the group record holds its rectangle (u0, u1, v1, v0) and
the sprite's width and height. Every one of the 401,498 records over
the 1,582 kind-7 tiles that have any carries that rectangle, with u0
and u1 swapped in 204,899 of them (mirrored sprites). In most records,
w and h are the group's width / 2 and height times one per-tree scale.
No kind-7 reference names record 19,580 (`_0x00005007`, the grass
atlas). The grass and the other vegetation quads (four further shaders
with the same 40-byte stride) take their records from somewhere other
than any `.pgeo` file; their source is open. The second stream (2,736
bytes, fetch constant 90) is not read by the tree shader.

### Sky

The track has no sky model: no render model covers the sky pixels
(about 9 % of the image, which the depth targets leave empty).
`media/realtimesky.zip` holds a procedural sky's data: `CloudDefs.xml`,
near and far cloud density and ambient maps (front and back, full size
and small), a far-cloud mask, sun, moon phases, `Stars.bin` and a dither
texture, all `.xds`. Its shaders are not in the track's effects. Which
draw of the frame paints the sky was not isolated. An engine's own
gradient dome is the right stand-in until that sky is specified.

## Reference frame

`world-materials.py reference` writes the RI-0.4 free-roam frame as a
reference for the engine, in the M1 reference conventions of
[AUTOSHOW_REFERENCE.md](AUTOSHOW_REFERENCE.md#reference-files):
`.local/re/world/reference/freeroam.json` and `freeroam.png` beside it
(local only: the image is a capture of the player's game).

| Field | Meaning |
| --- | --- |
| `schema` | `shift-engine.world-reference.v1` |
| `image`, `width`, `height` | the capture, 1280 × 720, as PNG |
| `clip_from_world` | 16 numbers, column-major, for column vectors: clip = M × (x, y, z, 1) with (x, y, z) a render model position in the file frame as stored |
| `near` | 0.29993 m: clip z/w is 0 at that view depth |
| `half_pixel_removed` | true |
| `camera_position` | (1999.04, 145.383, −962.878), file frame |
| `world_space_members` | the 73 world-space models drawn with this matrix |
| `game_clip_from_world` | provenance: the scene matrix as the game sets it (rows are the clip components) |

The conventions are the car references' (a loader for those reads
this file with two changes): `clip_from_world` takes the place of
`clip_from_car`, and there is no `view`, `proj`, `car_to_world`,
`image_car_only`, `mask`, paint or `checks` field. As for the Autoshow
references: clip space is Direct3D's for an upright
image (the game's half turn taken out by negating the clip x and y
rows), z/w is standard (0 at `near`, towards 1 far away; the game stores
1 − z/w), and the matrix has the game's half-pixel offset removed (clip
x moved by −w / width, clip y by +w / height), so a standard viewport of
the image's size reproduces the game's pixels. Checked: a vertex
projected with `clip_from_world` lands 0.5 px left of and above where
the game's matrix and its pixel convention put it, as intended.

The image is the run's parked capture (`before.ppm`, route frame 1,200);
the dump was taken a moment later with the car still parked at the same
pose, so the scenery is the same (WORLD_GEOMETRY's overlay and depth
check used the same pair). It includes the HUD (minimap, speedometer,
the "THE GAUNTLET" banner). For a HUD-free image, replay the dump with
the UI draws left out as `autoshow-refs.py` does for cars; not done here.

## Evidence

Run: the RI-0.4 free-roam dump (WORLD_GEOMETRY.md, Evidence), base
build, Vulkan, 1x. `check-dump` ties draws to the 120 models the
depth check used (73 world-space, 47 local-space), with the frame's
register state replayed per draw (shaders, texture fetch constants,
c0):

| Measure | Count |
| --- | --- |
| tied draws | 1,367 |
| colour-pass draws (pixel shader one of the material's effect) | 761 |
| other passes (depth prepass, shadow, reflection) | 606 |
| colour draws whose vertex shader microcode the dump kept | 667 |

Colour-pass render state (`check-dump`; RB_COLORCONTROL and
RB_BLENDCONTROL0 at each draw):

| Effect family | Draws | State |
| --- | --- | --- |
| `H_BLND*`, `H_ROAD` (not `_BLEND`), `H_VBLND` (not `DECAL`), `ANIM_FLAG*`, `UNDERGROUND`, part of `H_DIFF` | 408 | opaque, no alpha test |
| `H_DIFF` (props, including `OPAC` fences) | 297 | opaque, alpha to coverage |
| `TREE_DIFF_*OPAC*` | 18 | opaque, alpha to coverage |
| `H_ROAD_*_BLEND_*` | 15 | source alpha, one minus source alpha |
| `H_VBLND_DECAL_*` | 18 | source alpha, one minus source alpha |
| `LAKE` | 5 | source alpha, one minus source alpha |

No colour draw enabled the alpha test. The lighting constants in the
recipe are the pixel and vertex constants read at colour draws of
this frame; the world matrix of the track vertex shader is the z
negation at the world-space draw read.

Corpus counts come from `census` over the extracted members.

Q44 run (2026-11-20): base build, Vulkan, 1x, `gpu_record_thread=false`,
cheats on, hidden, seed `appdata-2026-09-27` (the runner's private copy).
After free roam, 13:00, then the cheat teleport (map open, destination
cvar, confirm) to the road nearest (2665, 115, 1315) and later
(2265, 117, 715), game frame; at each stop a capture and a frame dump
looking forward, back, left and right with the right stick. The cable
and hill results above use the first stop's forward dump and the
second stop's forward dump; the dumps were deleted after the analysis.
A second run of the first stop alone (same pose, same four views, the
same scenario cut after the first stop) gave the dumps for the
GuardRail coverage with placed models (COLLISION); its first launch
timed out before free roam and was relaunched once.

## Exact terrain, road, decal, and additive shader equations (RE-08, confirmed 2026-12-03)

Full constant-table and microcode analysis of `H_BLND1*`, `H_BLND2*`,
`H_BLND2B*`, `H_BLND3*`, `H_ROAD*`, `H_VBLND*`, and `ADD_DIFF_OPAC_RGBA`
resolves Open Questions #3 and #5 below (`confirmed`):

### Shared track lighting, AO, lightmap, and deferred headlights

- **Ambient occlusion (`AO_Sampler`, slot 5)**:
  `aoFactor = 0.05 + 0.95 * AO.g` (or `1.0` when unbound). **Confirmed**:
  `aoFactor` multiplies **both** direct sun diffuse and hemisphere ambient
  (`lerp(groundColor, skyColor, 0.5 + 0.5 * N_y)`), and does **not** multiply
  specular, `Light_Map`, or deferred headlights.
- **Baked night lightmap (`Light_MapSampler`, slot 7)**:
  `I_lm = Light_Map.rgb * max(EmissiveSwitchOnThreshold.y, c360_3.w)` is added
  to the **diffuse irradiance sum before albedo multiplication** (not
  post-albedo).
- **Deferred headlights (`bEnableDeferredLightContribution`, `ShadowMaskSamp`
  slot 13)**: when enabled, `I_hl = -log2(max(mask.gba, 2^-8)) *
  HeadLightParams2.x * saturate(dot(N, normalize(HeadLightParams1.xyz -
  worldPos)))` adds into diffuse irradiance.
- **Quadratic vertex-alpha darkening**: all opaque `H_BLND*`, `H_ROAD*`
  (including `_BLEND_`), and non-decal `H_VBLND*` shaders multiply blended
  albedo by **`COLOR0.a^2`**:

```text
I_diff   = sunColor.rgb * saturate(dot(N, sunDir)) * aoFactor * shadow
         + lerp(groundColor.rgb, skyColor.rgb, 0.5 + 0.5 * N.y) * aoFactor
         + I_lm + I_hl
C_spec   = sunColor.rgb * pow(saturate(dot(N, H)), sunColor.w) * specMask * TimeGain.w * shadow
C_lit    = (A_blend * COLOR0.a * COLOR0.a) * I_diff + C_spec
out.rgb  = sqrt(abs(C_lit * fog.w + fog.rgb))
```

  where `specMask` uses equal-weight luma `luma_13(c) = dot(c, (0.33, 0.33, 0.33))`.

### `H_BLND1*`, `H_BLND2*`, `H_BLND2B*`, and `H_BLND3*`

- **Pixel constants**: `c360_0.xy` / `.zw` = `Blend_A` / `Blend_B` UV0 tiling;
  `c360_1.xy` / `.zw` = `Blend_C` UV0 / `Splat` UV1 tiling; `c360_3.z` =
  normal-map strength (`NM1` only), `c360_3.w` = daytime `Light_Map` floor;
  `c360_5.xyz` = per-layer specular scale (`A`, `B`, `C`).
- **Blend weights**:
  - `H_BLND2*`: `w_AB = saturate(Splat.r)`.
  - `H_BLND2B*`: `w_AB = saturate(Splat.g)`.
  - `H_BLND3*`: `w_AB = saturate(Splat.r)`, **`w_C = saturate(Splat.g) * Blend_C.a`**.
  - Sequential two-stage blend: `A_AB = lerp(A, B, w_AB)`,
    `A_blend = lerp(A_AB, C, w_C)`; specular blends identically through
    `specMask = max(0, 0.1 * s_blend)`.
- **Stripped normal maps (negative finding)**: variants named `_NORM1` or
  `_NORM2` (without `NM1` or `MASK`) do **not** bind or sample any normal map
  and shade with the interpolated vertex normal. Only `H_BLND2_SPEC_NM1_AO`
  and `H_BLND3_SPEC_NM1_AO` sample `NormalMapSampler` (`s3`) on `uv_A` with
  `k_nm = c360_3.z * (1 - saturate(Splat.r)) * (1 - saturate(Splat.g))`
  (omitting the `Splat.g` factor on `H_BLND2_SPEC_NM1_AO`).
- **`_FU` variants**: use a 32-byte vertex layout with a dedicated `TEXCOORD2`
  stream and sample `AO` (`s5`) and `Light_Map` (`s7`) at unscaled `UV2`.

### `H_ROAD*` (roads, noise modulation, and `_BLEND_` skirts)

- **Pixel constants**: `c360_0` = `Blend_A`/`B` UV0 tiling; `c360_1` =
  `Blend_C`/`Noise` UV0 tiling; `c360_2.xy` = `Modulate` UV1 tiling;
  `c360_3.z` = normal strength (`*NORM1*`), `c360_3.w` = `Light_Map` floor;
  `c360_4` = `(COLOR0.r contrast, Noise.r weight, COLOR0.g contrast, Noise.g
  weight)`; `c360_5.xyz` = per-layer spec scale (omitted on `_BLEND_`).
  `AO` (`s5`) and `Light_Map` (`s7`) always sample unscaled `UV2`.
- **Blend weights**:

```text
w_AB  = saturate(0.5 + c360_4.x * (COLOR0.r - 0.5) + c360_4.y * (Noise.r - 0.5))
w_C   = saturate(0.5 + c360_4.z * (COLOR0.g - 0.5) + c360_4.w * (Noise.g - 0.5))
A_raw = lerp(lerp(A.rgb, B.rgb, w_AB), C.rgb, w_C)
```

- **`*MODULATE*`**: multiplies `A_raw` by
  `lerp(1, Modulate.rgb, saturate(COLOR0.b))` and `specMask` by
  `lerp(1, Modulate.g, saturate(COLOR0.b))`.
- **`H_ROAD_*_BLEND_*`**: fades road-edge skirts with
  `out.a = (1 - saturate(COLOR0.b)) * (1 - smoothstep(100.0, 200.0, dist))`
  and uses `specMask = max(0, 0.1 * luma_13(A_blend))`.

### `H_VBLND*` and `ADD_DIFF_OPAC_RGBA`

- **`H_VBLND*`**: base variants use `w_AB = saturate(0.5 + c360_4.x *
  (COLOR0.r - 0.5))` with `COLOR0.a^2` darkening (and no normal map unless
  `MASK` is present); `*MASK*` adds `+ c360_4.y * (Noise.r - 0.5)` and
  `Modulate` via `COLOR0.b`; `H_VBLND_NORM_MASK*` blends `NormalMap.xy` and
  `NormalMapB.xy` by `w_AB` before unpacking; `*OVLY_MASK*` overlays `Blend_C`
  with `w_C = saturate(0.5 + c360_4.z*(COLOR0.g - 0.5) + c360_4.w*(Noise.g -
  0.5)) * Blend_C.a`; `H_VBLND_OPAC_AO_LM` outputs `out.a = (1 - w_AB) *
  Blend_A.a`.
- **`H_VBLND_DECAL*_LM`**: omits `COLOR0.a^2` darkening, adds
  `COLOR0.rgb * EmissiveSwitchOnThreshold.y` into diffuse irradiance, and
  outputs `out.a = saturate(0.5 + c360_4.x * (COLOR0.a - 0.5)) * Blend_A.a`
  (or `- c360_4.y * (Noise.r - 0.5)` on `H_VBLND_DECAL_MASK_BIAS_LM`).
- **`ADD_DIFF_OPAC_RGBA`**: additive scrolling effect (no fog, no shadows):
  `scroll = sign(q) * frac(|q|)` with `q = TimeGain.x / c360_0.xy`,
  `T = saturate(lerp(sunColor.rgb, luma_709(sunColor.rgb), 0.5) +
  luma_709(ambColor.rgb))`, `out = (sqrt(|D * opacity.a * COLOR0.rgb * T|), 1)`.

### Unbundled type-1 texture records (1,327 records, confirmed)

All 1,327 type-1 records absent from `.bundle` archives have `flag = 1`. Only
59 distinct records are ever referenced by any Colorado `.rmb.bin` material
(666 slot bindings: 298 `Light_Map`, 287 `AO`, 81 `AOMap`), and **0** appear
in live `freeroam.fh1frame` draws. At startup the engine allocates three
procedural 32×32 `A8R8G8B8` fallback textures (solid black linear, solid black
sRGB, solid white linear). Missing/unbundled type-1 handles resolve to `NULL`
during track model fixup, and the GPU sampler binder unconditionally
substitutes **solid black (`0x00000000`)** (exact for `Light_Map`; a
clean-room renderer inspecting unplaced assets should substitute solid white
for missing `AO`/`AOMap`).

## Open questions

1. The 98 models without a `uvOffsetScale` write (road decals, trees).
2. Which `uvOffsetScale` a submesh takes when the order is not file
   order (one model of the frame).
3. Record types 1 and 3: answered 2026-11-20 for bundled records and
   2026-12-03 for the 1,327 unbundled type-1 records (solid black fallback in
   the sampler binder; only 59 distinct records referenced in Colorado and 0
   drawn in `freeroam.fh1frame`). Still open: the 24 bundle entries that read
   past their payload, and whether the type-3 magenta is data.
4. The 3 six-face CAFF textures per track (resource kind 2): face order
   and untiling ([CAFF `.bin`](#caff-bin)).
5. Terrain/road pixel constants, `Blend_C` weight, road weights, and AO on
   sun+ambient: **answered 2026-12-03** above (`confirmed` from `.fxobj`
   microcode).
6. `Light_Map` night lighting: answered in
   [SKY_AND_TOD.md](../specs/SKY_AND_TOD.md#6-night-world-lighting-light_map-emissive-props-and-street-light-glows)
   and corrected 2026-12-03 above (added to **diffuse irradiance before albedo
   multiplication**, scaled by `max(EmissiveSwitchOnThreshold.y, c360_3.w)`).
7. A HUD-free reference image.
8. Grass, vegetation quads, and tree billboards: **answered 2026-12-03** in
   [GRASS_AND_VEGETATION.md](../specs/GRASS_AND_VEGETATION.md) (zero
   grass-shell shaders; `.pgeo` kind-2 `CProceduralVegetation` 16-byte GPU
   quads + kind-7 `CProceduralModels` 40-byte billboards + 3D tree wind).
   Water (`LAKE_ANIM_NORM_OPAC_REFL_3`) is specified in
   [WATER_SHADERS.md](../specs/WATER_SHADERS.md).
9. Which `MIDDIST` level and `UberLOD` patch the game draws for a camera:
   **answered 2026-12-03** in [WORLD_GEOMETRY.md](WORLD_GEOMETRY.md#pvs-hex-grid-lookup-4-tier-lod-and-middist-depth-re-03-confirmed-2026-12-03).
10. The sky (`realtimesky.zip`): answered in
    [SKY_AND_TOD.md](../specs/SKY_AND_TOD.md#3-procedural-real-time-sky-realtimeskyzip)
    (all 6 runtime constants and `Q110` luminance parity confirmed 2026-12-03).
11. Which placements the game shows (event props): answered 2026-11-20
    for free roam (route lists on `.pvsz` records and switchable kind-7
    tiles; route 0 is free roam), see WORLD_GEOMETRY.md,
    [Which placements free roam draws](WORLD_GEOMETRY.md#which-placements-free-roam-draws-engine-question-q4).
    Still open: the camera-to-zone lookup, and which instances of the
    shown vegetation tiles are drawn.
12. Which gameplay state shows the `DIFF_GLOW_1` beacons (item 7 of the
    recipe), and their render state.

## Reproduce

```text
python -I tools/re/world-materials.py census .local/re/world/all
python -I tools/re/world-materials.py samplers .local/re/world/all [--verbose]
python -I tools/re/world-materials.py model .local/re/world/all 9271
python -I tools/re/world-materials.py texture .local/re/world/all 0x2EB6 --out road.png [--level N]
python -I tools/re/world-materials.py bundles .local/re/world/all --record 4203
python -I tools/re/world-materials.py texture .local/re/world/all 0x108E --out cable.png
python -I tools/re/world-materials.py check-dump .local/re/world/all <dump.fh1frame> \
    --members @<names file>
python -I tools/re/world-materials.py reference .local/re/world/all <dump.fh1frame> \
    .local/re/world/run1/before.ppm --members @<names file> \
    --out .local/re/world/reference/freeroam.json
```

`--pvs` names another `Colorado_00.pvs` than
`.local/game/base/media/tracks/colorado/Ribbon_00/Colorado_00.pvs`.
The members file for `check-dump` is the depth check's (WORLD_GEOMETRY.md,
Reproduce). `census` takes about a minute.
