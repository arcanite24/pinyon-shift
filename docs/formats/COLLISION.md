# Collision: Colorado's ground, walls and surfaces for the M3 drive

| | |
| --- | --- |
| Spec ID | `FORMAT-COLLISION` |
| Status | complete for M3 and Slice 1: tile mesh, `.col` tiling and the per-triangle surface index confirmed against the physics oracle; the active-route rule and the query filter confirmed (category masks 8 and 2 seen), free roam = route 0 observed; the surface record's `Bumpiness` noise (types 0 to 9, the sine wave exactly, clamping and rumble), `Springiness` smoothing, `IsPenaltySurface` and the respawn triggers confirmed; guard-rail walls are 50 m vertical planes; the masks of car and AI queries, 13 route exceptions, the spring force's cutoffs, props, `OWBB` and the tail word open |
| Written | 2026-11-22, specification role ([CLEAN_ROOM.md](../CLEAN_ROOM.md)) |
| Records | `site/findings/world.toml` groups "Collision and cameras" and "Placements and routes"; `site/findings/objects.toml` group "Car dynamics" (the wheel blocks the check reads) |
| Implements it | `shift-engine` (not yet), for plan item M3 |

Our own reading of the player's files, checked against the RF-5 physics
oracle's traces of the player's car. No disassembly, decompiled code or
game data is reproduced here ([LEGAL.md](../LEGAL.md)): values are names,
counts and our own measurements. The reader is
[`tools/re/collision.py`](../../tools/re/collision.py).

Priority (user, 2026-11-20): playable first. This spec gives what the
engine needs to drive one car around Colorado on the game's own collision;
fields not needed for that are listed as unknown, with a default.

## Summary

- The car's ground and walls are the **`N.fiz` members of Colorado's
  `bin.zip`**: 3,201 tiles, each a triangle soup with a surface index on
  every triangle and a 10 m grid of triangle lists. They are not the
  render models (WORLD-GEOMETRY): the `.fiz` triangles are a separate,
  coarser mesh. All 3,201 parse to their stated sizes: 1,729,941
  vertices and 2,007,595 triangles, of which 1,401,862 belong to a tile's
  own 100 m square (the rest are the 8 m aprons shared with neighbours).
- **Confirmed by the oracle:** in four oracle traces of the player's car
  (6,711 wheel-in-contact samples), the triangle each wheel's block holds
  as its contact triangle is, vertex for vertex, a `.fiz` triangle, and
  that triangle's surface byte equals the wheel's surface index every
  time (6,711 of 6,711). The wheel hub sits a rolling radius above the
  triangle's plane to a median within 1 cm on every wheel.
- **Frame:** the game frame, the one `CollObjs.xml`, `TrackRoute*.xml` and
  the car body use. That is WORLD-GEOMETRY's render file frame with z
  negated. Units are metres, y is up.
- **Tiling:** a 133 × 100 lattice of 100 m cells; a tile exists for 3,201
  of the 13,300 cells, numbered in row-major order (z row, then x).
  `Ribbon_00/Colorado_track_00.col` is the index of that lattice.
- **Surfaces:** the triangle's surface byte is a 0-based index into the
  `SurfaceTypesList` of `physics.zip` `surfaceTypes.xml` (68 names on the
  disc; v4 appends four). The same file defines each surface's friction,
  drag, bumpiness, springiness and effects, by name.
- **Props:** fixed walls, guard rails, concrete barriers and invisible
  edge walls are triangles in the tiles. The 21,877 movable or breakable
  props of `CollObjs.xml` (signs, fences, cones, tables, bins) carry their
  own physics shapes, which are not decoded; M3 can leave them out.
- **Spawn:** the reference seed's free-roam start, measured from a run,
  on asphalt, with the ground under each wheel checked; and a route start
  on asphalt beside the festival site, read from a route file.

## Files

| File | Where | What | Confidence | How |
| --- | --- | --- | --- | --- |
| `N.fiz`, N = 0 to 3200 | `media/tracks/colorado/bin.zip` (117 MB extracted) | collision tiles (this page) | confirmed | every tile parsed; oracle contact triangles found in them |
| `Colorado_track_00.col` | `media/tracks/colorado/Ribbon_00/`, loose | index of the collision tiles: the lattice and one record a tile | confirmed | its records agree with all 3,201 tiles |
| `surfaceTypes.xml` | `media/physics.zip` (v4: `media.zip` `physics/surfacetypes.xml`, read instead) | the surface list, categories, per-surface parameters and per-category-pair contact parameters | confirmed (list order); probable (columns' roles, by name) | the oracle's surface index against the list; reading the file |
| `NatalSurfaceTypes.xml` | `media/physics.zip` | a second surface file of the same kind; by its name, for the Kinect ("Natal") mode | guess | name |
| `CollObjects.xml` | `media/physics.zip` | 31 generic collision-object types (cones, poles, balls, boxes): sphere and block shapes, masses, a `SurfaceId` | probable | reading the file |
| `PhysicsSettings.ini`, `PI.xml`, `SecondaryTypes.xml`, `SmashableObjectTypes.xml` | `media/physics.zip` | global physics settings and type lists, not read for M3 | — | names |
| `PhysicsDefinitions.bin` | `media/tracks/colorado/`, loose (also in the UI tracks) | binary physics definitions for the track's collision objects (the executable has the class names `CPhysicsDefinitionList` and `CCollObjPhysicsDefinition`); layout not decoded | guess | class names, a count-like first word |
| `CollObjs.xml` | `media/tracks/colorado/Ribbon_00/` | placements of 21,877 collidable props, each a `PhysicsType` (`CO_<name>.<part>.rmb`, 180 names, 758 with the part number) with a position and three axis vectors | confirmed | WORLD-GEOMETRY; reading the file |

The disc has no `.col` per tile and no collision inside the render
models. The one `.col` file is the index above.

## Coordinate frame and units

- Positions are the **game frame** in metres, y up. A tile's ground under
  the car's position from the oracle (body position, same axes, same
  signs) lies within 0.5 m below it; with z negated the point lands on
  another tile 43 m lower. Route start positions and `CollObjs.xml`
  placements are in the same frame: in a sample of 314 route starts, the
  242 over a tile triangle sit a median 0.54 m above it (5th to 95th
  percentile 0.29 to 1.15 m).
