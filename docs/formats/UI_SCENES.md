# UI scenes: the static layout of `media/UI.zip` (go/no-go probe)

| | |
| --- | --- |
| Spec ID | `FORMAT-UISCENES` |
| Status | probe answered 2026-11-21: **partial go** (confidence probable). The element tree, base transforms, texture references, materials and text boxes (font, size, alignment, width) read statically for 204 of the 205 scenes that have all three files. Text content, list rows, stacker reflow, visibility states and animations are set at run time by the title's C++ UI contracts, not by Lua. The screen projection, the BGF property meanings and the 96-byte geometry records are open |
| Written | 2026-11-21, specification role ([CLEAN_ROOM.md](../CLEAN_ROOM.md)) |
| Records | `site/findings/ui.toml` groups "UI system" and "Scene files" ("Anark Gameface UI", "UI4 text binding", "BGF item deserializer", "UI4 scene record layout", "FBF native objects", "BSG scene graph", "UI scene census and static layout") |
| Implements it | `shift-engine` (not yet), screens from M1 onwards |

Our own reading of the player's files, with no game run. Earlier
Pinyon Shift work on the pause scene decoded the containers (findings
above; `tools/fh1-ui-scene-insert.py`, `tools/fh1-ui-fbf.py`); this
probe extends them to every scene. No game data is reproduced here
([LEGAL.md](../LEGAL.md)): only element names, counts and constants.
The census tool is [`tools/re/uiscenes.py`](../../tools/re/uiscenes.py).

## Verdict

**Partial go.** The engine can build each screen's static layout from
the three files without running anything: the element tree with names,
each element's position, rotation, scale and opacity, the textured quads
with their texture and atlas rectangle, material colours, and every text
box's font, pixel size, alignment and width.

What the files do not hold is what the screen *shows* at run time:

- **Text content.** The 230 scenes contain no string-table ids (no
  `_&N`, no `IDS_` name). Text boxes hold the designer's placeholder text
  only. The title binds text elements by name hash from C++ and fills
  them from the string tables (findings "UI4 text binding").
- **Repeated rows and reflow.** Lists and HUD stackers are authored with
  a few template rows. `SUPER_STACKER`, the list controls and the other
  contracts create, hide and move rows at run time.
- **State.** Which state or animation an element is in, and its
  visibility over time.

Lua is a small part of this: `media/UI.zip` holds 5 Lua behaviours (35
to 1,523 bytes each) that fire events and bind data-bound text. The
behaviour lives in the C++ contract classes the scene names
(`HUD_COMBINED_NOTIFICATION`, `SUPER_STACKER`, `PAUSE_MENU_BUTTON` and so
on). So "without running the Lua" is not the boundary. The boundary is
"without the contract code", and every screen spec must say what its
contracts do.

Confidence: probable. All structure checks pass (below), but no layout
has been compared with a frame yet. The oracle-frame capture now under
way is the check: projection, origin and the y direction.

## Files

