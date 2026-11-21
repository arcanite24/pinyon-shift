# UI screens: which scene each screen loads, text anchoring, materials

| | |
| --- | --- |
| Spec ID | `SPEC-UI-SCREENS` |
| Status | follow-up to [FORMAT-UISCENES](../formats/UI_SCENES.md), answered 2026-11-21 from static work only. Scene per screen: drive HUD, pause, map, barn-find HUD and help bar settled (confirmed or probable), backed by the title's resource-pack list; post-race and pre-race scenes are named, but their openers are not traced (interim). Text anchoring: probable for left and centre alignment, a guess for right. Material colour: confirmed as fields; the tint (multiply) and the two-texture crop are probable |
| Written | 2026-11-21, specification role ([CLEAN_ROOM.md](../CLEAN_ROOM.md)) |
| Records | `site/findings/ui.toml`: "UI4 bootstrap and scene registry", "UI4 screen openers by slot" (group "UI system"), "FBF native objects" (group "Scene files") |
| Implements it | `shift-engine`, UI parity (screens drawn from `media/UI.zip` at run time) |

Our own reading of the title's code and the player's scene files, with
no game run. No game data is reproduced ([LEGAL.md](../LEGAL.md)): only
scene and element names, counts and constants. The layouts measured on
oracle frames are in [UI_LAYOUTS.md](UI_LAYOUTS.md); this page says which
scene file holds each of those screens.

## Scene per screen

### How a screen gets its scene

At start-up the UI builds one **screen registry** with **350 screen
slots**. Each slot pairs a screen class (a constructor) with the name
of the scene file it loads. The registry looks a screen up only by slot
number, which must be below 350, and also keeps a table from alias
names to slot numbers, filled at run time. The UI screen manager opens
screens by slot number. The scene name is the
`Scenes/ui4/<name>.bgf` member.

Several slots can share one scene, each with its own class. For
example, 17 slots load `H_MESSAGE_POPUP`, and six load
`114_C_BUY_BUYCAR_COLOR`. Some slots hold the placeholder names
`SCENE_REMOVED`, `EMPTY_SCENE` or `NotImplemented`. The registry names
147 distinct scenes. 142 of them have a scene file. The other five have
none: `060_WELCOME`, `DEBUG_SPINNER_LIST_POPUP`,
`E3_LOADING_CONTROLLER`, `E3_LOADING_WHEEL` and `SCENE_REMOVED`.

One mode check in the retail title is a constant **false**, and a
second is a constant **true**. Every opener found for `708_PAUSE`
(two) and `710_POST_RACE` (two) sits behind the always-false check,
so the retail game never opens those two scenes (confirmed). The HUD
opener that would choose `948_HUD_Split_Screen` or `711_PRE_RACE` over
`947_HUD` also sits behind these checks. But `948_HUD_Split_Screen` has
one more opener, not behind them and not read, and the other
Kinect-era 7xx scenes have openers without these checks, so they are
not called dead here.

**Resource packs.** `ResPack.xml` in `UI.zip` lists which scenes the
title preloads together, by pack. Read as a cross-check, its packs
match the screen groups below:

- `HudScene`: `947_HUD`, `925_PAUSE_MENU`, `H_MAP` and
  `H_BARN_FIND_HUD`;
- `Global`: `EMPTY_SCENE`, `H_MESSAGE_POPUP`, `H_POPUP_MENU` and
  `2_C_INI_LOADING`;
- `PreEvent`: `PRE_CAREER_EVENT_TITLE`, `PRE_AND_POST_RACE` and
  `H_GENERIC`;
- `PostCareerEvent`: `H_POST_RACE_CREDITS_BREAKDOWN`,
  `H_POST_RACE_CAREER_POINTS` and `H_RIVAL_OFFER_CAREER_EVENT`;
- `PostOnlineEvent`: `H_POST_RACE_ONLINE_XP`.

No 7xx scene and no `948_HUD_Split_Screen` is in any pack.

### Per screen

