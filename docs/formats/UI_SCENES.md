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

## Unknowns and what to do

| Unknown | Interim |
| --- | --- |
| projection, origin and y direction (probable: centre, y up, orthographic) | as probable; confirm with the oracle frames |
| BGF attribute hashes and property meanings | not used |
| 96-byte geometry records and GPU data (1,613 non-quad models) | draw their bounds |
| text box fields after alignment; the two leading floats | ignore (the floats are scaled by the renderer and are not ignorable; meaning open, see [UI_SCREENS.md](../specs/UI_SCREENS.md)) |
| material and light bodies beyond the colour | white, opaque |
| 525 unresolved BGF node references (149 in `036B_D_POPUP`) | skip the item |
| 1,707 texture paths with no member | draw untextured |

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