| Member | Scenes | Role |
| --- | --- | --- |
| `Scenes/ui4/<name>.bgf` | 230 | the document: element items, contracts, properties, relations, styles, tracks and animations, and an identity string pool |
| `Scenes/ui4/<name>.bsg` | 205 | the scene graph: one 96-byte node per drawable or group, with transform, bounds and opacity |
| `Scenes/ui4/<name>.fbf` | 205 | the native objects: groups, text boxes, camera, layer, models, materials, lights, textures; then geometry records and GPU data |
| `Behaviors/UI4/*.lua` | 5 | event and data-binding helpers |
| `media/ui/textures/Horizon.zip` | 1,061 `.xds` | textures for paths under `GAME:\MEDIA\UI\TEXTURES\HORIZON\` |
| `media/ui/Textures.zip` | 3,312 `.xds` | textures for other paths under `GAME:\MEDIA\UI\TEXTURES\` (the `UI4\…` tree) |
| `media/ui/Fonts.zip` | | fonts, [FORMAT-FONTS](FONTS.md) |

25 BGFs have no companions; one scene (`1000_HorizonTest`) uses an FBF
object kind 11 that no other scene has. Both are ignored.

**Texture container and format.** A texture record names a path such as
`GAME:\MEDIA\UI\TEXTURES\HORIZON\HUD\…\NAME.TGA`. The member is found by
stripping `GAME:\MEDIA\UI\TEXTURES\`, and then:

- for paths under `HORIZON\`, by stripping that folder too, and looking
  in `Horizon.zip`;
- otherwise by looking in `Textures.zip`.

Either way the `.TGA` becomes `.xds` and the match is case-insensitive.
Every member is an `.xds` texture: a 52-byte header holding a Xenos
fetch constant (format, size, tiling, mips) followed by tiled
block-compressed or 8888 texels (findings "XDS texture header" and "UI
textures and fonts"; the same container as [FORMAT-CARS](CARS.md)).
Over all scenes, 10,800 references resolve in `Horizon.zip`, 2,301 in
`Textures.zip`, and 1,707 resolve nowhere. All 1,707 are `UI4\` paths,
mostly track logos and loading art of scenes the game does not use;
the probe scenes have 10 of them, all in the two 1007-version scenes.

## FBF: native objects

Big-endian. The file is u32 version (1006, 1007 or 1008; 6, 81 and 117
scenes) and u32 object count N. Then come N records, each a u32 kind,
u32 object id and a length-prefixed name (u32 length, bytes), then the
kind's body. The trailer is u32 geometry count G, u32 extra bytes E and
u32 GPU bytes P, followed by G·96 bytes of geometry records, E extra
bytes and P bytes of GPU data. All 204 files parse to their last byte
under the rule below.

| Kind | Name in scenes | Body |
| --- | --- | --- |
| 0 | groups (`Scene`, `Group`, `Stacker`, anchors, rows) | none |
| 1 | text box (`Text`, `TEXT_*`) | see below |
| 2 | camera | 64 bytes: a 4×4 matrix, translation (0, 0, 600) in 259 of 267 |
| 3 | layer | 24 bytes |
| 4 | model (`Pill`, `Panel`, `Rectangle`, icons) | u32 geometry index, f32 (1.0) |
| 5 | material | 104 bytes; the first four of 17 floats are the diffuse RGBA colour (confirmed, [UI_SCREENS.md](../specs/UI_SCREENS.md)) |
| 6 | light | 104 bytes |
| 7 | texture | u32 owner (the material's object id), length-prefixed path, a 4×4 texture matrix, 52 bytes of sampler fields |

**Text box** (kind 1): u32 0; two length-prefixed strings (empty in the
probe scenes); two floats (0.25, 0.25 in most); a length-prefixed
**font name**; then eight u32: **size** in pixels, **horizontal
alignment** (values 0, 1 and 2), then 1, 2 and four further words (floats; see [UI_SCREENS.md](../specs/UI_SCREENS.md) for what each field does and how text anchors). A byte follows.
Version 1008 then has an f32 **box width** in pixels; versions 1007 and
1008 then have a flag byte, and a nonzero flag adds a 59-byte extension.
Version 1006 has neither field; the loader then uses a width of −1
(unbounded). The second word is the horizontal alignment (probable, from
how text nodes sit on their quads in every scene).

**Fonts.** Text boxes name fonts in lower case. Over all scenes:
`horizon_b` 1,397, `horizon_d` 1,205, `horizon_e` 364, `horizon_a` 162,
and older names (`b_swiss_721_medium medium`, `d bold`,
`a_helvetica53-extended roman`, `arial` and so on). To resolve one, drop
any text after the first space and look it up case-insensitively in
`fontmap.xml`. 14 of the 26 names in the scenes are missing from it.
For 12 of those, use the target named by the leading letter before `_`.
For the other two (`din-boldalternate`, `carclassnumbers`), use `B`. All
of this is interim. Sizes run from 5 to 140 px; 14 px (1,326)
and 16 px (998) are the most common.

**Texture matrix.** Identity, with the v axis flipped, for a whole
texture. For an atlas such as the HUD icon sheet it is a scale and an
offset that select one cell. The engine applies it to the quad's
(0, 0)–(1, 1) UVs (probable).

## BSG: scene graph

Big-endian. 48-byte header: `01 04 00 00`, u32 24, the tag `FGBkranA`,
u32 2, then u32 8, node count, pool count and node bytes (= 96 × nodes).
Then come the nodes, then u32 pool bytes (= 5 × pool), then the pool of
(u32 object id, u8 kind). All 205 parse to their last byte. In 204 of
them, the nodes' and pool's ids together are exactly the FBF's object
ids. The nodes are the drawables and groups; the pool holds materials
and textures.

Node, 24 big-endian words:

| Offset | Field | Confidence |
| --- | --- | --- |
| 0 | parent node index (`FFFFFFFF` for the root; parents precede children) | confirmed |
| 4 | FBF object id | confirmed |
| 8 | 0 (unknown) | |
| 12, 16, 20 | position x, y, z, relative to the parent | probable |
| 24, 28, 32 | rotation about x, y, z, radians | probable (the pause list's 0.052 matches its slant) |
| 36, 40, 44 | scale x, y, z | probable |
| 48, 52, 56 | 0 (unknown; maybe a pivot) | |
| 60–68, 72–80 | bounds minimum and maximum; (1, 1, 1) and (−1, −1, −1) on groups (empty) | probable |
| 84 | opacity: 1, or 0 for elements that start hidden | probable |
| 88 | 0 on all but the root (unknown) | |
| 92 | 1 on drawables, 0 on groups | probable |

**Units and frame (probable, open until the frame check).** Positions
are pixels of the 1280×720 UI canvas, with the origin at its centre and
y up. Evidence: the pause rows step by −53 in y from the first (top) row
down, matching the 53-unit row spacing already recorded. The camera sits
at z = −600 in 259 of 267 scenes. Whether the projection is perspective
is not known; elements use small z offsets (−1 to −10). Interim: project
orthographically and ignore z, which differs from a perspective view by
under 2 % at those depths.

**Quads.** Models are mostly unit quads: 15,020 of the 16,633 model
nodes have bounds (−50, −50, 0)–(50, 50, 0). Their on-screen size is
100 × scale, so a panel with scale (10.24, 0.64) is 1,024 × 64 px. The
other 1,613 models are shaped meshes in the 96-byte geometry records and
GPU data, which are not decoded. Interim: draw their bounds as a quad.

## BGF: document

The container is decoded by the existing strict parser, which reads all
230 files to the last byte and checks the header counts. It holds a
26-byte header with the `AnarkBGF` tag, a block of counts (elements,
wrappers, properties, relations, identities, styles, tracks, animations)
at 0x24–0x80, and a length-prefixed identity string pool at 0x88. Then
comes the item section: each item is a name hash, parent item, value,
kind, flags, and (attribute hash, value) properties. Relations, styles,
tracks and animations follow (findings "BGF item deserializer", "UI4
scene record layout").

Item kinds and the FBF objects they reference by value:

| BGF kind | Value | What |
| --- | --- | --- |
| 1 | FBF id of a group, layer or model | node |
| 7 | FBF id of a group | node that is a wrapper (flag bit 2): a component instance |
| 2 | FBF id of the camera | camera |
| 3 | FBF id of the light | light |
| 4 | FBF id of a text box | text |
| 5 | FBF id of a material | material, child of its model |
| 6 | FBF id of a texture | texture, child of its material (one or two per material) |
| 8 | 0 | a contract or behaviour: its properties name the contract (`UIContract`, then its type, e.g. `SUPER_STACKER`) and its binding paths (`parent.State.DoubleTape.TEXT1`) and events (`SHOW_COMPLETE`) |

Over all scenes, 70,905 node references resolve to FBF objects and 525
do not (149 in `036B_D_POPUP`, a 1007-version scene, cause open).

**Properties are not decoded.** Their values are typed by the attribute
(floats, string-pool indexes, ids), and the attribute hashes are not yet
named. Some carry positions close to, but not equal to, the BSG node's
(a stacker at −173, 52 against −172, 49 in the BSG). They are probably
the authored state or keyframe values that animations and states apply.
Interim: lay out from the BSG; take no position from BGF properties.

## The probe scenes

From `tools/re/uiscenes.py stats --scene …`:

| Scene | FBF version | BSG nodes | Text boxes | Models | Textures (Horizon / Textures / unresolved) | Contracts | String ids |
| --- | --- | --- | --- | --- | --- | --- | --- |
| `947_HUD` | 1008 | 927 | 145 | 273 | 356 / 7 / 0 | 242 | 0 |
| `925_PAUSE_MENU` | 1008 | 241 | 37 | 106 | 154 / 0 / 0 | 53 | 0 |
| `924_POST_RACE` | 1008 | 696 | 152 | 311 | 50 / 57 / 0 | 100 | 0 |
| `4_C_INI_PRERACE` | 1007 | 203 | 21 | 124 | 0 / 15 / 3 | 24 | 0 |
| `H_BARN_FIND_HUD` | 1008 | 28 | 4 | 7 | 10 / 0 / 0 | 9 | 0 |
| `036B_D_POPUP` | 1007 | 78 | 21 | 19 | 0 / 11 / 7 | 15 | 0 |

`947_HUD` text uses `horizon_b` (80), `horizon_e` (47), `horizon_d` (11),
`arial` (4, the old gauge alias, `DG1`) and one each of `horizon_a`,
`horizon_dg2` and an old Helvetica name. Its sizes are mostly 14 px
(59) and 15 px (20). The two 1007 scenes use only the old Swiss and
`d bold` names, which resolve through `fontmap.xml` as above.

## What is only set at run time

| Thing | Who sets it | Interim for the engine |
| --- | --- | --- |
| text content | C++ binding by element name hash, from the string tables | each screen spec names the table and key per text element; until then show nothing (not the placeholder) |
| list rows and stacker lines | list and `SUPER_STACKER` contracts | lay out the template rows at their BSG positions; repeat by the template's spacing |
| visibility and opacity changes | contracts, states and animations | BSG opacity as the initial state |
| animations and transitions | BGF tracks and animations, started by contracts | none (static) |
| gauges, minimap, car and live images | custom renderer controls | screen specs |

## Runtime layout, cropping, slides, and projection (RE-05, confirmed 2026-12-03)

### 1. `SUPER_STACKER` and `SUPER_STACKER_LINKAGE` (C++ contracts)

All stacking runs in C++ (`CSuperStackerCtrl` and `CSuperStackerLinkageCtrl`;
the five small Lua files in `UI.zip/Behaviors/UI4/` are unrelated event/text
stubs). `SUPER_STACKER` is a **horizontal (X-axis) text-delta reflow and
background-bar scaler**, not a vertical list stacker:

- **Initialization**: binds up to 20 ordered elements (`ELEMENT_0..19`,
  `NUM_ELEMENTS`), up to 10 scalers (`SCALER_0..9`, `NUM_SCALERS`),
  `ALIGNMENT` (`0` = center, `1` = left, `2` = right), and `POSITION_TEXT`
  (bool). For each text element, records `initial_width = w0 * scale.x`, where
  `w0` is the FBF v1008 pixel box width (or measured placeholder text width
  when `w0 < 0`).
- **Pass 1 (`MeasureDeltas`)**: walks `i = 0..NUM_ELEMENTS - 1`, recording
  `cumulative_delta[i] = running_delta`; for each text element adds
  `delta_i = MeasureText().w * scale.x - initial_width` to `running_delta`
  (clearing a text string yields `delta_i = -initial_width`, collapsing its
  authored width). Stores `total_delta = cumulative_delta[N] = running_delta`.
- **Pass 2 (`ApplyLayout`)**:
  1. `align_offset = (ALIGNMENT == 0) ? -0.5 * total_delta : (ALIGNMENT == 1 ? 0.0 : -total_delta)`.
  2. Shifts each element `i` to `x = initial_x + cumulative_delta[i] +
     align_offset`. When `POSITION_TEXT != 0` on a text element, adds `0.5 *
     span_i` (`horzalign == 1` center) or `span_i` (`horzalign == 2` right)
     where `span_i = cumulative_delta[i + 1] - cumulative_delta[i]`.
  3. Resizes each scaler `j` spanning `[first_element .. last_element]`
     (`span_d = end_d - start_d`, `start_d = cumulative_delta[first]`,
     `end_d = (last == -1) ? total_delta : cumulative_delta[last + 1]`):

```text
Mode 0 (geometry scale):
  x       = initial_x + start_d + 0.5 * span_d + align_offset
  scale.x = (initial_scale_x * size + span_d) / size

