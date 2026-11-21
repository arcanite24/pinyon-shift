# Spec: car physics for the M3 drive

| | |
| --- | --- |
| Spec ID | `SPEC-CAR-PHYSICS` |
| Status | draft: parameters resolve for all 240 cars; longitudinal and lateral tyre, suspension units and anti-roll bars, inertia, the step, straight-line ABS, the braking friction scale and the gearbox and launch timing confirmed on one car; the launch-controller rule probable; low-speed steering, drag, front brake torque and the torque chain measured fits; the oracle lap for the M3 gate measured (38.78 s, two runs within 0.04 %); the tyre force's direction (across the wheel's heading) and the lap's cornering drag confirmed, the surface drag term probable (Q40, 2026-11-21); collision and surface friction in other specs |
| Written | 2026-11-20, specification role ([CLEAN_ROOM.md](../CLEAN_ROOM.md)) |
| Records | [objects findings](../../site/findings/objects.toml), group "Car dynamics"; [content findings](../../site/findings/content.toml), group "Game database" |
| Implements it | `shift-engine`, physics module (not yet) |

## What it is

This spec covers what `shift-engine` `docs/M3_DRIVE_NEEDS.md` lists as
items 4 to 7 for one car driven by the engine's own physics:

- **4. Car parameters:** which database tables and columns give a stock
  car's mass, inertia, suspension, engine, drivetrain, brakes, aero and
  steering, in which units.
- **5. Tyre model:** the force a tyre makes from its slip and load, the
  curves it reads, and how often it runs.
- **6. Assists and input shaping:** the default assists and how the pad
  reaches throttle, brake and steering.
- **7. Oracle comparison:** the trace format of
  `tools/physics-behaviour.py`, two scenarios with the oracle's numbers,
  and a drive on analytic ground that needs no world collision.

The aim is the plan's M3 gate: 0-100 km/h and a lap within 2 % of the
oracle, and a car that feels right in a play test. It is not bit-exact
physics. Where the exact form would take long to recover, the spec gives a
measured fit that is good enough for the gate, and says so.

All values come from the player's own files at run time: the game
database (`media/db/gamedb.slt`, merged with v4 and the packages as
[FORMAT-CARS](../formats/CARS.md) does), `media/physics.zip` and the
car's archive. This spec names tables, columns and keys; it quotes only
counts and scalars measured on the oracle.

Evidence comes from three places:

- the database, read-only, over the merged rows (250 `Data_Car` rows, 240
  distinct car models);
- oracle traces of a stock Nissan Skyline GT-R V-Spec II (2002, car 445,
  the "R34", seed `acc9-stock`), from `pinyon_shift_physics_oracle`
  (RI-0.5) and `pinyon_shift_physics_trace`;
- reading the translated step's data flow (what each stage reads and
  writes), recorded in the findings.

### Frames and units

- **World:** metres, y up. The car's body frame has x across the car, y
  up and z along it (the model frame of FORMAT-CARS: +z to the rear).
- **The game's body units:** the step keeps mass in units of 100 kg and
  force in units of 100 N (so a 1,560 kg car has mass 15.6), lengths in
  metres, time in seconds and angles in radians. Database columns are
  converted into these units when the car is built. An engine may work in
  SI throughout; the conversions below give SI.
- **Engine speed:** rad/s inside the step; rpm in the database and the
  trace (rpm = rad/s × 60 / 2π).

## Car parameters (item 4)

### How a stock car's rows are found

Every car row has exactly one row with `IsStock = 1` in each upgrade
table it uses. Select stock parts by `IsStock`, not by `Level`: stock
brakes, springs and anti-roll bars are level 1, other stock parts level 0.

| Key | Leads to |
| --- | --- |
| `Data_Car.Id` (the car) | `Ordinal` in `List_UpgradeCarBody`, `List_UpgradeEngine`, `List_UpgradeDrivetrain`, `List_UpgradeBrakes`, `List_UpgradeSpringDamper`, `List_UpgradeAntiSwayFront`, `List_UpgradeAntiSwayRear`, `List_UpgradeTireCompound`, `List_UpgradeRearWing`, `List_UpgradeRimSizeFront`, `List_UpgradeRimSizeRear` |
| `List_UpgradeCarBody.CarBodyID` (car × 1000) | `Data_CarBody.Id`; `CarBodyId` in `List_UpgradeCarBodyWeight`, `List_UpgradeCarBodyChassisStiffness`, `List_UpgradeCarBodyTireWidthFront`, `List_UpgradeCarBodyTireWidthRear`, `List_UpgradeCarBodyFrontBumper` (and hood, rear bumper, side skirt) |
| `List_UpgradeEngine.EngineID` | `Data_Engine`; `EngineID` in `List_UpgradeEngineCamshaft`, `List_UpgradeEngineFlywheel`, the turbo and supercharger tables and the other `List_UpgradeEngine*` tables |
| `List_UpgradeEngineCamshaft.TorqueCurveFullThrottleID` | `List_TorqueCurve.TorqueCurveID` |
| `List_UpgradeDrivetrain.DrivetrainID` | `Data_Drivetrain`; `DrivetrainID` in `List_UpgradeDrivetrainTransmission`, `…Differential`, `…Clutch`, `…Driveline` |
| `List_UpgradeSpringDamper.FrontSpringDamperPhysicsID`, `RearSpringDamperPhysicsID` | `List_SpringDamperPhysics` |
| `List_UpgradeAntiSway*.AntiSwayPhysicsID` | `List_AntiSwayPhysics` |
| `List_UpgradeTireCompound.TireCompoundID` | `List_TireCompound`, then its `FrictionMultiCurveLateralID` and `…LongitudinalID` into `List_TireFrictionMultiCurve`, then `TireFrictionCurveID0` and `…ID1` into `List_TireFrictionCurve` |
| `List_UpgradeRearWing.AeroPhysicsID`, `List_UpgradeCarBodyFrontBumper.AeroPhysicsID` | `List_AeroPhysics` |

**Count: all 240 distinct car models (and all 250 rows) resolve every
link above**, with exactly one stock row per table and every curve ID
present. 39 cars have a stock single turbo, 31 a twin turbo, 18 a
supercharger of one kind (`List_UpgradeEngineDSC`) and 1 of the other
(`List_UpgradeEngineCSC`); the rest are naturally aspirated. Drive types:
152 rear-wheel drive, 57 all-wheel drive, 31 front-wheel drive. Every
stock suspension is type 0 (independent). No car uses a CVT
(`CVTShiftTime` is −1 on every stock transmission). `Data_Motor` is
empty.

Upgrades change these values through the same tables (the non-stock
rows, `MassDiff`, `WeightDistDiff`, `DragScale` and the like). M3 needs
the stock car only.

### Mass, centre of mass and inertia

| Quantity | Table and column | Unit and rule | Evidence |
| --- | --- | --- | --- |
| Mass | `List_UpgradeCarBodyWeight.Mass` | kg, without a driver. `Data_Car.CurbWeight` holds the same in 100 kg, but the game does not take the weight from it (finding "not the car's weight in game") | body mass 15.6 for 1,560 kg; doubling `Mass` doubled the 0-100 time (#1019) |
| Front weight share | `List_UpgradeCarBodyWeight.CMBackFront` (also `Data_Car.WeightDistribution`) | fraction on the front axle | the front pair carries 57.5 % of the traced static load, the column within 1 % |
| Left-right share | `List_UpgradeCarBodyWeight.CMLeftRight` | fraction | data |
| Centre of mass height | `List_UpgradeCarBodyWeight.CMHeight` | metres above the ground at ride height | confirmed on the R34: the traced centre of mass sits 0.47 m above the contact triangles at rest (column 0.481), the hubs 0.31 to 0.32 m, so the centre of mass is 0.15 m above the hubs. The pitch arm the tyre forces act through is shorter (see scenario B, load transfer) |
| Inertia | `List_UpgradeCarBodyWeight.BlockDimX`, `BlockDimY`, `BlockDimZ` | the car's mass as a solid box of width X, height Y and length Z, in metres: I_xx = m (Y² + Z²) / 12, I_yy = m (X² + Z²) / 12, I_zz = m (X² + Y²) / 12 about the body axes | confirmed: the traced world inertia tensor, rotated into the body frame, is diagonal and equals the three box values to the printed precision |

### Suspension

Each axle has one `List_SpringDamperPhysics` row. **Its rates are per unit
of the car's mass:** the rate the step uses is the column × the car's mass.
In SI, a spring rate in N/m is `DefSpringRate` × mass in kg.

| Quantity | Column | Unit and rule | Evidence |
| --- | --- | --- | --- |
| Spring rate | `DefSpringRate` (Min and Max are the tuning range) | × mass (kg) → N/m | confirmed: front and rear rates in the trace equal the column × 15.6 within 0.01 % |
| Bump damping | `DefDampenBumpRate` | × mass → N·s/m | confirmed, same check |
| Rebound damping | `DefDampenReboundRate` | × mass → N·s/m | confirmed |
| Damper force limits | `DampenBumpClamp`, `DampenReboundClamp` | × mass → N; the damper force is clamped to them | confirmed values; the clamp is from the data flow |
| Ride height | `DefRideHeight` (also `Data_Car.FrontStockRideHeight`, `RearStockRideHeight`) | metres | the wheel's traced rest point is within 2 mm of the column |
| Travel | `MaxCompressHeight`, `MaxStretchDeltaFromRideHeight` | metres | probable from the names |
| Bump stop | `BumpstopStiffness`, `BumpstopDamping` | probably per mass like the springs | guess |
| Geometry | `StaticCamber`, `StaticToe`, `Caster` (degrees), `CamberChangeRatioCompression`, `CamberChangeRatioExpansion`, `ChassisPivotX`, `TirePivotX`, `SteerRotAxisTireOffsetX` | | names only; not needed on flat ground |
| Anti-roll bar | `List_AntiSwayPhysics.DefSwaybarStiffness` (`SwaybarDamping` not checked) | × mass (kg) → N/m. The force is the rate × the difference of the two wheels' compression, added to the more compressed wheel's load and taken from the other's | confirmed: over the oracle lap's first corner the traced bar force over the travel difference is 143.9 front and 96.0 rear (100 N/m), against 9.2352 × 15.6 = 144.1 and 6.1568 × 15.6 = 96.05 |

**The Mini 1566's ride (Q55).** Nothing lifts or stiffens the
`EXHIBITION_FEST_003` Minis: the event has `UpgradeAI` 0, and the AI
upgrade touches only mass, torque and friction anyway. They use the
stock row (`List_UpgradeSpringDamper` level 0, `IsStock` 1, physics rows
1566000 front and 1566100 rear): ride height 0.1703 m both axles (min =
max, not adjustable), `MaxCompressHeight` 0.0852 m, spring 39.808 front
and 22.392 rear, bump 3.1408 / 1.7667, rebound 4.7112 / 2.6501, bump
stop 200 and damping 2.0, all per kg of the car's mass. At the traced
606 kg that is 24.1 and 13.6 kN/m per wheel against static loads of
1.75 and 1.23 kN; the bump stop is 121 kN/m. Because every rate scales
with the mass, a heavier or lighter car sags the same. The upgraded
rows are lower and stiffer (level 3: 0.1277 m, springs 94.9 and 86.2),
and the AI does not use them. The 606 kg is the stock car (the stock
body row's `Mass` is 624.5 kg, `CMBackFront` 0.5875, `CMHeight`
0.4691), not an upgrade. The traces have no suspension travel, so
whether the oracle Minis touch the bump stops at the 2,700 m dip is not
measured.

The spring force is the rate × the compression from the rest point, and
the damper force the bump or rebound rate (by the sign of the suspension
velocity) × that velocity, clamped. Both act along the suspension at each
wheel; the step sums them with the anti-roll force into the wheel's
normal load. At rest the four normal loads sum to the car's weight (152.8
for 15.6 × 9.8, in 100 N).

### Engine

| Quantity | Table and column | Unit and rule |
| --- | --- | --- |
| Full-throttle torque curve | `List_TorqueCurve` row `TorqueCurveFullThrottleID`: `TorqueScale` × `v0`…`v(NumTorqueValues−1)` | N·m. Sample i is at i × `TorqueCurveMaxRPM` / (`NumTorqueValues` − 1) rpm; interpolate linearly. The samples are normalised to 1.0 at their peak, and the last sample is a negative sentinel, not torque |
| Closed-throttle torque | `List_TorqueCurve.ZeroThrottleTorqueScale` | N·m of engine braking, probable |
| Rev limit | `List_UpgradeEngineCamshaft.RedlineRPM` | rpm. The traced limiter (the clamp of engine speed) sits about 1.0 × the redline column; the dashboard's shift light at 0.9 × |
| Idle and stall | `List_UpgradeEngineCamshaft.StallRPM` | rpm; the traced idle sits 0 to 100 rpm below the column |
| Engine inertia | `Data_Engine.MomentInertia` + `List_UpgradeEngineFlywheel.MomentInertia` | kg·m²; the oracle behaves as 0.71 × this sum (see "Engine inertia and free rev" below) |
| Boost | stock `List_UpgradeEngineTurboSingle`/`Twin` (`MinScale`, `MaxScale`, `PowerMinScale`, `PowerMaxScale`, `RobScale`, `TorqueDropOff*`) or `List_UpgradeEngineDSC`/`CSC` (`ZeroRPMScale`, `RedlineRPMScale`) | multipliers on the curve; see the torque chain below |
| Wheel share | `Data_Car.GameTorqueScale` | multiplier |

