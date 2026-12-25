# Fonts: the UI's vector fonts (`*_vector_aa.dt`)

| | |
| --- | --- |
| Spec ID | `FORMAT-FONTS` |
| Status | complete for the Latin and Cyrillic vector fonts: container, header, metrics, the code-point table, the glyph record, the mesh buffers and the coverage rule confirmed over all 16 files (the coverage rule against recorded frames); font roles from frame captures; no kerning; three record words and the unknown-character fallback open; the CJK bitmap fonts out of scope |
| Written | 2026-11-21, specification role ([CLEAN_ROOM.md](../CLEAN_ROOM.md)) |
| Records | `site/findings/ui.toml` group "Strings and fonts" ("UI fonts", "font name to file"); `site/findings/files.toml` "UI textures and fonts" |
| Implements it | `shift-engine` (not yet), UI text for M1 onwards |

Our own reading of the player's files. The FontCompiler logs that ship
beside the fonts (`*.dt.log.xml`) name several fields, and the recorded
frames of the title's text pass fix the coverage rule
([UI_ASSETS.md](../UI_ASSETS.md#how-the-title-draws-a-vector-font)). No
glyph data is reproduced here ([LEGAL.md](../LEGAL.md)): values are names,
counts, constants and synthetic examples. The reader is
[`tools/re/fonts.py`](../../tools/re/fonts.py).

## Summary

- The UI's Latin and Cyrillic text is drawn from **vector fonts**: each
  glyph is a small triangle mesh in em units, with two curve coordinates
  per vertex. A pixel's coverage comes from the implicit quadratic
  u² − v and its screen-space gradient, so edges stay sharp and
  anti-aliased at any size. This is Loop–Blinn curve rendering, with an
  extra outer skirt of triangles that carries the anti-aliasing. It is
  not an outline font, an SDF or a bitmap.
- A file is a **CAFF container** with a `.data` section (header, a
  code-point table, metrics, 40-byte glyph records) and a `.gpu` section
  (one vertex buffer and one index buffer that all glyphs share).
- The code-point table is a hash table whose size is the largest code
  point + 1, so on the disc every glyph sits at slot = code point.
- Text has **no kerning**: the pen moves by each glyph's advance.
- Chinese, Japanese and Korean use separate bitmap fonts in
  `media/ui/fonts`, which this spec does not cover.

## Files

`media/ui/Fonts.zip` (members LZX method 21, read with the project's
extractor):

| Member | Glyphs | Code points | Role |
| --- | --- | --- | --- |
| `a_vector_aa.dt` | 237 | U+0021 … U+2122 | `A`: sans body text |
| `b_vector_aa.dt` | 237 | same | `B`: condensed slab: help bar, driver names, timers |
| `d_vector_aa.dt` | 237 | same | `D`: a heavier `B` |
| `e_vector_aa.dt` | 237 | same | `E`: heavy italic: pause menu items, titles |
| `aru`, `bru`, `dru`, `eru` `_vector_aa.dt` | 303 each | adds U+0401 … U+0451 | Cyrillic variants of `A`, `B`, `D`, `E` |
| `c_vector_aa.dt` | 79 | U+0030 … U+007E | `C`: digits, capitals and punctuation |
| `sym_vector_aa.dt` | 6 | U+002A … U+0056 | `SYM`: icons |
| `dg1` … `dg5` `_vector_aa.dt` | 19 each | U+002C … U+0052 | car digital gauges: digits, comma, point and a few capitals |
| `boing_vector_aa.dt` | 81 | U+0030 … U+0080 | not mapped by `fontmap.xml`; the title names it directly |
| `fontmap.xml` | | | font names to targets, per-language CJK fallback adjusters |
| `*.dt.log.xml`, `1252fallback.ini`, `comparison/` | | | build logs and leftovers; the engine ignores them |

**Names to files.** Scenes ask for a font by name. `fontmap.xml` maps the
name to a target: `Horizon_A` → `A`, `Horizon_B` → `B`, `Horizon_D` →
`D`, `Horizon_E` → `E`, `Horizon_SYM` → `SYM`, `Horizon_DG1` … `DG5` →
`DG1` … `DG5`, the bare target names to themselves, and older names
(`Dbold`, `A_Swiss_721_Bold_Condensed`, `DG2_lcd` and so on) to the same
targets. Two quirks: `Horizon_C` maps to `A`, not `C`, so no listed name
reaches `c_vector_aa.dt`; and `DG6` is mapped but has no file. A target
T becomes the file `<t>_vector_aa.dt`, with t the target in lower case. The
eight CJK bitmap names (`CHTB`, `CHSB`, `JPB`, `KORB` and the same with
`H`) stay bitmap fonts (confirmed, from the title's name rule; findings
"font name to file").

**Roles.** The roles in the table come from recorded frames
(UI_ASSETS.md): `E` on pause items, `B` on the help bar, `A` on body
text. HUD numerals in the car's own digital gauges use `DG1` to `DG5`
(the `fontmap.xml` comment and the gauge-font names). Which font each
scene element uses is set in the scene files, which this spec does not
decode. Interim: titles and menu items use `E`, labels and numbers `B`,
paragraphs `A`.

**Cyrillic.** Each `*ru` file is a strict superset of its Latin file: the
237 shared glyphs have identical advances, offsets and meshes, and 66
glyphs from U+0401 to U+0451 are added. The engine can always load the
`ru` variant where it exists (confirmed by comparison); when the game
itself picks it is not established.

## Container

All integers big-endian; offsets from the start of the file.

| Offset | Size | Field | Value |
| --- | --- | --- | --- |
| 0 | 4 | magic | ASCII `CAFF` |
| 4 | 16 | container version, ASCII | `21.11.05.0034` |
| 0x14 | 4 | varies per file (probably a checksum) | ignore |
| 0x44 | 4 | `.data` section size D | |
| 0x48 | 4 | `.data` section offset | 0x190 |
| 0x50 | 8 | section name | `.data` |
| 0x60 | 4 | `.gpu` section offset, relative to 0x190 | |
| 0x78 | 8 | section name | `.gpu` |

The `.data` section is D bytes from 0x190; the `.gpu` section runs from
0x190 + (word at 0x60) to the end of the file. Other container words
are the same in all 16 files and carry nothing the engine needs.

## `.data` section

Offsets in this section are relative to its start (file offset 0x190).

| Offset | Size | Field | Value on the disc |
| --- | --- | --- | --- |
| 0 | 6 | asset type | ASCII `vfont` and a NUL |
| 6 | 14 | asset version, ASCII | `12.07.06.0035` |
| 0x18 | 4 | offset of the character-set block | 0x340 |
| 0x1C | 4 | offset of the offset pair (below) | table end |
| 0x34C | 4 | glyph count G | |
| 0x350 | 2 | default character | U+25A1 in every file (no file has that glyph) |
| 0x354 | 4 | typeface | 1 |
| 0x358 | 4 | glyph count again | G |
| 0x35C | 4 | code-point table offset | 0x36C |
| 0x360 | 4 | code-point table size S, in slots | largest code point + 1 |
| 0x36C | 4·S | code-point table | |
| 0x36C + 4·S | 4 | metrics offset M | 0x36C + 4·S + 12 |
| 0x36C + 4·S + 4 | 4 | glyph records offset R | M + 72 |
| M | 72 | metrics block | |
| R | 40·G | glyph records | ends at D |

### Code-point table

S slots of (u16 code point, u16 glyph index). A glyph for code point c
is found at

```text
slot(c) = c mod S
```

On the disc S = (largest code point) + 1 in all 16 files, so every glyph
is at slot c, with no collisions (2,421 glyphs). The FontCompiler logs
call this the "Normal" hashing method and give the table size, the load
factor and a maximum number of probes equal to G. A slot is valid only
if its code point equals the query: the other slots hold stale bytes,
and none of them happens to name its own slot. How collisions would
probe is not observed (interim: next slot, mod S, at most G steps).

The engine may skip the table and map code points to records directly,
since every record holds its code point. That gives the same result on
every file.

### Metrics block (72 bytes)

| Offset | Type | Field | Value or meaning |
| --- | --- | --- | --- |
| 0 | u32 | | 1 |
| 4 | u32 | | 0 |
| 8 | u32 | vertex buffer bytes | 8 × vertex count |
| 12 | u32 | vertex count | |
| 16 | u32 | index count | 3 × the sum of all glyphs' triangles |
| 20 | f32 | space width, em | 0.18 to 0.34; space (U+0020) has no glyph |
| 24 | f32 | design size | 14 |
| 28 | f32 | baseline offset, em | 0.75 to 1.04 |
| 32 | u32 | bytes per vertex | 8 |
| 36, 40 | u32 | Windows ascent, descent (font units) | 1115, 372 for `A` … `E` |
| 44, 48, 52 | i32 | typographic ascent, descent (negative), line gap | |
| 56, 60, 64 | i32 | Macintosh ascent, descent (negative), line gap | |
| 68 | u32 | EM square size (font units) | 991 for `A` … `E` |

The names are the FontCompiler log's. Where checked (space width,
baseline offset, ascents, descents, EM size) the values equal the 15
logs'; `boing` has no log. Line height in em is (ascent + descent) / EM, about 1.5 for
`A` … `E` (probable: the title's line spacing is not measured here).

### Glyph record (40 bytes)

| Offset | Type | Field |
| --- | --- | --- |
| 0 | u32 | code point |
| 4 | f32 | advance, em |
| 8 | u32 | high half `0xFFFF` in every record; low half 0 in most (unknown, probably a kerning or link index meaning "none"; ignore) |
| 12 | u32 | first vertex, as a byte offset into the vertex buffer (a multiple of 8) |
| 16 | u32 | vertex count |
| 20 | u32 | first index, in indices |
| 24 | u32 | triangle count |
| 28 | f32 | horizontal offset, em (−0.25 to 0: the left bearing of the mesh, see below) |
| 32 | f32 | 0 in every record (unknown; ignore) |
| 36 | f32 | 1 in every record (unknown; ignore) |

Records follow the font's character list, not code-point order: they
are ascending in the eight small fonts, but not in the eight Latin and
Cyrillic ones (three breaks in `A`), so a reader must not binary-search
them. Their meshes are contiguous and in record order: each glyph's vertices and indices start
where the previous glyph's end, and the last glyph ends exactly at the
buffers' ends. No glyph is empty. There are no bounds in the record;
a glyph's box is its mesh's box. There is no kerning: the logs give
"num kerns" 0 for every font, and no kerning table exists in the
section.

## `.gpu` section: meshes

```text
.gpu = vertex buffer (vertex count × 8 bytes) ‖ index buffer (index count × 2 bytes)
```

A **vertex** is four big-endian IEEE half floats, (x, y, u, v):

- **position.** The vertex sits at (|x| + offset, y) em from the pen,
  with y up and y = 0 on the baseline (probable, from the glyph shapes).
  The offset is the glyph record's horizontal offset. It is negative, so
  the mesh starts a little left of the pen; the margin is the
  anti-aliasing skirt.
- **sign of x.** This is a flag, not a position. Positive marks a
  triangle inside the outline; negative marks the outer skirt that
  covers the outer half of the anti-aliasing edge. All three vertices of
  a triangle share the sign (every triangle of all 16 files).
- **(u, v)** are curve coordinates:
  - a curved-edge triangle carries (−1, 1), (0, −1) and (1, 1) at its
    corners, the canonical Loop–Blinn triangle;
  - a straight edge has u = 0, with v = 0 on the outline and v rising to
    1 inward or outward;
  - interior triangles have (0, 1) at all three corners.

  Other values occur where the compiler split or clipped triangles.
  Three gauge fonts (`DG2`, `DG4`, `DG5`) have no curved-edge triangles at
  all: they are straight-edged designs.

An **index** is a big-endian u16, relative to the glyph's first vertex.
Each glyph is a triangle list of (triangle count) triangles, starting at
its first index. Every index is below the glyph's vertex count.

## Coverage rule

For each pixel centre covered by a triangle, interpolate (u, v) and the
sign s ∈ {+1, −1} linearly over the triangle in screen space, then

```text
f = u² − v
g = s · f
d = g / |∇g|          (∇ in pixels; ∇g = s · (2u ∇u − ∇v))
coverage = clamp(0.5 − d, 0, 1)
```

Where u and v are constant over a triangle, the gradient is zero and
only the sign of g counts: g < 0 is fully covered and g > 0 not at all.
Glyph triangles blend over each other and the scene with ordinary
"source over" alpha (colour × coverage). No culling, depth or stencil is
used.

Confidence: confirmed. The rule was fitted to the title's text pass and
reproduced on the CPU; the result matches recorded frames to within the
background's contribution at the edges (UI_ASSETS.md). The title draws
one glyph per draw, straight to the screen, with no glyph cache. The
engine may instead rasterise glyphs into an atlas at the output size;
the pixels match as long as it uses the same rule at the final scale.

## Layout

- **Pen.** Start at the line's origin, baseline at y = 0. For each code
  point draw its glyph at the pen and advance by advance × size. A space
  advances by the metrics' space width × size.
- **Size.** The em is the requested text size: a font asked for at
  P pixels maps 1 em to P pixels (probable: it is the scale the CPU
  reproduction uses to match recorded frames).
- **Kerning.** None.
- **Line breaks.** U+000A in a string starts a new line
  ([FORMAT-STRINGTABLES](STRINGTABLES.md#text-and-markup)); line height
  is (ascent + descent) / EM em (probable).
- **Missing glyph.** The default character U+25A1 is in no file. Interim:
  advance by the space width and draw nothing, and log the code point
  once.

## Unknowns and what to do

| Unknown | Interim |
| --- | --- |
| Record words at 8, 32 and 36 | ignore |
| Collision probing in the code-point table | never needed on the disc; map code points from the records |
| What the title draws for a missing glyph | nothing, advance by the space width, log |
| When the title picks a `ru` variant | always load the `ru` variant where one exists (a strict superset) |
| Exact line spacing and per-element font choice | (ascent + descent) / EM; the interim roles above |
| The textured, outlined and bevelled text variants (in the title, not seen in frames) | not drawn |
| `boing_vector_aa.dt` | not needed until a screen asks for it |

## Tolerances

Glyph placement exact, in em. Coverage per pixel within 1/255 of the
rule above at the same scale; against a recorded frame, within the
background's contribution at glyph edges.

## Tests

Synthetic (no game data):

| Input | Expected |
| --- | --- |
| a table of S = 127 slots, code point 0x41 | slot 65 |
| S = 8,483, code point U+2122 (8,482) | slot 8,482, the last |
| a slot (0x41, 7) queried for 0x42 | not a match: keep looking or report missing |
| the half float bits `3C00`, `BC00`, `3800`, `0000` | 1.0, −1.0, 0.5, 0.0 |
| a vertex (−0.25, 0.5, 0, 1) of a glyph with offset −0.1 | position (0.15, 0.5) em; outer skirt (s = −1) |
| u = 0.5, v = 0.25, s = +1 | f = 0, on the curve: coverage 0.5 |
| u = 0, v = 1, s = +1, zero gradient | g = −1: coverage 1 |
| u = 0, v = 1, s = −1, zero gradient | g = +1: coverage 0 |
| a glyph record with first vertex 80 bytes | first vertex index 10 |
| advance 0.5 em at 28 px, then a space with width 0.2 em | pen at 14 px, then 19.6 px |

Counts over the player's disc (`tools/re/fonts.py stats`):

- 16 `*_vector_aa.dt` files; container and asset versions as above in
  all; data section offset 0x190, character-set block 0x340, table 0x36C,
  metrics 72 bytes, design size 14, 8 bytes per vertex, default
  character U+25A1 in all.
- Glyphs: `A`, `B`, `D`, `E` 237 each; `aru`, `bru`, `dru`, `eru` 303
  each; `C` 79; `SYM` 6; `DG1` … `DG5` 19 each; `boing` 81. Total 2,421.
- Table sizes: 8,483 for the eight Latin and Cyrillic fonts, 127 `C`, 87
  `SYM`, 83 the gauge fonts, 129 `boing`; each is the largest code point
  + 1, every glyph at slot = code point, no stray self-slot.
- Meshes: `A` has 82,933 vertices, 41,542 triangles, 124,626 indices;
  `C` 25,283, 12,536, 37,608; `SYM` 3,114, 1,474, 4,422. Index count is
  3 × triangles, vertex bytes 8 × vertices, and the two buffers fill the
  `.gpu` section exactly, in all 16. No triangle mixes signs.
- Curved-edge triangles: `A` 1,729, `E` 1,716, `C` 536, `SYM` 53;
  `DG2`, `DG4` and `DG5` none.
- Each `ru` variant holds its Latin font's 237 glyphs unchanged and 66
  more from U+0401 to U+0451.
- Records ascend by code point in `C`, `SYM`, `DG1` … `DG5` and `boing`,
  not in the other eight.
- Record word 8 has high half `0xFFFF` in all 2,421 records; word 32 is 0
  and word 36 is 1 in all.

## Reproduce

```text
python -I tools/re/fonts.py stats
```
