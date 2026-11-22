# Spec: driving cameras

| | |
| --- | --- |
| Spec ID | `SPEC-CAMERAS` |
| Status | complete for M4 and Slice 1: camera set, cycle, cockpit availability, button and default, the chase base distances and the box shift, per-car placement and lenses confirmed on two cars; the low chase at speed confirmed on an oracle lap and the high chase shares its rule; ground clearance, camera-vs-car collision, the hood near-plane rule, the free camera's defaults, the camera-effects switch, the layer pipeline and gamepad rumble confirmed; per-layer input details and rumble's global scale open |
| Written | 2026-11-22, specification role ([CLEAN_ROOM.md](../CLEAN_ROOM.md)) |
| Records | [world findings](../../site/findings/world.toml), group "Collision and cameras" ("driving camera cycle and button", "per-car camera overrides", "chase camera loaded tuning and per-car offsets", "cockpit-family camera placement", "car collision box for cameras", "camera physics layer", camera physics selection/collision/clip findings); [objects findings](../../site/findings/objects.toml), "camera controllers and free camera"; [ui findings](../../site/findings/ui.toml), group "Input and system UI" ("rumble and force-feedback output", "controller rumble gating, state commit and v4 scaling"); [rendering findings](../../site/findings/rendering.toml), "camera vertical field of view" and "camera position constants" |
| Implements it | `shift-engine` `libs/drive` (`drive::DriveCamera`, cameras.h), from the Q45 interims; the chase at speed below replaces them |

## What it is

While driving, the player looks through one of five cameras and steps
through them with one button. Two are chase cameras behind the car, low
and high; three ride on the car: the driver's eye in the cockpit, the
hood and the front bumper. The right stick looks back, left and right
from any of them.

Inputs, all on the player's disc:

| Input | File | Used for |
| --- | --- | --- |
| Camera tuning | `CameraSettings.ini` in `media/camera.zip` | per camera: FOV, near plane, chase height, distance and target offsets, the chase height band, chase springs, the bumper height, the default driver offset |
| Camera layers | `CameraPhysics.xml` (or `CameraPhysicsSansEffects.xml` when `Options/CameraEffects == 0`) in the same archive (v4 reads its own copy from its `media.zip`) | per camera mode (across the 24 camera-mode slots), a dynamically sized list of `<Layer>` records that turn the car's motion and collision pulses into offsets of the eye, view angles, and FOV ([layers](#camera-physics-layers)) |
| Per-car overrides | `gamedb.slt` table `CameraOverrides` | per car: chase, hood, bumper and cockpit offsets |
| Car geometry | `gamedb.slt`: `CarPartPositions`, `Data_CarBody`, `List_UpgradeCarBodyWeight`; the car archive's `Physics/MAXData.xml` | the steering wheel position, the frame shift, the centre of mass, the collision box |
| Controls & rumble | `ControllerLayouts`, `ControllerRumble.xml` (`media.zip` `controllerrumble.xml` in v4), and the profile (`ForzaProfile`) | the camera button, look stick, starting camera, `CameraEffects` toggle, and dual-motor gamepad rumble ([gamepad rumble](#gamepad-rumble-controllerrumblexml)) |

The engine reads every value from those files at load time; this spec
names the keys and says what they do. Values quoted are the oracle's
measurements, or values the tests need.

Output: per frame, an eye position, a view orientation and a vertical
field of view for the main view.

### Frames

- **Car frame**: [FORMAT-CARS](../formats/CARS.md)'s body frame, the one
  `CarPartPositions` uses: x to the right, y up, z forward, in metres.
  Its origin is the model origin; at rest the ground is at y = minus the
  stock ride height. The drawn model frame is this frame with z negated
  (FORMAT-CARS); the frame dumps report eyes in the model frame, so a
  model z of +5 is 5 m behind.
- **Collision box**: `MAXData.xml` `Collision/BoundingBox` (`MinX` ..
  `MaxZ`). Its x and y are car-frame values; its z is shifted: car-frame
  z = box z − `Data_CarBody.BottomCenterWheelbasePosZ` (car id × 1000).
  When loading `Data_CarBody.BottomCenterWheelbasePosX/Y/Z` from SQLite, the loader explicitly **negates `BottomCenterWheelbasePosZ`** into `(X, Y, -Z)` to match the car/camera pivot convention. `MAXData.xml` `Misc/BottomCenterWheelbasePos z` holds the opposite sign on 153 of 184 models (and the same sign on the other 31 models because those XML rows differ in sign convention), so `Data_CarBody.BottomCenterWheelbasePosZ` with the loader's negation rule is authoritative. This is not the
  `Data_CarBody` pristine box, which is larger (the R34's front is 2.42 m
  against the collision box's 2.11 m).
- **Centre of mass** (CoM): the car's physics body position,
  [SPEC-CAR-PHYSICS](CAR_PHYSICS.md). In the car frame it lies at
  z = rear axle z + `ModelWheelbase` × `CMBackFront` (rear axle:
  `CarPartPositions` rows 7 and 8), within 1 mm on both test cars, and
  `CMHeight` above the ground.

## State

| Field | Unit | Kept by |
| --- | --- | --- |
| Current mode | one of the five driving cameras (index 0-4 of the game's 24-mode table) | the player's camera; saved in the profile as the starting camera |
| Chase heading θ and its rate ω | rad, rad/s, world yaw | chase cameras |
| Chase height state h and its rate | m above the CoM | chase cameras |
| Chase start correction c | m, set once when the camera starts | chase cameras |
| Look angle and its spring | rad, added to the heading (chase) or turning the view (on-car) | every camera |
| Layer states | per layer: attack/decay follower, spring position and rate | every camera ([layers](#camera-physics-layers)) |

The renderer reads the eye, view and FOV; the audio and the HUD read the
mode (the cockpit draws the interior, the other cameras the exterior).

## Rule

### The camera set, the button and the default

The game's camera controller has a table of 24 modes. Five of them form
the driving group, in this order:

| Mode | Name in the table | Kind |
| --- | --- | --- |
| 0 | FollowCam | low chase (`FollowLowCam` tuning) |
| 1 | FollowCam2 | high chase (`FollowHighCam`) |
| 2 | DriverCam | cockpit (`Driver`, `CockpitCam`) |
| 3 | Hood | hood (`HoodCam`) |
| 4 | BumperHigh | front bumper (`BumperHighCam`) |

The other 19 are replay, photo, free, track-side, race-start and blend
cameras; the cycle never reaches them. (`Camera\FileData\FreeCam` uses built-in defaults: `MoveForwardBackwardSpeed = 75`, `MoveLeftRightSpeed = 40`, `MoveUpDownSpeed = 20`, `YawSpeed = 3`, `PitchSpeed = 1.5`, `RollSpeed = 0.5`, `FOVSpeed = 90`, `StartFOV = 45`, `TranslationalAccel = 5`, `TranslationalDecel = 25`, `RotationalAccel = 10`, `RotationalDecel = 20`.)

- **Cycle**: each press steps to the next mode of the driving group,
  wrapping from the bumper back to FollowCam. Cockpit is skipped when the
  car's 3-state cockpit availability flag is not `available` (`1 = unloaded`, `2 = available`, `3 = unavailable`, confirmed); hood and bumper are skipped in a special controller state
  that free roam does not use. Measured on two cars, parked and cruising:
  FollowCam, FollowCam2, cockpit, hood, bumper, FollowCam.
- **Button**: the `SwitchCamera` action. In the default controller layout
  (`ControllerLayouts` layout 0) it is the right shoulder button; other
  layouts put it on Y or the left shoulder. The right stick gives
  `LookForward` (centre), `LookBack` (down), `LookLeft` and `LookRight`;
  the right stick click is `LookStraightBack`.
- **Default**: the profile's `Main/CameraAngle` is the starting camera;
  a new profile has 0, FollowCam. The profile's `Options/CameraEffects` (1 by
  default) selects `CameraPhysics.xml`; when `CameraEffects == 0`, the camera physics loader reads `CameraPhysicsSansEffects.xml` instead (confirmed).

### Per-car overrides

`CameraOverrides` has one row per car (241 of the 250 `Data_Car` rows,
231 of 240 models; the 9 cars without one are traffic models). Its
columns, in this order: `CamFollowLowHeight`, `CamFollowLowRadius`,
`CamFollowLowTargetY`, `CamFollowHighHeight`, `CamFollowHighRadius`,
`CamFollowHighTargetY`, `CamBumperHighHeight`, `CamBumperHighZ`,
`CamBumperLowHeight`, `CamBumperLowZ`, `CamHoodHeight`, `CamHoodZ`,
`CamHoodPitch`, `CamCockpitOffsetX/Y/Z`,
`SplitscreenCamCockpitOffsetX/Y/Z`, `CockpitWheelPositionOffsetX/Y/Z`,
`CockpitWheelRotationOffset`. A car without a row has all zeros.

What the rows hold, over the 241:

| Fields | Rows with a non-zero value |
| --- | --- |
| low chase (height, radius, target) | 72 |
| high chase | 17 |
| bumper (both) | 0 |
| hood | 241 (none all zero); `CamHoodPitch` non-zero on 2 |
| cockpit camera and wheel | 172; 69 have every cockpit field zero, and no row has a zero camera offset with a non-zero wheel offset |

How each camera uses them is under that camera below. A chase override
replaces the matching `CameraSettings.ini` global (`HeightOffsetGlobal`,
`RadiusOffsetGlobal`, `TargetYOffsetGlobal`) only when it is non-zero.

### Chase cameras (FollowCam, FollowCam2)

The two chase cameras share one rule with their own tuning blocks
(`FollowLowCam\…`, `FollowHighCam\…`).

**Pivot.** The camera orbits the car's centre of mass. Its heading θ is
a world yaw, not the car's; the eye sits at horizontal distance r behind
the CoM along θ plus the look angle.

**Distance.**

```text
r0 = rear extent + R + d_base
rear extent = CoM z − (collision box MinZ − BottomCenterWheelbasePosZ)
```

R is the radius offset (global or override) and d_base a fixed base
distance, **confirmed** built-in constants `2.95 m` for FollowCam and `3.10 m` for FollowCam2. With the disc's
globals, r0 = rear extent + 2.80 m (low) or + 2.90 m (high). The rule
uses the car's own collision box, not its overall size: the R34's low
chase sits 5.19 m from its CoM and the CR-X's 4.83 m. (`FollowCam2` shares the identical chase update, height spring, slope term, heading spring, and `sin(F) / sin(F + dF)` distance rule as `FollowCam`, substituting the `FollowHighCam` tuning block with `L = 0.60 m`, `d_base = 3.10 m`, `FOV = 58°`, and `CamFollowHigh*` overrides.)

**Height.** When the camera starts, the game sets one correction c so
that the eye is between `HeightMinAboveGround` and
`HeightMaxAboveGround` above the ground:

```text
start height = box top above ground + L + H + split-screen term
c = (Min − start height) if below Min, (Max − start height) if above Max, else 0
c = 0 if the car has any non-zero override for this camera
```

Box top above ground is the collision box `MaxY` above the ground under
the car (one wheel's contact height at that moment, the physics wheel 2);
H is the height offset (global or override). L is a fixed lift of the eye
over the box top: 0.35 m for FollowCam and 0.60 m for FollowCam2, code
constants, not in `CameraSettings.ini`. c is added to both the height
offset and the target offset and kept until the camera restarts.

**Overrides skip the band.** When a chase camera starts it applies the
car's `CameraOverrides` for that camera (height, radius and target: the
`CamFollowLow*` values for FollowCam, `CamFollowHigh*` for FollowCam2),
each only where it is non-zero. If any of the three is non-zero, the band
correction is not computed and c = 0: the eye starts at box top above
ground + L + H, wherever that is. Only a car with no override for that
camera has its offsets reset to the tuning's H, R and T and brought into
the band. Both chase cameras on the disc have Min = Max, so at rest every
car without an override sits at the same height above its ground: 1.80 m
(FollowCam) and 2.08 m (FollowCam2). That holds for the CR-X and the
Miata and for the R34's FollowCam2 (no high-chase override). The R34's
FollowCam has an override (H 0.1375 m), so c = 0 and the eye sits
1.3725 + 0.35 + 0.1375 = 1.860 m above the ground plane (box top 1.1652
+ ride height 0.2073), against 1.858 m measured parked in two runs. On
the oracle lap the camera's height offset reads exactly the override,
0.1375 m, and its target offset exactly T, −0.0025 m, so no c was added.
72 cars have a low-chase override.

Every frame the eye height above the CoM is H + c + h. The state h
springs toward the box top above the CoM, plus L, plus a slope term:

```text
h'' = K_h · (target − h) − D_h · h'
target = (MaxY − CoM y) + L + slope term
```

(In split screen L is multiplied by a factor, 1.0 on the disc.)

with `Spring\HeightSpringK` and `Spring\HeightSpringD`, stepped
semi-implicitly: first h' from the old h and h', then h += |dt| · h'. The
slope term is the height of the car's own tilted plane at the eye's
horizontal position, relative to the CoM:

```text
slope term = −(n_x · d_x + n_z · d_z) / n_y,  limited to ±2 r
```

n is the car's up axis in the world and d the eye's horizontal offset
from the CoM, both this frame's (the eye at distance r along this frame's
heading). So on a hill the eye keeps its height above the road behind the
car, not above the car. The ±2 r limit is read from the update (probable)
and never acts on a road; the lap's largest term was 0.56 m. The term is applied while the car's up axis has
n_y > 0.7 (tilted less than about 46°) and the hold time is under 0.2 s;
the hold time is reset to 0 while three or four wheels touch and grows by
|dt| otherwise. Without it the target is the box top alone. When the
heading or the look angle moves the eye round the car, h is shifted at
once by the change of the slope term between the old and the new
direction, so swinging round on a slope does not spring (read from the
update, probable). Measured parked on a 2.7° slope, rear uphill: the low
chase eye is 1.56 m above the CoM looking forward and 1.10 m looking back,
both 1.80 m above the plane. Measured on the oracle lap (slope term
−0.56 to +0.49 m): the target the trace implies is the box top plus
0.350 m (L) plus 1.000 × the slope term within 0.2 mm rms (with the previous frame's eye and up
axis, 7 mm), and replaying the spring from the car's pose keeps h within
0.3 mm rms (2.5 mm at worst).

**Look-at.** The camera looks at a point above the CoM:

```text
look-at height above CoM = (MaxY − CoM y) + T + c
```

T is the target offset (global or override). At rest on flat ground the
eye is H + L − T above the look-at, so the view looks down by
atan((H + L − T) / r0): about 5° for the low chase and 7° for the high
one with the disc's globals. On the oracle lap the R34's look-at stays
0.889 m above the CoM, the box top plus T. (The first draft had an extra
look-at drop δ, 0.335 m and 0.58 m, fitted parked, with L left out of
the start and the target. For a car on the band that is the same rule
with δ = L; for a car with an override it is not, because c = 0.)

**Heading spring.** θ follows the car's world heading ψ with a spring:

```text
e  = wrap(ψ − θ)
ω' = g · (K_y · e − D_y · (ω − s · ψ'))
ω  = clamp(ω + dt · ω', ±YRotMaxSpeed)
θ  = wrap(θ + dt · ω)
```

`Spring\YRotSpringK` and `Spring\YRotSpringD` give K_y and D_y (4.5 and
4.4 on the disc for both chase cameras); s is `Spring\YRotCarDampScale`
(0.67); ψ' is the car's yaw rate. ψ and θ are measured the same way round:
the eye sits behind the CoM along the heading θ, and ψ is the heading of
the car's forward axis. The damping acts on the camera's rate relative to
s times the car's: in a steady turn the heading trails the car by
D_y · (1 − s) · ψ' / K_y, about 0.33 s of the car's yaw rate. g is the
fraction of the four wheels in contact (1 all down, 0 in the air), so the
heading stops following in a jump. Measured on the oracle lap (heading
lag up to 13°): replaying this spring from the car's pose and the trace's
dt keeps θ within 0.3° to 0.44° rms (1.4° at worst); with the sign of the yaw-rate
term the other way, as the first draft had it, the replay is 21° rms off
and swings up to 49° wide in the corners.

**Side.** At rest the eye is directly behind the CoM in the world (0 to
2 mm sideways on both cars); the car's small roll shows as a 3 cm model-x
offset in the dumps.

**Clearance and car body collision (confirmed).** After placement the eye is lifted to `0.30 m` above the world
collision hit under it whenever it would be lower. For camera-vs-car-body collision, the car propagates `IsCameraCollidable` and checks it at runtime, **unconditionally using oriented bounding box (OBB) collision** when enabled; `UseBoxCameraCollision` is stored on the body but never read at runtime.

### On-car cameras (cockpit, hood, bumper)

These are fixed to the car frame: eye = anchor + offset + layer offsets,
taken to the world with the car's pose (pitch and roll included). They
share the look rule below.

**Cockpit (DriverCam).**

- Anchor: the steering wheel, `CarPartPositions` row `PartId` 9.
- Offset: (`CamCockpitOffsetX`, `Y`, `Z`) when any of the car's cockpit
  fields is non-zero; otherwise `Driver\DefaultOffsetFromSteeringWheel`
  X, Y, Z. The 69 cars whose cockpit fields are all zero use the default.
  Split screen adds the split-screen offsets, triple screen
  `Driver\TripleScreenAdditionalZOffset`. `CockpitWheelPositionOffset` and
  `CockpitWheelRotationOffset` move the drawn steering wheel, not the eye.
- FOV: `Driver\FOV`; the layers add a constant pitch (the disc's: 1.11°
  down) and, above 140 mph, more FOV.

**Hood.**

- Anchor: (0, 0.45, 0.60) m in the car frame, the same for every car (a
  car-specific vector is added to it; it was zero on both test cars).
- Offset: (0, `CamHoodHeight`, `CamHoodZ`), pitch `CamHoodPitch`; when
  all three are zero the `HoodCam\CamYOffset`, `CamZOffset` and
  `CamPitchOffset` defaults (no drivable car needs them; the 9 traffic
  models without a row would).
- The disc's layers add a constant 0.03 m down, 0.164 m forward (scaled
  by a speed curve that is 1 up to 20 mph and grows to 1.44 at 190 mph),
  and a constant 7.2° look down.
- A near-plane correction halves the near clip plane (`0.5 * CamNearClip`) when the camera's hood-pitch flag is non-zero (`probable` that non-zero `CamHoodPitch` / `CamHoodPitchOffset` enables it; both test cars have zero pitch).

**Bumper (BumperHigh).**

- Anchor: x = 0; y = `BumperHighCam\RestHeightAboveGround` above the
  ground under one wheel (the physics wheel 0: wheel centre height minus
  tyre radius, taken when the camera starts); z = the collision box front
  (`MaxZ` − `BottomCenterWheelbasePosZ`) − 0.6096 m.
- Offset: (0, 0, `CamBumperHighZ`) when that override is non-zero (no
  car on the disc), otherwise (0, 0, `BumperHighCam\CamZOffset`).
- The disc's layers add a speed-scaled look down (5.06° at rest).
- `CamBumperHighHeight` and both `CamBumperLow` fields are zero on every
  row and unused here.

### Looking around

The look stick sets a look target: back (π), left or right (±π/2), and a
look spring moves the look angle to it.

- **Chase**: the look angle adds to θ. The eye swings round the CoM at
  the same r, and the slope term follows it. Measured: look back puts the
  eye 4.83 m in front of the CoM looking back; look left puts it 4.83 m
  to the car's right looking left, look right the mirror.
- **On-car cameras**: the view turns by the look angle. When the angle
  is near π the eye moves to the collision box rear (`MinZ` −
  `BottomCenterWheelbasePosZ` + 0.6096 m), keeping its height; near
  ±π/2 it moves sideways to the box side 0.6096 m inside (x = ±(`MaxX` −
  0.6096 m)), keeping its z. Measured on the bumper camera; the cockpit
  and hood are the same rule (probable).

### Field of view

Each camera's vertical FOV is its `CameraSettings.ini` `FOV` plus the
output of its FOV layers. On the disc every camera has one speed layer
(input `SpeedMPH`, a five-point or three-point curve, scaled by its
`Param.x` in degrees, sprung): the chase cameras widen from standstill
to the full 22° at 190 mph, the hood and the bumper from 20 mph (10° and
23° at 190 mph), the cockpit only above 140 mph (8°). The horizontal FOV follows from the
aspect ratio.

The tuning `FOV` is the **full** vertical angle in degrees, not the half
angle: the camera controller's final FOV, which the projection uses, is
0.8465 rad = 48.50° for the low chase at rest, and the car draws' clip
matrices give 48.5° (the parked table under Tests). At 16:9 that is a
horizontal FOV of 2 · atan(16/9 · tan 24.25°) = 77.4°. Oracle frame
(Q45 FOV check, 2026-11-21): the R34 parked in free roam at the FR06
entry, default low chase, 1280 × 720, hidden: the body spans 427 px at
the rear bumper (pixels 428 to 855), 1/3 of the frame width.

**Chase distance at speed.** The chase distance r0 is multiplied by
sin(F) / sin(F + ΔF), F the tuning FOV (the full vertical angle, 48.5° or
58°) and ΔF the FOV layers' sum, so the camera moves in as the lens
widens: on the oracle lap at 91 mph (ΔF 11.6°) the low chase sits 4.48 m
from the R34's CoM against 5.19 m parked. Confirmed within 0.2 mm over
the lap; tan(F) / tan(F + ΔF) misses by up to 1.12 m and the half-angle
tangents by up to 0.45 m. The layers then move the eye along the car's
axes ([how they compose](#how-the-layers-compose)): the speed layers and
the acceleration layer put it 0.3 to 0.75 m farther back. That is why the
cruises below, accelerating gently at 14 to 27 mph, sat farther back than
at rest:

| Camera, car | Speed | ΔF | Distance from the CoM, rest / cruising |
| --- | --- | --- | --- |
| FollowCam, CR-X | 13.6 mph | 1.17° | 4.829 / 5.150 m |
| FollowCam, CR-X | 15.4 mph | 1.34° | 4.829 / 5.134 m |
| FollowCam, R34 | 24.0 mph | 2.35° | 5.192 / 5.635 m |
| FollowCam2, CR-X | 17.0 mph | 1.48° | 4.929 / 5.131 m |
| FollowCam2, R34 | 27.2 mph | 3.05° | 5.290 / 5.459 m |

Over the lap the final eye is 0.1 to 0.75 m behind the chase eye
(braking pulls it forward, accelerating pushes it back).

### Camera physics layers

`CameraPhysics.xml` (or `CameraPhysicsSansEffects.xml` when `Options/CameraEffects == 0`) has one element per driving camera (`FollowCam`,
`FollowCam2`, `DriverCam`, `Hood`, `BumperHigh`) holding `Layer`
elements. The camera physics manager registers **24 camera-mode slots** (`FollowCam`..`NoCarCamera`) and keeps a list of `<Layer>` records per camera, of any length (`74`/`69`/`51`/`47`/`46` total and `41`/`36`/`49`/`45`/`44` enabled in base `CameraPhysics.xml`, with active `SpeedMPH -> FOV` layers at indices `34..40`; `25`/`25`/`27`/`26`/`26` enabled in `CameraPhysicsSansEffects.xml`; `80`/`75`/`51`/`47`/`46` total in v4 `cameraphysics.xml`), with four enumerations (`InputType` `0..34`, `NoiseType` `0..4`, `CurveType` `0..4`, `OutputType` `0..14`). Each enabled layer:

1. reads an input (`InputType`, indices `0..34`): longitudinal or lateral g, speed (mph
   or a 0-1 fraction), longitudinal or lateral slip, the car's pitch in
   degrees, a constant one, one when stationary, `WorldCollision` or `CarCollision`
   pulses (injected directly into the layer pipeline on impact events), per-wheel surface bumps, the suspension's longitudinal bias,
   head tracking, an external source;
2. clamps it (`InputClampMin`/`Max`), optionally takes its derivative and
   follows its magnitude with attack and decay rates;
3. maps it through a curve (`InputToParamMapping` / `CurveType` `0..4`: constant one, linear,
   three-point or five-point, optionally mirrored for negative inputs);
4. optionally multiplies by a noise (`NoiseType` `0..4`: `Perlin`, `Simplex`, height
   grid, `Sine`, or none/constant, with frequency from its own curve, seed, and output range);
5. scales `Param.x`, `y`, `z`, `w` by the result and adds them to its
   output (`OutputType`, indices `0..14`): car-space eye offset (x right, y up, z forward,
   m), car-space or camera-space yaw, pitch, roll (degrees; yaw positive
   right, pitch positive down, roll positive tilts left), camera-space
   eye offset, FOV (degrees), a car-space or camera-space angular impulse,
   or the drawn steering wheel's angle;
6. when `Sprung`, passes the output through a spring with `SpringK` and
   `SpringDPercent`.

For a first playable engine only the layers without noise and without
collision or impulse inputs matter: the constant layers, the speed
layers, the g layers and the pitch-angle layers. The slip and bump layers
are motion effects; the noise layers are shake.

**Inputs** (measured on the oracle lap by replaying the low chase's
layers from the car's pose, below):

| `InputType` | Value |
| --- | --- |
| `SpeedMPH` | the car's speed in mph |
| `Gs_Longitudinal` | the body's acceleration along its forward axis, in g (9.81 m/s²), positive when speeding up; gravity not included |
| `Gs_Lateral` | the same along the car's right axis |
| `PitchAngleDegrees` | the car's nose-up pitch: the angle of its forward axis above the horizontal, in degrees, positive nose up |

**Curve.** The clamped input is mapped through the curve's points as a
polyline, flat beyond the first and last point; `Linear` passes the
input through; a mirrored curve is applied to |x| and takes the input's
sign. **Spring.** A sprung layer's factor x follows the curve's output f
as x'' = K · (f − x) − C · x', with K = `SpringK` and C = `SpringDPercent`
× 2√K, a fraction of critical damping, stepped implicitly each frame
(x' from x' + dt · K · (f − x) over 1 + dt · C + dt² · K, then x += dt ·
x'). The damping reading and the step are fits (probable): they replay
the lap's FOV sum within 0.009°, while explicit Euler is unstable for the
stiffest layers at 60 Hz and C = `SpringDPercent` alone misses the FOV by
0.5°.

#### How the layers compose

Per frame, after the chase rule has placed its eye and look-at:

- **Eye**: the chase eye plus the summed car-space offsets along the
  car's current axes (x right, y up, z forward).
- **Direction**: the chase eye's direction to the look-at, its pitch
  raised by the summed car-space pitch (positive looks down), not re-aimed
  at the look-at from the moved eye. The summed yaw turns it (no stock
  chase layer drives yaw outside collisions).
- **Roll**: the summed roll alone; the view never takes the car's own
  roll or pitch.
- **FOV**: the tuning FOV plus the summed FOV.

The stock low chase layers that act on a clean lap, by what they do
(values from `CameraPhysics.xml`; magnitudes measured on the R34):

| Input | Output | Effect on the lap |
| --- | --- | --- |
| speed | FOV | +11.6° at 91 mph (and the distance factor above) |
| speed | eye z (two layers) | together about 0.25 m back from 10 mph on: one peaks (0.3 m) near 15 mph and fades, the other grows with speed (0.15 m at 91 mph) |
| longitudinal g, accelerating | eye z, pitch | 0.5 m back and 1.2° up within 0.1 g |
| longitudinal g, braking | eye y, z, pitch | up to 4° down, the eye 0.05 m lower and up to 0.3 m forward |
| lateral g | roll | up to 1.2° |
| pitch above +3.5° or below −3.5° | eye y, pitch | both bands raise the eye and look down, more nose up (0.15 m, 1.5° at 6°) than nose down (0.10 m, 1.0° at −6°); nothing within ±3.5° |

The pitch layers therefore never tilt the camera toward the slope. How
far the view looks down on a hill comes from the height spring's slope
term (the eye stays 1.8 m above the road behind the car, so the camera
looks down more on a descent and less on a climb) and from the look-at
above the CoM: on the lap the view looks down 10.8° to 14.1° braking on a
5° descent and 0.1° to 3.3° over a 7° crest.

### What to change in the engine's chase camera

The M3 chase camera puts the eye 1.9 + 0.6 × length behind the car's
origin and 0.6 + 0.77 × height up, and trails the heading with a 0.2 s
time constant. For the game's cameras:

The Q45 build follows the first seven items; at speed it must also take
the corrections of Q51: the heading spring damps ω − s · ψ' (it had
ω + s · ψ'), the distance factor is sin(F) / sin(F + ΔF) of the full angle,
the slope term is limited to ±2 r and held 0.2 s, and the layers compose
as above (item 8).

1. Pivot on the CoM, not the model origin.
2. Distance: the collision box rear extent behind the CoM plus the
   radius offset plus d_base, not a multiple of the length.
3. Height: set the start correction so the eye is at the band (1.80 m or
   2.08 m) above the ground, but only for a car with no override for that
   camera (c = 0 otherwise), then spring h toward the box top plus L plus
   the slope term with the height spring; not a multiple of the height.
4. Look at the CoM plus the box top, T and c, instead of a point
   0.35 × length ahead.
5. Heading: the yaw spring above, scaled by wheel contact and limited to
   `YRotMaxSpeed`, instead of the exponential lag.
6. FOV 48.5° or 58° plus the speed layer, and the speed layer's pull-back.
7. Add the cockpit, hood and bumper cameras and the right-shoulder cycle;
   the right stick's look back and sides as above.
8. Run the speed, g and pitch layers with the curves and springs above
   and compose them into the view.

The engine's pull-in against the ground's collision can stay; the game's
own clearance rule is above.

### Gamepad rumble (`ControllerRumble.xml`)

When driving with a gamepad (and not a force-feedback wheel, which uses the wheel FFB path instead), per-frame vibration is driven by `ControllerRumble.xml` (`controllerrumble.xml` in v4 `media.zip`):

- **Dual-motor split (`confirmed`):** `ControllerRumble.xml` defines independent `(x, y)` response curves per channel for **`LeftMotor`** (low-frequency heavy rotor: road bumps, kerbs, surface bumpiness, impacts) and **`RightMotor`** (high-frequency light rotor: engine RPM, shift, sputter).
- **Per-frame vehicle channels (`confirmed`):**
  - `EngineNormRPM`: `(RPM - idle) / (limiter - idle)`.
  - Transmission value, `TireTractionFront`, `TireTractionRear`, and overall traction (load-weighted per-wheel traction values).
  - `CarToCarCollision`, `CarToWorldCollisionTime`, and a third collision pulse (cleared after reading).
  - Air friction and surface bumpiness (maximum across the four wheels of `2.0 * SurfaceType.Bumpiness.Rumble`, scaled by vehicle speed).
  - Two scripted motor-add channels, plus `OnEngineSputter`, `OnShift` (triggered on gearbox gear-change state `4`), and backfire event flags.
- **Mute and gating (`confirmed`):** gated by active driver/profile vibration setting and gameplay state; outputs `0.0` when paused or in non-gameplay UI menus. Final per-motor outputs are clamped to `[0.0, 1.0]` (`0..65535` 16-bit integer range) scaled by the user vibration/rumble setting.
- **Base vs v4 scaling and revised curves (`confirmed`):** comparing base `ControllerRumble.xml` against v4 `controllerrumble.xml`, read the active build's XML directly rather than applying a uniform multiplier to base:
  - **`<Wheel>` (`16` channels):** **0 changes** between base and v4 (completely unscaled).
  - **`<Controller>` (`35` of `45` changed attributes):** scaled by `1 / 0.6` (`~1.6667x`) relative to base.
  - **`<Controller>` (`9` attributes across `4` curves):** use revised curves (`SurfaceBumpiness.LeftMotor`, `TireTractionFront.LeftMotor` and `.RightMotor`, `TireTractionRear.LeftMotor`) rather than `1 / 0.6`.
  - **v4 file quirks:** `CarToWorldCollisionTime`'s first point was not rescaled, and one `TireTractionRear.RightMotor` value is malformed (two decimal points); read the file as it is and parse a malformed number up to its second point.

## Rates and timing

- Every rendered frame: the springs step with the frame time; the
  heading and height springs use its absolute value.
- The chase start correction c and the bumper's ground height are taken
  once when the camera starts (each cycle into it), so a camera that
  starts while the car is still settling keeps that error.
- Layer springs and attack/decay followers run every frame.

## Unknowns

| Unknown | Confidence of the current reading | What to do meanwhile |
| --- | --- | --- |
| A car with only a radius or target override | the band is skipped when any of the three overrides is non-zero (read from the start, confirmed only with the R34's height override) | c = 0 for any non-zero override |
| Parked chase look-at drop 1.5 cm over the rule (both cars, low chase) | the lap trace fits L and the look-at to 0.4 mm; parked the slope term at rest is the least certain part | as written |
| Collision box for models whose `MAXData.xml` was not checked (65 of 240 in this extraction, DLC packs) | the file is in every checked car archive | read it from the car archive; failing that, the pristine box |
| `FollowCam2` (`FollowHighCam`) XML layers & speed trace | same update and tuning keys as `FollowCam` (`L = 0.60 m`, `d_base = 3.10 m`, `FOV = 58°`); per-layer XML values inside encrypted `media/camera.zip` not verified in a speed trace | run the `FollowCam` update rule with `FollowHighCam` tuning and `FollowCam2` XML layers |
| Slope hold: the wheel count and the 0.2 s | the reset at three or more wheels and the n_y limit read from the update; on the lap two wheels for up to 0.08 s, the term kept (probable) | as written |
| Gravity in the g inputs | the lap's fits use the body's acceleration without gravity (longitudinal z within 2.5 cm, pitch 0.17°); a slope's gravity was not tested apart | leave gravity out |
| Individual `CameraPhysics.xml` `InputType 1..34` sub-branches | 24 camera-mode slots with per-camera `<Layer>` lists of any length (`74`/`69`/`51`/`47`/`46` total in base, `80`/`75`/`51`/`47`/`46` in v4), enum ranges (`InputType 0..34`, `NoiseType 0..4`, `CurveType 0..4`, `OutputType 0..14`), collision pulse injection, and `CameraEffects == 0 -> CameraPhysicsSansEffects.xml` confirmed; per-case telemetry sub-branches inside `InputType 1..34` partially unread | evaluate all enabled layers dynamically (do not cap at 24 layers per camera; active speed->FOV layers sit at indices `34..40`) from `CameraPhysics.xml` (or `CameraPhysicsSansEffects.xml`) |
| Look spring rate | the dumps were taken 1 s after the stick, fully turned | ease the look angle with a 0.1 s time constant |
| `CamHoodPitch` exact consumer coupling | `0.5 * CamNearClip` scaling confirmed when flag set; exact `CamHoodPitchOffset` -> flag coupling `probable` | apply `0.5 * CamNearClip` when `CamHoodPitch != 0` |
| Rumble global `RumbleSetting` / `RumbleScale` scalar offsets & exact summation order | `ControllerRumble.xml` motor split, channel inputs, pause/menu mute gate, and base-vs-v4 curve differences (unscaled `<Wheel>`, 35/45 changed `<Controller>` attributes at `1 / 0.6`, 9 revised attributes across 4 curves, plus 2 retail XML quirks) confirmed; exact global scalar offsets and summation order open | clamp `sum(channels) * profile_vibration_enabled * global_rumble_scale` to `[0.0, 1.0]` per motor, muting when paused or in UI menus |

## Tolerances

- At rest, each camera's eye within 5 cm of the oracle in the car frame
  (on-car cameras) or in distance from the CoM and height above the
  ground plane (chase), and its vertical FOV within 1°.
- View pitch at rest within 0.5°.
- At speed, FOV within 1° of the oracle at the same trace speed.
- Chase at speed, replayed from the oracle's car pose and dt
  (`chase-<run>.csv`): heading within 1° rms, chase eye height (h) within
  5 mm rms, distance from the CoM within 1 cm, layer sums within 3 cm and
  0.3°, final view direction within 0.5° rms and FOV within 0.1°.
- Gamepad rumble: `LeftMotor` / `RightMotor` responses match the active build's XML directly (`ControllerRumble.xml` in base; `controllerrumble.xml` in v4, where `<Wheel>` is unscaled, 35 of 45 changed `<Controller>` attributes scale by `1 / 0.6`, and 4 traction/bumpiness curves use revised values), drop to `0.0` when paused or in non-gameplay UI menus, and clamp within `[0.0, 1.0]`.

## Tests

Oracle: `tools/re/cameras.py route` on two pinned seeds, the R34 V-Spec
II (`acc9-stock`, car 445) and the Honda CR-X Si (`i895-crx-owned`, car
320), parked on the same road at (2002.9, 143.8, 960.0), a 2.7° slope
with the rear uphill; the immersive camera mod's layers set to 0. Each
camera dumped twice parked (40 frames apart, identical), then the look
directions, then a part-throttle cruise. Read with `tools/re/cameras.py
analyse` (eye from the car draws' view constants) and the camera position
constants for the bumper, whose view draws no car.

Car data used:

| | R34 | CR-X |
| --- | --- | --- |
| Collision box `MinZ` / `MaxZ` / `MaxY` / `MaxX` | −2.2040 / 2.1097 / 1.1652 / 0.8455 | −1.7524 / 1.8117 / 1.0150 / 0.8200 |
| `BottomCenterWheelbasePosZ` | 0.0004 | 0.0426 |
| CoM z (car frame), measured / from the axle rule | 0.1856 / 0.1862 | 0.2339 / 0.2334 |
| Ride height | 0.2073 | 0.2547 |
| Overrides: low chase H, R, T | 0.1375, −0.15, −0.0025 | none |
| Overrides: hood H, Z | 0.5249, 0.1762 | 0.3769, 0.0834 |
| Overrides: cockpit X, Y, Z | 0, 0.21, −0.44 | 0, 0.21, −0.49 |
| Steering wheel (`PartId` 9) | (0.3599, 0.7275, 0.2600) | (0.3502, 0.6104, 0.2849) |

Rule against oracle, parked (on-car eyes in the car frame, z forward;
chase as distance from the CoM and height above the ground plane):

| Camera | Car | Rule | Oracle | FOV rule / oracle |
| --- | --- | --- | --- | --- |
| FollowCam | R34 | 5.191 m, 1.860 m (override, no band) | 5.192 m, 1.858 m | 48.5 / 48.5 |
| FollowCam | CR-X | 4.828 m, 1.800 m | 4.829 m, 1.798 m | 48.5 / 48.5 |
| FollowCam2 | R34 | 5.291 m, 2.080 m | 5.290 m, 2.078 m | 58.0 / 58.0 |
| FollowCam2 | CR-X | 4.928 m, 2.080 m | 4.929 m, 2.078 m | 58.0 / 58.0 |
| Cockpit | R34 | (0.360, 0.938, −0.180) | (0.360, 0.938, −0.180) | 62.0 / 62.0 |
| Cockpit | CR-X | (0.350, 0.820, −0.205) | (0.350, 0.820, −0.205) | 62.0 / 62.0 |
| Hood | R34 | (0, 0.945, 0.940) | (0.000, 0.945, 0.940) | 66.0 / 66.0 |
| Hood | CR-X | (0, 0.797, 0.847) | (0.000, 0.797, 0.847) | 66.0 / 66.0 |
| Bumper | R34 | (0, 0.943, 1.450) | (0.000, 0.943, 1.450) | 53.0 / 53.0 |
| Bumper | CR-X | (0, 0.895, 1.110) | (0.000, 0.895, 1.109) | 53.0 / 53.0 |

Every eye is within 2 mm and every FOV within 0.01° (a second R34 run,
presses after the car settled, read 5.190 m and 1.858 m again for the
starting FollowCam).

A third car, the 1994 Miata (car 1110, no chase override, a box shift of
the other sign: `BottomCenterWheelbasePosZ` −0.0429), from an earlier
FollowCam dump at the same spot (`.local/mr981/parked.fh1frame`, the
camera's start time unknown): the rule gives 4.819 m from the CoM and
1.800 m above the ground plane, the dump 4.819 m and 1.818 m.

View pitch, parked: cockpit 1.11°, hood 7.20° down in the car frame
(oracle 1.11° and 7.20°). Chase, the eye-to-look-at drop at the CoM, in
the world, on the 2.7° slope: low chase 0.736 m (R34) and 0.677 m (CR-X)
by the rule against 0.723 m and 0.662 m measured, 1.5 cm over; high
chase within 2 cm on both cars. On the oracle lap the R34's target and
look-at fit the rule within 0.4 mm.

Looking, parked:

| Camera, car | Look | Rule | Oracle |
| --- | --- | --- | --- |
| Bumper, R34 | back | eye z −1.595 (box rear + 0.6096) | −1.595 |
| Bumper, R34 | right | eye x 0.236 (box side − 0.6096), z 1.450 | 0.235, 1.450 |
| FollowCam, CR-X | back | 4.83 m ahead of the CoM | 4.828 m |
| FollowCam, CR-X | left, right | 4.83 m to the right, left | 4.828 m |

FOV at speed (speed from the physics trace, which is sampled every few
frames; the FOV layers are sprung):

| Camera, car, speed | Steady layer | Oracle |
| --- | --- | --- |
| FollowCam, CR-X, 13.6 mph | +1.20° | +1.17° |
| FollowCam, CR-X, 15.4 mph | +1.36° | +1.34° |
| FollowCam, R34, 24.0 mph | +2.52° | +2.35° |
| FollowCam2, CR-X, 17.0 mph | +1.50° | +1.48° |
| FollowCam2, R34, 27.2 mph | +3.12° | +3.05° |
| Hood, CR-X, 18.0 mph | 0 | 0 |
| Hood, R34, 30.3 mph | +0.52° | +0.50° |
| Bumper, R34, 21.8 mph | +0.30° | +0.53° |
| Cockpit, both, under 30 mph | 0 | 0 |

From the player's disc:

- `CameraOverrides` gives the counts under "Per-car overrides".
- The cycle from FollowCam visits the five cameras in the table's order
  and wraps, skipping DriverCam when the car's cockpit availability flag is not `available` (`2`).
- `CameraEffects = 0` selects `CameraPhysicsSansEffects.xml`; `IsCameraCollidable` uses OBB collision; non-zero hood pitch halves `CamNearClip`; `ControllerRumble.xml` maps `LeftMotor` (bumps/impacts) and `RightMotor` (engine/shifts/sputter) and mutes in pause/menus; v4 `controllerrumble.xml` leaves `<Wheel>` (`16` channels) unscaled, scales `35` of `45` changed `<Controller>` attributes by `1 / 0.6`, revises `9` attributes across `4` curves (`SurfaceBumpiness.LeftMotor`, `TireTractionFront.{Left,Right}Motor`, `TireTractionRear.LeftMotor`), and the parser accepts the malformed `TireTractionRear.RightMotor` value.

Chase at speed (Q51), the oracle lap of SPEC-CAR-PHYSICS (stock R34 on
`m3-lap-r34`, the title's AI driving circuit track 158, 38.79 s) in the
default low chase, immersive camera layers at 0, base build, run hidden
twice with `--pinyon_shift_camera_trace=true`; `tools/re/chase.py fit`
over the lap from the start camera's blend to the finish line (1,976
kept samples, 38.56 s from first motion against the race clock's 38.77
s, 0 to 91 mph, car pitch −6.0° to +7.0°, a stop from 91 to 52 mph in 2.0
s at 0.88 g mean on a 4° to 6° descent, corners with the heading up to
13° behind the car, two wheels off for up to 0.08 s):

| Check | Result (two runs) |
| --- | --- |
| Heading spring replayed from the car's pose and dt, yaw-rate term −s · ψ' | 0.31° / 0.44° rms, 0.59° / 1.41° worst |
| The same with +s · ψ' (the first draft) | 23° / 21° rms, 52° worst |
| Height target against the box top plus the slope term | coefficient 1.000, 0.1 / 0.2 mm rms |
| Height spring replayed | 0.3 / 0.2 mm rms, 2.5 / 1.7 mm worst |
| Distance r0 · sin(F) / sin(F + ΔF) | within 0.2 mm (tan, full angle: 1.12 m off; tan, half angle: 0.45 m) |
| Layer sums replayed (speed, g, pitch layers; one run) | FOV 0.009°, eye y 7 mm, eye z 23 mm, pitch 0.16°, roll 0.14° rms |
| `PitchAngleDegrees` positive nose up, against nose down, on frames past ±3.5° | eye y 12 / 7 mm and pitch 0.16° / 0.10° rms (nose up / nose down frames), against 26 / 18 mm and 0.32° / 0.25° |
| Final eye from the chase eye plus the offsets | 13 mm rms, 28 mm worst |
| Final direction from the chase direction plus the pitch sum | 0.15° rms, 0.38° worst (re-aimed at the look-at: 0.78°) |

The engine's comparison: `shift-engine/out/oracle/chase-r34-lap.csv`, one
row per sample: t and dt (from the trace's own integration, the game's
frame time varies), the car's CoM, axes, velocity, speed and wheels in
contact, the view's eye, forward and up axes and FOV, the chase eye,
look-at, heading, its rate, h, h' and the slope hold time, and the layer
sums. dt is the car's displacement along its velocity over the
interval (within 0.05 % of the height spring's own step), t its sum;
samples a game frame repeated are dropped. Replay the car's pose through
the engine's camera with the row's dt and compare. Stretches: the stop t
= 13.2 to 15.1 s (91 to 52 mph, the view 9° to 14° down), a long corner t
= 15.6 to 19.8 s, a 7° crest t = 25.0 to 26.4 s (the view 0° to 3°
down), a climb t = 28.7 to 30.4 s. The first rows (t < 2.7 s) are the
car waiting on the grid.