**The torque chain is a measured fit, not decoded.** On the R34 (stock twin turbo) the
engine-side torque rebuilt from the trace (the four tyres' F_x × the
rolling radius, through gear × final drive, plus the wheel, gearbox and
engine inertias times their angular accelerations) equals
`TorqueScale` × curve(rpm) × k with **k = 1.00 ± 0.02** over first and
second gear between 4,900 and 7,600 rpm at full throttle, in two runs. So
on this car the boost multiplier and `GameTorqueScale` together come to
about 1. Build the engine torque as `TorqueScale` × curve(rpm) × the stock
boost row's multiplier × `GameTorqueScale`. If that product is not near 1
on the R34, use k = 1 for M3 (that is what the gate was measured with) and
leave the split open. Confidence: the net torque is confirmed on one car;
the split between boost and `GameTorqueScale` is open. The torque reaches
the axles through gear × final drive, and an all-wheel-drive car splits it
by `RearToqueSplit`.

**Engine inertia and free rev (measured fit).** With the clutch fully
open (standing start, gear change, rev-match) the engine's angular
acceleration is `TorqueScale` × load / J with **J = 0.145** on the R34:
the median of every open-clutch step with positive load is 0.1445 to
0.1461 in four runs, flat from 1,600 to 4,900 rpm and the same in the
start, gear-change and rev-match states. That is about 19,000 rpm/s per
unit of load. Here load is the engine's own load value, which with the
throttle held at 1 from rest reads 0.30 × curve(rpm) at 0.1 s, 0.58 at
0.2 s, 0.62 at 0.3 s, 0.68 at 0.4 s and 0.83 at 0.5 s (boost building,
probable); an engine that applies the full curve at once revs too fast.
On closed-throttle steps (negative load) the same J gives an engine
braking torque of 93.8 N·m × |load|, which is 0.71 ×
`ZeroThrottleTorqueScale` (132.8). The engine alone (0.0957) is far
below 0.145, so the flywheel counts with the clutch open; the measured
J is 0.71 × (engine + flywheel), and the same 0.71 appears on the
closed-throttle torque and (as 0.72) on the clutch capacity. So the
oracle's engine is equivalent to the rows' inertia and torques with
every engine-side torque scaled by 0.71, or the drive torques as above
with J = 0.145; the source of the factor is not decoded. In gear the
torque chain above is unchanged (k = 1.00), because there the engine's
inertia term is small.

**All-wheel drive.** The clutch output speed is the axle speeds
weighted by the split: (1 − `RearToqueSplit`) × front + `RearToqueSplit`
× rear, each axle the mean of its wheels × gear × final drive
(0.3 front, 0.7 rear on the R34, matching to about 1 rpm in the
clutch-open steps of a stop). So the centre differential behaves as an
open planetary that gives the rear 70 % of the driveline torque under
drive and under braking alike. The R34's `…LimitedSlipTorqueDecel`
columns (centre, front and rear) are 0: no locking under braking.

### Drivetrain

| Quantity | Table and column | Unit and rule |
| --- | --- | --- |
| Layout | `Data_Drivetrain.DrivetypeID` (also `Data_Car.DriveTypeID`) | 1 FWD, 2 RWD, 3 AWD (`List_DriveType`) |
| Gear ratios | `List_UpgradeDrivetrainTransmission.GearRatio0`…`GearRatio8`, `NumGears` | `GearRatio0` is reverse (negative); `NumGears` counts reverse, so a 6-speed has 7; unused gears hold −1 |
| Final drive | `…Transmission.FinalDriveRatio` | |
| Shift time | `…Transmission.GearShiftTime` | seconds |
| Gearbox and driveline inertia | `…Transmission.MomentInertia`, `List_UpgradeDrivetrainDriveline.MomentInertia` | kg·m² |
| Clutch | `List_UpgradeDrivetrainClutch.ClutchMaxTorque` (N·m), `ClutchInTime`, `ClutchOutTime` (s) | |
| Differentials | `List_UpgradeDrivetrainDifferential`: `Front`/`Rear`/`CenterLimitedSlipTorqueAccel` and `…Decel` (N·m of locking torque), `…RelVelClamp`, `…AccelDefInputTorque`, `RearToqueSplit` (sic; AWD share to the rear) | limited-slip torques probable from the names. The AWD split is confirmed: the R34's rear tyres made 67 % of the traced drive force, within 3 points of the column |
| Wheel inertia | `List_TireCompound.MomentInertia` | kg·m² per wheel (one value on every compound) |

### Clutch and gearbox states

The clutch value c runs from 1 (open) to 0 (locked). The transmitted
torque, fitted over the whole launch state of the accel run together
with the engine inertia (see "Engine inertia and free rev"), is
(1 − c) × `ClutchMaxTorque` × 0.72, with J = 0.145 and the engine
torque `TorqueScale` × load (rms 10 N·m over 63 steps; measured fit).
An earlier fit gave 0.78 because it used J = 0.2035. The gearbox is a small state machine,
and each state sets how c moves:

| State | What it does | Clutch rate |
| --- | --- | --- |
| Open | standing start, or reverse just selected | c = 1 |
| Launch | slips the clutch to hold the engine at a falling target (below) | servo |
| Engaged | normal driving | c falls to 0 at 1/`ClutchOutTime` if not already 0 |
| Clutch in | a shift was requested; the throttle is closed | c rises at 1/`ClutchInTime` |
| Gear change | the gear number changes at the end | c = 1 for `GearShiftTime` |
| Rev-match | the engine is driven towards the new gear's speed | c = 1, about 0.05 s |
| Clutch out | power comes back | c falls at 1/`ClutchOutTime` |

In the rev-match and clutch-out states the throttle the engine sees is
the blend of the driver's throttle and the gearbox's own request by c,
so power returns as the clutch closes.

**Launch.** From open, the box enters the launch state when the throttle
is above 0.1, the brake below 0.1, the clutch output speed (driven-wheel
speed × gear × final drive) at most 700 rpm and the engine speed above
lerp(S₀, `StartRPM`, throttle), where S₀ = idle + 0.2 × (`StartRPM` −
idle) and idle is `StallRPM`. Rolling faster than 700 rpm at the clutch
it goes to rev-match instead. In the launch state, with τ = the time in
the state over 1.5 s (clamped to 1), the engine target is
lerp(L, H, throttle), with

- H = lerp(`StartRPM` + 0.2 × (`RedlineRPM` − `StartRPM`),
  idle + 0.3 × (`StartRPM` − idle), τ): 5,485 falling to 2,017 rpm on
  the R34;
- L = lerp(idle + 0.2 × (`StartRPM` − idle), idle + 0.01 × (`StartRPM` −
  idle), τ).

The clutch rate is 53 × (target − (ω + 0.04 s × dω/dt)) / `RedlineRPM`
per second (ω the engine speed in rpm, dω/dt its rate), so c opens when
the engine is below the target and closes when it is above. The launch
ends, into clutch out, when the clutch output speed passes the target
and the mean |normalised slip| of the driven wheels is under 0.7; a
brake above 0.1 returns it to open. Confidence: the rule and constants
from the data flow, probable; the timing below confirmed on one car in
three runs.

Measured on the R34 at full throttle (scenario A, sim time from the
throttle onset):

| t (s) | km/h | State | c | Engine rpm | Clutch output rpm | Rear slip | Front slip |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 0.0 | 0.0 | open | 1.00 | 791 | 0 | 0.00 | 0.00 |
| 0.3 | 0.4 | open | 1.00 | 2,395 | 44 | 0 | 0 |
| 0.5 | 0.6 | open | 1.00 | 4,857 | 71 | 0 | 0 |
| 0.6 | 2.1 | launch | 0.65 | 5,874 | 353 | 0.21 | 0.13 |
| 0.7 | 5.7 | launch | 0.43 | 5,334 | 929 | 0.73 | 0.22 |
| 0.9 | 12.7 | launch | 0.58 | 4,623 | 1,525 | 0.32 | 0.11 |
| 1.1 | 19.2 | launch | 0.53 | 4,203 | 2,291 | 0.45 | 0.13 |
| 1.3 | 25.8 | launch | 0.56 | 3,726 | 3,018 | 0.39 | 0.12 |
| 1.4 | 28.9 | launch | 0.54 | 3,562 | 3,320 | 0.29 | 0.09 |
| 1.5 | 31.1 | clutch out | 0.25 | 3,535 | 3,530 | 0.23 | 0.12 |
| 1.6 | 33.1 | engaged | 0 | 3,776 | 3,776 | 0.22 | 0.06 |
| 2.0 | 42.6 | engaged | 0 | 4,867 | 4,867 | 0.23 | 0.07 |
| 2.5 | 54.0 | engaged | 0 | 6,146 | 6,146 | 0.20 | 0.06 |
| 3.0 | 64.4 | engaged | 0 | 7,276 | 7,276 | 0.16 | 0.06 |

(Slip is the mean normalised slip ratio of the axle.) The clutch stays
fully open for 0.5 s while the engine revs to `StartRPM`; the car only
creeps on the grade. The launch then holds the engine 80 to 100 rpm above
the falling target with c between 0.43 and 0.58, the rears slipping at
0.2 to 0.47 (peaks of 0.72 and 0.86 on single wheels near 0.7 s). At
about 1.42 s and 29.6 km/h the clutch output speed passes the target
(3,394 against 3,364 rpm) and the clutch closes over `ClutchOutTime`, locked
by 1.58 s at 32.7 km/h. The engine's effective throttle (its load over
the curve) is 0.3 at 0.1 s, 0.6 at 0.2 to 0.3 s, 0.83 at 0.5 s and 1 by
0.9 s, which looks like boost build-up (probable).

**Up-shift.** The automatic box requests a shift (engaged to clutch
in) when the engine passes about 0.945 × `RedlineRPM`. On the R34
(`RedlineRPM` 8,000) the body traces of four runs (the lap run and
three straight-line runs) put 13 of 14 requests at 7,560 to 7,600 rpm
in first and second and 7,615 to 7,620 rpm in third; why third asks
about 40 rpm later is open. The 14th, 7,457 rpm in second, came as the
car left the asphalt in scenario A's run. Earlier text gave 7,680 rpm, which no
body trace shows. Whether a lift or the brake blocks or withdraws a
request is not established: two requests on the lap read a gas word of
0, but those may be the cleared control words of "Files and format", and
under braking the engine falls away from the threshold, so the case
does not arise. On the R34 (three runs, within 0.02 s): request at
3.20 s (68.5 km/h, 7,573 rpm); clutch in for 0.17 s with the throttle
closed, so the engine brakes (this is the power cut); gear change for
0.18 s, the gear number changing at its end, 3.55 s, which is the time
scenario A quotes; rev-match 0.05 s; clutch out 0.30 s, locked at
3.91 s, full power again by about 4.0 s.

**Braking.** The clutch stays locked under the brake; the box shifts
down and, near the stop, into reverse.

**Down-shift under braking.** With the brake on, the box requests the
next lower gear when the clutch output speed times the ratio step
(lower gear ratio over current) falls to about 6,400 rpm: the speed the
engine would turn in the lower gear. Measured on the R34: 6,310 to
6,525 rpm over eight braking downshifts in the lap run (the race lap and the AI's flying laps after it; 3→2 and 4→3, brake
0.14 to 0.48), 6,420 rpm on a 0.37 pad brake (2→1), and 5,560 rpm on a
full press, where the locking fronts pull the clutch output speed down
faster than a step, which does not explain the whole 840 rpm gap (open).
6,400 is both 0.8 × `RedlineRPM` and
`FullThrottleShiftDownSafetyScale` (0.85) × the up-shift speed; one car
cannot tell the two apart (probable). Every braking downshift in the
traces had the brake above 0.04 at the request; a downshift with the gas
held is a separate case (one was seen off the asphalt at full throttle,
3→2 at 3,766 rpm, rule open). On the lap the AI's first stop runs so:

| t (s) | Event | Speed | Engine | Brake |
| --- | --- | --- | --- | --- |
| 10.55 | gas lifts, third gear | 40.5 m/s | 7,142 rpm (peak) | 0 |
| 10.70 to 11.30 | braking in third, clutch locked | 40.6 → 31.9 m/s | 6,970 → 4,970 rpm | 0.21 → 0.45 → 0.40 |
| 11.71 | 3→2 requested | 28.6 m/s | 4,507 rpm (6,313 in second) | 0.35 |
| 12.05 | gear becomes 2 | 24.9 m/s | 3,748 rpm | 0.24 |

Third never reaches the up-shift threshold in this zone, so an engine
that shifts 3→4 there has the threshold too low.

The rest of the stop:

- On the R34 the 2→1 downshift starts 0.18 s after the press (75 km/h,
  3,570 rpm) and runs the same states as an up-shift: the gear becomes
  1 at +0.50 s (59.8 km/h), the rev-match blips the engine to about
  5,500 rpm, and the clutch is locked again at +1.02 s (36.7 km/h).
- With the brake held and the speed below
  `PhysicsSettings.ini` `MaxForwardVelShiftReverseMPH` (15 mph,
  24.1 km/h), the box selects reverse (clutch open), and the pedals swap:
  the brake pedal becomes the reverse throttle and the wheel brakes
  release. On the R34 this came at 22.8 and 23.0 km/h in the two stops,
  1.31 to 1.36 s after the press. The car then coasts for about 0.39 s
  while the engine revs, a reverse launch spins the rears backwards, and
  the clutch locks near 4 km/h, which stops the car 2.57 to 2.65 s after
  the press.

### Brakes

