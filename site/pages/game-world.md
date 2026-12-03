---
title: World and tracks
section: Reverse engineering
order: 8
description: Forza Horizon's Colorado world: its track data and precomputed scenery visibility, why there is no draw-distance setting, what the car LOD tables do and do not control, placements, cameras, time of day and the absence of weather.
---

# World and tracks

The game ships one open world, Colorado, plus small UI "tracks" for the Autoshow, workshop and photo studios. Colorado's scenery is about 10,500 distinct model files in one 2.9 GB archive (`media/tracks/colorado/bin.zip`; its 230,057 entries repeat most files many times), named through a filename map and made visible per **precomputed visibility zone** (PVS). What can be seen from where was baked when the track was built.

That answers the most asked question about this world: there is no draw distance to raise. The search for one ([#421](https://github.com/arcanite24/pinyon-shift/issues/421)) traced every distance-like setting the game reads, and each one either belongs to something else (the minimap, a car shader) or changed nothing visible when pushed to extremes. Those negative results are kept below so the search does not have to be repeated.

The track folder, with what each file is known to hold (unmarked names are not yet traced):

```text
media/tracks/colorado/
  bin.zip                    230,057 members: .rmb.bin models, .bix textures, .pgeo,
                             .fiz collision tiles
  TrackSettings.xml          grass, crowd, lightmap and depth-pass distances, tone map, wind
  SmashableObjectTypes.xml   object types the car may smash: Fence, Flyer, Mailbox, RaceActivation
  PVSZoneSpeeds.dat          per-zone data for the visibility system
  ColorGradingLookup.dds, ColorGradingLookup_Night.dds
  PhysicsDefinitions.bin     binary rigid-body, break-speed and shape definitions for track props
  colorado.nav, colorado.owr, colorado.oww
  colorado_ambience.xml, colorado_reverb.xml, colorado_soundbank_lookup.xml
  Ribbon_00/
    FilenameMap_00.dat       member names in bin.zip
    Colorado_00.pvs          visibility data, 18-byte object table and 14,560 model OBBs
    PVSZLookup_00.dat        zoneId -> FilenameMap streaming index (1,434 x 8 B)
    CollObjs.xml             21,877 collidable placements: physics type, position, orientation
    GameObjs.xml             2,148 gameplay objects by GameplayID (barn finds and others)
    TrackRoute*.xml          243 routes: starts, waypoints, checkpoints, boundaries, finish
    TimeOfDay*.xml, PostProcessingZones_Safe.xml, ParticleEmitters.xml
    PreRaceCams.xml, TrackSegCams.xml, SmashableEffects.xml
    Colorado_00.hex          HEXY v101 91x60 flat-top hex grid (camera-to-zone spatial lookup)
    Colorado_track_00.col, Colorado_track_00.crowd
```

## Track data and scenery visibility

Camera-to-PVS-zone lookup uses `Ribbon_00/Colorado_00.hex` (`HEXY` v101, a `91 x 60` flat-top odd-q hex grid with `R = 100 m` in game `+Z`, 6-bit neighbor connectivity masks, and a 4-ring BFS nearest-center fallback), while `PVSZLookup_00.dat` maps `zoneId -> FilenameMap_00.dat` for `CTrackPVSZoneResource` streaming (up to `2 views x 7 zones = 14` active zones with `0.8 s`/`1.2 s` lookahead). Per-object LOD selection tests squared distance to each model's `.pvs` file-frame OBB against Xbox 360 D3D `FLOAT16` thresholds (`0x7FFF = 131,008 m`, defaults `[20, 40, 60] m`) and `.pvs` object `flags` (LOD bits `11..13`, bit `14` cull past `d2`, bit `23` shadow-only, bit `24` cubemap-only). `NearTerrain`, `MIDDIST`, and `UberLOD` share identical reversed-Z depth state with zero polygon offset or depth bias: Finley Dam (`Zone 1424`) carries `0` `MIDDIST` models and excludes all 9 overlapping `UberLOD` patches, so active-zone PVS selection alone prevents gorge overlap ([WORLD_GEOMETRY.md](https://github.com/arcanite24/pinyon-shift/blob/dev/docs/formats/WORLD_GEOMETRY.md)).

{{findings:world/Track data and scenery visibility}}

## Draw distance

`TrackSettings.xml` is plain XML the game reads in free roam; its distance fields work, but none of them extends what is drawn in the distance. The camera's far plane is a code default, and the `draw_distance` string belongs to the map screens.

{{findings:world/Draw distance}}

## Render scenarios and car level of detail

Car LOD distances live in the render scenarios ([Rendering](game-rendering.md#render-scenarios)). Hooks on every writer of these tables showed they are read, but scaling them by 0.01 did not change which car model is drawn: the visible LOD is chosen elsewhere, and where is not yet traced. The main-thread chain once suspected (see "scene draw on the render thread" above) is most likely the physics-world step.

{{findings:world/Render scenarios and car level of detail}}

## Collision and cameras

The car drives on a collision mesh of its own, not on the render models: 3,201 `.fiz` tiles of 100 m in Colorado's `bin.zip`, indexed by `Ribbon_00/Colorado_track_00.col`, about two million triangles each tagged with a surface type from `physics.zip`'s `surfaceTypes.xml`. Surface `Bumpiness` (`NoiseType 0..9` including `SinWave` with zeroed gradients when clamped to `[ClampMin, ClampMax]` and `2.0 * Rumble`), `Springiness` soft-ground contact, `IsPenaltySurface`, and `IsHandOfGodTriggerSurface` plus global world floor/water Y thresholds drive wheel-surface contact and resets. Guard rails, barriers and invisible walls are triangles in the same tiles, mostly vertical planes about 50 m tall so a car cannot jump them, and a guard-rail wall can run on where no rail is drawn; signs, fences and other breakable props are not. Event road closures are in the same tiles too: each tile lists the track routes it has closures for, each triangle says which of those routes it belongs to, and the game keeps one route active (route 0 in free roam), so a closure collides only during its event; both raycasts and shape casts test both the route mask and a query category mask (`0x8` and `0x2` observed directly). The format is in [COLLISION.md](https://github.com/arcanite24/pinyon-shift/blob/dev/docs/formats/COLLISION.md).

The chase camera starts from a `CameraSettings.ini` tuning block, then applies
per-car placement overrides. Live placement must adjust the instance's
cached offsets as well as the ground-height limits; changing only the
original INI-backed block does not update the cached placement. The
[camera editor](https://github.com/arcanite24/pinyon-shift/blob/dev/docs/MODDING.md#camera-editor) retains
those loaded values so resetting preserves another mod's tuning too.

The right shoulder steps through five driving cameras: low chase, high
chase, cockpit (gated by a 3-state cockpit availability flag), hood and bumper, then back to the low chase. The chase
cameras orbit the car's centre of mass at a distance set by its collision
box (not its drawn size) and start at a fixed height above the ground,
1.80 m or 2.08 m, because the minimum and maximum of the height band
are equal (a car with a non-zero chase override for that camera, such as the
R34's low chase, skips the band and sits at its own box top plus a
fixed lift and its height override, 6 cm higher for the R34). The cockpit eye hangs off the
steering wheel's position, the hood eye off one point shared by every
car (halving `CamNearClip` when the hood pitch flag is non-zero), and the bumper eye sits 1.15 m above the ground, 0.61 m behind the
collision box front. Parked frame dumps of the R34 and the CR-X match
these rules within 2 mm apart from that height. At speed, traced every
frame over an oracle lap, the chase heading trails the car on a spring
that damps its rate against two thirds of the car's yaw rate (up to 13°
behind in the lap's corners), the eye springs toward a constant height
above the car's tilted ground plane behind it, so the view looks down
more on a descent than on a climb, and the camera moves in as the speed
layer widens the lens, by sin(F) / sin(F + ΔF) of the full angle (5.19 m
parked, 4.48 m at 91 mph). When `Options/CameraEffects` is disabled, `CameraPhysicsSansEffects.xml` replaces `CameraPhysics.xml` across the 24 camera-mode slots (each holding a dynamically sized list of 272-byte `<Layer>` records — `74`/`69`/`51`/`47`/`46` total and `41`/`36`/`49`/`45`/`44` enabled in base `CameraPhysics.xml`, `25`/`25`/`27`/`26`/`26` enabled in `CameraPhysicsSansEffects.xml`, `80`/`75`/`51`/`47`/`46` total in v4 — with `InputType 0..34`, `NoiseType 0..4`, `CurveType 0..4`, `OutputType 0..14`), which also receive `WorldCollision` and `CarCollision` pulses; `IsCameraCollidable` uses oriented bounding box (OBB) collision (`UseBoxCameraCollision` is unused), and chase ground clearance keeps the eye at least `0.30 m` above terrain. The g layers push the eye back and tilt it up
under throttle, pull it forward and tilt it down up to 4° under braking.
Replayed from the car's pose these rules hold the heading within 0.5° and
the height within 1 mm rms. The native engine's specification (including dual-motor gamepad rumble via `ControllerRumble.xml`, where v4 `controllerrumble.xml` keeps `<Wheel>` unscaled, scales `35` of `45` changed `<Controller>` attributes by `1 / 0.6`, and revises `4` traction/bumpiness curves) is
[SPEC-CAMERAS](https://github.com/arcanite24/pinyon-shift/blob/dev/docs/specs/CAMERAS.md).

{{findings:world/Collision and cameras}}

## Placements and routes

`CollObjs.xml`, `GameObjs.xml` and the `TrackRoute*.xml` files in the ribbon folder place everything the player interacts with. They are plain XML. Free-roam activities are listed under [Cars, events and DLC](game-content.md#events-and-career); their objects, and the trackside crowd, under [Game objects](game-objects.md).

Free-roam traffic drives on the road graph in the loose `colorado.nav`, not on the race routes' racing lines. The file is a road map in the OpenStreetMap style: 12,036 nodes with positions in the physics world frame, 459 ways listing them in order, and key-value tags. The 426 ways with a `road_type` are the roads (238 km); their `traffic_density` tag picks an entry in `AIOpenWorld.xml` that gives the road's car density range, its speed in mph and its spawn distances. A time-of-day factor moves every density between its night minimum and daytime maximum, and a registry cap limits the total. In a measured cruise on a town B-road, about six cars drove around the player at noon and one at 02:00. They spawned about 330 m away and were removed at about 393 m. They drove 2.2 m right of the centre line at the road's 30 mph, and only the cars within 30 m of the player took full physics steps. The layout, the rules and the measurements are in [TRAFFIC.md](https://github.com/arcanite24/pinyon-shift/blob/dev/docs/specs/TRAFFIC.md).

{{findings:world/Placements and routes}}

## Time and weather

The world has a full 24-hour cycle driven by one float, seconds since midnight, stepping through `TimeOfDayA.xml` / `TimeOfDayB.xml`'s non-uniform `TimeSpeed` curve for a `30.46`-minute real day (`3.0` real minutes of night, `18.2` minutes midday; see [Rendering](game-rendering.md#sky-time-of-day-and-fog) and [SKY_AND_TOD.md](https://github.com/arcanite24/pinyon-shift/blob/dev/docs/specs/SKY_AND_TOD.md)). There is no weather: the only wet strings are tyre friction scales and the sky has one cloud set.

{{findings:world/Time and weather}}