Mode 1 (UVMAGIC — crop via tex0.u_offset, no geometry scale):
  u_step = span_d / ((initial_scale_x * size) / tex0.u_scale)
  if initial_u_offset >= 0:
      tex0.u_offset = clamp(initial_u_offset - u_step, 0.0, 1.0)
      x = initial_x + start_d + align_offset
  else:
      tex0.u_offset = clamp(initial_u_offset + u_step, -1.0, 0.0)
      x = initial_x + start_d + align_offset + span_d

Mode 2 (geometry scale + proportional U preservation):
  x             = initial_x + start_d + 0.5 * span_d + align_offset
  new_scale_x   = (initial_scale_x * size + span_d) / size
  tex0.u_scale  = initial_u_scale * new_scale_x
  tex0.u_offset = (initial_u_offset / initial_u_scale) * tex0.u_scale
```

- **`SUPER_STACKER_LINKAGE`**: coordinates up to 8 linked stackers
  (`STACKER_0..7`, `_GAP`, `_CENTER_INDEX`, `_RIGHT_INDEX`), suppressing their
  standalone updates. After running `MeasureDeltas` on all linked stackers, it
  computes `max_delta = max_k(total_delta_k - gap_k)`, adds `0.5 * slack`
  (`slack = max_delta - cumulative_delta_k[N]`) to `[center_index ..
  right_index - 1]` and `+1.0 * slack` to `[right_index .. N]`, sets
  `total_delta_k = max_delta`, and runs `ApplyLayout`.
- **Vertical list sizing (`SIZE%u`, `Q187`)**: driven by `CMenuCtrl` (not
  `SUPER_STACKER`). When `BOOLEAN_FIRE_SIZE_EVENTS` is true, `SetDataSource`
  computes `n = min(data_count, max_visible_slots)` and fires event `"SIZE%u"`
  (scrubbing `925_PAUSE_MENU` `Option_List` `Slide1` via `SIZE0..SIZE7`).

### 2. `BigPane01` geometry, BGF node sync, and two-texture crop

- **Not a 9-slice mesh (`confirmed`)**: `BigPane01`'s FBF 96-byte geometry
  record (`vertex_count`, `subset_count`, AABB `[-50, +50]^2`, 32-byte VB
  header with 32-byte `float3 pos / float3 normal / float2 uv` vertices, and
  36-byte IB subset headers) is a standard 18-vertex / 48-index unit quad
  scaled `(10.24, 5.12)` to `1024 x 512` px.
- **BGF node property sync (`confirmed`)**: BGF item properties (`position`,
  `rotation`, `scale`, `pivot`, `opacity * 0.01`) overwrite stale BSG values
  at load/update. In `H_SPONSOR_CHALLENGE_STATUS`, `Sponsor_Back` and
  `Progress_Back` share stale BSG `pos.x = -388, pivot.x = 0`, whereas BGF
  sets `pivot.x = +388` and `pos.x = -484` / `-100`.
- **FBF texture 52-byte tail (`confirmed`)**: after the 7 UV floats
  (`rotationuv`, `positionu`, `positionv`, `scaleu`, `scalev`, `pivotu`,
  `pivotv`) and mapping mode word (`0` = UV, `1` = screen-projected), words
  `8..10` are `D3DTSS_COLOROP` (`4` = `MODULATE`), `COLORARG1` (`2` =
  `TEXTURE`), `COLORARG2` (`1` = `CURRENT`), and words `11..12` are Xbox 360
  0-based `D3DSAMP_ADDRESSU` / `ADDRESSV` (`0` = `WRAP`, `1` = `MIRROR`,
  `2` = `CLAMP`, with `BORDERCOLOR = 0`).
- **Two-texture crop (`confirmed`)**: when `textures.size() == 2 &&
  tex0.address_u != 0 && tex0.address_v != 0 && tex1.u_offset == 0 &&
  tex1.v_offset == 0`, the renderer pre-crops the quad horizontally in local
  space (`s = 1 - |u0|`, `tx = -50 * u0`, `M_world' = Scale(s, 1, 1) *
  Translate(tx, 0, 0) * M_world`) and adjusts both textures' U transforms
  (`u_scale' = u_scale * s`, `u_offset' = |u_offset / s|`). Vertically,
  `tex0`'s `CLAMP` addressing clamps `v > 1 - v0` onto the 0-alpha rim of
  `BIGPANE01.TGA`, leaving only the visible sub-rectangle
  `W = 100 * scale.x * (1 - |u0|)` by `H = 100 * scale.y * (1 - |v0|)` (matching
  `27_sponsor_challenges` measured rects within 1–3 px).

### 3. BGF slide flags (`+0x38` / `+0x3C`), `GotoSlide`, and visibility (`Q183`/`Q184`/`Q188`)

1. **5-bit BGF slide `flags` byte (`confirmed`)**:
   - **Bits `0..1` (`flags & 3`)**: `loop_count` (`0` = infinite, `1..3` =
     finite repeats stopping at `loop_count * duration`).
   - **Bit `2` (`flags & 4`, time-manager slot `+0x3C`)**: `paused` (`1` =
     starts paused / scrubbed via `GotoTime`).
   - **Bit `3` (`flags & 8`, time-manager slot `+0x38`)**: **`ping_pong`**
     (odd cycles reverse `duration - (raw_t % duration)`, and **suppresses
     returning `completed = 1`**; thus retail's ubiquitous `flags = 9` =
     `loop_count=1, ping_pong=1` plays once `0 -> dur`, clamps at `dur` where
     odd cycle 1 gives `dur - 0 = dur`, holds at the end frame, and never
     fires play-through).
   - **Bit `4` (`flags & 16`, time-manager slot `+0x38`)**: `play_through`
     (sets element flag `0x4000`; when a non-ping-pong finite slide finishes
     with `0x4000` set, the time manager fires `COMMAND_GOTONEXTSLIDE`, e.g.,
     `flags = 17`).
2. **`GotoSlide(component, slide_idx)` (`Q184`, `confirmed`)**: rejects
   `slide_idx < 1`; runs (1) `PrepareDynamicCurves(target)` to capture current
   values before reset, (2) `ApplySlide(master_slide_0)` — copying each track's
   `active` byte (typically `0`) into element flag `0x2000`, resetting shared
   properties, and disabling curves/actions, (3) `ApplySlide(target)` — setting
   `0x2000 = track.active`, configuring time flags, overwriting properties,
   and enabling curves/actions, and (4) `SetTime(0)`. An element omitted by
   `target` retains the Master Slide's `0x2000` flag.
3. **Active tree & initial slide (`Q188`, `confirmed`)**: an element is active
   (`0x1000`, copied to BSG visibility) iff its parent is active,
   `timeoffset <= t <= endtime`, and `(flags & 0x2000) != 0`. Whenever a
   component (`flags & 1`) transitions `0x1000: 0 -> 1` (including scene
   load), Anark unconditionally calls `GotoSlide(component, 1, false)`. BGF
   attribute hash `0x03BF5F8` is `endtime` (ms), never an initial slide.

### 4. Camera projection, text-box fields, and BGF attribute hashes (`confirmed`)

- **Projection**: 263 of 296 retail BGF cameras set `orthographic = 1`
  (33 perspective with `fov = 60 deg`, `clipnear = 10`, `clipfar = 5000`);
  origin at viewport center, Y up, right-handed Z negated to left-handed D3D,
  and orthographic projection includes a D3D9 half-pixel offset (`-1 / (r - l)`
  in X, `+1 / (t - b)` in Y).
- **FBF text box fields**: the two leading floats are `boxwidth` and
  `boxheight` viewport fractions (`int(vp_w * boxwidth)`, `int(vp_h *
  boxheight)`); the 8 words after font name are `size`, `horzalign`
  (`0/1/2 = L/C/R`), `vertalign` (`0/1/2 = T/M/B`), `renderstyle`, `leading`,
  `tracking`, `horzscroll`, `vertscroll`; followed by `u8 wordwrap`, v1008
  `f32` pixel wrap width (`-1.0` default in v1006/1007), and optional 59-byte
  shadow/outline block.
- **BGF attribute hash**: `h = (h + int8(c)) * 65599` (32-bit, matched on low
  27 bits `h & 0x07FFFFFF`), mapping `position.x/y/z`, `pivot.x/y/z`,
  `scale.x/y/z`, `opacity`, `timeoffset`/`endtime`, `orthographic`/`fov`/
  `clipnear`/`clipfar`, and texture/text attributes.

## Unknowns and what to do

| Unknown | Interim |
| --- | --- |
| material and light bodies beyond the colour | white, opaque |
| 525 unresolved BGF node references (149 in `036B_D_POPUP`) | skip the item |
| 1,707 texture paths with no member | draw untextured |

*(Previously open projection, BGF node/slide/attribute semantics, 96-byte
geometry records, 52-byte texture tail, `BigPane01` crop, `SUPER_STACKER`,
and text-box fields are now confirmed above.)*

## Tolerances

Structure exact: every count below. Layout: no tolerance yet. The first
frame comparison sets one: element rectangles within 1 px on the
1280×720 canvas.

## Tests

Synthetic (no game data):

| Input | Expected |
| --- | --- |
| a BSG node with parent `FFFFFFFF` | the root |
| a node at x = 10 under a parent at x = 100, scale 2 | x = 120 in the parent's parent frame |
| a model with bounds ±50 and scale (10.24, 0.64) | a 1,024 × 64 px quad |
| texture path `GAME:\MEDIA\UI\TEXTURES\HORIZON\HUD\A\B.TGA` | `Horizon.zip` member `HUD/A/B.xds` (case-insensitive) |
| texture path `GAME:\MEDIA\UI\TEXTURES\UI4\X\Y.TGA` | `Textures.zip` member `UI4/X/Y.xds` |
| font `d_swiss_721_roman_condensed roman` | `fontmap.xml` entry `D_Swiss_721_Roman_Condensed`, target `A` |
| font `b_helvetica63-extendedmedium medium` (not in `fontmap.xml`) | leading letter: `B` |
| an FBF text record of version 1006, 1007 or 1008 | width present only in 1008, flag byte from 1007 |

Counts over the player's disc (`tools/re/uiscenes.py stats`):

- `Scenes/ui4`: 230 BGF, 205 BSG, 205 FBF members (and one `.txt`).
- BGF: all 230 parse; 85,509 items, 553,846 properties, 98,250 identity
  strings; kinds 1: 28,539, 2: 296, 3: 297, 4: 5,945, 5: 19,941,
  6: 15,903, 7: 7,999, 8: 6,589; no string-table id in any.
- BSG: all 205 parse; 38,829 nodes and 32,463 pool records; node and
  pool ids equal the FBF ids in 204.
- FBF: 204 of 205 parse to the last byte (versions 1006: 6, 1007: 81,
  1008: 117; the other has kind 11). Objects: 15,877 groups, 5,467 text
  boxes, 267 cameras, 267 layers, 267 lights, 16,633 models, 17,642
  materials, 14,808 textures; 16,633 geometry records, one per model.
- Model bounds: 15,020 unit quads.
- Textures: 10,800 in `Horizon.zip`, 2,301 in `Textures.zip`, 1,707
  unresolved.
- The six probe scenes: the table above.

## Reproduce

```text
python -I tools/re/uiscenes.py stats
python -I tools/re/uiscenes.py stats --scene 947_HUD --scene 925_PAUSE_MENU --scene 924_POST_RACE --scene 4_C_INI_PRERACE --scene H_BARN_FIND_HUD --scene 036B_D_POPUP
```