| Quantity | Column of `List_UpgradeBrakes` | Unit and rule |
| --- | --- | --- |
| Brake torque | `BrakeTorqueSlider` with `FrontBrakeSize`, `RearBrakeSize` (inches), `…CaliperPistons`, `…BrakeTypeID` and `GameFrictionScaleBraking` | the formula is not decoded. Measured fit: at full press each front wheel takes about 3,500 to 4,000 N·m (3,100 to 4,200 over eleven steps in two stops; the wheel's own inertia × its deceleration plus the tyre's F_x × the radius). Each wheel carries a brake torque value, constant through both stops: the rears' is 0.41 × the fronts' on the R34 (both sliders at 0.5, both brakes 11 in, four pistons front and two rear), so take the rear as 0.41 × the front for M3 (measured on one car; the bias rule is open). By the wheel balance on fully braked steps with the clutch open, the front takes 3,900 N·m (median 3,880 to 3,970 in two stops, quartiles 3,670 to 4,280) and the rear 1,750 N·m (quartiles 1,710 to 1,770), so in N·m the rear is 0.45 × the front; prefer these two numbers to the field ratio. The torque is far above the grip limit: the fronts pass the ABS release point within 0.09 s of the press, so the stop is set by the ABS cycle and the tyre curve past its peak (scenario B), and a few percent of brake torque hardly changes it. Below a full press the pad's torque follows the brake input curve (see "Throttle, brake and steering from the pad"); the AI's is linear and 1.57 times higher per unit of brake (see "What the AI's controls mean"). A held partial press calibrates one unit of the wheels' brake torque value at about 1,200 N·m on both axles (full press then 4,390 and 1,790 N·m); the 3,900 and 1,750 above are the full-press stop's fit, where the tyre sets the stop and the balance reads low. Use 1,200 N·m per unit wherever the brake is partial |
| Braking friction | `List_TireCompound.TorqueFreeLongFrictionScaleBrake` × `GameFrictionScaleBraking` | the tyre's longitudinal friction scale on a wheel whose applied torque slows it (brake, or engine braking through the driveline): 1.8 × 1.0025 = 1.805 on the R34, against the speed-blended `…Accel0`/`…Accel1` scale (1.25 to 1.15) when the wheel is driven or free. The tyre's F_x already includes the scale, and its torque on the wheel is F_x × the rolling radius with no further factor. Confirmed on one car |
| Bias | `BrakeBiasSlider` and `PhysicsSettings.ini` `BrakeBiasOffsetRear` | fraction |
| Handbrake | `BiasHandbrake` | probable: handbrake strength |
| ABS | `ReleasePointABS`, `DurationABS`, `ReleasePointABSFrontNoSteer`, `…FrontFullSteer`, `…RearNoSteer`, `…RearFullSteer` | see Assists |

### Aerodynamics

| Quantity | Column | Unit and rule |
| --- | --- | --- |
| Drag | `Data_Car.BodyAeroLongitudinalDrag`, × `Data_Car.GameDragScale` and each fitted part's `DragScale` | probable: F = `BodyAeroLongitudinalDrag` × `GameDragScale` × v², unit factor open. The traced resistance at full throttle (tyre force minus mass × acceleration, corrected for the grade) fits c₀ + c₂·v² with c₂ ≈ 0.21 N/(m/s)² and c₀ ≈ 240 N between 19 and 29 m/s, ±60 N of noise. Two readings of the column fit within that noise: the drag force in N at 100 km/h, or the coefficient × 1,000. Use the fit for M3: below 100 km/h resistance is under 4 % of the drive force |
| Lift and downforce | `Data_Car.BodyAeroForwardDownforceFront`, `…Rear`, `BodyAeroAngleZeroDownforce`; wing and bumper `List_AeroPhysics` (`Drag0`/`1`, `Downforce0`/`1`, `DefaultTuneSlider`) | probable: force per speed squared at each axle; the R34's stock wing and bumper rows have zero drag and downforce |
| Side and vertical drag | `BodyAeroLateralDragFront`, `…Rear`, `BodyAeroVerticalDrag` | probable from the names; damping of sideways and vertical motion |
| High-speed drag | `PhysicsSettings.ini` `HighSpeedDragSpeed0MetersSec`, `…Speed1MetersSec`, `HighSpeedDragScale0`, `…Scale1` | a drag multiplier ramped between two speeds (not reached by a stock car) |

### Steering

| Quantity | Column of `Data_Car` | Unit and rule |
| --- | --- | --- |
| Lock | `SteerMaxAngle`; `SteerMaxAngleFiltered` | degrees at the road wheels; the filtered lock is the one the default (assisted) steering uses, probable |
| Steering rates | `SteerMaxAngVelTurning`, `SteerMaxAngVelStraighten`, `SteerAngVelCountersteer`, `SteerAngVelDynFindPeak`, `SteerAccelTimeToMaxRate` | degrees per second, seconds |
| Speed sensitivity | `SteerSpeedSensitiveMaxGees`, `…MinMaxAngle`, `…SlowSpeed`, `…FastSpeed`, `…FastRateScale` | see Assists |
| Rear grip fix | `FixListingRearFricScale`, `FixListingNormSlip0`/`1`, `FixListingSteerAngle0`/`1` | a rear lateral-grip multiplier, see the tyre model |
| Ratio | none | the game steers the road wheels directly; there is no steering-wheel ratio column |

### Files in the car's archive

`media/cars/<MediaName>.zip` holds `physicsdefinition.bin` (2,400 bytes on
the R34) and `Physics/MAXData.xml`. `MAXData.xml` holds the wheelbase,
track and ride heights (the same as `Data_CarBody`) and the collision
bounding box and spheres; `physicsdefinition.bin` holds the same kind of
sphere list in binary. They describe the car's collision shape, not its
dynamics, and the M3 drive on flat ground does not need them. Their
layout is open (the collision spec).

### Global settings

`media/physics.zip` member `PhysicsSettings.ini` holds the game-wide
tunables as `Section\Key value` lines. The ones this spec uses are named
where they apply. `CarPhysicsUpdateHz` is the substep rate (below).
`CarGravityScale`, `AirbornGravityScale` and `PerTireOffGroundGravityScale`
scale gravity on the car (on the ground, in the air, and per wheel off the
ground).

## Tyre model (item 5)

### Inputs and outputs

Per wheel in contact, once per substep:

| Input | Meaning |
| --- | --- |
| Load N | the wheel's normal load from the suspension (force) |
| Contact velocities | the ground's velocity at the contact patch along the wheel's heading (v_x) and across it (v_y), and the slip velocity: the wheel's surface speed ω·r − v_x |
| Surface | the surface index under the wheel (the surface spec's table) |
| Wheel | which axle (front or rear) and the car's scales below |

The outputs are the longitudinal and lateral forces at the contact patch,
an aligning torque, and the wheel's slip state (which the ABS, traction
control and the HUD read).

### Slips

- **Slip ratio** σ = |ω·r − v_x| / max(|v_x|, v_min), with a small v_min
  floor at standstill.
- **Slip angle** α = atan2(|v_y|, |v_x|), where v is the velocity of the
  body at the wheel's contact point (the body velocity plus the angular
  velocity × the arm), v_x its part along the wheel's forward axis and
  v_y its part across it in the contact plane. The forward axis is the
  road wheel's: it includes the steer angle and the inner wheel's extra
  lock, and no toe (the fronts read 41.85° × steer within 0.06°, the
  rears 0°). The code works in radians; the curve axis below is in
  degrees. Rebuilt this way from the body state, the angle matches the
  tyre's own within 0.02° to 0.1° (median) on all four wheels. Below
  about 1 m/s the angle is blended towards a linear term in v_y, and at a
  near standstill it is that linear term only, so the force fades
  smoothly instead of jumping.
- **Normalised slips:** s_x = σ / σ_peak(N) and s_y = α / α_peak(N), so
  1 is the peak of each curve.
- **Combined slip:** s = max(√(s_x² + s_y²), 10⁻⁴). This is a friction
  circle in normalised slip.

Signs follow the velocities; the forces oppose the slip.

### Curves and where they live

The longitudinal and the lateral curve each come from one
`List_TireFrictionMultiCurve` row (the compound's
`FrictionMultiCurveLongitudinalID` and `FrictionMultiCurveLateralID`):