- WORLD-GEOMETRY's render models are in the **file frame**, the game frame
  with z negated. An engine that keeps one world frame negates z when it
  reads either the tiles or the render models, and negating z flips the
  triangle winding (see the normal rule below).
- The car body's physics frame, measured on a stock R34 from the oracle:
  the body's three rotation rows are its x, y and z axes in the game
  frame, +z forward (the rear axle to the front), +y up, x = y × z. The
  four wheel hubs sit at body x ±0.77 m, y −0.15 m, z +1.146 m (front) and
  −1.519 m (rear), so the body's reference point is not FORMAT-CARS' body
  origin (that one lies on the ground under the car). Wheels 0 and 1 are
  the front pair, 2 and 3 the rear; wheels 0 and 3 are at −x and 1 and 2
  at +x. If this frame is FORMAT-CARS' body frame (left at −x, +z forward;
  probable), the order is left front, right front, right rear, left rear,
  the same order as `CarPartPositions` rows 5 to 8.

## Tiling and loading

**Lattice.** Cell (i, j), i = 0 to 132 and j = 0 to 99, covers x from
X0 + 100 i to X0 + 100 (i + 1) and z from Z0 + 100 j to Z0 + 100 (j + 1)
in the game frame. X0 and Z0 are the two floats the `.col` header gives
(below; about −6,409 and −6,133). A tile's box is its cell widened by an
8 m apron on all four sides, 116 m square. The tile number is the rank of
its cell in (j, i) order among the cells that have a tile: tile 0 is the
first occupied cell of row j = 0. Confirmed for all 3,201 tiles.

**Aprons.** A triangle that reaches into a neighbour's apron is stored in
both tiles, with the same vertices. To get each triangle once, keep a
tile's triangle when the centroid of its three vertices (x and z) lies in
the tile's own cell (lower bounds inclusive, upper exclusive). That keeps
1,401,862 triangles, 1,399,504 distinct by their three vertices (the
other 2,358 are repeats inside a tile). No triangle is lost: the distinct
triangles over all tiles, aprons included, are the same 1,399,504. Vertices may lie outside the
box (161,489 do): triangles are whole, not clipped.

**Loading around a point.** For the M3 drive, load every tile whose box
overlaps a square of a few hundred metres around the car and drop the
apron repeats as above (or keep them: repeats are harmless to ray and
shape casts). How the game itself streams tiles is not traced; the
`.col` record order and offsets look like a streaming layout.

**The `.col` index.** All words are big-endian unless noted.

| Offset | Size | Field | Confidence | How |
| --- | --- | --- | --- | --- |
| 0 | u32 × 2 | lattice width and height: 133, 100 | confirmed | tile cells |
| 8 | f32 × 2 | lattice origin X0, Z0 | confirmed | every tile box is origin + 100 × cell − 8 |
| 16 | f32 × 2 | a far corner, short of the lattice's own (a world bound, guess) | guess | values |
| 24 | f32 × 2 | 100, 100 stored little-endian | probable | bytes |
| 32 | f32 × 2 | 0.01, 0.01: the inverse cell size | confirmed | value |
| 40 | u32 | end of the record stream (the last record's offset plus its size) | confirmed | sum |
| 44 | u32 × 2 | 4, then a constant marker word | constant | |
| 52 | f32 × 4 | 100, 100 (cell size), 8, 8 (apron) | confirmed | tile boxes |
| 68 | f32 × 2 | 10, 10 (the tiles' grid cell) stored little-endian | probable | bytes |
| 76 | u32 | number of records: 3,201 | confirmed | |
| 80 | u32 | offset of the record table: 84 | confirmed | |
| 84 | 24 bytes × count | records: a stream offset, the tile number, the cell index j × 133 + i, the stream offset again, the size of the tile's first block, and a zero word | confirmed (number, cell, size, offsets contiguous from the `.col`'s own length) | all 3,201 against the tiles |

## Tile layout (`N.fiz`)

All values are big-endian. A tile is a 32-byte file header, block A (the
collision mesh) and, in 2,212 tiles, block B.

### File header

| Offset | Size | Field | Confidence |
| --- | --- | --- | --- |
| 0 | 4 bytes | `fiz ` | confirmed |
| 4 | u32 | version, 1 in every tile | constant |
| 8 | u32 | size of block A | confirmed: header + A + B is the file size in all tiles |
| 12 | u32 | size of block B (0 in 989 tiles) | confirmed |
| 16 | u32 | block B's record count (equals the count in B's own header) | confirmed |
| 20 | 12 bytes | zero | constant |

### Block A: the mesh

