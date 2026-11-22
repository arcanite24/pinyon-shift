# Clean-room process for the native engine

The native engine ([REIMPLEMENTATION_PLAN.md](REIMPLEMENTATION_PLAN.md))
ships binaries. Its code therefore must not be derived from the game's code
by transcription. [LEGAL.md](LEGAL.md#native-replacements-of-game-and-library-code)
already sets the rule for native replacements inside Pinyon Shift. This page
applies it to a separate program, splits the work between two roles, and
says how each role is enforced (RF-8, set up by RI-0.7 on 2026-11-19).

## Two roles

| | Specification | Implementation |
| --- | --- | --- |
| Works in | `pinyon-shift` (this repository) | `shift-engine` (provisional name) |
| May use | Ghidra and its MCP server, the generated translation under `.local/generated*`, the running recompilation, traces, frame dumps, the player's files | The specs in `docs/specs/`, the format specs in `docs/formats/`, `site/findings`, the project's own tools and documentation, oracle outputs (traces, images, numbers), public references |
| Must not use | — | Ghidra, the MCP tools, disassembly, generated code, decompiler output |
| Writes | findings, struct layouts, specs: prose, tables, equations, diagrams | engine code and tests |
| Must not write | code, pseudocode, disassembly, decompiler output, game data | guest addresses, generated-code names, game data |

What passes between the roles is a spec. A spec says what a part of the game
does: its inputs, state, update rule, rates, edge cases and tolerances. It
is written in our own words, and it does not say how the original code is
laid out.

## Enforcement

- **Specs are linted.** `python -I tools/re/kb.py lint` also checks
  `docs/specs/*.md` and `docs/formats/*.md`. It refuses:
  - fenced code blocks, except `text` blocks;
  - instruction listings;
  - hex dumps;
  - generated-code idioms such as `ctx.r3`, `REX_LOAD_*` and `__imp__`.
- **The engine is linted.** `shift-engine` has its own check
  (`tools/check-provenance.py`). It refuses guest function names
  (`sub_8xxxxxxx`), guest code addresses and generated-code idioms in
  source files.
- **Agents get the tools of one role.** A specification session runs in
  this repository with the Ghidra MCP server. An implementation session
  runs in `shift-engine`. That repository's `.claude/settings.json` denies
  the Ghidra MCP tools and reads of `horizon1-recomp/.local/generated*`. A
  session never changes role. Work that needs both roles is two sessions,
  joined by a spec.
- **Provenance.** Each engine commit that implements behaviour names the
  spec IDs it follows in its body, for example
  `Spec: SPEC-EVENT-RESTRICTIONS`. Each spec lists the modules that
  implement it.

## Writing a spec

Specs go in `docs/specs/<NAME>.md`, and format specs in
`docs/formats/<NAME>.md`. Start from [the template](specs/TEMPLATE.md). A
spec:

- has an ID, a status, a date and links to the findings it rests on;
- gives each fact its evidence: data, a trace, an experiment or a string.
  Tie a confidence to anything that is not confirmed;
- says what is unknown, and what an implementation must do about it
  (reject, default, or log);
- ends with tests: values the implementation must reproduce, taken from
  synthetic cases or from counts over the player's disc. Never quote game
  data beyond names and counts;
- puts its facts in `site/findings` too, so the address index and the
  reverse-engineering pages stay complete.

## Recorded specs

| Spec | Subsystem | Status | Implemented by |
| --- | --- | --- | --- |
| [SPEC-EVENT-RESTRICTIONS](specs/EVENT_RESTRICTIONS.md) | event rules | complete for the disc's bits | `shift-engine` `libs/data` (`event_restrictions`), commit `34a4804` |
| [WORLD-GEOMETRY](formats/WORLD_GEOMETRY.md) | Colorado render models and prop placements | positions and index lists, `.pgeo` and `.pvsz` placements through the `.pvs` object table; the LOD and visibility rule open | `shift-engine` `libs/fh1data` (`rmb`, placements) and `carview` world mode, commits `d55ed64`, `6ed6cdc`..`dc76af7` |
| [WORLD-MATERIALS](formats/WORLD_MATERIALS.md) | Colorado vertex attributes, materials and textures | vertex layout, UV scale, material records, slot-to-file chain and `.bix`/CAFF texture layout confirmed over every model and file and against one frame; slot roles by sampler name; per-family blend state confirmed for one frame, a first-pass shading recipe (probable/guess) and a free-roam reference frame; terrain layer rules, far-terrain draws and tree billboards (probable); `DIFF_GLOW_1` beacons not drawn near one placement (probable, 2026-11-20; why and their blend state open); the no-file record types are `.bundle` textures, one colour each for cables (dark grey), AO (white) and lightmaps (black), confirmed; far slopes at a second day pose: binary per-vertex layer choice, AO 1, both layers render warm, never grey (B brighter by a factor that varies per hill), grey only on the far peaks (2026-11-20, Q44); the 53 models textured with the `_0x00002CA9` placeholder (terrain blockouts, shadow stand-ins) are not drawn (2026-11-21, Q44d); exact shading formulas, the fog ramp and 98 models' UV scale open | `shift-engine` (not yet) |
| [FORMAT-CARS](formats/CARS.md) | car models, textures, paint and wheels for the M1 showroom | `.carbin` and `.xds` complete for the disc and official DLC (every model parses, every texture lays out); materials, paint and brakes probable; radial wheel fit, two-tone paint, lamp and node blocks and livery shapes open | `shift-engine` `libs/fh1data` (`carbin`, `xds`), before this spec |
| [FORMAT-COLLISION](formats/COLLISION.md) | Colorado collision tiles, surface types and a spawn point for the M3 drive | tile mesh, `.col` tiling and the per-triangle surface index confirmed against the physics oracle; the active-route rule and query filter confirmed, free roam = route 0 observed live (2026-11-20); surface `Bumpiness`, `Springiness` smoothing, `IsPenaltySurface` and the respawn triggers confirmed (2026-11-22); `GuardRail` walls are 50 m vertical planes; the car and AI query masks, 13 route exceptions, prop shapes, `OWBB` and the edge word open | `shift-engine` (not yet) |
| [SPEC-CAR-PHYSICS](specs/CAR_PHYSICS.md) | car parameters, tyre model, assists and input shaping, 3D driving line, and the oracle scenarios for the M3 drive | parameters resolve for all 240 cars; tyre (including dirt and `VelDepFriction`), suspension, gearbox, reverse entry, launch, Manual with clutch, brakes, aerodynamics and drafting, boost, the torque chain, differentials, ABS, TCS, STM, auto-brake, steering modes and the 3D driving line confirmed (2026-11-22); the oracle lap (38.78 s) and Scenario B measured; details listed under Unknowns | `shift-engine` physics module (not yet) |
| [FORMAT-SHOWROOM-LIGHTING](formats/SHOWROOM_LIGHTING.md) | Autoshow showroom lighting: environment cubes, light terms, drop shadow, post chain and lamp glow | static cube, light direction and colour, tone-map and desaturation constants confirmed; glossy cube, shading equations, composite order and the glow's post pass open | `shift-engine` `carview` (not yet) |
| [SPEC-ENGINE-SOUND](specs/ENGINE_SOUND.md) | engine loops for the M3 drive: car to bank, XMA banks, loop crossfade, pitch and parameter curves | file chain resolves for 239 of 240 cars; crossfade, pitch and curves confirmed; rpm map, loop index rule and input scales probable; DSP stages, views and the event-project sounds open; no capture check yet | `shift-engine` audio module (not yet) |
| [SPEC-TRAFFIC](specs/TRAFFIC.md) | free-roam traffic for M4: the `colorado.nav` road graph, densities, population cap, spawning, lane following, physics level of detail and mass | road graph complete; time-of-day factor and cap confirmed; density unit, spawn and despawn distances, speeds, lane side and physics LOD measured on one oracle cruise; junction choice, avoidance, lane count and collision response open | `shift-engine` traffic module (not yet) |
| [SPEC-CAMERAS](specs/CAMERAS.md) | the five driving cameras for M4 and gamepad rumble (`ControllerRumble.xml`): set, cycle button and default, per-car placement from `CameraOverrides`, the steering wheel and the collision box, chase springs, looking, FOV, the camera physics layers, and dual-motor rumble | cycle, cockpit availability, button, default, per-car placement and lenses confirmed on two cars; the chase at speed confirmed on an oracle lap (Q51, 2026-11-21); clearance, camera-vs-car collision, the camera-effects switch, the layer pipeline and gamepad rumble confirmed (2026-11-22); per-layer input details and rumble's global scale open | `shift-engine` `libs/drive` (`DriveCamera`) |
| [SPEC-RADIO](specs/RADIO.md) | the radio for M4: stations, tracks, idents and DJ lines from the disc, decoding, the cycle, background playback, sequencing, levels and the station popup | files, name resolution, counts and the cycle order confirmed; background rule, shuffle, ident and DJ order, levels and popup measured on two oracle runs; start station, picker details, ducking and the new-track popup open | `shift-engine` audio module (not yet) |
| [SPEC-FREEROAM-COLLECTIBLES](specs/FREEROAM_COLLECTIBLES.md) | discount signs, barn finds and the minimal map for M4: placements, profile records, the upgrade discount, barn states and the map projection | placements, profile records, discount rule and map projection confirmed (100 signs, 9 barns, checked live on the reference save); sign break threshold, rumour spawn rule and minimap zoom open with interim rules | `shift-engine` free-roam module (not yet) |
| [SPEC-EVENTS](specs/EVENTS.md) | events and race routes for M5: event to route chain, route files, grid, start line, laps, sprint finish, countdown, race clock, finish order, resets and rewards | chain, route counts, grid slots and the start line confirmed; countdown timing, circuit finish and the sprint finish measured on two oracle races (FR22 circuit, FR16 sprint); player grid 0, AI slot order, place rule, resets and rewards open with interim rules | `shift-engine` events module (not yet) |
| [SPEC-RACE-AI](specs/RACE_AI.md) | AI opponents for M5: the `OWTM` racing line, following it, pace, difficulty and rubber-banding, the opponents' cars and an interim for traffic between cars | line format confirmed (46 files); rubber-banding formula confirmed on an oracle race; rubber-band mode ids, the draw and what `Amount` sets confirmed (Q49, 2026-11-20; the mistake's hold time measured, its end open); line adherence measured; the speed planner decoded (per-car capacity tables from the car's physics, the skill scalars and their boost clamp, banked-curve corner pass and friction-circle braking pass; Q53, 2026-11-20), its capacity queries' inside probable; steering law, overtaking and avoidance interim | `shift-engine` AI module (not yet) |
| [SPEC-EVENT-REWARDS](specs/EVENT_REWARDS.md) | race rewards for M5: career credits by place and mode, wristband points, the saved race and event results, profile counters, prize cars and the results screen | credit split, rounding, wristband points by improvement, result records and counters confirmed from the records (Q50, 2026-11-20); Rewind difficulty bonus (`+20%` OFF / `+0%` ON) confirmed (2026-11-22); results banner and buttons seen on one oracle race; breakdown bonus lines, remaining assist bonuses, driver-level XP and popularity open with interim rules | `shift-engine` events module (not yet) |
| [SPEC-REWIND](specs/REWIND.md) | in-gameplay time rewind (`Mulligan`): 8-slot keyframe ring, capture intervals, first-keyframe skip rule, trigger/menu controls (`921_I_REWIND`), reverse scrub, audio ducking/DSP/SFX, dirty lap, and difficulty bonus | first draft for S1-Slice1 (2026-11-22): 8-slot `143,360`-byte ring, `10` s start delay, `2.5` s cadence, `1.0` s skip rule, `-1.0x` reverse scrub, `1.0` s settle, `<Rewind>` mixer/DSP/`TapeStart` cues, `+20%` OFF bonus, and dirty-lap flag confirmed; inner keyframe binary payload and live `fh1-rewind-sync` frame check open | `shift-engine` rewind module (not yet) |
| [FORMAT-PROFILE](formats/PROFILE.md) | the player's save for the M6 import: profile folder, `cmss` container, secure-file envelope and key derivation, profile body and class-serialised tail, the 19 `PlayerDatabase` tables, garage, parts, results, signs, barns, 1000 Club, Rally and DLC ownership | container, envelope, keys, body, tail and tables confirmed by decrypting both reference trees offline (2026-11-20; `tools/re/profile-export.py` from the player's own image); DLC ownership is the installed content, not a profile record; 1000 Club layout probable (SPEC-V4-CONTENT); livery key, `CPlayerState` and the challenge payloads open; the engine imports the exported plaintext meanwhile | `shift-engine` save import (not yet) |
| [SPEC-GARAGE-UPGRADES](specs/GARAGE_UPGRADES.md) | the garage loop for M6: the Autoshow list and a purchase, the owned-car record and the active car, the 45 part slots and their tables, part prices with the sign discount, the parts value, the mass rule, class bands and the shown index, the performance index of an upgraded car, Auto Upgrade | dealer filter, slots, prices, parts value, mass, class and shown index confirmed from the database and two profile copies; stock owned index = database index on 15 cars; upgraded index is a virtual lap with the time map confirmed and the lap model open (interim: stock index moved by the engine's own lap time difference); selling, garage size and the Auto Upgrade order interim | `shift-engine` garage module (not yet) |
| [SPEC-AUTOSHOW-PAINT](specs/AUTOSHOW_PAINT.md) | the Autoshow and paint for M6: which cars are listed, filters and order, the price and the purchase hand-off, hidden cars by configuration, the colour bar and the stored colour, finishes as overlays of the shared shader settings, special colours, and what an imported car needs of liveries | listing rule, counts (127 / 127 / 200 listed) and price confirmed, signs do not discount cars (one capture, 2026-11-20); the stored colour is a `Sequence` and paint-shop colours live in the livery file (probable); finish overlays confirmed as files, their per-finish use probable; colour grids, two-tone blend, metallic and matte look and the livery format open with interims | `shift-engine` (not yet) |
| [SPEC-V4-CONTENT](specs/V4_CONTENT.md) | the 1000 Club, Horizon Rally and the DLC packs for M6: package layout, mounts, the merge and ownership, the challenge files and their grammar, medals, the profile's 1000 Club record, Rally events, stages, splits, AI field, progression and twins | package layout, merge sources, licence rule and every count confirmed from the 22 packages and v4; challenge grammar confirmed, condition checks and medals probable; 1000 Club record probable (order, blob, completed flag; key algorithm open); Rally data and unlock chain confirmed, scoring, XP, AI times and the stage finish probable or interim; Rally block 2 open | `shift-engine` (not yet) |
| [FORMAT-STRINGTABLES](formats/STRINGTABLES.md) | localized text: `.str` tables, the `_&N` id rule, encoding and markup, and the disc, v4 and DLC override order | container, header, entries, hash rule and UTF-16BE confirmed over 113 disc, 35 v4 and the official packs' tables; 5,498 of 5,501 merged references resolve (all 250 `Data_Car` names); whole-table override probable; markup rendering, missing-id behaviour and the role of `stringtables.xml` open with interims (2026-11-21) | `shift-engine` (not yet) |
| [FORMAT-FONTS](formats/FONTS.md) | the UI's vector fonts: CAFF container, vfont header, code-point table, metrics, 40-byte glyph records, half-float meshes with curve coordinates, the coverage rule, names to files and roles | layout confirmed over all 16 `*_vector_aa.dt` (2,421 glyphs, slot = code point, no kerning); the Loop–Blinn-style coverage rule confirmed against recorded frames; three record words, the missing-glyph fallback and per-element font choice open with interims; CJK bitmap fonts out of scope (2026-11-21) | `shift-engine` (not yet) |
| [FORMAT-UISCENES](formats/UI_SCENES.md) | UI4 scenes in `media/UI.zip`: FBF objects, BSG scene graph and BGF document; textures, fonts and text boxes; what contracts set at run time | probe verdict partial go (probable): tree, transforms, quads, textures, materials and text boxes read for 204 of 205 scenes; no string ids in scenes (text bound at run time by C++ contracts); projection, BGF properties and non-quad geometry open with interims (2026-11-21) | `shift-engine` (not yet) |
| [SPEC-UI-LAYOUTS](specs/UI_LAYOUTS.md) | screen layouts for UI parity: free-roam HUD, race title card, grid menu, start and racing HUD, results banner and cash reward, pause menu, with rectangles, anchors, fonts, colours, string ids and show rules | measured on hidden 1280 × 720 oracle frames (2026-11-21): rectangles and colours measured, fonts probable, string ids confirmed, textures and anchoring at other resolutions guessed; discovery, level-up and wristband popups not captured (interim from the strings) | `shift-engine` UI (not yet) |
| [SPEC-UI-SCREENS](specs/UI_SCREENS.md) | which UI.zip scene each live screen loads (screen registry and openers), the leftover scenes, text box fields and anchoring, material colour, texture fields and the two-texture crop | static, 2026-11-21: HUD, pause, map, barn-find HUD and help bar confirmed or probable; post-race and pre-race openers interim; 62 scenes unreferenced in the base game; anchoring probable for left and centre, guess for right; RGBA confirmed, tint and crop probable | `shift-engine` UI (not yet) |
| [FORMAT-PHYSICS-DEFINITIONS](formats/PHYSICS_DEFINITIONS.md) | prop collision definitions and smashables for Slice 4: `PhysicsDefinitions.bin`, `BreakSpeedMph`, 384-slot dynamic pool, `SmashableEffects.xml`, `CollObjects.xml`, barn-door collision swap and `.fiz` edge coverage | complete for Slice 4 (2026-11-22): `PhysicsDefinitions.bin` parses all 128,707 bytes of Colorado (`84` defs, `189` global indices, `370` debris children, `827` spheres, `394` OBBs, `7` convex hulls); break rule (`BreakSpeedMph * 0.44704`, `Flyer` = 0 mph, `RaceActivation` = 9999 mph), 384-slot pool, 31 movable `CollObjects.xml` types, barn-door `DoorInfo` collision swap, and `flyer_053` / Bugatti barn `.fiz` checks confirmed; `ObjectNameHash` algorithm and `OWBB` binding open | `shift-engine` (not yet) |