- `TireFrictionCurveID0` is the curve at the light load `MinLoadCurve`,
  `TireFrictionCurveID1` the curve at the heavy load `MaxLoadCurve`. The
  loads are in kilograms-force (the same pair on every row: 10.2 and
  1,019.7 kgf, which is 100 N and 10 kN). Between them the curves are
  blended linearly by load in kgf, and outside they hold the end curve.
  The force itself takes the unclamped load (the outer front reached
  11.9 kN in the lap's first corner); `LoadClamp` (5,000 kgf) is out of
  reach.
- Each curve's values are multiplied by its row's
  `List_TireFrictionCurve.FrictionScale` (on the R34's lateral row 1.09
  for the light-load curve and 0.86 for the heavy one, so grip falls with
  load; longitudinal 1.14 and 0.98), and the blended value by a tyre-width
  scale: `List_TireCompound.TireFricScale0` at `TireFricWidth0` to
  `TireFricScale1` at `TireFricWidth1`, linear in the tyre's width in mm
  (`Data_Car.FrontTireWidthMM`, `RearTireWidthMM`), clamped, probable.
  On the R34 (245 mm, 0.8625 at 150 to 1.2 at 650) it is 0.9266.
- A `List_TireFrictionCurve` row is `NumCurveValues` (100) friction values
  `v0`…`v99` at evenly spaced slips from 0 to `MaxSlip`: slip ratio for the
  longitudinal curve, slip angle in degrees for the lateral one. The values rise from 0 to a peak of 1.0 and fall off past it.
- **Peak slip:** the slip of a curve's largest sample, blended by load
  like the values, and scaled by the sidewall factor below. This gives
  σ_peak(N) and α_peak(N).
- **Sidewall factor:** the sidewall height h = tyre width × aspect / 100
  (from `Data_Car.FrontTireWidthMM`, `FrontTireAspect` and the rear pair)
  maps through `PhysicsSettings.ini` `SidewallScalePeakSA`
  (`TireSidewall0`, `TireSidewall1` in metres to
  `TireSidewallScalePeakSASR0`, `…SASR1`), clamped at the ends. The factor
  scales the peak slips and the curve's slip axis together, so a taller
  sidewall stretches the whole curve. The lateral peak is then clamped to
  `TireClampHeavyPeakSALow`, `…High` (degrees), probable.

### Force

```text
mu_x = curve_x( s · σ_peak(N), N )      the longitudinal curve at the combined slip
mu_y = curve_y( s · α_peak(N), N )      the lateral curve at the combined slip

F_x = mu_x · (s_x / s) · N · k_x        each direction takes its share of the circle
F_y = mu_y · (s_y / s) · N · k_y
```

curve(x, N) reads both load curves at slip x (on the stretched slip axis),
each times its `FrictionScale`, blends them by load and multiplies by the
width scale (see "Curves and where they live"). N is the wheel's whole
normal load: spring, damper and anti-roll bar. The scales are products:

| Scale | Longitudinal k_x | Lateral k_y |
| --- | --- | --- |
| Surface friction | the surface's `FrictionScale` (1 on asphalt, 0.95 on dirt) | same |
| Body | `List_UpgradeCarBodyChassisStiffness.FrontLongFrictionScale` / `RearLongFrictionScale` | `…FrontLatFrictionScale` / `RearLatFrictionScale` (0.985 and 0.9925 on the R34) |
| Compound | under drive, `List_TireCompound.TorqueFreeLongFrictionScaleAccel0` at `…AccelSpeed0` m/s to `…Accel1` at `…AccelSpeed1`, clamped (the trace reads 1.15 above 15 m/s); on a wheel whose torque slows it, `TorqueFreeLongFrictionScaleBrake` × `GameFrictionScaleBraking` (see Brakes) | `List_TireCompound.TorqueFreeLatFrictionScale` (1.8 on the R34's compound), confirmed. The tyre reads one value for the car and checks that the four wheels agree |
| Off-road | none: the code's 1 + `OffRoadness` × a constant has the constant 0 | none |
| Rear | the surface's `RearGripMultiplier` (1 on asphalt, 0.93 on dirt) on the rear wheels | the same, and on the rear wheels the `Data_Car.FixListing*` multiplier below |
| Handbrake | the surface's `HandbrakeGripMultiplier` on the rear wheels while the handbrake is held | same |
| AI grip | a factor on both forces written by the AI controller; on the oracle lap only its dirt term was non-zero (rule in "What the AI's controls mean") | 1 (probable: every writer is AI controller code) |
| Misc | a constant near 1 (1.01 on the R34; the source is not identified) | same |

**Rear-grip fix.** On each rear wheel the lateral force is multiplied by
g + d × (1 − g). g is `FixListingRearFricScale` (1.35 on the R34) while
the normalised slip angle |s_y| is at most `FixListingNormSlip0` (0.5),
falls linearly to 1 at `FixListingNormSlip1` (1.0) and is 1 beyond. d is
0 while the absolute road-wheel steer angle is at most
`FixListingSteerAngle0` (0.5°), rises linearly to 1 at
`FixListingSteerAngle1` (1.0°) and is 1 beyond. So a rear tyre at a small
slip angle has 35 % more lateral grip while the front wheels point within
0.5° of straight, and none of it once they are turned past 1°. Confirmed:
with it, near-straight rear wheels rebuild within 2 % on 99 % of 3,325
lap samples and 329 no-AI samples.

**Off-road surfaces.** A surface with `OffRoadness` moves the lateral
peak slip towards its `OffRoadDryPeakSA` (degrees, not stretched by the
sidewall): α_peak = α_peak,road + `OffRoadness` × (`OffRoadDryPeakSA` −
α_peak,road), 18° on dirt (`OffRoadness` 1). The normalised angle s_y and
the combined slip use that peak, but the curve is still read at
s × α_peak,road. So on dirt the same slip angle gives a smaller s and less
force; with `FrictionScale` and `RearGripMultiplier` that is the whole
dirt rule for the lateral force (confirmed on the lap's dirt samples). The
surface's `MinimumArcadeGripValue` (0.3 on dirt) blends the tyre towards a
second, arcade curve, which on the R34 gives the same values; the
longitudinal peak's dirt rule was not checked. The surface table itself is
the surface spec's.

**A rear tyre on dirt** (Q40, 2026-11-21). No separate off-road curve acts
on the R34 (the arcade blend gives the same values): its rear on dirt is its asphalt curve, read with the rule
above and scaled by the surface. With OffRoadness 1, OffRoadDryPeakSA 18°,
FrictionScale 0.95 and RearGripMultiplier 0.93:

```text
asphalt:  s_y = α / α_peak,road(N)      μ_y = curve(α, N)
dirt:     s_y = α / 18°                 μ_y = curve(α · α_peak,road(N) / 18°, N) × 0.95 × 0.93
F_y = μ_y · (s_y / s) · N · (the other scales of "Force", the AI's grip factor included)
```

So on dirt the slip axis is stretched by 18° / α_peak,road (2.0 to 2.4 on
the R34's rear), the peak moves to about 18°, and the peak force falls by
0.88. α_peak,road is the load-blended, sidewall-stretched peak (7.6° to
8.8° on the R34's rear). Rear F_y / N with every scale of "Force" except
the AI factor and the rear-grip fix (off once the fronts are turned past
1°), from the compound-5 curves:

| Load | Surface | Peak F_y / N | at α | F_y / N at 1.5° | 2° | 3° | 5° | 9° | 17° |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 2.0 kN | asphalt | 1.75 | 8.8° | 0.78 | 0.97 | 1.26 | 1.61 | 1.74 | 1.68 |
| 2.0 kN | dirt | 1.54 | 16.5° | 0.43 | 0.54 | 0.73 | 1.04 | 1.40 | 1.54 |
| 5.0 kN | asphalt | 1.63 | 8.2° | 0.80 | 0.98 | 1.24 | 1.53 | 1.62 | 1.53 |
| 5.0 kN | dirt | 1.44 | 16.7° | 0.42 | 0.52 | 0.70 | 0.99 | 1.31 | 1.44 |
| 6.5 kN | asphalt | 1.57 | 7.6° | 0.81 | 0.98 | 1.23 | 1.50 | 1.56 | 1.45 |
| 6.5 kN | dirt | 1.39 | 16.1° | 0.42 | 0.51 | 0.69 | 0.96 | 1.26 | 1.39 |

At the slips of a fast corner (2° to 3°) a rear on dirt gives about 0.55
of the asphalt force. The same law, fed the first corner's traced slips
and loads, gives the traced per-wheel F_y within 1 % on the outer wheels
and 8 to 10 % high on the inner ones, with the traced s_y to three digits.
The surface's `VelDepFriction` lateral term (0.35 on dirt, "Surface drag")
is not in these numbers; its size on dirt is open.

The **AI's grip factor** (rear 1 + 0.55 k, "What the AI's controls mean")
then multiplies all four wheels, the ones on asphalt too, whenever any
wheel is on dirt. It is the car's own state: k follows its own surfaces,
speed, yaw rate and time on dirt, so a car on another line than the
oracle's gets another factor. Rear slip needed in a steady corner on the
R34 (rear axle force m · a_lat · a / L; load transfer of "Load transfer
in the corner"; slips past the peak shown as none):

| a_lat | Both rears on asphalt | Outer rear on dirt | Both rears on dirt |
| --- | --- | --- | --- |
| 12 m/s², factor 1 | 2.9° | 5.7° | 7.2° |
| 13.5 m/s², factor 1 | 3.7° | 8.1° | 10.0° |
| 13.5 m/s², factor 1.2 | 2.6° | 5.1° | 6.4° |
| 15 m/s², factor 1 | 4.8° | none | none |
| 15 m/s², factor 1.2 | 3.2° | 6.7° | 8.1° |

**Check against the oracle's 622 to 647 m** (left turn, the left wheels
on dirt: the inner rear on 80 % of the samples, the outer rear on 12 %;
the AI factor 1.20 on the rear). With the kinematic rear slip of "Check:
speed in a full-throttle corner" (1.34°, median) and estimated loads, the
law gives 0.59 of the rear axle force the lateral acceleration needs. On
the asphalt either side the same method gives 0.72 (600 to 622 m) and 0.95
(647 to 662 m), so the kinematic slips read low by a varying amount and
the check only supports the rule; it does not confirm it. Without the AI
factor the dirt stretch gives 0.49, and with the dirt wheels counted as
asphalt 0.56. So the oracle loses about 12 % of its rear's force at a given
slip by having its lightly loaded inner rear (about 1.7 kN) on dirt, and
the factor's 1.20 on all four wheels more than returns it. That is why its
rear stays at a low slip there. An outer rear on dirt (about 4.8 kN) with
the factor at 1 loses about 35 %, and at 13.5 to 15 m/s² it needs 8° or
more, at or past the dirt curve's knee, so the rear steps out.

**Not seen.** A further multiplier on both forces applies only when a
dynamics byte is clear and a wheel word passes a threshold. The byte is 1
on the lap and 0 in pad runs, but the forces rebuild without the
multiplier in both, so it was never active here.

Temperature, pressure, wear and camber act through `List_TireAffectCurve`
rows named by the compound (`AffectCurve…ID`) and the `PhysicsSettings.ini`
`TempAffectFrictionScale`, `PressureAffectFrictionScale`,
`WearAffectFrictionScale`, `CamberAffectFrictionScale` switches. On the
R34's drive they stay within 1 % of 1 (the lateral scale read 0.982 to
0.9925). For M3 an implementation may leave them out.

### Force direction, surface drag and cornering drag

**Direction (confirmed).** The tyre works in the wheel's own frame: two
axes in the contact plane, the road wheel's heading (steer and Ackermann
included) and the axis across it. The contact velocity is split on these
two axes to give v_x and v_y for the slips, and the force applied to the
body is F_x along the heading plus F_y along the cross axis, on the same
two axes. The lateral force is therefore perpendicular to the wheel's
heading, not to the contact-patch velocity, and it has a component
against the motion:

```text
drag share of one wheel   = |F_y| · sin α      (against the contact velocity)
cornering drag of the car ≈ Σ |F_y,i| · sin α_i / m  ≈  a_lat · (w_f · sin α_f + w_r · sin α_r)
```

w_f and w_r are the axles' shares of the lateral force (b / L and a / L
in a steady turn). Evidence: the data flow of the wheel step (the same two
axes decompose the velocity and build the force vector), and the oracle
lap, where the measured cornering drag is 0.7 to 1.0 of this prediction
(see "Check: speed in a full-throttle corner"). A force across the
contact velocity instead would leave no cornering drag beyond the
longitudinal slip losses, which the lap rules out.

**Combined slip** is the friction circle in normalised slip of "Slips"
and "Force". In the curves' near-linear part (s below about 0.5) μ(s) is
about proportional to s, so F_x ≈ μ'·s_x·N whatever s_y is: at the
oracle's cornering slips the lateral slip takes almost nothing from the
drive force. No further induced-drag term was found.

**Surface drag (probable).** After the tyre, each wheel's two force
components each get a further term against the matching contact-velocity
component, before the force vector is built. Its coefficients are the
surface's `Friction/VelDepFriction` columns (the code reads the sixteen
fields in the file's order): a longitudinal coefficient ramped from
`LongCoeff0` to `LongCoeff` and a lateral one from `LateralCoeff0` to
`LateralCoeff` as the speed goes from `VelPeak0` to `VelPeak`, clamped,
times a per-wheel scale (load-like, not decoded). Which speed each ramp
reads, and the scale, are open.

| Surface | `VelPeak0`..`VelPeak` | longitudinal | lateral |
| --- | --- | --- | --- |
| Asphalt | 0 to 8 m/s | 0 to 0.01 | 0 to 0.03 |
| Dirt | 0 to 35 m/s | 0 | 0 to 0.35 |

If the scale is the load, on asphalt the longitudinal part is a rolling
resistance of 0.01 × the load, which a straight already has (about 150 N
on the R34; the drag fit's c₀ is about 240 N). It does not grow with lateral load, because the
four loads always sum to the weight. The lateral part acts across the
heading like F_y, so only its sin α share (under 0.002 g on asphalt)
slows the car. The trace's F_y is rebuilt within 2 % without this term,
so the traced force probably excludes it.

### What was checked

Against the R34's oracle traces (stock compound 5):

| Check | Result | Confidence |
| --- | --- | --- |
| Curve value, both directions | the load-blended, sidewall-stretched curve with each row's `FrictionScale` and the width scale gives the traced μ to four digits on 1,760 longitudinal and 1,000 lateral wheel samples, asphalt and dirt; without the width scale the ratio is a constant 0.9266 | confirmed |
| Longitudinal force | F_x = μ_x × N × the compound scale × the misc scale × the affect scale, exact to the printed precision | confirmed |
| Sidewall factor | 1.27 on the R34's tyres, applied to both the peak slips and the curve's slip axis; the lateral peak rebuilt from the curves is within 0.4 % of the traced one | confirmed |
| Lateral force | rebuilt from the rebuilt slip angle, the slip ratio and the load: within 2 % of the traced F_y on 95 % of the oracle lap's 28,391 wheel samples and within 10 % on 98.6 % (the rest are the AI grip factor's one-step lag and slow wheels); within 2 % on 98 % of `m3-steer-speed` and 99 % of the no-AI lap. Median ratio 1.002 to 1.004, the small excess probably the camber affect on the body scale | confirmed |
| Low-speed turn | at full lock and 2 to 3 m/s, coasting (the throttle released with the steer input, measured from 0.8 s after it), the car's path radius is 3.37 m, steady for 3 s | measured |

Earlier drafts left out `FrictionScale` and the width scale and stood a
0.915 factor in for them, and had no compound scale on the lateral force.
Their longitudinal match without the two scales was a coincidence:
1.14 × (1 − f) + 0.98 × f is about 1.076 at mid loads, and 1.076 × 0.9266
is 0.997. The missing `TorqueFreeLatFrictionScale` (1.8) halved the
lateral force (see "Check: the first corner" under the oracle lap).

### Step and rates

- **Substeps:** the per-body step clamps dt to 0.1 s and splits it into
  n = ⌈dt × 359⌉ equal substeps. 359 is `PhysicsSettings.ini`
  `CarPhysicsUpdateHz`. So the body runs at about 360 Hz: 3 substeps at
  8.33 ms, 6 at 16.67 ms (confirmed, RI-0.5).
- **Tyre calls:** each substep evaluates every wheel in contact once: four
  calls per substep with all wheels down, 1,440 a second per car. One
  contact point per wheel (confirmed, RI-0.5).
- **Order within a substep:** suspension and contact, then the tyres, then
  the drivetrain and body integration (from the data flow; the order of
  the last two is probable).

An engine can use a fixed 1/120 s outer step with three substeps, which is
the oracle's own pattern at 120 fps; RI-0.5 found the oracle deterministic
at that step.

## Assists and input shaping (item 6)

### Defaults

A new profile (`media/profileschema/ForzaProfile.sch`, "Career Assists")
starts with `Braking` 1, `Steering` 1, `StabilityControl` 1,
`TractionControl` 0 and `Shifting` 0 (values of the profile's enums). In
the seed's traces the ABS setting reads 1, the traction and stability
flags stay 0 and the gears change on their own: ABS on, traction control
off, automatic gears. M3 implements that set.

### ABS

Each step, for each wheel: when the smoothed normalised slip ratio (the
mean of the wheel's last five substep values) passes the release point (locking, so the slip is negative), the brake on that
wheel goes to 0, and it is applied again after `DurationABS` seconds. The
release point is blended by the steering input between the `NoSteer` and
`FullSteer` columns of the axle (`ReleasePointABSFrontNoSteer`,
`…FrontFullSteer`, `…RearNoSteer`, `…RearFullSteer`, in units of the
normalised slip, so 1 is the tyre's peak). The ABS flag that the HUD
shows is set on the steps where a wheel is released, so it flickers
during a stop.

Measured on the R34's straight stops (no steering): the fronts released at
a normalised slip of −2.9 to −3.3 and the rears at −2.4 to −2.7, which are
the two `NoSteer` columns within the step size; each release lasted 0.045
to 0.06 s against `DurationABS`, after which the brake went straight back
to 1 with no ramp. Three releases checked against the trace came one step
after the five-substep mean passed −3.0 (means −3.00, −2.86 and −2.96
just before). Over the ABS part of the stop (the press to the reverse
selection) the fronts were braked on 50 to 54 % of steps and the rears on
74 to 81 %; an engine that releases far more often stops short of the
oracle's deceleration. So a straight ABS stop lets the wheels run to two or three times the
peak slip before it releases, which is why the mean deceleration (0.87 g)
sits well below the tyre's peak grip: the gate number depends on these
release points and on the curve past its peak. Confidence: the straight-
line rule confirmed on one car; the steering blend is from the data flow,
probable. With ABS off the game uses `PhysicsSettings.ini`
`NoABSSlipDef…` and `NoABSBrakeTravel` instead (probable).

While the title's AI drives the car, the ABS takes a third path: one
release point for both axles, `ReleasePointABS` (0.71 on the R34), with
no steering blend, and the wheel is braked again on the next physics
step rather than after `DurationABS`: the slip is retested every step
against 0.71, and the release time is a global of at most one step (the
`PhysicsSettings.ini` `NoABSDisableTime` is 0.0, but which global this
path reads is not established). On the oracle lap 149 wheel releases
came at a five-substep mean of −0.63 to −0.86 (the mean read on the step
after the release); all but one lasted a single step (12.5 to 21 ms, the
step's dt), the other 0.035 s. This keeps the AI's tyres near their peak slip,
which is why its stops reach 1.5 to 1.7 g on a brake of 0.45 where a
pad's full press averages 0.87 g. Confirmed on one car.

### Traction control

When the driven wheels' normalised slip ratio passes 1 under drive, the
traction control pulls the wheel's speed back so that the slip sits at
the peak, rather than cutting engine torque (from the data flow, probable).
`Data_Car.AssistsTCSSlipDefTakeoff` and `…Moving` and the
`PhysicsSettings.ini` `TractionControlSpeed`, `TCSFullEffectFricDiff`,
`TCSFullSteerSlipScale*` and `YawMin`/`MaxAngleForTCS` keys tune it. With
traction control off (the M3 default) the flag stays 0 in every oracle
run. The R34's full-throttle launch then takes the rear normalised slip
ratio to about 0.79 and the front to 0.25: below the peak, so the launch
is limited by the clutch phase (below), not by wheelspin, and M3 does not
need traction control.

### Stability control

`PhysicsSettings.ini` `StabilityManageSpeed` and `AutoSteerOverrides`
(`STMSlipMin`, `STMSlipMax`) name it; the cockpit's STM light reads its
active flag. What it does was not traced. An implementation leaves it
out for M3.

### Throttle, brake and steering from the pad

| Stage | Source | Rule |
| --- | --- | --- |
| Deadzones | `ForzaProfile.sch` `ControllerAdvancedOptions` (`SteeringAxisDeadzoneInside`, `…Outside`, `ThrottleDeadzoneInside`, `…Outside`, `BrakeDeadzoneInside`, `…Outside`) | the axis is rescaled from the inside to the outside deadzone to 0..1 and clamped, probable |
| Throttle ramp | `PhysicsSettings.ini` `ControllerDelays\AccelDelaySpeed` | the throttle moves towards the trigger at that many full travels per second. Measured: the traced gas control's lower envelope rises at 4.9 per second, so about 0.2 s from 0 to 1. On alternate steps of the ramp the control reads 1.0 (finding "controls at step entry are not the step's input"), so take the envelope |
| Brake ramp | `ControllerDelays\BrakeDelaySpeed`, `HandBrakeDelaySpeed` | the same rule. Measured: the traced brake control reads 1.0 on the first step of a full press, but the wheels' brake value ramps 0, 0.38, 0.68, 1.0 over 0.05 s, which is `BrakeDelaySpeed` full travels per second; the handbrake rate is probable |
| Brake pedal curve | `PhysicsSettings.ini` `BrakeInputScale` (`…Input0`…`3`, `…Output0`…`3`: inputs 0, 0.001, 0.9, 1 to outputs 0, 0.12, 0.70, 0.81) | the wheel's brake torque is the piecewise-linear curve of the wheel's brake value times a per-wheel constant, so a full press is 0.81 of that constant. Measured on the pad's path at brake values of 0.12, 0.30, 0.37 (held 0.65 s), 0.38, 0.68 and 1.0: torque over curve is 4.48 to 4.56 trace units on the fronts and 1.86 on the rears, drifting down by 1 % over a held press (brake heating, probable). Confirmed on one car. The AI does not use the curve |
| Steering | `Data_Car.Steer*`, `PhysicsSettings.ini` `SteeringWheelFilter\*`, `SteerDefCountersteerRate`, `SteerDefDynSteerFindPeakRate` | measured at walking pace: the traced steer control steps straight to the stick (−1 at full left), so the shaping acts after it. The car's yaw then builds linearly over 0.40 s, the lock divided by `SteerMaxAngVelTurning`. At full lock the path radius (3.37 m) gives a kinematic road-wheel angle of 41.5°, which is `SteerMaxAngle` within 1°. So at low speed the road-wheel angle moves towards stick × `SteerMaxAngle` at `SteerMaxAngVelTurning` degrees per second, probable. At speed (route `fh1-physics-steer-speed`, 19 to 22 m/s, second gear) the pad's path both narrows and slows the wheels: a quarter stick read as a steer control of 0.0141 (the stick's deadzone or response curve, not decoded) and held the road wheels at 0.091° at 19.3 m/s, falling to 0.078° at 20.9 m/s, so the effective lock was 6.4° to 5.5° per unit of control, about 2,410 / v² degrees (v in m/s). A full stick then moved the wheels at 20 to 38°/s (about a quarter of `SteerMaxAngVelTurning`) and they reached 6.7° in 0.26 s without settling, past that lock, so the rule is not a simple cap; the assisted steering (`Steering` 1, with its counter-steer and find-peak rates) may be acting. Centring returned them at 140 to 190°/s. The rule is open (measured, one run). The AI does not take this path |
| Gears | `Shifting` 0 | automatic: it shifts up at about 0.945 × `RedlineRPM` (1→2 requested at 7,560 to 7,590 rpm and 68.5 km/h in every run) and, under braking, down when the lower gear would turn the engine at about 6,400 rpm. A shift takes about 0.70 s from the request to the clutch locking, which is `ClutchInTime` + `GearShiftTime` + `ClutchOutTime` plus the short rev-match, with the throttle cut while the clutch opens. Under braking it shifts down (2→1, gear changed near 60 km/h). With the brake held below `MaxForwardVelShiftReverseMPH` it selects reverse and the brake pedal becomes the throttle (23 km/h in both stops). See "Clutch and gearbox states" |

## Oracle comparison (item 7)

### The trace format

`--pinyon_shift_physics_trace=N` writes one JSONL event every N frames to
the session log (`<state>/logs/<session>.jsonl`), which the route runner's
`result.json` names as `event_log`:

| Field | Meaning |
| --- | --- |
| `event` | `fh1.physics_trace` |
| `frame` | the route's frame number (wall frames at the route's `# clock-hz`) |
| `t_ms` | host time in milliseconds, for routes without a fixed clock |
| `mode` | the game mode: 17 free roam, 3 a race, 20 a v4 Rally stage |
| `cars` | one entry per car in the world, joined by `|`; each entry is `index:car:driver:speed:rpm:gear:gas:brake:steer` |

In an entry: `index` is the car's place in the world's car vector, `car`
its identity (stable for the run), `driver` 0 for the player, `speed` m/s
(always positive), `rpm` the engine speed, `gear` 0 reverse, 1 to 8
forward and 9 neutral, and `gas`, `brake` (0 to 1) and `steer` (−1 to 1)
the car's control words. For a pad they hold the stick and triggers after
the deadzones and the throttle ramp, but before the brake input curve and
the steering model, which act downstream; when the title's AI drives,
they hold the AI's own output, which takes a different path (see "What
the AI's controls mean").

`tools/physics-behaviour.py summary` integrates the player's speed over
the route's fixed clock (frame / clock-hz) and reports 0-60 and 0-100
km/h from the **launch**, the first sample with gas above 0.05 at a speed
below 1 m/s, interpolated at the crossing, plus distance and top speed per
car, and the race time when a race or Rally stage finished. `compare` fails when
the player's 0-60, 0-100 or race time differs by more than 2 % (or the AI
field's mean distance by more than 3 %). The engine writes the same
events, and `compare` can compare the two files once the engine's frame
follows its sim time.

Notes for an implementation:

- The launch is the first sample with gas above 0.05, not the trigger
  press: the throttle ramp is inside the measured time.
- With N = 6 at 60 Hz a sample is 0.1 s apart.
- **Use sim time, not route frames.** A route frame is wall time at the
  route's clock, while the game's sim time per frame drifts by up to 2 %
  within a run and between runs (the runner's `wall_time_ratio` read 1.05
  to 1.11 over whole runs). The summary's 0-100 therefore varies from 5.68
  to 5.82 s between oracle runs of the same route, while the body trace's
  sim-time crossings repeat within 0.3 %. The engine writes `frame` as
  round(sim time × clock-hz), and the gate uses the sim-time numbers
  below.
- `compare` has no gate for a free-roam segment: with no Rally stage the
  race time is missing on both sides, which passes. The segment's gate
  below is therefore a separate check on the same events.

The oracle's body trace (`physics-oracle.bin`, RI-0.5) is finer: the whole
body state at every step, with the step's dt. The reference curves below
come from it.

### Scenario A: 0-100 km/h standing start

| | |
| --- | --- |
| Car | car 445 (Nissan Skyline GT-R V-Spec II, 2002), stock, as the seed `acc9-stock` has it |
| Assists | ABS on, traction control off, automatic gears (the defaults above) |
| Place | the Colorado free-roam spawn, on asphalt |
| Start | at rest, all wheels down and settled (normal loads summing to the weight), first gear, engine at idle (about 770 rpm), at world (2002.9, 143.84, 960.0) |
| Direction | along the world vector (x, z) = (0.805, −0.593), straight, no steering |
| Input | full throttle from t = 0, no brake, no steering. The oracle route is `config/render-tests/fh1-physics-accel.fh1test` (throttle at route frame 1100). The time is measured from the launch, the first step with the gas control above 0.05 |
| Road | falls 5.1 m over the first 100 m (the profile under "Drive on analytic ground"); the car leaves the asphalt at about 110 m |

Oracle numbers (sim time from the launch, from the body trace):

| Crossing | Run A | Run B1 | Run B2 | Run C (accel route) | Distance |
| --- | --- | --- | --- | --- | --- |
| 0-20 km/h | 1.122 s | 1.126 s | 1.126 s | 1.119 s | 1.7 m |
| 0-40 km/h | 1.891 s | 1.899 s | 1.892 s | 1.893 s | 8.4 m |
| 0-60 km/h | 2.780 s | 2.788 s | 2.781 s | 2.782 s | 20.7 m |
| 0-80 km/h | 4.557 s | 4.556 s | (lifted at 79 km/h) | 4.572 s | 55.1 m |
| **0-100 km/h** | **5.837 s** | | | **5.851 s** | 87.2 m, 3.80 m lower |

What happens on the way:

- **Clutch phase:** for the first 0.5 s the clutch is open while the
  engine revs from idle to `StartRPM`; the launch controller then slips
  it, holding the engine above a falling target, until about 1.42 s and
  29.6 km/h, and it is locked from 1.58 s (32.7 km/h). The table and the
  rule are under "Clutch and gearbox states". This phase sets 0-20 and
  most of 0-40 and 0-60: an engine that locks the clutch later is slow
  there, and one that lets it bite at once is quick.
- **First gear:** rear normalised slip ratio up to 0.79, front 0.25, no
  traction-control action.
- **1→2 shift:** requested at 3.20 s (68.1 km/h); the gear number changes
  at 3.55 s, and the clutch locks at 3.91 s (see "Clutch and gearbox
  states"). Gate the gear change, not the request.
- The physics-behaviour summary of the same routes (frame clock) gives
  0-60 2.62 to 2.69 s and 0-100 5.68 to 5.82 s; do not gate on those (see
  the trace notes).

### Scenario B: a straight segment (launch, lift, brake)

Route `config/render-tests/fh1-physics-launch-brake.fh1test`: the start of
scenario A, full throttle from route frame 1100 to 1440, then full brake
until frame 1700, all on the spawn road's asphalt. The throttle takes
effect about 70 route frames after the input (a game-side delay before the
car responds, outside the gate), so the brake comes at a slightly
different speed in each run. Gate the stop from the brake onset:

| Quantity | Run B1 | Run B2 |
| --- | --- | --- |
| 0-80 km/h (sim time) | 4.556 s | (lifted at 79.4 km/h) |
| Brake onset after the launch | 4.664 s | 4.517 s |
| Speed and gear at the onset | 81.69 km/h, 2nd | 79.37 km/h, 2nd |
| Distance at the onset | 57.4 m | 54.2 m |
| Time to stop (speed below 0.3 m/s) | 2.645 s | 2.573 s |
| Stopping distance | 24.95 m | 23.63 m |
| **Mean deceleration** | **8.58 m/s²** | **8.57 m/s²** |
| ABS-active steps during the stop | 64 | 64 |

The mean deceleration is 0.87 g on a road falling about 4 % there; the
tyres themselves make about 0.91 g. The fronts reach the ABS release
point within 0.09 s of the press and the rears within 0.25 s, and the ABS
then cycles each wheel between about −3 (front) or −2.5 (rear) and near 0
until the stop (see ABS). The gearbox drops to first and then reverse on the way
(see "Clutch and gearbox states"), and the stop has two phases:

| Phase | Run B1 | Run B2 |
| --- | --- | --- |
| ABS braking, press to reverse selection | 1.355 s, 81.7 → 22.8 km/h, 12.06 m/s² | 1.313 s, 79.4 → 23.0 km/h, 11.92 m/s² |
| Reverse: coast, then reverse launch to the stop | 1.29 s, about 4.9 m/s² | 1.26 s, about 5.1 m/s² |

The first 0.2 s of the press, front left wheel of run B1 (forces in N,
normal load from the wheel block; the front right is within 5 %):

| t (s) | Brake torque value | Normalised slip | F_x | Load | F_x / load |
| --- | --- | --- | --- | --- | --- |
| 0.000 | 0 | 0.06 | +1,050 | 2,500 | (driven) |
| 0.019 | 1.66 | −0.23 | −3,400 | 2,600 | 1.30 |
| 0.034 | 2.55 | −0.63 | −5,150 | 2,900 | 1.78 |
| 0.053 | 3.70 | −1.50 | −6,070 | 3,400 | 1.79 |
| 0.070 | 3.69 | −2.37 | −7,200 | 4,200 | 1.73 |
| 0.085 | 3.69 | −3.20 | −7,200 | 4,300 | 1.68 (released next step) |
| 0.106 | 0 | −1.51 | −8,080 | 4,600 | 1.76 |
| 0.165 | 3.69 | −1.17 | −8,480 | 4,800 | 1.77 |

So the front tyre's braking F_x / load peaks at about 1.8 (the 1.805
scale included) near a normalised slip of −1 and falls slowly past it.
Its torque on the wheel, 7,200 N × 0.322 m ≈ 2,300 N·m, is well below
the brake torque (about 3,500 to 3,700 N·m by the wheel balance), so the
front locks to the release point within 0.085 s of the press, through the
brake ramp. An engine whose fronts hold at −0.3 to −0.6 under 3,900 N·m
is making about 12,000 N, about 2.7 × the load: its braking F_x is
about 1.5 × the oracle's. The rears in the same stop carry only 1,300 to
2,600 N each (the weight moves forward) and make F_x / load of about
1.8 too, −2,300 to −4,700 N.

**The rears and the driveline.** With the clutch locked (the first
0.17 s, and again after the downshift) the engine sits on the centre
differential and the rears take 70 % of its torque (see "All-wheel
drive"). As the fronts lock, the engine is pulled down from 5,660 to
4,240 rpm in 0.085 s, and its inertia (0.145 × (gear × final drive)²,
10 kg·m² at the wheels in second) plus the still-positive engine torque
(the throttle ramps down) feed roughly 1,400 N·m to the rear axle (an estimate from the trace), about
the rears' own brake torque: the rears stay within 3 % of the ground
speed until 0.085 s and first reach their release point at 0.25 s,
during the clutch-in of the downshift. In the clutch-open gear change
they are free wheels, and their slip cycles between −0.7 and −2.7 with
long braked stretches, because their small load leaves the tyre torque
(900 to 1,250 N·m) not far below the brake torque (about 1,500 to
1,750 N·m). So driveline torque is part of the rears' ABS behaviour,
and the split is the same as under drive.

**Load transfer.** Wheel loads (N) and the body's pitch against the road
(degrees, nose down negative; +0.03 at rest) through the ABS phase of run
B1:

| t (s) | km/h | Gearbox | FL | FR | RR | RL | Sum | Tyre F_x sum | Pitch |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 0.0 | 81.7 | engaged, 2nd | 2,490 | 2,565 | 3,634 | 3,504 | 12,193 | +6,352 | +0.68 |
| 0.11 | 78.6 | engaged | 4,588 | 4,680 | 1,755 | 1,549 | 12,572 | −22,403 | +0.01 |
| 0.20 | 74.5 | clutch in | 4,632 | 4,845 | 1,358 | 1,376 | 12,212 | −20,966 | −0.61 |
| 0.30 | 69.6 | clutch in | 5,332 | 5,399 | 1,771 | 1,578 | 14,081 | −24,474 | −1.01 |
| 0.40 | 64.9 | gear change | 5,632 | 5,955 | 2,198 | 2,072 | 15,856 | −27,867 | −0.99 |
| 0.50 | 59.8 | rev-match, 1st | 5,019 | 5,388 | 2,583 | 2,118 | 15,107 | −26,848 | −0.82 |
| 0.60 | 55.0 | rev-match | 4,657 | 4,995 | 2,574 | 2,489 | 14,715 | −25,637 | −0.74 |
| 0.72 | 49.9 | rev-match | 4,814 | 5,091 | 2,484 | 2,243 | 14,632 | −23,899 | −0.67 |
| 0.81 | 46.1 | clutch out | 4,886 | 5,268 | 2,560 | 2,346 | 15,061 | −16,926 | −0.68 |
| 0.90 | 41.8 | clutch out | 5,046 | 5,164 | 2,443 | 2,203 | 14,856 | −7,831 | −0.78 |
| 1.01 | 37.0 | clutch out | 4,813 | 5,010 | 2,393 | 2,042 | 14,259 | −15,120 | −0.83 |
| 1.12 | 32.7 | engaged, 1st | 4,942 | 5,419 | 2,507 | 2,423 | 15,290 | −19,773 | −1.01 |
| 1.20 | 29.3 | engaged | 5,141 | 5,547 | 2,446 | 2,033 | 15,167 | −15,339 | −0.94 |
| 1.31 | 25.3 | engaged | 5,220 | 5,321 | 2,709 | 2,377 | 15,627 | −27,552 | −0.93 |

(The F_x sum swings from step to step with the ABS cycle; the loads do
not.) The front pair never carries more than about 11,600 N, and the
rears keep 1,350 N or more each. Averaged over time, the front pair's
gain over its static 57.5 % share × the wheelbase (2.665 m) / the
tyres' total braking force gives the pitch arm the oracle uses:

| Window | Run B1 | Run B2 |
| --- | --- | --- |
| 0.2 to 1.3 s | 0.279 m | 0.292 m |
| 0.4 to 1.2 s | 0.255 m | 0.273 m |
| 0.2 to 0.6 s (the first dive) | 0.328 m | 0.328 m |
| 0.6 to 1.3 s | 0.248 m | 0.270 m |

So the effective arm is about **0.27 m**, a little over the dive's
first 0.4 s, not the 0.47 m of a tyre force at the contact patch and not
the 0.15 m of one at the hub. The trace does not show why (anti-dive
from the suspension geometry columns, or a force point between hub and
ground, are both possible); for M3 apply the tyres' longitudinal forces
to the body through a 0.27 m arm (measured fit, one car), which is in
the band the engine found by sweeping the centre-of-mass height. The
pitch settles at about −1° within 0.3 s and stays between −0.7 and −1.0°.

**The reverse phase.** After reverse is selected (1.36 s in B1) the
stop runs in two parts:

- A coast of 0.38 s: no brake, the clutch open, the car speeding up
  slightly (about 0.5 m/s², the grade) while the engine revs from 1,940
  rpm to `StartRPM` at the free-rev rate.
- A reverse launch of 0.91 s from 6.3 m/s at about 6.7 m/s² mean (7 to
  9.7 m/s² in its first 0.3 s): the launch controller slips the clutch
  at c 0.43 to 0.58 with the engine held near 4,300 to 5,800 rpm. The
  rears spin backwards to a normalised slip of −15, and **the fronts
  carry most of the force**: −7,000 to −12,500 N on the front pair at
  a slip of only −0.1, against −5,000 to −9,000 N on the spinning rears.
  With the rears spinning, the centre differential's drive-side locking
  (`CenterLimitedSlipTorqueAccel`, 255 on the R34) moves torque to the
  front axle (probable, from the forces). An engine that drives only
  through the open 30/70 split here loses most of the reverse
  deceleration.

The 8.57 m/s² mean depends on both: an engine that keeps braking to the
stop with the ABS alone will be quicker than the oracle, so it needs the
reverse selection with the pedal swap. The engine runs the same inputs and compares the stop from
its own onset speed v₀: stopping distance v₀² / (2 × 8.57 m/s²).

### The lap

See "Oracle lap for the M3 gate" below: a one-lap solo circuit race
driven by the title's AI, with its trace, gate and lap time.

### Drive on analytic ground (no world collision)

The engine can reproduce scenarios A and B without the world: an
analytic ground that follows the spawn road's height along the start
direction and is level across it, all asphalt (surface friction 1, no
off-road terms), no other cars.

Height along the road, relative to the launch point, from the oracle's
body trace (the car's centre of mass; the road surface follows it within
a few centimetres):

| Distance | 0 m | 10 m | 20 m | 30 m | 40 m | 50 m | 60 m | 70 m | 80 m | 90 m | 100 m |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Height | 0 | −0.44 | −0.85 | −1.24 | −1.57 | −1.80 | −2.06 | −2.58 | −3.24 | −4.06 | −5.06 m |

Interpolate linearly; the road is straight (the heading stays constant to
0.1°). A level plane is also worth running, as a sanity check, but its
times are not the oracle's: the grade gives the car about 0.4 m/s² of
free acceleration, so on the level the 0-100 comes later. Gate on the
profile.

Checks on this ground:

| Check | Oracle | Tolerance |
| --- | --- | --- |
| Static normal loads | sum to the weight, front pair 57.5 % | 1 % |
| 0-20, 0-40, 0-60, 0-80 km/h | scenario A's table | 2 % or 0.05 s, the larger |
| 0-100 km/h | 5.84 s (5.837 and 5.851 in two runs) | 2 % (5.72 to 5.96 s) |
| 1→2 gear change | 68 km/h, 3.55 s | 2 % |
| Stop from scenario B's onset speed | 8.57 m/s² mean | 2 % |
| Full-lock circle at 2 to 3 m/s (route `fh1-physics-steer`) | 3.37 m path radius | 2 % |

The turn circle's inputs: full throttle for about 0.6 s of motion, then
the gas released with full lock at about 3 m/s. The car coasts in first
with the clutch locked and no throttle, the engine idling down from
1,100 to 816 rpm, and the speed decays from 2.84 to 2.08 m/s over 3.5 s
(about 0.22 m/s²). There is no creep throttle.

## Oracle lap for the M3 gate

The plan's M3 gate compares the engine's lap with the oracle's within 2 %
(`tools/physics-behaviour.py compare`). This section gives the oracle's
lap: one clean standing-start lap of a short asphalt circuit by the stock
R34. The title's own AI drives the car, so the lap repeats. The engine
follows the oracle's line, replays its pedals by distance and steers by
pure pursuit.

### Method

| | |
| --- | --- |
| Seed | `tools/create-oracle-lap-seed.py --seed .local/render-seeds/acc9-stock --output .local/render-seeds/m3-lap-r34`. It copies the pinned seed, including its modded profile, which holds the stock R34 (car 445, `NIS_SkylineGTRVSpecII_02`), and adds the mod `m3_oracle_lap` |
| Event | the mod's database script copies festival race `FR06` into a new event `M3_ORACLE_LAP`: no other drivers, no prize, no restriction rows, one lap on track 158. A generic-activity portal at FR06's trigger enters it; the seed's car stands at that trigger, and FR06's own trigger is switched off |
| Driver | the race flow's pre-race clean-up hands the car to the title's AI (`global.enable_ai_player_car_control`, the node `create-rally-stage-seed.py --autopilot` adds). The car stays the player's car (driver type 0) with the player's physics and ABS setting |
| Route | `config/render-tests/fh1-oracle-lap.fh1test`, run hidden, with `--pinyon_shift_physics_trace=6`, `--pinyon_shift_physics_oracle=true`, `--pinyon_shift_physics_oracle_snapshot_frame=1800` and `--pinyon_shift_physics_oracle_trace_ticks=9000` (no inject frames, the game's own dt). The race loads at route frame 1780 and starts near 2750 |
| Trace | the body oracle writes the whole player body at every physics step with the step's dt (`physics-oracle.bin`). `tools/re/oracle-lap.py <run> --repeat <run> --meta <json> --output .local/re/physics/oracle-lap` resamples it at 60 Hz of simulated time |

**Simulated time** is the sum of the steps' dt, here 5 to 31 ms a step,
14.4 ms on average. t = 0 is the start signal, placed at the finish
crossing minus the race time the game reports, so the lap time equals the
race time by construction. One check is independent: the AI's gas opens
0.0035 and 0.0052 s after that t = 0, within one step of the start, so
the line crossing and the race clock agree. The race time also advances
with the race manager's own clock through the race (their difference stays
constant).

**The car under the AI is the player's car.** It keeps driver type 0,
mass 15.6 (1,560 kg) and ABS setting 1. Its launch from idle at the start
signal crosses 20, 40, 60 and 80 km/h at 1.06, 1.84, 2.73 and 4.46 s from
the gas, and 100 km/h at 5.76 s; scenario A on another road gave 1.12,
1.89, 2.78, 4.56 and 5.84 s. A control run without the AI, with the same
seed, event and grid, compares the settled body 30 steps before the gas:
of its 5,136 words, 1,057 differ from run B and 1,075 differ between runs
B and C. Only 8 words differ from B and not between B and C. Six are
last-bit rounding of rotation entries. One is a wheel's friction scale,
which changes with the wheel's state every step (finding "braking
friction scale and brake torque"). The last is a word that reads 0 under the AI, 57.0
without it and NaN in free-roam player runs; its use is unknown. No car
parameter differs, so the AI drives the player's physics (probable: one
pre-start state compared). The control run's own launch cannot be
compared, because its gas went down before the start signal (2.5 s from
gas to motion against 0.52 s). It also left the asphalt at 4.7 s with no
steering.

### The race

| | |
| --- | --- |
| Event | `M3_ORACLE_LAP`, a solo copy of `FR06` |
| Track | `Tracks` row 158, `FESTIVAL_FEST_007`: a circuit (`RibbonConfiguration` 0) at the festival site, route file `Ribbon_00/TrackRoute158.xml`; database length 1,173 m |
| Laps | 1, standing start; no checkpoints (a circuit). The route file's five `route_waypoint` transforms are for the map |
| Surfaces | asphalt (surface 0) on 92.7 % of wheel samples; the AI cuts the two slow corners over dirt (surface 1, `Dirt`) on 7.3 % |
| Distance | 1,159.4 m and 1,158.9 m along the body point's path from the grid to the finish; the grid is 12.7 m behind the line |
| Top speed | 146.8 km/h, fourth gear |

**Gate.** The start/finish line is the vertical plane through the
route file's `start_gantry_cannon_00` transform, normal to its horizontal
facing, crossed in the facing's direction. The route gives the line no
width. Measured crossings of the car's body reference point in the game
frame:

| Crossing | t | Body point | Yaw | Speed |
| --- | --- | --- | --- | --- |
| start, run B | 2.169 s | (−1802.89, 34.12, 1865.19) | −83.6° | 47.9 km/h |
| finish, run B | 38.784 s | (−1802.86, 34.12, 1865.44) | −89.0° | 137.9 km/h |
| start, run C | 2.173 s | (−1802.90, 34.12, 1865.14) | −84.0° | 47.8 km/h |
| finish, run C | 38.798 s | (−1802.86, 34.12, 1865.44) | −89.0° | 138.0 km/h |

The gas opens 0.0035 to 0.0052 s after race time 0, and the finish
crossing falls at the race time. So the race clock runs from the start
signal to the moment the body point crosses this plane, within one step.
An engine that loads the route file takes the plane from the transform;
one that does not can take it through the finish points above, normal
to the measured grid heading (yaw −82.27°, below), which lies within 0.5°
of the transform's facing. Confirmed on this track; on other
circuits the start gantry is probable.

**Lap time** (`dlc.rally.race_trace` `time_72`, the race statistics
record's race time, at `started` 1, `ended` 1, `end_reason` 1):

| Run | Race time | Trace |
| --- | --- | --- |
| A (`.local/runs/m3lap-a`) | 38.757 s | snapshot at frame 3700, after the start: race time only |
| **B (`.local/runs/m3lap-b`, the reference trace)** | **38.784 s** | whole lap |
| C (`.local/runs/m3lap-c`) | 38.798 s | whole lap |

B and C differ by 0.014 s (0.035 %); all three span 0.041 s (0.11 %),
which is well inside the 2 % gate. `physics-behaviour.py compare` passes B
against C, at 0-100 km/h 5.76 and 5.77 s. After the finish the AI keeps
lapping. Its flying laps, gantry to gantry, took 33.7 to 34.1 s; they
are not gated.

### Start state

| | |
| --- | --- |
| Grid | the pole, `start_location_00` of the route file. Measured: the body reference point settles at (−1790.46, 34.614, 1863.44) in the game frame, on the slot's x and z |
| Heading | measured: forward (−0.9901, −0.0413, 0.1344), yaw −82.27° (from +z towards +x), along the slot's facing |
| Start | standing, at rest, first gear, engine idling at 800 rpm. The car is dropped onto the grid when the race loads and settles about 18 s before the start |
| Throttle | the AI opens the gas within 0.005 s of the start signal. The clutch phase of scenario A follows, and the car first moves 0.52 s after the start |

### Settings

| | |
| --- | --- |
| Car, tune, tyres | car 445, stock, no upgrades, stock tyres; mass 1,560 kg |
| ABS | on: the setting word reads 1. It released a wheel on 62 and 66 steps of the lap |
| Traction and stability control | the settings were not read (their words are not known). Read over the lap from the cockpit lights' sources (finding "ABS, traction and stability flags"), the TCS intervention amount peaked at 0.064 and 0.042, under the light's 0.1, and the STM flag was 0 on every step. M3 leaves both out, as "Assists and input shaping" does. Which of the two the AI-driven car has on stays open |
| Gearbox | automatic: 1→2 at 3.49 s; second to fourth over the lap |
| Line | none shown; the AI follows its own racing line |
| Input | no pad. The AI writes the car's controls: gas and brake from 0 to 1, steer from −1 to 1, the same fields `fh1.physics_trace` reports. While it drives, the car runs in an AI-input mode that skips the player's brake curve, steering model and ABS timing, so these values are not pad values: see "What the AI's controls mean" |

### What the AI's controls mean

When the race flow hands the car to the AI, a mode flag in the car's
dynamics turns on, at the first step of the AI's gas, and stays on
through the lap. It is off before the start, in every pad run, and in a
no-AI control run on the same grid and event, so it belongs to the AI,
not to the race. In this mode the three controls skip the pad's shaping
and enter the physics further downstream. An engine that replays the
lap must feed them in at these stages:

| Control | Stage it enters under the AI | Rule | The pad's path, for comparison |
| --- | --- | --- | --- |
| `brake` | the wheels' brake value (a trace taken at the step's entry shows it one step behind the control; the step itself applies the value it reads, so an engine adds no delay) | each wheel's brake torque is brake × a per-wheel constant, linear, with no `BrakeInputScale`. The constant is 5.811 trace units on the fronts and 2.373 on the rears of the R34, the same to four digits over the lap's 7,500 AI steps: 1.57 to 1.60 × the pad's full-press torque (3.63 to 3.70) on both axles. In N·m (unit below) a front wheel takes about 6,970 × brake and a rear 2,850 × brake. The AI's brake changes at 16 per second at most, so `BrakeDelaySpeed` (20 per second) never binds | torque = `BrakeInputScale`(brake) × 4.48 to 4.56 front, 1.86 rear; a full press is 3.63 to 3.70 and 1.48 to 1.51 |
| ABS | the same brake model | retested every step against `ReleasePointABS` (0.71) on both axles, no steering blend, with a global release time of at most one step (see ABS) | release at the axle's `NoSteer`/`FullSteer` blend (−3.0 front, −2.5 rear straight), off for `DurationABS` |
| `steer` | the road wheels (the same one-step offset in the trace as the brake) | the mean angle of the two front wheels is 41.85° × steer (`SteerMaxAngle` is 42°), at every speed from 0 to 45 m/s, with no speed narrowing and no rate limit: over 7,329 AI steps the residual is under 0.01° on 99 % of steps, and the wheels follow jumps of the steer value within one step. The inner wheel turns about 4 % more than the outer (median ratio 1.042 above 3°) | the lock narrows with speed and the wheels move at a limited rate (see "Throttle, brake and steering from the pad") |
| `gas` | the engine's throttle | not ramped: it jumps between 1.0 and about 0.01 within one 11 to 13 ms step (up to 90 per second; 415 of 6,266 AI steps change faster than 5 per second), where `AccelDelaySpeed` (5 per second) would take 0.2 s. The engine's own load value lags it (boost and the closed-throttle term), so do not build a torque map from that value | ramped at about 5 per second |
| gears | — | the AI does not shift: the automatic box does, with the same thresholds as in pad runs ("Clutch and gearbox states") | the same |
| grip on dirt | a factor on both tyre forces of every wheel (the tyre's "AI grip" scale) | front 1 + 0.5 k and rear 1 + 0.55 k, so the rear's excess is 1.1 × the front's and the caps are 1.50 and 1.55 (confirmed). k is 0 unless at least one wheel stands on a surface with `OffRoadness` above 0 and the car moves faster than 0.5 m/s; a timer then runs from the step the first wheel reached such a surface and resets when none is on one. Below 10 m/s, k = 1. From 10 m/s, k = k_yaw × k_time: k_time is 1 for the first second, falls linearly to 0.5 at 3 s and stays 0.5; k_yaw is 0 below a yaw rate of 0.3 rad/s, 1 above 0.6 rad/s and linear between (the ramp's input is probable: it matches the car's yaw rate, median error 0.03 in k over the lap's 329 dirt steps, 81 % within 0.1, against 0.19 for the steer and 0.41 for a constant). That is why it falls with speed and rises with steer. The value written in a step applies from the next one (the 8 steps after leaving dirt; the lap file gives it per sample as `ai_grip`, already shifted, so a replay adds no delay). The AI controller adds further terms to the same factor (a cornering term, a heavy-braking term, a term on entering some controller states; [RACE_AI](RACE_AI.md#difficulty-and-rubber-banding)); all were 0 on this lap. The total is clamped to 0 to 2 | 1: every writer found is AI controller code, so a pad-driven car keeps 1 (probable) |t (they saw asphalt, grass and other hard surfaces) |

So the lap's `steer` is a fraction of `SteerMaxAngle` at the road
wheels, `brake` a fraction of the AI's linear brake torque, and `gas` the
engine throttle. Measured on one car. The flag's only reader found is
the ABS branch; whether the same flag or the AI's own write path
switches the brake and steering maps is not decoded, and neither is the
flag's writer.

**Brake torque unit.** One unit of the wheels' brake torque value is
about 1,200 N·m on both axles. A wheel balance on the AI's clutch-open,
braked steps (the gear change of each braking downshift: the tyre's F_x
× the rolling radius minus `List_TireCompound.MomentInertia`
(1.6 kg·m²) × the wheel's angular acceleration) gives 1,190 to
1,230 N·m per unit on three wheels (medians; quartiles within 3 %), the
front left noisier at 1,060. A held pad brake of 0.37 with no ABS
release (route `fh1-physics-steer-speed`, 0.47 s) settles it: at
1,200 N·m per unit the brakes, wheel inertia and engine rebuild the
tyres' F_x to −11.02 against −11.09 m/s², where the basis of the
3,900 and 1,750 N·m under Brakes (1,066 and 1,175 N·m per unit) gives
−10.08, 9 % short. That basis came from full-press stops, where the ABS
cycles the wheels through lock and the balance reads low on the fronts;
on those stops 1,200 over-predicts the tyre force by 10 %, so a
full-press stop is no calibration (the tyre, not the brake, sets it).
Use 1,200 N·m per unit for partial braking, the AI's included.

**Check: the first braking zone** (10.8 to 11.3 s, 39.4 to 32.0 m/s,
brake 0.40 to 0.45, third gear, clutch locked). The oracle decelerates
at 15.0 m/s² along the body, with gravity along the road +0.87 m/s², so
the tyres make −15.1 m/s² of force over mass. Rebuilt from the trace's
brake values through the AI map at 1,200 N·m per unit, with the lap's
ABS releases: brakes −15.3, wheel inertia +0.6, engine braking and
engine inertia in third −0.4 (the closed-throttle torque of "Engine
inertia and free rev"), so tyre force −15.1; with the grade and drag
(−0.3), −14.6 m/s², 3 % under the oracle. Over the whole stop (10.75 to
12.05 s, to the 3→2 change) the rebuilt tyre force is −11.3 against
−11.5 m/s², and the deceleration −10.8 against −11.5 m/s² (6 % under).
The old linear pedal (3,900 and 1,750 N·m × brake) gives −9.8 m/s² from
the brakes alone, and the AI map without its ABS releases about −17, so
the engine needs both the map and the AI's ABS rule. With the pad-basis
unit (1,066 and 1,175 N·m) the zone rebuilds to −13.3 m/s², 12 % short.

**Check: the first slow corner** (12.0 to 13.0 s, 23.6 to 24.9 m/s,
steer −0.06 to −0.20). The road wheels read 2.6° to 9.5°, which is
41.85° × the previous step's steer within 0.01°; the lateral
acceleration is 11 to 13 m/s² with single samples to 22 (path radius about 47 m). Under the pad's
speed-narrowed lock the same steer values would give under 1°.

**Check: the first corner** (300 to 400 m, 12.1 to 16.0 s, 24.2 to
30.4 m/s, second gear, mostly at part or full throttle). The car turns
left. From 12.99 to 14.6 s the AI cuts the inside over dirt: the front
left wheel is on surface 1 for 43 % of the window and the rear left for
41 %. From 12.31 to 12.59 s the inner wheels leave the ground (the front
left on 19 steps, the rear left on 11), so the steady part of the corner
is 14.7 to 16.0 s: 88 steps, all four wheels down on asphalt, a_lat
−11 to −15 m/s². The tyre's per-wheel state there (medians, N; α from
the contact velocities above), and over the whole window:

| Wheel | 14.7 to 16.0 s: load | α | s_y | μ_y | \|F_y\| | F_y / load | Whole window: load | α | \|F_y\| |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| front left (inner) | 2,694 | 2.95° | 0.31 | 0.73 | 3,110 | 1.18 | 2,688 | 2.76° | 2,973 |
| front right (outer) | 6,550 | 2.85° | 0.34 | 0.67 | 7,834 | 1.18 | 6,432 | 2.71° | 8,260 |
| rear right (outer) | 5,638 | 2.24° | 0.26 | 0.60 | 5,846 | 1.03 | 5,358 | 2.15° | 6,313 |
| rear left (inner) | 2,618 | 2.30° | 0.24 | 0.69 | 2,539 | 0.97 | 2,537 | 2.19° | 2,412 |

The tyre law above, fed the oracle's slip angles, slip ratios, loads,
surfaces and AI grip factor, gives each wheel's traced F_y with a median
ratio of 1.002 to 1.004 (5th to 95th percentile 1.001 to 1.02) over the
whole window. The four lateral forces sum to 12.5 m/s² of the car's mass
(traced 12.47, rebuilt 12.50, median). Projected on the body's lateral
axis with the fronts' steer, the tyre forces give −12.5 m/s² over the
window, where the lap's `a_lat` reads −11 to −15. No tyre is near its
peak: s_y is 0.2 to 0.5. The peak F_y / load falls with load, through
the curves' `FrictionScale` pair: on a front wheel about 1.74 at 1.7 kN,
1.64 at 4.3 kN, 1.57 at 6.2 kN and 1.50 at 8 kN.

Two terms carry the corner. **The compound's `TorqueFreeLatFrictionScale`
(1.8)**: without it the same slips give 6.9 m/s², which is the 5 to
8 m/s² an engine without it reaches, with its front axle saturating at
8 to 15° of lock. **The AI's grip factor on dirt** (see "What the AI's
controls mean"): without it the window gives 11.1 m/s² (about 11 % less
from 322 to 365 m, where a wheel is on dirt).

**Load transfer in the corner.** Each wheel's load is its spring force
(rate × compression) plus its damper force plus the anti-roll bar's
(confirmed: the remainder after spring and bar has a median of −0.5 to
+0.3 hundred N on each wheel over 14.7 to 16.0 s, the damper's swing).
Over 14.7 to 16.0 s each front wheel's load moves by 1,920 N from the
inner to the outer wheel and each rear wheel's by 1,610 N, so the front
axle takes 55.5 % of the lateral load transfer (quartiles 54 to 56 %).
The roll stiffness from the springs and bars predicts 58 %: per axle the
springs give k_s × t² / 2 and the bar k_bar × t², with k_s = 855 and 645
(100 N/m), k_bar = 144.1 and 96.05 (100 N/m), and tracks t = 1.541 and
1.530 m, which is 1,358 front against 980 rear (100 N·m/rad). The bars
carry 25 % of the front's transfer and 22 % of the rear's (traced; 25 and
23 % predicted). The front's share is about its 57.5 % share of the
weight, so the split does not overload the front. **Arm:** the size of
the transfer matches the lateral tyre forces acting 0.28 m below the
centre of mass (0.278 m, quartiles 0.273 to 0.283), the same as the
0.27 m pitch arm of scenario B. For M3, apply the tyres' lateral forces
through the same 0.27 to 0.28 m arm as the longitudinal ones, not at the
contact patch (0.47 m below the centre of mass). At the contact patch an
engine moves 1.7 times too much load onto the outer wheels, which
saturates the outer front first.

**Check: speed in a full-throttle corner** (Q40, 2026-11-21). From
`lap.jsonl`, samples at gas ≥ 0.97 for ±0.1 s, no brake, the clutch
engaged, one gear, all four wheels down on asphalt, binned by gear, speed
and the window's mean |a_lat|. The acceleration is the one along the
path (velocity · acceleration / speed), with gravity along the path
removed. Do not use `a_long` for this: it is along the body's forward
axis, which in a corner points about 1.5 to 2° inside the velocity, so it
reads a_lat × β higher (2.37 against 1.97 m/s² in the first row). The
slip angles are kinematic, from the body point's velocity, the yaw rate
and the axle arms (1.133 m front, 1.532 m rear: the 57.5 % front weight on
the 2.665 m wheelbase) with the road wheels at 41.85° × the previous
sample's steer. In the first corner (14.7 to 16.0 s) that gives 2.95°
front and 2.30° rear, against the traced 2.85 to 2.95° and 2.24 to
2.30°.

| Gear, speed | \|a_lat\| | Along the path | Straight, same bin | Cornering cost | a_lat · Σ w sin α | α front | α rear | Samples |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 3rd, 130 to 140 km/h | 12 to 14 | 1.97 | 2.42 | 0.46 | 0.68 | 3.4° | 2.6° | 31 |
| 3rd, 130 to 140 km/h | 14 to 16 | 1.79 | 2.42 | 0.63 | 0.80 | 3.6° | 2.2° | 29 |
| 3rd, 140 to 150 km/h | 10 to 12 | 1.78 | 2.27 | 0.49 | 0.54 | 3.5° | 2.5° | 21 |
| 3rd, 140 to 150 km/h | 12 to 14 | 1.83 | 2.27 | 0.44 | 0.62 | 3.2° | 2.5° | 22 |
| 2nd, 80 to 90 km/h | 10 to 12 | 3.42 | 3.92 | 0.50 | 0.53 | 3.2° | 2.5° | 45 |
| 2nd, 100 to 110 km/h | 10 to 12 | 2.84 | 3.25 | 0.41 | 0.45 | 2.5° | 2.2° | 28 |
| 2nd, 100 to 110 km/h | 12 to 14 | 2.85 | 3.25 | 0.40 | 0.58 | 2.8° | 2.4° | 14 |

All accelerations in m/s². The corner and straight samples of a bin run
at the same rpm within 2 %, so the engine's torque is the same. So at full
throttle the oracle loses only 0.4 to 0.6 m/s² to a 12 to 15 m/s² corner,
0.7 to 1.0 of the drag that F_y across the wheel's heading predicts (the
kinematic angles carry the Ackermann and sample noise, so the prediction
is high rather than low). The corner samples come from four stretches of
one run (15.1 to 15.6, 21.4 to 23.2, 26.4 to 27.4 and 33.0 to 34.6 s).
Samples within 0.1 s of the throttle reaching 1 are not used.

**The 600 to 650 m stretch** is not all asphalt for the oracle: its left
wheels are on dirt from about 622 to 647 m (the AI's grip factor reads
1.21 front and 1.23 rear there), and the road climbs.

| Distance | t | Speed | d(speed)/dt | Along the path, gravity removed | Grade | \|a_lat\| | α front | α rear |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 600 to 622 m, asphalt | 21.70 to 22.27 s | 131.7 → 135.3 km/h | 1.78 | 1.94 | −0.17 | 13.7 | 3.1° | 2.2° |
| 622 to 647 m, left wheels on dirt | 22.28 to 22.93 s | 135.4 → 138.0 km/h | 1.10 | 1.93 | −0.94 | 13.0 | 2.2° | 1.3° |
| 647 to 662 m, asphalt | 22.95 to 23.32 s | 138.0 → 138.5 km/h | 0.37 | 1.43 | −1.07 | 14.2 | 5.1° | 3.6° |

The oracle's front tyres there run at about 3° of slip, a normalised
angle s_y of about 0.3 (the first corner's 0.31 to 0.34 at 2.9°). At
s_y 0.5 to 0.8 a front tyre runs about 4.5 to 7°, which costs about 0.3 to
0.8 m/s² more at 13 m/s² by the rule above. That is under half of a 2.5
to 3 m/s² gap between a car that loses speed and the oracle on the same
stretch, so cornering drag alone does not explain such a gap; the rest is
open.

### Files and format

The engine reads `.local/re/physics/oracle-lap/` on multivac (copy it
beside the engine's oracle data):

- **`lap.jsonl`**: one line per 1/60 s of simulated time, from 2 s before
  the start to 1 s after the finish (frames −120 to 2,387), then the
  run's final `dlc.rally.race_trace` event. Each sample is an
  `fh1.physics_trace` event that `physics-behaviour.py` reads as it stands
  (`summary lap.jsonl --clock-hz 60`), with `mode` 3 and `frame` =
  round(t × 60). It adds these keys:

| Key | Meaning |
| --- | --- |
| `t_s` | simulated time from the start signal, s |
| `cars` | `0:R34:0:speed:rpm:gear:gas:brake:steer`, the nine fields of the trace format (speed in m/s; gear −1 reverse, 0 neutral) |
| `x`, `y`, `z` | the body reference point in the game frame of [FORMAT-COLLISION](../formats/COLLISION.md#coordinate-frame-and-units), m |
| `yaw_deg` | heading, the angle of the body's forward axis from +z towards +x |
| `forward`, `up` | the body's z and y rows (unit vectors) |
| `vx`, `vy`, `vz` | velocity, m/s, world |
| `a_long`, `a_lat` | acceleration along the forward axis and along the body's x row, m/s², from the velocity 1/120 s either side. `a_lat` is negative while `yaw_deg` falls |
| `clutch`, `handbrake` | the other two control words |
| `distance_m` | path length of the body point from t = 0 |
| `surfaces`, `contact` | each wheel's surface index and contact flag (front left, front right, rear right, rear left, probable) |
| `ai_grip` | the AI's grip factor on dirt, front axle and rear axle, interpolated like the positions (1 off dirt) |

- **`lap.json`**: race, gate, start state, settings (the tables above) and,
  per run, the checks: race and lap time, launch delay, gate crossings,
  ABS steps, peak accelerations, surface shares, step dt range and how
  many control words were repaired.

**Control words.** The controls read at a step's entry are cleared
between steps now and then (finding "controls at step entry are not the
step's input"). A lone exact zero between two non-zero neighbours is
replaced by their mean: 713 and 748 words in runs B and C. No step is
left with gas and brake both 0 for one or two steps between full-throttle
neighbours. Positions and speeds need no repair. Take gas and brake against `distance_m` for the
replay.

**Clean lap.** No car contact (the field is empty). Wall contact is
inferred, not read: no sample shows a speed loss beyond braking, and the
collision pulses are not in the trace. The peaks are 1.73 g longitudinal under
braking at 40 m/s (brake 0.45) and 1.3 to 1.8 g lateral in
the two slow corners, with single 60 Hz samples up to 3.0 g over the dirt
edges. Those peaks match the yaw rate times the speed (17.3 m/s² against
17.5 at 31 s), so they are cornering. The 1.7 to 1.8 g figures fit the
tyre's peak F/load of about 1.8 under "Scenario B".

### What the engine must reproduce

- **Gate:** the race time from its own start signal to its body point
  crossing the plane above, within 2 % of 38.78 s (38.01 to 39.56 s).
  Report the run in `physics-behaviour.py compare` against `lap.jsonl`.
- The engine needs friction for asphalt and dirt (surfaces 0 and 1): the
  AI's line cuts two corners onto dirt. The tyre's lateral use of the
  surface columns is under "Off-road surfaces" (confirmed on this lap);
  the engine also needs the AI's grip factor on dirt (`ai_grip`). The 2 %
  gate depends on both.
- For `compare` to see a race time, the engine's own file needs `mode` 3
  samples and a final `dlc.rally.race_trace` event with `started`,
  `ended` and `end_reason` the strings "1" and `time_72` its race time.
- The route's frame numbers (snapshot 1800, start near 2750) are output
  frames, which depend on the machine; re-check them on another host.
- The engine's start is the same standing start: idle, first gear, gas at
  t = 0. Its own clutch phase sets the first 0.5 s.

## Unknowns

| Part | State | What closes it |
| --- | --- | --- |
| Lateral tyre | confirmed on one compound at slip angles up to about 0.5 of the peak; the width scale's clamping and the arcade curve not checked | a second compound and a corner near the peak |
| Grip factor on dirt | rule confirmed from the AI controller's writer ("What the AI's controls mean"); its ramp input matches the yaw rate (probable); a pad-driven car keeps 1 (probable: every writer is AI code) | a pad drive onto dirt; the AI's other grip terms in a race |
| Brake torque | the pad's curve confirmed at partial presses and the AI's linear map measured; the per-wheel constant's formula and the bias rule not decoded; one trace unit is about 1,200 N·m by steady partial braking, while full-press stops balance lower on the fronts | a car with other brake columns; the brake model's torque code |
| AI-input mode | the flag, the AI's brake, ABS and steering paths measured on one lap; the flag's writer and the switch in the code not decoded | the code that reads the flag in the brake and steering models; a second AI-driven car |
| Gearbox thresholds | up-shift at about 0.945 × `RedlineRPM` (third about 40 rpm later), braking down-shift at about 6,400 rpm in the lower gear; whether a lift or the brake withdraws a request, and the full-throttle down-shift, open | the gearbox state machine's engaged-state compares |
| Engine inertia and the common 0.71 factor | free-rev J = 0.145 = 0.71 × (engine + flywheel); closed-throttle torque 0.71 × `ZeroThrottleTorqueScale`; clutch 0.72 × `ClutchMaxTorque`, all on one car | the same three fits on a car with other engine, flywheel and clutch rows |
| Drag and rolling resistance | noisy fit, unit of the drag column open; the tyre's lateral force acts across the wheel's heading, so cornering drag is a_lat × the slip angles (confirmed: data flow, and 0.4 to 0.6 m/s² measured at 12 to 15 m/s² on the lap); the surface's `VelDepFriction` drag term probable, which speed its ramps read and its per-wheel scale open | a coasting route in neutral; the term's scale from the wheel step's data flow |
| Boost and `GameTorqueScale` | net 1.00 on one car | the same fit on a naturally aspirated car and a supercharged one |
| Differentials | limited-slip columns named only | a cornering trace under power |
| Steering at speed (pad), assisted steering, stability control | one pad run at 19 to 22 m/s: the lock narrows about as 1 / v² and the wheels move at 20 to 38°/s, rule open; the AI's path has neither | the steering model's code; the steer-speed route at several speeds and stick levels |
| Traction control on | not traced | a launch with the assist on |
| ABS with steering | straight-line release points and duration confirmed; the steering blend probable | a stop with the wheel turned |
| Temperature, pressure, wear, camber | stay within 1 % of 1 on these drives | not needed for M3 |
| Aligning torque | outputs seen, not used here | steering feel, after M3 |
| Other surfaces | grass (surface 2) seen past 110 m | the surface spec |
| Collision shape | out of scope here | [FORMAT-COLLISION](../formats/COLLISION.md) |
| Dirt friction | lateral rule confirmed on the oracle lap (`FrictionScale`, `OffRoadness`, `OffRoadDryPeakSA`, `RearGripMultiplier`); a rear on dirt tabulated for the R34 and checked on the oracle's 622 to 647 m with only the inner wheels on dirt (supports, kinematic slips); an outer rear on dirt not seen in the oracle; the `VelDepFriction` lateral term's size on dirt and the longitudinal peak on dirt not checked | a braking or launch trace on dirt; an oracle corner with the outer wheels on dirt |

## Tolerances

- The oracle repeats its sim-time crossings within 0.4 % (four runs; 0-100 within 0.24 % in two) and
  its braking deceleration within 0.2 % (two runs). The physics-behaviour
  summary on the frame clock repeats only within about 2.5 %.
- The M3 gate is 2 % on 0-100 km/h (sim time) and on scenario B's mean
  deceleration; the intermediate crossings take 2 % or 0.05 s, the larger,
  because the clutch phase dominates the first second.
- Quantities marked measured fit (drag) carry their own
  spread; a miss within those spreads is not an implementation bug.
- Bit-exact agreement is not a goal; the step only has to keep the
  oracle's rate of about 360 Hz (an engine may use 1/120 s with three
  substeps).

## Tests

Oracle side (multivac, run lock, hidden, a copy of the pinned seed):

- `tools/run-fh1-render-test.py config/render-tests/fh1-physics-launch-brake.fh1test --state-root .local/render-seeds/acc9-stock --hidden`
  with `--game-argument=` for each of `--pinyon_shift_physics_trace=6`,
  `--pinyon_shift_physics_oracle=true`,
  `--pinyon_shift_physics_oracle_snapshot_frame=1095` and
  `--pinyon_shift_physics_oracle_trace_ticks=800`. It writes the JSONL
  events and `physics-oracle.bin` (scenarios A and B).
- The same with `config/render-tests/fh1-physics-accel.fh1test` (scenario A's
  0-100; Run C), and with `config/render-tests/fh1-physics-steer.fh1test`, trace
  N = 1 and 600 trace ticks (the turn circle), and with
  `config/render-tests/fh1-physics-steer-speed.fh1test` and the
  launch-brake arguments (the pad's steering and partial brake at speed).
- The oracle lap: `tools/create-oracle-lap-seed.py` (above), then
  `config/render-tests/fh1-oracle-lap.fh1test` on that seed with the trace
  and oracle arguments of "Oracle lap for the M3 gate", twice, and
  `tools/re/oracle-lap.py <run B> --repeat <run C> --meta <json> --output
  .local/re/physics/oracle-lap`. The two race times agree within 0.1 %.
- `tools/physics-behaviour.py summary <result.json>` for the frame-clock
  summary; `tools/re/physics-inject-compare.py` reads the body trace.

Engine side, as unit tests on the R34's rows:

- The inertia from the box rule and the spring, damper and clamp rates
  from the per-mass rule against the values above.
- The substep count n = ⌈dt × 359⌉ for dt 1/120, 1/60 and the clamp.
- The tyre curve read at a load between the two curves, and the sidewall
  factor, against the longitudinal check.
- Scenarios A and B and the turn circle on the analytic ground, against
  the tolerances.
- The oracle lap on the world's collision: the race time from the start
  signal to the gate within 2 % of 38.78 s, following `lap.jsonl`.