| Screen | Scene the game loads | Not this | Evidence | Confidence |
| --- | --- | --- | --- | --- |
| Drive HUD (free roam and race) | `947_HUD` | `948_HUD_Split_Screen` (the always-false branch); no `H_*` HUD | Three openers; the one that could choose the split-screen HUD takes the always-false branch. In the `HudScene` pack | confirmed |
| HUD notifications (`CombinedNotification`) | part of `947_HUD`; `H_BARN_FIND_HUD` holds its own copy | not a scene | The element is a node in both scenes. The C++ class that drives it is the HUD status notification control | confirmed |
| Barn-find HUD | `H_BARN_FIND_HUD`, a separate overlay | | Its own slot with one opener; in the `HudScene` pack | probable |
| Pause menu | `925_PAUSE_MENU` | `708_PAUSE` (always-false branch); `H_POPUP_MENU` is a different screen | The pause opener has two branches: the dead one opens `708_PAUSE`, the live one opens `925_PAUSE_MENU`. The live slot is one of two that load this scene. In the `HudScene` pack | confirmed |
| Popup menus (the options list on a popup) | `H_POPUP_MENU`; plain message boxes use `H_MESSAGE_POPUP` | not the pause menu | The popup helper opens these slots from many screens | probable |
| Map | `H_MAP` | | Three openers, none behind a mode check; in the `HudScene` pack | confirmed |
| Help bar | `BUTTON_BAR_SCENE` | | A dedicated button-bar class owns the slot. No opener was found, so it is probably created once and kept alive | probable |
| Post-race | `H_POST_RACE_FINISHED` (probably the finish banner) and `H_POST_RACE_RESULTS` | `710_POST_RACE` (never opened) | `H_POST_RACE_FINISHED` has two openers; `H_POST_RACE_RESULTS` is opened through the popup helper. Their order and the routines that call them are not established | probable |
| Post-race pages | `H_POST_RACE_CAREER_POINTS`, `H_POST_RACE_CREDITS`, `H_POST_RACE_CREDITS_BREAKDOWN`, `H_POST_RACE_ONLINE_XP`, `H_POST_RACE_WON_CAR` | `POST_RACE_FINISH`, `POST_RACE_CAREER_XP`, `RESULTS_LEADERBOARD` (leftovers) | Each has its own slot and class; the career pages are in the `PostCareerEvent` pack, the online page in `PostOnlineEvent`. No opener found by slot number | interim |
| `924_POST_RACE` | slot 1, its own class | | Registered; opener not traced | interim |
| Pre-race | `PRE_AND_POST_RACE` (four slots) and `PRE_CAREER_EVENT_TITLE`, preloaded together in the `PreEvent` pack; `4_C_INI_PRERACE` (slot 2) | `711_PRE_RACE`; `CAREER_EVENT_DESCRIPTION` (referenced nowhere) | `PRE_CAREER_EVENT_TITLE` has no slot, so it is probably loaded by name as part of another screen (the event title card). Openers not traced. The frame-measured event card and grid menu ([UI_LAYOUTS.md](UI_LAYOUTS.md)) still need matching by element names | interim |
| Hubs | `H_STREET_RACE_HUB`, `H_MISSIONS_HUB` | `RACE_CENTRAL` (leftover: the image has only lower-case `race_central` stat names) | Each has one slot; no opener found by slot number | probable for "registered", interim for "live" |

Each element's position and look still comes from that scene file. The
frame-measured rectangles in [UI_LAYOUTS.md](UI_LAYOUTS.md) check the
projection. The pause rows step 53 scene units apart in the file but
**50 px** apart on the oracle frames, and the text starts about 20 px
further left than a 1:1 projection of the file would put it. Each row's
tile is 50 units high, the same as the frame pitch. So the likely cause
is the menu's stacker contract laying the rows out again at run time at
the item height, not a projection scale (probable). The engine should
lay out stacker children itself and keep the 1:1 projection for
everything else (interim).

### Leftovers

**62 of the 205 scenes** are named by no registry slot and are
referenced nowhere else in the base game. No string in the title image
names them, and neither does any other scene's document or the Lua and
XML members of `UI.zip`, read through the archive's LZX decoder. The
same searches do find the registered names: all 138 that have a scene
file are in the image, and at least 20 appear in the Lua and XML
members. The v4 and DLC packages were not searched. The base game never
needs to load these scenes:

`030_BONUS_CONTENT`, `036B_D_POPUP`, `037_D_POP_DIALOG`,
`039_D_SPINNER_LIST`, `043_D_POP_UP`, `076_I_PLAYERCARD_MENU`,
`1000_HorizonTest`, `118_D_MNU_ASSISTS`, `205_D_CAL_MESSAGE`,
`206_SEASON_WELCOME`, `209_SPECIAL_EVENT_PAYOUT`, `243_C_CAL_YEAR_END`,
`244_C_CAL_EVENTRESULTS`, `300_C_OPT_ASSISTS_DIFFICULTY`,
`313_M_LOB_LOBBY`, `316_D_HOPPER`, `3_C_INI_IE_LOADING`,
`451_CLUB_SETTINGS`, `526_C_LIV_PHOTOMODE`, `554_D_INSTALL_UPGRADES`,
`569_C_UPG_WIZ_RECOMMEND`, `703_LOADING`, `704_NATAL_MAIN_MENU`,
`709_PHOTO_MODE`, `720_KINECT_PHOTO_SELECT`, `7_E3_LOADING`,
`802_C_MESSAGE_CENTER`, `833_C_VIEW_SAVED`, `833_I_VIEW_SAVED`,
`837_C_AUDIO_OPTIONS`, `837_C_OPT_AUDIO`, `837_I_OPT_AUDIO`,
`838_C_PRO_OPTIONS_SET_DIFFICULTY`, `839_I_D_PLAYERCARD`,
`997_DEV_WELCOME_VIDEO`, `998_LOADING`, `CAREER_EVENT_DESCRIPTION`,
`CAREER_REWARD_CAR`, `C_UPG_WORKSHOP`, `CrashTest`,
`DEBUG_FOCUS_GROUP_TEST`, `DEBUG_SCROLLING_TEXT_TEST`, `DEBUG_TEMPLATE`,
`DEBUG_THUMBNAIL_EDITOR`, `DEBUG_THUMBNAIL_POPUP`,
`DEV_REPLAY_HUD_TRIAL`, `FontTest`, `H_RIVALS_CHALLENGE_DESCRIPTION`,
`H_RIVALS_CHALLENGE_RESULTS`, `H_RIVAL_VS`, `H_SPLASH_SCREENS`,
`Headline_Champion_Placeholder`, `MER_SLSAMG_11_BRAKES_TIRES`,
`MER_SLSAMG_11_DRIVETRAIN`, `MER_SLSAMG_11_ENGINE`,
`MER_SLSAMG_11_TOUR`, `MIN_MEMORY`, `POST_RACE_CAREER_XP`,
`POST_RACE_FINISH`, `RACE_CENTRAL`,
`RESULTS_LEADERBOARD`, `TEST_OPACITY`.

`PRE_CAREER_EVENT_TITLE` also has no slot, but `ResPack.xml` lists it,
so it is not counted here (see Pre-race above).

A second group is registered but never opened in the retail build:
`708_PAUSE` and `710_POST_RACE`, whose every opener sits behind the
always-false check. Other registered scenes whose opener was not found
are not called leftovers.

## Text boxes: fields and anchoring

The loader stores a text box's fields as follows. This corrects the
reading in [UI_SCENES.md](../formats/UI_SCENES.md).

| Record field (in file order) | Meaning | Confidence |
| --- | --- | --- |
| two leading floats (0.25, 0.25 in most) | multiplied by a width and a height that the text renderer holds, and stored as whole pixels. Not ignorable, but what the pair is for is open | interim |
| font name | resolved to a font handle when the scene loads | confirmed |
| word 0 | **size**: the font's em size in pixels. The renderer scales the font's own units by it | probable |
| word 1 | **horizontal alignment**: 0 left (3,608 boxes), 1 centre (897), 2 right (962) | probable |
| word 2 | **vertical alignment**: 1 in 5,090 boxes, 0 in 358, 2 in 25 | guess (from the range; see the anchoring test) |
| word 3 | mode word: 2 in 4,529 boxes, 0 in 944 | open |
| words 4 to 7 | **floats**, not integers: two small spacing values (whole numbers from −7 to 10, 0 in about 97 % of boxes), then two that are 0 in every box | probable for "float", open for meaning |
| byte after them | a flag: 1 in 5,339 of 5,473 boxes | open |
| f32 width (version 1008) | **box width** in pixels. Versions 1006 and 1007 have no width; the loader then uses −1, meaning unbounded | confirmed (the −1 default), probable (width) |
| flag and 59-byte extension (1007, 1008) | effect fields, copied whole into the text renderer's format | open |

**Anchoring.** The text node's position is the text's **alignment
point**:

- **x.** For left alignment the node sits at the line's left end. For
  centre alignment it sits at the line's centre. For right alignment it
  is probably the right end.
- **y.** The node sits at the line's **vertical middle**. It is neither
  the top of the box nor the baseline.

Evidence, from every scene, comparing each text node with the unrotated
textured quads under the same parent (a quad spans ±50 units times its
scale), within 1.5 units:

- **Left alignment:** 130 node positions sit on a quad's left edge,
  against 26 on a centre and 15 on a right edge. In the pause menu each
  row's text sits on its tile's left edge (−433 against −432.5).
- **Centre alignment:** 146 sit on a quad's centre, against 12 on a
  left edge and 18 on a right edge. In the race results, the position
  digit sits exactly on its badge's centre.
- **Right alignment:** too few matches to tell (3 on a right edge). A
  1008 box at x 575 with width 167 would run off the 640-unit edge if
  x were its left end, so the right end is the likely reading.
- **Vertical:** 3,386 text-and-quad pairs share the quad's vertical
  centre, against 50 at its top and 31 at its bottom. In the pause menu
  each row's text is 1 unit off its tile's centre. On the oracle frame,
  the selected row's text (145 to 186) sits on its brush (125 to 195)
  with its middle 5 px below the brush's middle. If the node marked the
  text's top or its baseline, the text would sit 15 to 20 px off the
  brush instead.

