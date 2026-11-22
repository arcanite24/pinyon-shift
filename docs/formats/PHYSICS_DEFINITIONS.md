# Format: prop physics definitions and smashables

| | |
| --- | --- |
| Spec ID | `FORMAT-PHYSICS-DEFINITIONS` |
| Status | complete for Slice 4: `PhysicsDefinitions.bin` binary layout (header, recursive definitions, sphere/OBB/convex-hull shapes, global-index and child-render-model tables) confirmed over all 128,707 bytes of Colorado's file; `BreakSpeedMph` break rule, 384-slot dynamic pool, `SmashableObjectTypes.xml`, `SmashableEffects.xml`, `physics.zip/CollObjects.xml` (31 movable types), barn-door collision swap (`DoorInfo`), and `flyer_053` / Bugatti barn `.fiz` coverage confirmed; `ObjectNameHash` hash algorithm and `OWBB` runtime binding open with defaults |
| Written | 2026-11-22, specification role ([CLEAN_ROOM.md](../CLEAN_ROOM.md)) |
| Records | [world findings](../../site/findings/world.toml), groups "Collision and cameras" and "Placements and routes"; [objects findings](../../site/findings/objects.toml), group "Activities and collectibles" |
| Implements it | `shift-engine` (not yet) |

## What it is

Static track terrain and walls live in the `.fiz` triangle tiles
([FORMAT-COLLISION](COLLISION.md)). Everything breakable or movable in the
world — fences, discount signs, mailboxes, picnic tables, bins, marker poles,
speed-camera posts, race arches, and event cones/barriers — is governed by a
separate prop-physics layer composed of five disc files:

| File | Location | Role |
| --- | --- | --- |
| `PhysicsDefinitions.bin` | `media/tracks/<track>/` (loose) | Binary library of prop rigid-body properties, break speeds, collision shapes (spheres, boxes, convex hulls), debris children, and render-model indices |
| `SmashableObjectTypes.xml` | `media/tracks/<track>/` and `media/physics.zip` | Ordered list of special gameplay smashable categories (`0 = Fence`, `1 = Flyer`, `2 = Mailbox`, `3 = RaceActivation`) |
| `SmashableEffects.xml` | `media/tracks/<track>/Ribbon_00/` | Maps lower-case smashable names (`smashableName`) to burst particle effects (`system_name`) in `media/effects.zip` |
| `CollObjs.xml` | `media/tracks/<track>/Ribbon_00/` | Placements of 21,877 static/smashable world props (`PhysicsType`, `GraphicsName`, `Pos`, `Orientation`) |
| `CollObjects.xml` | `media/physics.zip` | 31 movable sphere-cluster prop definitions (cones, brake markers, barriers, soccer ball, bowling pins) placed in events by `collobjsplacement<id>.xml` |

In addition, barn-find buildings swap between closed and open collision
objects named in `Colorado/barnfinds.xml` (`DoorInfo`) and placed in
`Ribbon_00/GameObjs.xml`.

All binary integers and IEEE-754 floats in `PhysicsDefinitions.bin` are
**big-endian**. Lengths are in metres, mass in units of **100 kg** (matching
`SPEC-CAR-PHYSICS`), inertia in **100 kg·m²**, and break speeds in **mph**.

## `PhysicsDefinitions.bin` layout

Confirmed by parsing all 128,707 bytes of Colorado's file to zero leftover
bytes (and the 4-byte empty files of the five UI tracks).

### Top-level sequence

1. `NumDefinitions` (`u32`): number of top-level definitions (`84` in
   Colorado; `0` in `uiautoshow`, `uiworkshop`, `uipaintshop`, `uithumbnail`,
   `uithumbig`).
2. `NumDefinitions` sequential **Definition records** (each may recursively
   contain child definitions).