Block A starts at file offset 32. **Offsets inside block A are from its
start.**

| Offset | Size | Field | Confidence | How |
| --- | --- | --- | --- | --- |
| 0 | u32 | vertex count | confirmed | references never exceed it |
| 4 | u32 | triangle count | confirmed | grid lists never exceed it |
| 8 | u32 | offset of the vertices (144 in every tile) | confirmed | |
| 12 | u32 | offset of the triangles (the vertices' end) | confirmed | all tiles |
| 16 | u32 × 2 | grid width and height in cells: 12 × 12 in every tile | confirmed | |
| 24 | f32 × 4 | the tile box: x min, z min, x max, z max | confirmed | the lattice |
| 40 | f32 × 2 | grid cell size in x and z: 10 m | confirmed | |
| 48 | f32 × 2 | their inverses | confirmed | |
| 56 | u32 | offset of the grid table (the triangles' end) | confirmed | all tiles |
| 60 | 60 bytes | the tile's **route list**: u16 track route numbers (`Ribbon_00/TrackRoute<NNN>.xml`), as many as the count at 122 says (the longest holds 13; the mask has room for 15), the rest zero | confirmed (list); probable (route numbers) | the collision query reads it; [Route groups](#route-groups) |
| 120 | u16 | zero in every tile | constant | |
| 122 | u16 | number of entries in the route list, 0 to 13 | confirmed | the query reads it; no tile's triangles use a bit past it |
| 124 | u32 | the tile's **active mask**, rewritten by the game when the active route changes; on the disc 0x80000000 in every tile | confirmed | the query reads its low 16 bits |

**Vertex**, 16 bytes: x, y, z as f32 (game frame, metres; confirmed),
then a u32 that is not decoded (it looks like four small signed bytes).

**Triangle**, 32 bytes:

| Offset | Size | Field | Confidence | How |
| --- | --- | --- | --- | --- |
| 0 | u8 | **query categories**: a query passes a category mask and takes the triangle only if they share a bit. Bit 3 is set on all but 46 triangles, bits 1 and 2 mostly on up-facing ones, bits 4 to 7 on a few. Bit 0 is never set on the disc: the game uses it as a scratch mark while it gathers triangles from several cells | probable (the test confirmed; what each category means unknown) | the collision query; counts |
| 1 | u8 | **surface index** into `SurfaceTypesList` | confirmed | oracle wheels, 6,711 of 6,711 |
| 2 | u16 | **route word**: 0x8000 (collides whatever route is active) on 1,851,859 triangles; on the other 155,736 the top bit is clear and bit i (i under 15) means "collides while route i of the tile's route list is active" | confirmed | the collision query; [Route groups](#route-groups) |
| 4 | u32 × 3 | the three corners, as byte offsets into block A: the vertex index is (offset − vertex offset) / 16 | confirmed | every reference lands on a vertex start |
| 16 | f32 × 3 | unit normal | confirmed | |
| 28 | u32 | 0x00FFFFFF on 89 % of triangles; three bytes per edge, perhaps neighbour or edge flags. Neither the triangle gather nor the ground cast reads it | guess | negative: not used by the query |

**Normal rule:** with corners a, b, c in the order stored, the normal is
(b − a) × (c − a) normalised, in the game frame (all 2,007,593
non-degenerate triangles; one is degenerate). After negating z the same
corners give the opposite cross product, so swap two corners or negate
the normal.

**Grid table:** 144 u32 offsets, one per cell, row-major (z row, then x);
cell (gx, gz) covers x from box x min + 10 gx and z from box z min + 10 gz.
An offset of 0 is an empty cell; otherwise it points (within block A) at a
u16 count followed by that many u16 triangle indices of the triangles that
touch the cell. Every triangle is in at least one list. A point query
takes the tiles whose box holds the point, the cell under it, and tests
that cell's triangles; it gave the same answers as testing every triangle
of the tile at the points tried.

### Route groups

Event closures live in the same tiles as the open road: steep `Asphalt`
sheets standing across side roads, plus a few barriers, that only some
events use. The game filters them per query; nothing is loaded or
unloaded.

**The rule (confirmed).** Both raycast and shape-cast triangle filters take a triangle only when both hold:

- the triangle's route word shares a bit with (the tile's active bits OR 0x8000), and
- the triangle's category byte shares a bit with the query's category mask.

The tile's active bits (the low 16 bits of block A `+124`) are set from one **active route number** `R`, the same for every loaded tile, applied to each (and to newly streamed tiles as they load): if R is entry i of the tile's route list (`+60`), `+124` holds 0x80000000 OR (1 shifted left by i); otherwise (R = 0, or R not in the list) it holds 0x80000000, so the low 16 bits are 0 and only the 0x8000 triangles collide. Exactly one route is active at a time. A triangle's bits are positions in its own tile's list, so the same bit means a different route in another tile: an engine must translate per tile, never use one global mask.

**Free roam (confirmed for R; the route-0 bit probable):** R is 0. The
collision world is created with R = 0, and memory snapshots of a hidden
free-roam run on the reference seed (one at the festival spawn by day,
one after travelling to (−1615, 17, −1280) at night) read R = 0 in the
collision world; in the second, all 91 loaded tiles held 0x80000000 at
+124, 51 of them with a route list (none listing 0). With R = 0 the free-roam mask of a tile is 0x8000, plus
bit i in the 7 tiles whose route list holds 0. Over all tiles that
collides 1,851,955 triangles and skips 155,640 (155,582 `Asphalt`, 44
`Concrete`, 14 `Invisible`); over tile cores, 1,291,222 and 110,640
(110,596 `Asphalt`, 107,740 of them steeper than normal y 0.7). 96
triangles (64 `BumpyConcreteExtreme`, 32 `Invisible`) collide only
through route 0: free-roam-only barriers that events remove.

**During an event (probable):** R is the event's track route number, so
its closures appear and route 0's free-roam barriers go. Example: tile
2325 lists routes 134, 157, 160 and 210; its 26 triangles with word
0x0009 (bits 0 and 3) are a closure for routes 134 and 210, and with R =
0 they do not collide, which is why the car drives through them in free
roam. The event-start code that sets R was not traced; that the number
is the event's route is inferred from the data:

- the 116 numbers in the tiles' lists are track route numbers: 115 have
  a `TrackRoute<NNN>.xml` (15 has none, as on the render side), and for
  102 of them the closure triangles lie within 300 m (median 21 m) of
  that route's own transforms (waypoints, checkpoints, starts), against
  kilometres from other routes';
- the 13 exceptions: route 0 (the free-roam barriers above); routes 21
  to 24, 26 and 28 to 31, which share one set of 228 triangles 0.5 to
  13 km from their transforms; and routes 170, 204 and 213, 0.4 to 2.4 km
  from theirs (perhaps closures for a variant of the route);
- render placements use the same numbers the same way
  ([WORLD-GEOMETRY Q4](WORLD_GEOMETRY.md#which-placements-free-roam-draws-engine-question-q4)).

**Category masks.** Two query category masks are confirmed: 8 (the ground and camera snap cast, which takes every triangle but 46) and 2 (a secondary ray query). Which masks the wheel casts, the car body's shape queries and the AI and traffic queries pass was not traced (they reach the collision world through calls that could not be followed statically), nor what the category bits other than 8 and 2 mean; an engine may ignore non-zero category bits or gate only on `0x8` / `0x2` until those indirect callers are traced.

### Block B

`OWBB`, a header of its own and records that look like a linked graph
(16-bit index pairs). Not collision geometry: no vertex of it was used.
Skip it by its size (unknown; guess: road or AI data).

## Surface types

**Per triangle:** byte 1 of the triangle record. **Per wheel** the game
keeps the index of the triangle it stands on (the oracle's wheel blocks),
so a wheel's surface is the surface of its contact triangle.

**The list.** `surfaceTypes.xml` (in `physics.zip`) has a
`SurfaceTypesList` whose `SurfaceType value="<name>"` children, in order,
are indices 0, 1, 2, and so on. 68 on the disc. The v4 file is the same
with four appended (`RallyGrass`, `Dirt2`, `Dirt3`, `RallyGravel`, 68 to
71); indices 0 to 67 do not change. The index-to-name mapping is
confirmed for 0 (`Asphalt`) and 2 (`Grass`), the indices the oracle drove
on; for the rest it is probable: walls carry wall surfaces, the
`CollObjects.xml` cone's `SurfaceId` names `RubberCone`, and the up-facing
share of each index fits its name (roads and ground up, rails and walls
sideways).

Indices the tiles use (triangles, and how many face up: normal y over 0.7):

| Index | Name | Category | Triangles (up-facing) |
| --- | --- | --- | --- |
| 0 | `Asphalt` | HardWorld | 507,494 (333,715) |
| 1 | `Dirt` | SoftWorld | 675,593 (647,432) |
| 2 | `Grass` | SoftWorld | 351,735 (343,695) |
| 3 | `GuardRail` | GuardRail | 145,547 (293) |
| 4 | `ConcreteBarrier` | HardWorld | 30,560 (2,620) |
| 5 | `Asphault2` | HardWorld | 89,648 (78,563) |
| 6 | `RumbleStrip` | RumbleStrip | 2,085 (2,085) |
| 9 | `Invisible` | HardWorld | 39,572 (165) |
| 10 | `Brick` | HardWorld | 13,405 (6,559) |
| 15 | `Wood` | HardWorld | 18,931 (303) |
| 23 | `Gravel` | SoftWorld | 8,107 (8,107) |
| 25 | `SlowGrass` | SoftWorld | 15,666 (12,205) |
| 28 | `Concrete` | HardWorld | 38,396 (33,823) |
| 29 | `Concrete2` | HardWorld | 14,975 (14,893) |
| 41 | `BumpyAsphaltExtreme` | HardWorld | 6,915 (6,915) |
| 44 | `BumpyConcreteExtreme` | HardWorld | 27,992 (293) |
| 57 | `Trackway` | HardWorld | 3,153 (3,153) |

The other 33 indices in use have under 5,000 triangles each (50 indices
in all, the largest 62). `tools/re/collision.py stats` prints them all.
Indices 58 (`Kerb`) and 60 and up (the `Smashable*` types) are not on any
tile triangle except 61 (one) and 62 (126).

**Name quirk.** Definitions are matched to list names by element name. One
list name, `Kerb` (58), has no definition, and one definition,
`BowlingPin`, has no list entry; no triangle uses 58. Engine: give an
index without a definition the defaults of `Asphalt` and log it.

**Per-surface parameters.** `<SurfaceTypes>` holds one element per
surface, named after it, with a `Category` attribute and these children
(each a `value` attribute):

| Group | Columns | Units and role |
| --- | --- | --- |
| `Friction` | `FrictionScale`, `HeatTireScale`, `OffRoadness`, `OffRoadWetFrictionScale`, `OffRoadDryPeakSA`, `OffRoadWetPeakSA`, `RearGripMultiplier`, `MinimumArcadeGripValue`, `HandbrakeGripMultiplier`, the `TCS*` multipliers, `TCandStabilitySpeedMultiplier` | dimensionless scales; the two `PeakSA` look like peak slip angles in degrees. `FrictionScale` multiplying the tyre's grip is a guess from its name |
| `Friction/Offroad` | `ChaseCamSpringMultiplier`, `MaxSteeringLockCap`, `SteeringRateMultiplier`, `SteeringMaxGeesMultiplier` | off-road handling and camera scales |
| `Friction/VelDepFriction` | `VelPeak0`, `VelPeak`, `LateralCoeff0`, `LateralCoeff`, `LongCoeff0`, `LongCoeff`, `TorqueVel0`, `TorqueVel1`, `TorqueLateralCoeff0/1`, `TorqueLongitudinalCoeff0/1`, `LatTorqueScaleSlipAngle0/1`, `LatTorqueScale0/1` | speed-dependent drag coefficients, the speeds probably m/s; a candidate for rolling resistance (guess) |
| `Friction/CarWorldCollFricMods` | `CarUpAxisY0`, `CarUpAxisY1`, `FrictionScale0`, `FrictionScale1` | friction scale for the car body against the world, by how upright the car is |
| `Aerodynamics` | `LinearDrag`, `AngularDrag` | drag on the car while on the surface (guess) |
| `Bumpiness` | `NoiseType`, `Frequency`, `ClampMin`, `ClampMax`, `Scale`, `Offset`, `Rumble` | procedural height-noise and rumble model for rough surfaces (see below) |
| `Springiness` | `IsSpringy`, `SpringK`, `SpringCompD`, `SpringRebD`, `NormDepSpringNormYCutoff`, `NormDepSpringSpeedCutoff` | soft-ground spring with slew clamp and 3-sample ring (see below) |
| `SteerTorque` | `FrictionTorqueScale` and the `SurfaceNoise*` columns | steering-wheel force feedback |
| `SkidData`, `DebugColor` | colours, `TextureIndex`, `MinIntensity`, `SmokeType` | skid marks and smoke |
| (top level) | `ShouldSpark`, `CarDamageScalar`, `IsPenaltySurface`, `IsHandOfGodTriggerSurface` | spark/damage flags, off-track penalty check, and Hand-of-God trigger flag (see below) |

Some surfaces leave groups out (`CameraCollision`, `BowlingPin` and the
`Smashable*` types lack parts of `Aerodynamics` and `Bumpiness`; the
smashable ones add `SmokeType`). Read missing columns as `Asphalt`'s.

**Runtime `SurfaceType` -> `PhysicsSurface` evaluation (confirmed):**

- **`Bumpiness` height and gradient perturbation:** Each `SurfaceType` entry becomes one runtime surface record. Tyre/wheel contact height and surface normal perturbation evaluate `Bumpiness` at world `(x, z)` scaled by `Frequency` (`x_f = x * Frequency`, `z_f = z * Frequency`) across `NoiseType 0..9`:
  - `0 = None`: returns `(h = 0.0, dh/dx = 0.0, dh/dz = 0.0)`.
  - `1 = HeightGrid`
  - `2 = Simplex`
  - `3 = Ridges` (rational remapping, squares height `h^2`, and scales gradient by `2 * h`)
  - `4 = RidgesAndBumps`
  - `5 = Simplex4`
  - `6 = Simplex4Power` (integer power shaping)
  - `7 = Simplex4Abs`
  - `8 = Simplex3Multiplied`
  - `9 = SinWave` (exact formula): `u = 2 * pi * x_f`, `v = 2 * pi * z_f`, `h_raw = 0.5 * (sin(u) + sin(v))`, `dh_raw/dx = 0.5 * Frequency * 2 * pi * cos(u)`, `dh_raw/dz = 0.5 * Frequency * 2 * pi * cos(v)`.
  - **Common clamp / scale / offset epilogue:** if `h_raw < ClampMin`, set `h_clamped = ClampMin` and **zero both horizontal gradients (`dh/dx = 0.0`, `dh/dz = 0.0`)**; else if `h_raw > ClampMax`, set `h_clamped = ClampMax` and **zero both horizontal gradients**; else preserve `h_clamped = h_raw` and its gradients. Final outputs:

```text
h_out      = Offset + h_clamped * Scale
dh_out/dx  = (dh_clamped/dx) * Scale
dh_out/dz  = (dh_clamped/dz) * Scale
```

  - **Surface bumpiness rumble:** the surface rumble getter returns **`2.0 * Bumpiness.Rumble`**, consumed by the gamepad rumble pipeline (`SPEC-CAMERAS`).
- **`Springiness` soft-ground contact:** Consumed by the vehicle suspension/contact handler (`RubberTireSpringy` and `FoamBarrier` in v4 `surfacetypes.xml` have `IsSpringy = true`, `SpringK = 30`, `SpringCompD = 7`, `SpringRebD = 1`, `NormDepSpringNormYCutoff = 0.707`, `NormDepSpringSpeedCutoff = 4.0`). It rate-limits contact surface deflection using slew clamp `clamp(target, cur - max_delta, cur + max_delta)` and accumulates a 3-sample moving-average suspension delta ring buffer. Exact closed-form force combination of `NormDepSpringNormYCutoff` and `NormDepSpringSpeedCutoff` remains open.
- **`IsPenaltySurface`:** Checked solely by the car's off-track / penalty surface classification (`AsphaultNoPenalty`, `Asphault2NoPenalty`, `ConcreteNoPenalty`, `Concrete2NoPenalty`, `BrickNoPenalty`, and `RumbleStrip` set `IsPenaltySurface = false`).
- **`IsHandOfGodTriggerSurface` and global floor/water Y thresholds:** The wheel-contact Hand-of-God respawn trigger checks **both** `IsHandOfGodTriggerSurface != 0` **and** whether wheel contact Y drops below the world singleton's global floor/water Y thresholds. Either condition sets the car's Hand-of-God respawn trigger state.

**Per category pair.** `<SurfaceCategories>` lists 13 categories (`Car`,
`Cone`, `Tire`, `HardWorld`, `SoftWorld`, `RumbleStrip`, `TireWall`,
`GuardRail`, `GenCollObj`, `Pylon`, `SoccerBall`, `NoCollision`,
`Smashable`). `<CategoryToCategoryParams>` has one `Node` per pair
(`Category0`, `Category1`) with `FrictionCoefficient`,
`LowSpeedFrictionCoefficient` (some rows), `Elasticity` and `FrictionNoise*`
columns, and a `Default`/`Default` row. The `Car` rows are the car body
sliding on or hitting the world; the `Tire` rows the tyre against each
category. Elasticity is negative in many rows; its sign convention is not
known (guess: negative means the default restitution is replaced).

**Surface friction and walls:** the tyre model's exact use of `FrictionScale`, `OffRoadness`, `OffRoadDryPeakSA`, `RearGripMultiplier`, and `VelDepFriction` is now specified in [SPEC-CAR-PHYSICS](../specs/CAR_PHYSICS.md). For body-against-walls, use the `Car`-row `FrictionCoefficient` and a small restitution. Treat `Invisible` (9) as a solid wall (its triangles are nearly all vertical; where they stand was not mapped) and `CameraCollision` (49, 46 triangles) as not touching the car. For water/out-of-bounds resets, trigger Hand-of-God respawn on `IsHandOfGodTriggerSurface != 0` or below the global floor/water Y threshold.

## Props

- **Fixed barriers are in the tiles.** Guard rails, concrete barriers,
  wood and wire fences are triangles with those surfaces, nearly all
  facing sideways (see the table). The car collides with them through the
  mesh.
- **Movable and breakable props** are the 21,877 placements of
  `CollObjs.xml` (the most common types: fence sections, festival signs,
  marker poles, speed signs, picnic tables, benches, bins, cones, wooden
  barriers, armco arrows). Their physics shapes are not in the tiles or
  the render models. For 31 generic types `CollObjects.xml` gives spheres
  and blocks (`Collision` with `SphereN` radius and position, and
  `MassDistribution`); the track's own `CO_*` types are presumably the
  records of `PhysicsDefinitions.bin`, which is not decoded.
  `SmashableObjectTypes.xml` names the smashable kinds (`Fence`, `Flyer`,
  `Mailbox`, `RaceActivation`). Trees and the chain-link fence from
  `.pgeo` are not in `CollObjs.xml`.
- **For M3:** leave the `CollObjs.xml` props out (the car passes through
  signs and fences), or as an engine choice give each a static box from its
  render model's bounds. Neither blocks the drive.

### Bare GuardRail walls (engine question Q44)

Answered 2026-11-20 for the engine's spot: tiles 2463, 2508 and 2562,
x 2634 to 2802, z 1205 to 1577 (game frame), near (2665, 115, 1315).

**The wall's shape.** The 160 `GuardRail` triangles of the three tiles
are two walls, one on each side of the road (the `-x` wall at lower x
and the `+x` wall at higher x, game frame), which meet near (2786,
1556) at the far end: every
triangle exactly vertical (normal y 0),
route word 0x8000 (always on), and 50 m tall, from 1.2 to 4.4 m below
the ground to 46 to 49 m above it. Most `GuardRail` triangles of the
track look like this: of 145,547, 86,491 are vertical with a height
span of 45 m or more, and only 1,711 are under 3 m tall. `Invisible`
(11,577 of 39,572) and `ConcreteBarrier` (11,301 of 30,560) have the same
tall vertical kind. So a collision wall stands for a barrier line as a
tall plane the car cannot jump, not as the rail's own shape (counts
confirmed; the reading probable).

**What the game draws there.** A hidden day frame (13:00) at the road
nearest the spot (the car at about (2682, 117, 1300), the camera within
a few metres of it), with four views (forward, back, left, right) and their frame
dumps (WORLD_MATERIALS, Evidence, "Q44 run"). Points every metre
along the wall's foot, 0.8 m above the ground: 723. For each, the
nearest surface of any draw tied to a render model in the main view.
The models searched were every world-space model whose box meets the
area and every placed (local-space) model of the disc, 2,671 in all,
each placed one at its draw's matrix; terrain and road models were left
out. A second run at the same pose (the same four views) gave these
counts; the first run, world-space models only, gave the same
within-1-m count:

| Nearest drawn surface | Points |
| --- | --- |
| within 1 m: metal barrier models `OBJ_CLRD_RedstoneA6_Barrier_LOD00_05` (219), `_LOD00_11` (20), `Redstone_Area02__Armco_LOD01_012` (24), `Object063` to `Object065_LOD00` (45) | 308 (43 %) |
| between 1 and 3 m: a wooden power pylon, a tree, one armco edge | 16 |
| none within 3 m in any of the four views | 399 (55 %) |

By wall: in each 5 m band of z where the points form two groups in x
the lower group is `-x`, and the points of bands with one group (z 1300
to 1355, where the `+x` wall's foot found no ground, and z 1556 to
1576, where the walls meet) go to the nearer of the two lines:

| Wall | Within 1 m | 1 to 3 m | None within 3 m |
| --- | --- | --- | --- |
| `-x` | 13, all at z 1556 to 1576 where the walls meet (`Redstone_Area02__Armco_LOD01_012`) | 16 | 399, every point from z 1258 to 1555 |
| `+x` | 295 | 0 | 0 |

So the `+x` wall has a drawn rail along its whole length and the `-x`
wall has none from z 1258 to 1555; only its last 20 m, where it meets
the `+x` wall, has the armco end. The engine's point (2665, 115, 1315)
is on the `-x` wall (nearest wall point (2672, 115, 1311), 8 m from any
drawn surface).
In the left-hand view, which faces the `-x` wall, its foot projected
into the capture runs across the whole image along a grass verge with
shrubs and trees and no rail. In the right-hand view the armco of the
`+x` side is drawn. The barrier models are world-space render models
(vertices in the world frame).

**Answer.** The game draws a rail along the `+x` wall, from those
models, and nothing along the `-x` wall from z 1258 to 1555, which
holds the engine's point: it is an invisible rail by design.
Confidence: confirmed that no draw tied to a render model is within
1 m of that stretch in these four frames (only a pylon and a tree
within 3 m; untied draws and placed draws with a scaled matrix were
not searched, and the left-hand capture shows no rail there either);
probable that this holds from every camera, since the models the four
views draw near the camera do not depend on the view direction.

**Engine rule.** Collide with every always-on `GuardRail`,
`ConcreteBarrier` and `Invisible` triangle and draw nothing for them; a
wall with no drawn geometry nearby is expected, not a defect. At this
spot an engine should show the armco on the `+x` side (the barrier
models above) and nothing on the `-x` side short of the far end where
the walls meet. Whether the game's car query treats a `GuardRail` wall
differently from other walls (category masks) is open
([Unknowns](#unknowns-and-what-to-do)).

## Spawn point

**Primary, measured** (reference seed's free-roam start, the place of
WORLD-GEOMETRY's free-roam frame dump and of the RI-0.5 oracle runs): the
player's stock R34 spawned and settled at rest on `Asphalt`:

| | Game frame |
| --- | --- |
| Body reference point at rest | (2002.96, 143.84, 960.00) m |
| Forward (rear axle to front axle) | (0.8072, −0.0464, −0.5884) |
| Heading | 126.1° from +z towards +x, about the y axis |
| Ground under the hubs | 143.30 to 143.45 m, surface 0, all four wheels in contact |

The car is dropped onto the ground there: it was first traced 0.91 m
above the tile's ground (the body reference point) with its wheels off
the ground, already falling, and settled to 0.48 m above it. With the R34's hubs 0.15 m below the body
reference point, the hubs then sit a rolling radius (0.32 m) over the
ground.

**Secondary, from data** (not run): `Ribbon_00/TrackRoute021.xml`
`start_location_06`, 16 m from `festival_04` and 85 m from the centre of
the six festival objects (`festival_01` to `_06` in `GameObjs.xml`), on `Asphalt` with the tile ground 0.58 m below
its position. A route `Transform` has `pos.x/y/z` and a horizontal unit
`facing.x/z`, in the game frame. `TrackRoute110.xml` `start_location_00`
(364 m away, 0.52 m above asphalt) is a second choice.

**Placing a car (engine rule):** cast down from the spawn point to the
tiles, put the body at its rest height over that ground (each hub a
rolling radius above it, or the body reference point about 0.5 m above
the ground for a car like the R34), face along the stated forward with y
up, and let the physics settle it. A route position is already about
0.5 m over the ground.

## Evidence

- **Contact triangles (confirmed).** Each wheel block of the player's
  body holds three float3 vertices of the triangle the wheel stands on,
  its normal, the hub position and the surface index (offsets in the
  "Car dynamics" findings). Over the four RI-0.5 oracle traces (one
  two starting at the spawn and two drives on asphalt and grass, 6,711 samples of a wheel
  in contact), every held triangle equals a `.fiz` triangle bit for bit,
  and its surface byte equals the wheel's surface index every time.
- **Ground height (measured).** The hub's distance to that triangle's
  plane minus the rolling radius (0.323 m front, 0.319 m rear) is, per
  wheel: median −8.7, −8.6, −2.2 and −1.1 mm; 5th to 95th percentiles
  −32 to +24 mm; range −59 to +40 mm. The spread includes tyre deflection,
  camber and the hub's vertical offset on slopes, so it measures the
  wheel model, not the collision; the collision itself matches exactly
  (the triangle identity above). In 418 samples the hub lies just past its
  triangle's edge in x and z: the contact point is not straight under the
  hub.
- **Frame.** The ground under the body is 0.4 to 0.9 m below it with the
  frame as read; with z negated it is 43 m off.

## Unknowns and what to do

| Unknown | Engine default |
| --- | --- |
| Category masks of the wheel, car-body and AI queries (bits other than 8 and 2) | not traced | ignore category bits other than 8 (ground and camera casts) and 2 until those queries are traced |
| The tail word, the vertex's fourth word, and runtime `OWBB` (Block B) usage | not verified in `.col`/`.fiz` loaders; preserve vertex/triangle tail words verbatim when authoring/reading and skip `OWBB` by its size |
| Upstream `SetRoute` event callers and the 13 route exceptions (`0`, `21..24`, `26`, `28..31`, `170`, `204`, `213`) | `SetRoute(route_id)` mask rule confirmed; set `R = 0` in free roam and `Tracks` row's track route number (`TrackRoute<NNN>.xml`) in events until upstream callers and the 13 exceptions are traced |
| Exact closed-form `Springiness` force equation combining `NormDepSpringNormYCutoff` and `NormDepSpringSpeedCutoff` | slew clamp and 3-sample ring confirmed; apply spring `SpringK` with `SpringCompD`/`SpringRebD` rate-limited deflection and 3-sample smoothing |
| `surfacetypes.xml` (v4) filtered dump across all 72 `<SurfaceType>` entries | `RubberTireSpringy`, `FoamBarrier`, `*NoPenalty`, and `RumbleStrip` verified; parse all 72 elements by `<Name>` / child tags and default missing fields to `Asphalt` |
| How the game streams tiles | load by box around the car (above) |
| Elasticity sign convention | a small positive restitution against walls |
| Prop collision shapes (`PhysicsDefinitions.bin`, `CO_*`) | leave props out, or boxes from render bounds (closed in Slice 4) |
| Global world floor/water Y thresholds (`IsHandOfGodTriggerSurface` + singleton floor/water heights) | trigger Hand-of-God respawn if `IsHandOfGodTriggerSurface != 0` or wheel contact Y drops below lowest tile vertex (`~ -46 m`) |
| A list index with no definition | `Asphalt`'s parameters, logged |
| Which side wheel 0 is | left (probable, FORMAT-CARS' body frame) |

## Tolerances

The collision is exact data: an engine reading must reproduce the tile
triangles bit for bit. The plan's M3-era gate "ground height under four
wheels within 1 cm of the oracle" is met in the sense that the contact
triangle is identical; a hub-height comparison carries the wheel model's
own ±3 cm and belongs to the physics gate, not to this format.

## Tests

Counts over the player's base disc (`tools/re/collision.py stats`):

- 3,201 tiles, all version 1, each with a 12 × 12 grid of 10 m cells and a
  116 m box; header + A + B equals the file size in all; 2,212 have
  block B.
- 1,729,941 vertices, 2,007,595 triangles; 1,401,862 core triangles
  (1,399,504 distinct by vertices, the same number as distinct over all
  tiles); every triangle in a grid list; no
  vertex reference out of range.
- Tile numbers are the (j, i) rank of their cells, i from 0 to 132, j from
  0 to 99; the `.col` index has 3,201 records whose tile number, cell
  index and first-block size agree with the tiles, and whose offsets are
  contiguous.
- The stored normal equals (b − a) × (c − a) normalised on all 2,007,593
  non-degenerate triangles.
- The surface counts in the table above; 50 distinct indices in use, the
  largest 62.
- Route lists: 1,997 tiles have none, the longest has 13 entries; 116
  distinct route numbers; no triangle sets a bit at or past its tile's
  list length; every word is either exactly 0x8000 or has the top bit
  clear. With route 0 active: 1,851,955 collide, 155,640 skip, 96 collide
  only through route 0.
- `ground` at the measured spawn's x and z (game frame) finds one
  up-facing `Asphalt` triangle 0.48 m under the settled body reference
  point (it lies in two tiles' boxes, so it is listed twice).
- `oracle-check` over the four RI-0.5 traces: 6,711 of 6,711 contact
  triangles found, 6,711 surface indices equal.
- Surface `Bumpiness` (`NoiseType 9 = SinWave`) clamps `h_raw = 0.5 * (sin(2*pi*x*freq) + sin(2*pi*z*freq))` to `[ClampMin, ClampMax]`, zeroes `(dh/dx, dh/dz)` when clamped, outputs `Offset + Scale * h_clamped`, and returns `2.0 * Rumble` for surface vibration.
- Setting route R gives each tile active bits 0x80000000 when R is 0 or not in its list, and 0x80000000 OR (1 shifted left by i) when R is its entry i; a cast takes a triangle only when its route word shares a bit with (the active bits' low 16 OR 0x8000) and its category byte shares a bit with the query's mask.

## Reproduce

```text
python -I tools/re/world-geometry.py extract \
    .local/game/base/media/tracks/colorado/bin.zip .local/re/world/all
python -I tools/re/collision.py stats .local/re/world/all \
    --col .local/game/base/media/tracks/colorado/Ribbon_00/Colorado_track_00.col
python -I tools/re/collision.py ground .local/re/world/all 2002.96 960.00
python -I tools/re/collision.py oracle-check .local/re/world/all \
    .local/runs/ri05-aa1/physics-oracle.bin .local/runs/ri05-aa2/physics-oracle.bin \
    .local/runs/ri05-aa3/physics-oracle.bin .local/runs/ri05-aa4/physics-oracle.bin
```

`physics.zip` members are LZX-compressed; extract them with
`pinyon_shift_fh1_archive_extract --archive-all`. The traces come from the
`fh1-physics-inject-aa` route with `pinyon_shift_physics_oracle` on
(REIMPLEMENTATION_PLAN RI-0.5).