**Box width and growth.** The width bounds the line; text is laid out
inside it according to the alignment. Whether text wraps to more lines
downward, or grows both ways about the middle, is not established. No
probe scene has text that is plainly multi-line. Interim: one line,
clipped to the width when a width is given.

**Engine rule (interim).** Let the line's advance be *a*.

- **x:** for horizontal alignment 0 the line starts at the node's x;
  for 1 it starts at x − *a*/2; for 2 at x − *a*.
- **y:** the line's vertical middle is at the node's y. Which box's
  middle is not established: the em box, the ascent-to-descent box or
  the capitals. Interim: the ascent-to-descent box at the box's size,
  from the font's metrics block ([FONTS.md](../formats/FONTS.md)). With
  y pointing up and the descent counted as a positive depth below the
  baseline, the baseline is at y − (ascent − descent)/2.

## Materials and textures

**Material colour.** The first four of the material's 17 floats are its
**diffuse red, green, blue and opacity**, each from 0 to 1. The loader
copies the fourth into the material's opacity. The binder lets a scene
property override each value. A colour channel is given from 0 to 255
and scaled by 1/255. Opacity is given in percent and scaled by 0.01.
Floats 4 to 6 are a second colour, read and overridden the same way
(0.502 grey in most materials; probably specular). Float 11, when
nonzero, sets a flag that enables a further group of fields. Floats
over all scenes: the alpha is 1 in 16,843 of 17,655 materials.
Confidence: **confirmed** for the four fields. The colour is very
probably a tint that multiplies the texture sample (the usual Gameface
combine), but this is not read from the renderer (probable).

**Texture record.** It holds the owner material, the path and the 4×4
texture matrix, and the loader appends it to its material's texture
list in file order. The 52-byte tail is 13 words:

- **Words 0–6** are floats: probably a rotation in degrees (0 in
  14,300 of 14,808 textures; also 90, 357, 15, 269 and 270), then a u
  offset, a v offset, a u scale, a v scale and a pivot (0.5, 0.5 when
  set). They look like the matrix's inputs, and the u offset equals the
  matrix's u translation. The rotation reading is a guess.
- **Word 7** is a flag.
- **Word 8** is probably an addressing enum: 4 in 13,206 of the 14,808
  textures, 3 in 1,595 and 5 in 7. Every texture of the 2,455 materials
  with two or three textures uses 4. Its meaning is not traced.
- **Words 9–12** are small enums (filter or usage; open).

**Texture matrix.** The quad's (0, 0)–(1, 1) coordinates are multiplied
as a row vector by the matrix: (*u*, *v*, 0, 1) × M. Translation is in
the fourth row. A whole texture is the identity with v flipped (v′ = 1
− v). An atlas cell or a tiled pattern adds a scale and an offset.
Confidence: probable.

**Two-texture materials.** 2,450 materials have two textures and five
have three. There are two patterns:

- **A pattern and its mask** (noise and noise mask, sheen and scroll
  mask). The second texture is the mask and the first is tiled or
  rotated over it.
- **The same texture twice**, used for the pill, tape and HUD-pill
  "crop" bars. The first copy has a u offset (for example 0.69, 0.832,
  0.305 or −0.75, at unit scale). The second is unshifted.

The engine's reading is the unit-scale, positive-offset case of a
general rule. The first texture's coordinates after its matrix
(*u*′ = *s*·*u* + *o*) fall inside 0 to 1 only on part of the quad.
Outside that range the first texture's addressing mode applies, word 8
= 4 on every such texture. Read as a transparent border, which fits
these crops, this means:

- the bar is visible where 0 ≤ *s*·*u* + *o* ≤ 1, which for *s* = 1 is
  *u* ≤ 1 − *o* when *o* > 0 and *u* ≥ −*o* when *o* < 0;
- inside that range, colour = material colour × first sample × second
  sample.

The UI then animates a fill by moving *o*. Confidence: **probable**. The
data fits the rule, but the addressing enum and the combine step are not
read from the renderer, and the scaled second textures (for example a
u scale of −4) are not covered by the probes.

## Frame checks wanted

These are for the layout agent, through the coordinator. Each needs one
frame at 1280 × 720:

1. **Post-race and pre-race scenes.** Match the finish banner,
   results, event card and grid menu by element names against
   `H_POST_RACE_FINISHED`, `H_POST_RACE_RESULTS`, `924_POST_RACE`,
   `4_C_INI_PRERACE` and `PRE_AND_POST_RACE`.
2. **Pause row text.** Check the text's top, middle and baseline
   against its tile, and the 53-unit against 50-pixel pitch (the
   projection scale, or stacker reflow).
3. **A right-aligned text box.** For example the multiplayer timer in
   `925_PAUSE_MENU`, to settle where right alignment anchors.
4. **A pill or tape crop edge** at a known offset, to confirm the crop
   rule and the multiply.