3. **Global-to-list lookup table** (present when `NumDefinitions > 0` and the
   first definition's `Version >= 11`):
   - `MaxGlobalIndex` (`u32`, `189` in Colorado);
   - `GlobalToListIndex` (`u16[MaxGlobalIndex]`): maps a global prop index
     `g` (`0..MaxGlobalIndex - 1`) to an index in `0..NumDefinitions - 1`.
4. **Child render-model table** (present when `NumDefinitions > 0` and the
   first definition's `Version >= 13`):
   - For each global index `g` from `0` to `MaxGlobalIndex - 1`, let `d` be
     `Definitions[GlobalToListIndex[g]]` and `count = max(1, d.NumChildren)`.
   - `ChildRenderModelIndices[g]` (`i32[count]`): render-model indices for
     each child piece (or the single intact object when `NumChildren == 0`).

A packed 32-bit definition identifier addresses any parent or debris child:
the high 16 bits are `GlobalIndex` (`0..MaxGlobalIndex - 1`), and the low
16 bits are `ChildIndex` (`0xFFFF` selects the parent definition;
`0..NumChildren - 1` selects child `ChildIndex` of that parent).

### Definition record

Every definition (top-level or child) starts with:

| Field | Type | Condition | Meaning |
| --- | --- | --- | --- |
| `Version` | `i32` | always | Format version (`13` across all Colorado records) |
| `DefinitionType` | `i32` | `Version >= 8` (else `0`) | `0` = track collidable prop; `1` = vehicle physics definition (`physicsdefinition.bin` in car archives) |
| `Mass` | `f32` | always | Rigid-body mass in 100 kg units (multiply by 100 for kg) |
| `InertiaTensor` | `9 × f32` | always | 3×3 local inertia tensor in 100 kg·m² |
| `InverseInertiaTensor` | `9 × f32` | always | 3×3 local inverse inertia tensor |
| `HalfExtents` | `3 × f32` | always | Local AABB half-extents (m) |
| `BoundingRadius` | `f32` | always | Bounding sphere radius (m) |
| `GraphicsOffset` | `3 × f32` | always | Local offset from physics origin to render origin (m) |
| `NumChildren` | `i32` | always | Number of debris child definitions following the shapes |
| `AabbCentreOffset` | `3 × f32` | `Version >= 12` | Local AABB centre offset (m) |

When `DefinitionType == 0` (collidable prop), the record continues with:

| Field | Type | Condition | Meaning |
| --- | --- | --- | --- |
| `RenderModelIndex` | `i32` | `Version < 13` | Legacy single render-model index (replaced by the trailing `ChildRenderModelIndices` table in version 13) |
| `VisibleDistance` | `f32` | always | Streaming/draw visibility distance (m; `200.0` on nearly all Colorado props, `0.0` on one fence variant) |
| `SurfaceTypeIndex` | `i32` | always | Index into `physics.zip/surfaceTypes.xml` (`60` = `SmashableWood`, `61` = `SmashableMetal`, `63` = `SmashablePlastic`, `64` = `SmashableRoadCone`, `65` = `SmashableParasol`, `66` = `SmashableSpeedCameraBox`, `67` = `SmashableSpeedCameraPole`, `15` = `Wood`, `56` = `Litter`, `-1` = none) |
| `BreakSpeedMph` | `f32` | always | Minimum striking vehicle speed in mph to break the object (`0.0` = breaks on any contact; `9999.0` = unbreakable sentinel) |
| `UniqueIndex` | `i32` | always | Sequential unique ID across all definitions and children |
| `ObjectNameHash` | `u32` | always | 32-bit hash of the prop name (shared by a parent and its children) |
| `ObjectTypeIndex` | `i8` | `Version >= 9` | Signed index into `SmashableObjectTypes.xml` (`-1` = generic breakable; `0` = `Fence`; `1` = `Flyer` / discount sign; `2` = `Mailbox`; `3` = `RaceActivation`) |
| `NumCollisionShapes` | `i32` | always | Count of primitive shapes below |
| `Shapes` | variable | `NumCollisionShapes` entries | Shape list (see below) |
| `Children` | variable | `NumChildren` entries | Recursive **Definition records** for debris pieces (each begins with its own `Version` and `DefinitionType`) |

### Collision shapes

Each entry in `Shapes` begins with `ShapeType` (`i32`):

- **`ShapeType == 0` (Sphere):**
  - Header: when `Version >= 10`, `u8 ShapeType` (`0`) and `u8 ShapeFlags`
    (`3` in all Colorado entries); when `Version < 10`, `i32 ShapeType` with
    flags defaulting to `3`.
  - Payload: `PositionPlusRadius` (`4 × f32`: local centre `(x, y, z)` and
    radius `r` in metres).
- **`ShapeType == 1` (Oriented Bounding Box):**
  - Header: same `(u8 ShapeType, u8 ShapeFlags)` (`(1, 3)` in all Colorado
    entries).
  - Payload: `Transform` (`16 × f32`, 4×4 local transform matrix) followed by
    `HalfExtents` (`4 × f32`, local box half-extents `(hx, hy, hz, w)` in
    metres).
- **`ShapeType == 2` (Convex Hull):**
  - `ConvexHullSize` (`i32`): byte length of the following self-contained
    convex-hull blob (`568` bytes for all 7 hulls in Colorado).
  - Blob layout (all offsets relative to byte 0 of the blob):

| Offset | Type | Meaning |
| ---: | --- | --- |
| 0 | `u8, u8` | `ShapeType` (`2`), `ShapeFlags` (`3`), followed by 14 zero bytes |
| 16 | `16 × f32` | 4×4 local transform matrix |
| 80 | `4 × u32` | Relative byte offsets: `off_verts`, `off_vert_adj`, `off_edges`, `off_faces` |
| 96 | `4 × u8` | `num_verts`, `num_edges`, `num_faces`, pad (`0`) |
| 100 | `u32` | `total_size` (equals `ConvexHullSize`) |
| 104 | `72 × u8` | Reserved zero padding (all zero across all 7 Colorado hulls) |
| `off_verts` | `num_verts × 4 × f32` | Local vertex positions `(x, y, z, 0)` |
| `off_vert_adj` | `num_verts × 12 B` + index pools | Per-vertex adjacency records: `(u32 off_adj_edges, u32 off_adj_faces, u8 num_adj_edges, u8 num_adj_faces, u16 pad)`, followed by `u8` edge-index and face-index pools |
| `off_edges` | `num_edges × 2 × u8` | Edge vertex pairs `(v0, v1)` |
| `off_faces` | `num_faces × 8 B` + index pools | Per-face records: `(u32 off_face_verts, u8 num_face_verts, 3 B pad)`, followed by `u8` vertex-index loops per face |

## Runtime smashable rules

### Break threshold and state transition (confirmed)

At object creation, `break_speed_mps = BreakSpeedMph × 0.44704`.

When an intact prop collides with a vehicle body:

1. Check both conditions:
   - vehicle speed squared exceeds `break_speed_mps²`, and
   - `break_speed_mps` is below the unbreakable threshold (definitions with
     `BreakSpeedMph = 9999.0` — 5 in Colorado, including all 3
     `RaceActivation` arches — never break).
2. When both hold, the prop breaks:
   - its intact static flag clears and it switches to broken/dynamic state;
   - if `NumChildren > 0`, it spawns its child debris pieces (each using its
     own child `Mass`, `InertiaTensor`, `Shapes`, and render model from
     `ChildRenderModelIndices`) as dynamic rigid bodies driven by the impact
     impulse;
   - if `ObjectTypeIndex >= 0`, it notifies the smashables tracker with
     `ObjectTypeIndex` (`0 = Fence`, `1 = Flyer`, `2 = Mailbox`,
     `3 = RaceActivation`). For `1 = Flyer` (discount signs, `UniqueIndex =
     346`, `BreakSpeedMph = 0.0`, `Mass = 0.20` = 20 kg, 4 spheres, 12 child
     debris pieces), this fires the "Activity Discount Sign Smashed" event
     ([SPEC-FREEROAM-COLLECTIBLES](../specs/FREEROAM_COLLECTIBLES.md));
   - it fires the audio break cue (`AUDIO_EVENTS.md`) and looks up the prop's
     lower-case stem in `Ribbon_00/SmashableEffects.xml` to emit a one-shot
     particle burst from `media/effects.zip` (15 pairs in Colorado, such as
     `co_bench_001` → `BI_Wood_Picnic`, `co_woodenbarrier_001` → `BI_Wood`,
     `co_housemailbox_001` → `BI_Dust_Small`, `co_fest_speedcamera_001` →
     `BI_Sparks_Medium`, `co_clrd_binb` → `BI_Litter`,
     `co_clrd_flowerholdera` → `BI_Foliage`).

### Active dynamic pool (confirmed)

The world collidable manager maintains a fixed pool of **384** active dynamic
prop bodies at once. When a new prop activates or breaks and the pool is full,
the oldest active dynamic prop is evicted and faded out.

## Movable event props (`physics.zip/CollObjects.xml`)

Event-specific movable props (cones, brake markers, barriers, barrels, gates,
bowling pins, soccer ball) are defined separately in `physics.zip/CollObjects.xml`
(31 named `<CollObjTypes>` entries) and placed per event via
`Ribbon_<NN>/collobjsplacement<id>.xml` when an event sets a non-zero
`CollObjLayoutId`. Each XML type gives:

- `<Collision>`: `NumCollSpheres`, `SpherePosOffsetX/Y/Z`, `SpherePosScale`,
  `SphereRadiusScale`, and `Sphere0..N-1` `(Radius, XPos, YPos, ZPos)`
  transformed as `centre = pos * SpherePosScale + SpherePosOffset` and
  `radius = Radius * SphereRadiusScale`;
- `<MassDistribution>`: `<SphereMasses>` (`Mass`, `Radius`, `XPos/YPos/ZPos`)
  and `<BlockMasses>` (`Mass`, `XPos/YPos/ZPos`, `XDim/YDim/ZDim`) summed to
  form total mass and inertia tensor;
- `<Misc>`: `SurfaceId` (index into `surfaceTypes.xml`) and `IsTrigger` (`1`
  for the three soccer scoring/guard trigger volumes, `0` for physical props).

`physics.zip/SecondaryTypes.xml` lists 19 secondary debris/VFX material tags
(`Wood`, `Water`, `Plastic`, `WoodDust`, `Wood_Picnic`, `Litter`,
`Sparks_Medium/Small`, `Dust_Medium/Small`, `Glass_Medium/Small`,
`Dirt_Medium/Small`, `Concrete_Small/Medium`, `Plastic_Barrier`,
`Foliage`, `Foliage_Small`) matching the `BI_<tag>` effects in `effects.zip`.

## Barn-door collision swap (confirmed)

Each of the 9 barn finds in `Colorado/barnfinds.xml` specifies a `<DoorInfo>`
element naming four `Ribbon_00/GameObjs.xml` entries:

- `closed_id` and `open_id`: the closed-door and open-door barn render
  objects (`Barnfind_Barn__LOD00` variants);
- `closed_coll_id` and `open_coll_id`: the matching closed-door and
  open-door collision objects placed at the exact same `(Pos, Orientation)`
  (`BF_*_CLOSEDC` and `BF_*_OPENC`, 36 `GameObjs.xml` objects across all 9
  barns).

Rule: while a barn find's profile status is not `2` (undiscovered), enable
`closed_id` and `closed_coll_id` and disable `open_id` and `open_coll_id`.
Once the barn is discovered (status `2`), disable `closed_id` and
`closed_coll_id` and enable `open_id` and `open_coll_id` so the open doorway
both renders and admits the car physically.

## `.fiz` collision coverage at `flyer_053` and the Bugatti barn

Two locations previously suspected as `.fiz` collision holes were checked
directly against the extracted tiles:

- **`flyer_053` at `(6497.95, 91.70, -227.24)` (confirmed not a hole):**
  lies in `.col` cell `(129, 59)` = tile **`1782.fiz`** (and within tile
  `1781.fiz`'s apron). Triangle `0` of `1782.fiz` is a valid horizontal
  ground triangle (`SurfaceTypeIndex = 5` `Asphault2`, category byte `0x0E`,
  route mask `0x8000`, upward normal, `y = 91.70 m`) listed in cell `(1, 1)`
  of `1782.fiz`'s 12×12 grid. Its vertices span more than 110 m, so its
  centroid is > 9 m away; any collision gather or point test must intersect
  the triangle geometry (via the tile's 12×12 cell lists) rather than
  filtering by triangle centroid or vertex proximity.
- **East of the Bugatti barn at `(1448.0, -5363.0)` (confirmed `.fiz` edge
  boundary):** lies in `.col` cell `(78, 7)` = tile **`193.fiz`**. The barn
  itself at `(1418.53, 198.79, -5366.79)` is covered (`Dirt`, `y = 198.77 m`),
  but the `.fiz` triangle strip terminates around `x ≈ 1438.5 m`, leaving zero
  triangles at `(1448.0, -5363.0)`. Colorado's `.fiz` mesh intentionally
  covers only the drivable strips; off-strip containment relies on guardrails
  plus the Hand-of-God floor/water respawn trigger ([FORMAT-COLLISION](COLLISION.md)).

## Unknowns

| Unknown | Confidence | Engine default |
| --- | --- | --- |
| `ObjectNameHash` hash algorithm | not matched by standard CRC32, FNV-1/1a, DJB2, or SDBM | match `CollObjs.xml` `PhysicsType` stems to definitions via `.pvsz` `flag == 1` physics index (`GlobalIndex`), `ObjectTypeIndex`, or bounding-box fit until the hash function is decoded |
| `.pvsz` `flag == 1` u32 and `.fiz` Block B (`OWBB`) exact binding to `CollObjs.xml` | `OWBB` carries 24-byte index records and 48-byte world-space bounding-box records in the tile's frame (2,212 of 3,201 tiles); exact runtime dispatch between `.pvsz`, `OWBB`, and `CollObjs.xml` open | place smashables from `CollObjs.xml` (21,877 props) and `GameObjs.xml` (`flyer_*`, `BF_*_CLOSEDC`/`OPENC`) using `PhysicsDefinitions.bin` shapes and `BreakSpeedMph` |
| Exact broken-debris fade/despawn timer | pool cap of 384 active dynamic bodies and oldest-first eviction confirmed; exact timeout in seconds open | fade and remove settled debris after 8–10 s or immediately on pool eviction (384 cap) |
| Collision-impulse damping on the striking car when breaking a prop | `Mass` and `InertiaTensor` drive the rigid-body impulse in the physics step; exact car-speed-loss cap (if any) open | apply standard rigid-body momentum exchange clamped so lightweight smashables (`Mass <= 0.3` = 30 kg, such as fences and signs) cause minimal deceleration |

## Tests

Counts over the player's base Colorado disc:

- `media/tracks/colorado/PhysicsDefinitions.bin` (128,707 bytes) parses to
  exact EOF with `NumDefinitions = 84`, `MaxGlobalIndex = 189`, `370` child
  definitions across `64` parents (max `16` children), and `1,228` collision
  shapes (`827` spheres, `394` OBBs, `7` convex hulls of `568` bytes / 8
  vertices / 12 edges / 6 faces each).
- `ObjectTypeIndex` counts across all Colorado definitions: `15` `Fence`
  (`0`), `1` `Flyer` (`1`, `UniqueIndex = 346`, `BreakSpeedMph = 0.0`,
  `12` children), `2` `Mailbox` (`2`), `3` `RaceActivation` (`3`, all
  `BreakSpeedMph = 9999.0`), `434` generic (`-1`).
- The five UI tracks' `PhysicsDefinitions.bin` files are 4 bytes each
  (`NumDefinitions = 0`).
- `physics.zip/CollObjects.xml` has `31` types (`3` triggers, `28` physical
  props); `Ribbon_00/SmashableEffects.xml` has `15` pairs; `Ribbon_00/CollObjs.xml`
  has `21,877` placements (`180` stems, `758` part variants).
- Synthetic break check: a `Flyer` (`BreakSpeedMph = 0.0`) breaks at any
  non-zero car speed; a `Mailbox` (`10.0 mph`) stays intact at `4.0 m/s`
  (`8.95 mph`) and breaks at `5.0 m/s` (`11.18 mph`); a `RaceActivation` arch
  (`9999.0 mph`) never breaks at `100 m/s`.
- Tile `1782.fiz` returns a ground hit at `(6497.95, -227.24)` (`y = 91.70 m`,
  surface `5`); tile `193.fiz` returns a hit at `(1418.53, -5366.79)`
  (`y = 198.77 m`) and zero hits at `(1448.0, -5363.0)`.
