# Spec: race AI for the first M5 race

| | |
| --- | --- |
| Spec ID | `SPEC-RACE-AI` |
| Status | first playable draft for M5: the AI line format, line source and line adherence confirmed; difficulty, skill rolls, rubber-banding and catch-up confirmed from the records and checked on one oracle circuit race; the speed planner (per-car capacity tables, scalars, corner and braking passes) decoded from the records (Q53, 2026-11-20), the capacity queries' inside probable and not checked against a planned-speed trace; overtaking interim; AI car upgrades decoded (Q53 follow-up, masses checked on two races) and the slot order open |
| Written | 2026-11-20, specification role ([CLEAN_ROOM.md](../CLEAN_ROOM.md)) |
| Records | [content findings](../../site/findings/content.toml), "routes and AI lines"; [systems findings](../../site/findings/systems.toml), group "AI opponents" (event AI assignment, AI config, missing id, rubber-band state, catch-up, skill re-roll, per-track override, code-only boosts, rubber-banding measured, rubber-banding in an oracle race, AI line following, dynamic difficulty) |
| Implements it | `shift-engine` race AI module (not yet) |

## What it is

Each opponent is a car driven by a controller that follows the route's AI
line, at a speed set by its skill, and that rubber-bands towards the
player. The controller writes the same three controls a pad does (gas,
brake, steer), in the AI-input mode of [CAR_PHYSICS](CAR_PHYSICS.md#what-the-ais-controls-mean):
linear brake map, steer as a fraction of the full lock, gas not ramped,
automatic gears. This spec covers the line, the speed and steering rule,
difficulty, rubber-banding, the grid's cars and an interim for traffic
between cars. The event, grid and flow are [SPEC-EVENTS](EVENTS.md).

The design is the engine's own: a per-car controller reading a line and a
skill record each step. Only the behaviour below is binding.

## The AI line

**Source.** `aiopenworld.zip`, members `colorado/Ribbon_00/route_NNN.owt`,
NNN the race's `Tracks.RouteId` ([SPEC-EVENTS](EVENTS.md#data-chain)). 46
files: 25 for closed routes (all ribbon-0 circuits on the disc), 21 for
open ones (festival sprints, some showcase routes). Street and nemesis
routes have none.

**Layout** (all big-endian; confirmed on all 46 files: each file's size
is exactly header + points + trailer):

| Part | Size | Content |
| --- | --- | --- |
| header | 32 bytes | the magic `OWTM`; a version, 1; two zero words; the point count n; a closed flag (1 loop, 0 open); two zero words |
| points | n × 48 bytes | per point: the centre (x, y, z, then 0), a lateral vector (x, y, z, then 0), an offset, then three zero floats |
| trailer | 16 bytes | the magic and version again, then 8 zero bytes |

The plan's earlier note ("a 48-byte header") counted the trailer's
16 bytes into the header; the points start at byte 32.

**Meaning** (confirmed on route 158 against the M3 oracle lap, and on
route 143 against eight AI cars):

- The centre points are 1.9 to 2.1 m apart along the road (median 2.02 m
  on route 158), in driving order. A closed line's last point is 2 m
  before its first.
- The lateral vector is horizontal-ish, perpendicular to the centre line
  (cosine with the tangent under 0.05), and its length is the road's half
  width: 2.5 to 8.0 m over the disc, 6.0 m on route 158. It points to the
  side at heading − 90° (yaw measured from +z towards +x).
- The offset is in units of the half width, −0.91 to 1.0 over the disc.
- **The racing line is centre + offset × lateral vector.** The M3 lap's
  car stays on it: its lateral position, in the same units, differs from
  the offset by a median of 0.027 (16 cm) over the lap.
- An open line runs past both ends of the race: on routes 109 to 211 the
  grid is 30 to 580 points after the first point and the finish trigger
  80 to 3,600 points before the last.
- The line carries no speed, no width other than the vector's, and no
  per-point flags.

**Line choice.** `AILineChoices` gives each skill row the odds of lines
1 to 3 (for example skill 3: line 2 at 0.1; skill 21: line 2 always). The
disc has one line per route; what lines 2 and 3 are is **open**. Interim:
every AI follows the one line.

## Following the line

Measured on route 143 (`FR22`, eight cars, four laps): with no car near,
the leading AI kept within a median of 0.28 m of the racing line (90 % of
samples within 0.84 m); in the pack the medians were 0.40 to 0.85 m and
the 90th percentiles 2.9 to 3.8 m (cars moving off the line to pass or
avoid). No AI left the road's half width (|lateral| > 1) for more than
1.6 % of samples.

**Steering (interim, as the M3 engine already does):** pure pursuit on
the racing line, with the steer written as a fraction of
`SteerMaxAngle` ([CAR_PHYSICS](CAR_PHYSICS.md#what-the-ais-controls-mean)).
The M3 replay of the oracle lap with this rule came within 5.5 % of the
lap time; its loss was the line follower putting wheels on dirt.

**Steering at speed (measured 2026-11-21, `EXHIBITION_FEST_003`).** One
hidden oracle race on a pinned seed, the seven stock showcase Minis
(wheelbase W = 2.031 m, `SteerMaxAngle` 42°) logged every frame (about
23,000 AI samples, 15,800 above 15 m/s) with the steer control, the
body's heading and the velocity, against the racing line of route 126.

1. *No speed-sensitive lock.* The AI writes the steer as a fraction of
   the full lock and the road wheels follow it at every speed:
   δ = 41.85° × steer, with no speed narrowing and no rate limit
   (confirmed at the wheels on the R34 under the AI,
   [CAR_PHYSICS](CAR_PHYSICS.md#what-the-ais-controls-mean); the same
   path on the Minis, probable). The pad's lock
   (`SteerSpeedSensitiveMaxGees` and the rest) is not in this path.
2. *What bounds the angle at speed* is only the controller's own output
   and the ±1 range of the steer (±41.85°). Over 25 m/s the Minis used
   a median of 1.4° and a 90th percentile of 4.0°, a 99th of 8.7° and at
   most 13.4°; the largest values were spread over every speed band
   (0.31 × lock at 15 to 20 m/s, 0.32 at 25 to 30, 0.30 at 35 to 40),
   with no pile-up at a bound. The large angles are counter-steer: on
   the window the engine asked about (lap distance 790 to 830 m, 20 to
   25 m/s, full gas), the Minis slide with a body slip β down to −11°
   and a heading 16 to 21° off the line, steer 6 to 9° against the
   bend for about 1 s, and are back within 0.6 m of the line by 815 m.
   A cap near 1.7° removes that counter-steer.
3. *How it steers* (probable form, fitted; the controller is the
   `PredictiveControllerRLH` block of `AIRacing.xml`, whose update code
   was not decoded). The best fit of the measured angle is a look-ahead
   on the line plus a slip term:

   P = the racing line point at arc length s + T v ahead of the car's
   projection s, with T = 1.0 s (the fit is flat from 0.75 to 1.25 s);

   α = the bearing of P from the car, less the body's heading;

   β = the direction of the velocity, less the body's heading;

   δ = 0.27 α + 0.29 β, clamped to ±41.85° (angles in degrees, all
   measured in the steer's rotational sense).

   This explains 69 % of the variance over 15 to 50 m/s (residual 1.6°
   rms of 3.1°; per band 0.71, 0.71 and 0.53). Pure pursuit
   (δ = atan(2 W sin α / D), D the distance to P) fits worse at any
   look-ahead (best 20 to 25 m, residual 1.8 to 1.9° of 2.6 to 3.0°)
   and needs a gain of 1.6 to 1.9 on top. A linear fit on the line's
   curvature k, the lateral error and the heading error puts the
   feedforward at 1.8 to 2.5 × atan(W k) above 20 m/s, so the AI steers
   about twice the geometric angle (the front tyres' slip).

   `AIRacing.xml` gives the controller's look-ahead settings (meaning
   from the names, not decoded): a minimum look-ahead of 0.25 m that is
   blended in between 7 and 17 m/s, and a look-ahead stretched up to 4 ×
   when the dot product of the heading and the velocity falls below 0.98
   (a slip over about 11.5°).

**Interim for the engine:** the rule in 3 with T = 1.0 s (P at least
2 m ahead), no speed-sensitive lock, the steer clamped to ±1 of the full
lock.

**Speed planning (decoded, Q53).** The line carries no speed. Each AI
driver plans one from three per-car capacity tables, its two skill
scalars and the line's geometry, in a corner pass and a braking pass over
the points ahead. The structure, the constants and the formulas below are
confirmed from the records (systems findings, "AI line following and
pace"); the inside of the capacity queries is probable; no trace of the
planned speed exists (`ai.trace` does not log it).

*Per-car capacity tables* (built once when the driver is created). Three
tables of 40 entries over speed, entry n at v = 2.5 n m/s (0 to
97.5 m/s); a lookup takes entry ⌊0.4 v⌋, clamped to 0 to 39, with no
interpolation:

| Table | What the car reports at speed v | Used by |
| --- | --- | --- |
| A_lat(v) | the largest steady lateral acceleration (m/s²) | corner pass |
| A_brk(v) | the largest braking deceleration (m/s²) | braking pass |
| A_acc(v) | the largest forward acceleration (m/s²) | not in these passes |

The car computes them from its own physics. They are not stored in the
database or the line:

- the axle loads: weight from `List_UpgradeCarBodyWeight.Mass` × g
  (9.80665), split by `CMBackFront`;
- the downforce at each axle, the aero coefficients
  (`Data_Car.BodyAeroForwardDownforceFront`, `…Rear` and the fitted aero
  parts of [CAR_PHYSICS](CAR_PHYSICS.md#aerodynamics)) × v², then scaled by
  the planner's aero factor f(v) (below). Only downforce is scaled; lift
  is taken whole;
- each axle's peak tyre force at that load, from the compound's friction
  curves (`List_TireFrictionMultiCurve` and `List_TireFrictionCurve`) at
  half the axle load per wheel, times the axle's grip scale
  ([CAR_PHYSICS](CAR_PHYSICS.md#curves-and-where-they-live));
- load transfer. For A_brk, a fixed point of six passes moves load to
  the front by the deceleration × `CMHeight` / wheelbase and re-reads both
  axles' peak force, each axle's force bounded by its load. A_lat also
  runs six passes (Q53 follow-up, from the records):
  - each wheel's force is its load × the peak friction at that load (the
    light- and heavy-load curves' peaks blended by load, as the tyre
    does) × the wheel's lateral scale × cos(the peak slip angle at that
    load);
  - the rear axle's force is capped at (1 − w) / w × the front's, w the
    front weight share: the yaw balance of a steady turn;
  - each axle moves load from the inner to the outer wheel by its force ×
    a per-axle arm / its track;
  - the sum is × `TorqueFreeLatFrictionScale` (the one value the four
    wheels share) / mass.

  A_brk's sum is × the car's braking friction scale (the wheel's braking
  value × a car factor, × a global unless a car flag is set), / mass,
  plus the aero drag over mass. Both use peak, not sliding, friction, and
  apply `FrictionScale` once, through the curves' peaks.

The result is the summed peak force over the mass. Interim for the
engine: evaluate its own tyre model (SPEC-CAR-PHYSICS) this way at the 40
speeds, with the AI car's own mass.

**Measured tables** (`ai.tables`, a one-off dump per driver added to the
AI trace for Q53; runs on the `FR22`, `FR16` and `EXHIBITION_FEST_003`
seeds, 2026-11-20 and 21). Values
in m/s² at 0, 20, 40 and 60 m/s; braking is stored negated:

| Car (event) | Trace mass | Drivetrain field | A_lat | A_brk | Top speed |
| --- | --- | --- | --- | --- | --- |
| R34, the player's car under the title's AI (both) | 1,560 kg | 2 | 15.31, 15.44, 15.82, 16.39 | 17.23, 17.60, 18.68, 20.33 | 77.6 m/s |
| R34, AI (`FR22` ×2, `FR16`) | 1,531 kg | 2 | 15.87, 16.01, 16.42, 17.02 | 17.88, 18.26, 19.40, 21.12 | 79.0 m/s |
| 419, AWD (`FR22`) | 1,679 kg | 2 | 15.05, 15.10, 15.26, 15.50 | 17.27, 17.48, 18.09, 19.05 | 86.5 m/s |
| 1554, AWD (`FR22`) | 2,294 kg | 2 | 15.53 at every speed | 17.76, 17.87, 18.21, 18.78 | 80.6 m/s |
| 1525, AWD (`FR22`) | 2,476 kg | 2 | 15.25 at every speed | 17.84, 17.96, 18.30, 18.87 | 80.3 m/s |
| 375 or 633, AWD (`FR22`) | 1,237 kg | 2 | 16.35, 16.46, 16.78, 17.25 | 18.31, 18.66, 19.70, 21.31 | 74.4 m/s |
| 1323, AWD (`FR16`) | 1,489 kg | 2 | 16.40, 16.44, 16.54, 16.69 | 18.82, 19.00, 19.53, 20.38 | 79.1 m/s |
| 1103 or 461, RWD (`FR16`) | 1,486 kg | 1 | 15.81, 15.88, 16.10, 16.43 | 17.98, 18.22, 18.92, 20.02 | 83.7 m/s |
| 441, RWD (`FR16`) | 1,187 kg | 1 | 16.58, 16.65, 16.89, 17.22 | 18.42, 18.67, 19.43, 20.61 | 78.1 m/s |
| 1566, the showcase Mini, FWD (`EXHIBITION_FEST_003`, all seven AI) | 606 kg | 0 | 16.22, 16.24, 16.27, 16.32 | 18.73, 19.12, 20.29, 22.23 | 56.3 m/s |

The R34's tables at 20 m/s are 15.44 and 17.60 m/s² on the stock car and
16.01 and 18.26 on the AI's (0.98 of the mass, on an `UpgradeAI` event).
A table that stays flat over speed has hit the yaw-balance cap.

**The Mini 1566** (seven identical tables, Q53 follow-up): 16.24 m/s²
lateral and 19.12 braking at 20 m/s, both C and B scalars as above. The
tyre sets the lateral table, not the yaw cap. Per wheel, at the static
loads (178 kgf front, 125 kgf rear: 606 kg, `CMBackFront` 0.5875 of
the stock body row; corrected 2026-11-21 from `WeightDistribution`
0.64):

- the lateral curves' `FrictionScale` blend by load is 1.139 front and
  1.151 rear (1.18 at 10.2 kgf to 0.93 at 1,019.7 kgf; both curves peak
  at 1.0), so the light-load end dominates on so light a car;
- the width scale is 0.8625: the 145 mm tyre is under the 150 mm end
  and clamps;
- `TorqueFreeLatFrictionScale` is 1.73 (compound 7).

Front 0.5875 × 1.139 × 0.8625 × 1.73 = 0.998 g; rear 0.4125 × 1.151 ×
0.8625 × 1.73 = 0.709 g against a cap of 0.702 × 0.998 = 0.701 g, so
the cap trims the rear by 1 % and the total by 0.5 %. The sum, 1.70 g =
16.7 m/s², less the lateral transfer and cos(α_peak), is the measured
16.22 at rest. The table rises 1.4 % to 97.5 m/s: the Mini has almost
no downforce. A 20.7 m/s² table is 1.27 × the title's; neither the cap
nor the `FrictionScale` pair accounts for it. Leaving out the width
scale alone gives 19.2. On a 50 m radius at C = 0.9 the title plans
27.0 m/s, a 20.7 table 30.5.

**The drivetrain field** is 2 on every four-wheel-drive car above
(`DrivetypeID` 3) and 1 on every rear-drive one (`DrivetypeID` 2). So it
is `DrivetypeID` − 1 (front drive 0: the Mini 1566, `DrivetypeID` 1).

The aero factor is f(v) = 1 up to 15 m/s, then
1 − 0.22 × ((v − 15) / 60.1)^3.8 up to 75.1 m/s, then 0.78. So the
planner counts on 78 % of the downforce at top speed.

*The two scalars* the planner multiplies the tables by:

- cornering C = the skill's cornering value as rubber-banding and
  catch-up leave it ([difficulty](#difficulty-and-rubber-banding)), × 1.0;
- braking B = the skill's braking value × k_B, with k_B = 0.96 for a
  four-wheel-drive car (`Data_Car.DrivetypeID` 3) and 0.94 otherwise
  (confirmed on every race car of two runs; the earlier draft had
  rear-drive, which was wrong). A second driver value is 0.97 for four-wheel drive and
  0.94 otherwise; it is not used in these passes.
- **Boosts clamp them.** While a code-only boost is on
  ([below](#difficulty-and-rubber-banding), the nemesis rival and the
  race-start boost), each scalar becomes min(m × s, max(s, cap)). Here s
  is the scalar, m the boost's skill multiplier (1.5 for the nemesis), and
  the cap 1.25 for cornering and 1.0 for braking. So a nemesis rival with
  rolled cornering 0.90 and braking 0.84 plans with 1.25 and 1.0. A
  scalar already above its cap is kept. `ai.trace` reads the skill object
  before this step, so it never shows the boosted values.
- **When the nemesis skill boost is on (probable).** The boost update
  runs only for race-AI cars, and only after the start boost has ended.
  It then asks whether the car is a nemesis rival. If so, it counts the
  other race-AI cars and those of them ahead of it in route progress.
  The 1.5 skill multiplier and +0.3 torque apply only while at least one
  other race AI is ahead. Otherwise, with no other race AI in the race at
  all, a torque-only variant applies: it ramps with the rival's gap
  behind the player between two distances (50 and 100 m in the finding)
  and ends near the finish. It leaves the skill scalars at 1. A
  one-on-one nemesis race (`NR02`) therefore never gets the skill boost:
  its rival plans with its rolled scalars. The torque variant's size is
  a tunable not read here (interim: none). The start boost also carries
  a skill multiplier, ramped to 1 with the torque, whose start value is
  not read (interim: 1).

*Corner pass* (per line point i, every 2 m):

1. Take the racing line's points i − 7, i and i + 7 (14 m chords), or
   i − 4, i, i + 4 at points the line object flags (the flag's meaning is
   open; interim, no point flagged). Their circle gives the horizontal
   curvature κ (1/m) and the vertical curvature κ_v (1/m, positive in a
   dip). From points i − 1 and i + 1 take the grade s_g (rise over run
   along the line).
2. Take θ, the road's bank across the line at point i, from the surface
   normal: positive when the road leans into the turn. The grade also
   enters this angle through m_s (step 6); how exactly is open. The engine
   can take θ from the collision mesh under the point (interim: 0 where it
   has no normal).
3. With μ = C × A_lat(v) / g, the corner speed solves:

   v² = g (sin θ + μ cos θ) / ( |κ| (cos θ − μ sin θ) − 0.75 κ_v (sin θ + μ cos θ) )

   where 0.75 is `SpeedComputerSlopeCurvatureModifier` of the race's
   `AIRacing.xml` set (`default` 0.75, `freeroam` 1.0). A negative
   result, or κ = κ_v = 0, means no limit (1,000 m/s). Because A_lat
   depends on v, repeat with the new v, up to 10 times, until ⌊0.4 v⌋ stops
   changing. With θ = 0 and κ_v = 0 this is v² = C × A_lat(v) / |κ|, the
   form of the old fit.
4. At a flagged point multiply by 0.95. Cap at the car's top speed (a
   value the car reports; interim the car's top speed from the engine's
   own physics).
5. On an open line, the last 10 points get 0 when the line asks for a
   stop at its end (a line flag; interim off).
6. Also keep, per point, the along-line gravity term
   a_g = −9.81 × m_s × s_g, with m_s = `SpeedComputerSlopeModifier` (1.0
   in every set).

*Braking pass* (each update, from the car's point j₀ forward). The pass
takes the 210 points ahead (420 m; fewer near an open line's end;
probable) and walks them backwards from the farthest:

1. v_lim(j) = min(v_carry, the mean of the corner speeds at j − 1, j and
   j + 1), at least 0.001 m/s. The first point walked starts from
   v_carry = 1,000.
2. The braking the corner leaves, signed (negative is deceleration):
   a(j) = −B × A_brk(v_lim) × √(1 − min(v_lim² / v_c(j)², 1)) + a_g(j),
   with v_c(j) the point's corner speed and a_g = −9.81 × m_s × s_g
   (negative uphill). So a car at its corner speed has no braking left,
   the friction circle; an uphill grade adds to the braking and a
   downhill grade takes from it. The title stores the braking table
   already negated, so its sum has this sign (confirmed, Q53 follow-up).
3. Carry to the point before (2 m back):
   v_carry = v_lim − 2 a / v_lim from 10 m/s up, and
   v_carry = √(v_lim² − 4 a) below 10 m/s.

The target speed at the car is v_lim at j₀. The planner also takes the
minimum with a second estimate built from the same scalars and tables,
which is not decoded (interim: none).

*Rubber-band mistakes* act through C and B. Over-braking (B = 7.5) or
over-cornering (C = 5.5) multiplies A_brk or A_lat in these formulas, so
the car plans braking and corner speeds it cannot reach.

**Throttle and brake** (interim, unchanged): full gas below the target,
lift or brake above it. The AI's gas jumps between 1 and near 0 within a
step ([CAR_PHYSICS](CAR_PHYSICS.md#what-the-ais-controls-mean)).
**Grip on dirt:** the AI-only grip factor of CAR_PHYSICS applies to AI
cars on dirt.

**What the old fit becomes.** "Cornering × 1.7 g" stood for C × A_lat(v),
and "braking × 2.0 g" for k_B × A_brk(v). The passes above replace both.
The fit's constants were tuned for the old, simpler passes, so they are
not a calibration for the tables. The calibration is the measured R34
tables (16.0 and 18.3 m/s² on the AI car at 20 m/s), not 16.7 and
20.9. Two parts of the
title's rule change the pace on every route, not only for other cars, and
an engine without them is off by route:

- the 14 m chords (the fit used 8 m);
- the three-point mean, the friction circle, the bank and the vertical
  curvature.

**What the oracle shows per car.** The corners are measured per car with
`tools/re/race.py corners RUN`: the car's own path, v²κ in curves, at part
throttle. Within one route the AI cars differ by little, whatever their
mass or drivetrain. Between routes the same car differs more. On `FR16`
the R34 corners at 9.7 m/s². The three 1,500 kg cars (two rear-drive,
one four-wheel-drive) corner at 9.4 to 10.3 and the three rear-drive cars
of 1,200 to 1,300 kg at 8.9 to 10.0. On `FR22` the same R34 corners at
10.7 and 10.8. So in the oracle, the FR16 cars'
pace deficit is not their corner speed. An engine that plans 1.7 g × C
(10.5 to 11.7 m/s²) there already corners faster than the oracle. It
loses time elsewhere: on its braking, its acceleration or its line. On
`NR02` the nemesis Challenger (1,882 kg) corners at 11.1 m/s². Its
controller ran skill 31 (Med 36 plus the driver's modifier), with
rubber-band row 43, rolled cornering 0.823 to 0.890 (mostly 0.84 to 0.86)
and braking 0.82 to 0.88. With no skill boost on a one-on-one race, that
implies A_lat ≈ 13 m/s². An engine that plans this car at 1.7 g × 0.86
(14.3) asks more, so its 23 % deficit is not the planner's corner speed
either.

## Routes with no AI line

Street and nemesis routes have no `OWTM` file and the disc has no other
line for them (`colorado.owr` and `colorado.oww` are empty stubs). On the
two oracle checkpoint races ([SPEC-EVENTS](EVENTS.md#checkpoint-races-street-and-nemesis))
the AI drove on the road graph of [SPEC-TRAFFIC](TRAFFIC.md) (`colorado.nav`):

| Measure (each AI car, samples every 0.2 s) | Route 186, 7 AI | Route 61, 1 AI |
| --- | --- | --- |
| distance from the nearest nav road's centre line, median | 1.0 to 2.7 m | 1.8 m |
| the same, 90th percentile | 3.7 to 5.5 m | 4.4 m |
| side of that centre line (+ left of travel), median | −0.7 to +0.3 m | 0.0 m |
| the same, 10th and 90th percentiles | −4.5 to −2.4 m, +1.8 to +4.8 m | −4.1, +3.1 m |
| distance from the straight lines between checkpoints, median | 8 to 10 m | 21 m |
| distance from the `route_waypoint` polyline, median | 10 to 12 m | 23 m |
| distance from the nearest other AI car's path, median | 1.1 to 1.7 m | |

So the AI follows the roads between the checkpoints, spread over the whole
road around its centre line (both sides, about ±4.5 m), not a line built
from the checkpoints or the waypoints, and not one traffic lane; the cars
follow nearly the same path (1.1 to 1.7 m apart), as on a racing line.
The player's car under the title's AI did the same (1.6 and 2.0 m).

Interim for the engine:

- **Route:** the shortest path on the nav road graph through the
  checkpoints in order (grid → 00 → … → last). Not checked against the
  game's own route choice, only that every AI sample was on a nav road;
- **line:** the centre line of that path as the line's centre, a half
  width of 4.5 m (the measured spread; the lane count is open in
  SPEC-TRAFFIC), and a racing offset the engine computes to the inside of
  bends, as the OWTM lines have; then the speed, braking and steering
  rules of [following the line](#following-the-line);
- **traffic:** the race's traffic is on; the `streetrace` set of the AI
  tunables (`AIRacing.xml`) says pass on the right, track-edge avoidance
  off, and a wider clearance for traffic cars (0.35 m) than for AI (0.2 m)
  or the player (0.3 m). How the cost weights combine is not decoded;
  interim, the avoidance rule of [traffic between cars](#traffic-between-cars-interim)
  with traffic cars as obstacles;
- **resets:** the `streetrace` set resets a car stuck within 1, 4 or 8
  waypoints for 25, 30 or 35 s, slower than 3 m/s for 25 s, upside down
  for 3 s, or fallen 50 m (cancelled once it moves 20 m).

Confidence: the road-graph following is measured on two routes
(probable); the route choice, the line within the road and the pass and
avoidance costs are interim.

## Difficulty and rubber-banding

Confirmed from the records (systems findings "AI opponents") unless
marked; checked on the `FR22` oracle race.

**Skill, temperament and rubber-band row** at the race's start:

1. Take the event's `AISkill<d>`, `AITemperament<d>` and `AIRubberband<d>`,
   d the difficulty (Easy, Med, Hard, Pro; the player's setting; the
   oracle ran Med).
2. Add each driver's `AIPlayers.SkillModifier` and `AggroModifier`; clamp
   skill to 1 to 80 and temperament to 1 to 10. On `FR22` (Med skill 50)
   this gave skills 50, 45 (the driver with modifier −5) and 51 (+1).
3. The rubber-band id: the event's, plus the driver's `RubberBandModifier`
   only when the id is 1 to 10. An id below 1 (0 on 81 events) takes the
   skill row's `Rubberbands_id` (`FR22`: skill 50 → row 6, skill 45 →
   row 5). An id with no row gets built-in values: rubber band from 100 m
   ahead, no torque cut, no catch-up.
4. The `AISkills` row gives braking and cornering minima and maxima, the
   distance behind for maximum performance (10 to 25 m), torque scales and
   the far-behind boost (off on every stock row).

**Skill roll.** Braking and cornering are drawn uniformly between the
row's minimum and maximum at the start and again whenever a threshold is
crossed; an AI more than `DistBehindForMaxPerformance` behind the player
takes the maxima (a step, not a ramp). On `FR22` the traced values stayed
inside the rows' ranges (skill 50: braking 0.686 to 0.763, cornering 0.63
to 0.70), and two leaders also showed 1.000 and 1.250 for some samples
(see catch-up; open why the leaders).

**Gap.** The controller's gap to the player in metres along the route,
positive when the AI is ahead.

**Rubber-band mode** (only while the AI is ahead of the player or level,
at least `StartRubberbandingDistance` ahead, and its row has mode
choices):

- past `StartTorqueCutDistance`: torque cut, the engine torque ×
  (1 − r × `TorqueCutFactor`), r rising linearly from 0 at
  `StartTorqueCutDistance` to 1 at `MaxTorqueCutDistance`;
- otherwise a mode drawn from `AIRubberbandModeChoices` by relative
  frequency (below);
- `MaxRubberbandingEffectDistance` has no effect (probable).

**When a mode is drawn.** The mode is drawn again whenever the AI's race
place changes or its gap crosses one of `StartRubberbandingDistance`,
`StartTorqueCutDistance`, 0 (level with the player) or
−`DistBehindForTorqueBoost` (confirmed). It ends when the conditions above
fail; the AI then goes back to its rolled braking and cornering.

**The draw.** The rows of the AI's `AIRubberbands_id` are taken in `Id`
order; their `RelativeFrequency` values are summed into a running total, a
uniform number u in [0, 1) is drawn, and the first row whose running total
is at least u wins (the last row if none). The totals are not normalised:
every multi-row set on the disc sums to 1.0, and the single-row sets
(frequency 100) always win. `Region` selects a set of up to three rows;
every row on the disc is region 0, and the region is 0 unless a per-place
table is switched on (no stock data does; probable). An id with no row uses
three built-in choices: under-cornering (running total 0.67, `Amount`
0.45), under-braking (0.96, 0.35) and over-braking (1.0, 1.0).

**Mode ids** (`AIRubberbandModes_id`; confirmed from the mode names and
the mode switch, and modes 3, 4 and 8 checked on three oracle races).
"Braking" and "cornering" are the AI's two performance scalars, the values
the skill roll sets (row minimum to maximum) and catch-up pulls towards 1.0
and 1.25:

| Id | Mode | Effect while on |
| --- | --- | --- |
| 0 | none | the rolled braking and cornering |
| 1 | under-braking | braking = max(the skill row's braking minimum − `Amount`, 0.25); cornering as rolled |
| 2 | under-cornering | cornering = max(the row's cornering minimum − `Amount`, 0.25); braking as rolled |
| 3 | over-braking | braking = 1 + `Amount`; cornering as rolled |
| 4 | over-cornering | cornering = 1 + `Amount`; braking as rolled; the cornering grip term below is off |
| 5 | throttle lag | both as rolled; a throttle lag of `Amount` (unit open) |
| 6 | brake lag | both as rolled; a brake lag of `Amount` |
| 7 | throttle and brake lag | both as rolled; both lags of `Amount` |
| 8 | torque cut (not in the table: chosen by distance) | braking and cornering = the row's minima; torque cut as above |

So `Amount` is an absolute change to a scalar, not a factor, and does not
depend on the gap, the skill or the difficulty. The disc uses only modes 0,
3 (`Amount` 6.5, braking 7.5) and 4 (`Amount` 4.5, cornering 5.5), at 3 to
10 % of draws (rows 5 to 10; rows 1 to 4 and 21 to 44 are none only). A
scalar far above the catch-up ceiling makes the AI plan its braking or
corner speed as if it had several times its grip, so it arrives too fast:
a deliberate mistake by a leading AI. With the planner of "Following the
line", 7.5 means braking from 7.5 × 2.0 × g and 5.5 a corner speed of
√5.5 ≈ 2.3 times the nominal one; how the title's own planner uses the
scalar is not decoded. The lag modes are not used on the disc.

**How long the mistake lasts (measured).** In the oracle traces (2 Hz) the
scalar 1 + `Amount` held for 1 to 4 samples (0.5 to 2 s) and then fell
back to the rolled values while the mode id stayed set until the next
draw: in 3 races, 32 over-braking and 17 over-cornering samples showed the
raised scalar, and 4 and 17 more showed the mode with the rolled values.
What restores the scalar is open; interim: hold the mistake for 1 s, then
use the rolled values until the next draw.

**Skill-level cheat terms (no effect on the disc).** `AISkills` also has
`NominalCheatLevel` and `TorqueBoostCheatLevel`, 0 on every row. Modes 0,
5, 6 and 7 reapply the nominal level and modes 1 to 4 and 8 set it to 0; a
level L scales two driving terms by 1 + 0.025 L and 1 + 0.05 L (what they
drive is open). An engine can ignore the level while the data has 0.

Checked on `FR22`: the two leaders were in a rubber-band mode on 97 and
98 % of their samples (2 a second), the third on 71 %, and the cars
behind the player on 0 to 49 %; the deepest torque cut was 0.933 at a gap
of 200.5 m, which is 1 − (200.5 − 140)/(500 − 140) × 0.4 = 0.933 for row 6
(140 m, 500 m, 0.4). Under the oracle's settings no car caught up beyond
4 % of its samples.

**Catch-up** (confirmed; Q53 follow-up 2026-11-21 for the exact pull
and the reference car). Measured to the player, not the leader: the
reference is the best-placed car that passes the controller's human
filter (an AI that is itself that car skips catch-up). With n = the
AI's place − the player's place, d = how far the player is ahead along
the route, and the row's distances:

- on when no rubber-band mode is on and d > `StartCatchUpDistance` +
  `CatchUpGapPerPosition` × n; off again when d < `StopCatchUpDistance`
  + `CatchUpGapPerPosition` × n (hysteresis);
- while on, with f = `CatchUpFactor`, braking b and cornering c (the
  rolled or far-behind values): b′ = b + f (1.0 − b), c′ = c + f (1.25 −
  c); f ≥ 1 gives 1.0 and 1.25 outright, f ≤ 0 nothing. Then the
  boost clamp of the speed planner. No torque.

Row 6 (skill 50 on Med): rubber-banding from 10 m ahead, torque cut
from 140 m (× 0.6 at 500 m, `TorqueCutFactor` 0.4), catch-up on at
60 + 20 n m, off at 40 + 20 n m, f = 0.8. So a skill-50 AI one place
behind and 80 m back plans with b′ = 0.763 + 0.8 × 0.237 = 0.953 and
c′ = 0.70 + 0.8 × 0.55 = 1.14: 63 % more cornering than its own
maximum. Row 5: torque cut 160 to 600 m, f = 0.9; row 7: 120 to 400 m,
f = 0.7; row 43 (`NR02`): rubber-banding from 50 m, torque cut 600 to
1,200 m × 0.1, catch-up 40/20 m, f = 0.8.

**What else compresses the field (Q53 follow-up): nothing beyond the
player-relative rules.** The field is held together around the player
from both sides: AI ahead by the rubber-band modes and the torque cut,
AI behind by the far-behind maxima (more than
`DistBehindForMaxPerformance`, 20 m on rows 45 to 52, behind the player:
the row's braking and cornering maxima) and catch-up on top. There is no
torque or speed boost while behind on stock data:
`DistBehindForTorqueBoost` is 0 on skill rows 1 to 80 (1.0 only on rows
201 to 207, which no event uses) and `FarBehindTorqueBoost` is 1.0 on
every row. Checked on the oracle traces (2 Hz, AI only):

- torque never above 1.000 on `FR24`, `FR01` or `NR02`; the values below
  1 are torque cuts more than 140 m ahead (min 0.933 on `FR24`, 0.806 on
  `FR01`);
- every sample more than 20 m behind the player has the row's maxima
  (skill 50: 0.763 and 0.700; `FR01`'s skill 56: 0.725 and 0.640);
- catch-up was on only while the AI was behind the player in place: 119
  of 709 such samples on `FR24`, 159 of 593 on `FR01`, 1,420 of 3,488 on
  `FR22`, and on none of the samples where an AI was ahead of the
  player (801, 809 and 2,359), however far it trailed the leading AI;
- the trace's braking and cornering are the rolled values; catch-up
  writes its pulled values to the planner, so the trace does not show
  them.

With the player's path replayed, the title's spread on `FR24` (3.8 s,
every AI within 3.8 s of the player's 108.77 s) comes from these rules.
An engine tail 10 to 15 s back points at one of them missing or weaker:
the far-behind maxima step at 20 m, the catch-up pull (not a factor on
the scalar), the 20 m per place in the thresholds, or the torque cut
and mistakes on the cars ahead.

**AI-only grip terms.** The AI controller also writes the tyre's AI grip
factor ([CAR_PHYSICS](CAR_PHYSICS.md#what-the-ais-controls-mean)): a term
on dirt (the rule is there), a cornering term that over-cornering switches
off, a heavy-braking term and a term set on entering some controller
states. On the oracle lap all but the dirt term were 0; their sizes in a
race are open (interim: 0).

**Code-only boosts (probable):** a race-start torque boost by grid place
(0.4 on pole down to 0.1 last, held for 300 m, gone over the next 700 m)
and a nemesis rival boost. The first race includes the start boost.

**After the race:** the profile's skill moves by `AISkillAdjustments` for
the player's time ratio (dynamic difficulty). Not needed for the first
race.

**Per-track overrides** (`TrackSpecificAI`) name tracks that do not exist:
ignore.

**Option for the engine:** a "no rubber-banding" setting (the Pinyon
Shift option) sets every rubber-band, torque-cut and catch-up distance
out of reach, the factors neutral, and the far-behind maxima off.

## The opponents' cars

- One car per `EventParticipants` row: `Ordinal` is the car's
  `Data_Car.Id` (confirmed on `FR22`). `ColorSequence`, `LiveryLevel`
  and `TuningLevel` choose its paint and tune (not needed for the first
  race: stock paint).
- **Upgrades** (Q53 follow-up, decoded from the records 2026-11-21; masses checked
  on `FR01` and `FR22`). On an `UpgradeAI` event each AI car gets its own
  scales, solved for a target PI. See [AI car upgrades](#ai-car-upgrades).
- **Slots:** [SPEC-EVENTS](EVENTS.md#grid) (open; interim by row order).
  The measured grids of `FR06` and `HEADLINE_EVENT` are in
  [Oracle grids](#oracle-grids-and-the-tail-on-fr06-q53-follow-up).

### AI car upgrades

`GameTunableSettings.ini` `[AIAutoUpgrades]`: `MinMassScale` 0.9,
`MaxTorqueScale` 1.4, `MaxFrontTireFrictionScale` and
`MaxRearTireFrictionScale` 1.2, `Iterations` 10, `FakedPIRange` 5,
`PIAdditionForFaking` 300.

**PI in shown points.** The rule works on the shown index of
[SPEC-GARAGE-UPGRADES](GARAGE_UPGRADES.md#class-bands-and-the-shown-index)
(the code takes D(k−1) + 1 + the band fraction × 100, truncated, inside
the band). Class C runs 301 to 400, B 401 to 500, A 501 to 600.

**1. The target PI, per car** (decoded, confirmed for the rule;
probable that the player's PI is the input). The two settings fake each
AI car's PI. With P the player's car's points, C the AI car's own
points, and the event class (`Events.TargetClass`) running from lo to
hi points:

- if P ≤ C + 300 (`PIAdditionForFaking`): start from P. If
  hi − 5 ≤ P + 5 use hi − 5; then if that − 5 ≤ lo + 5 use lo + 5 (5 =
  `FakedPIRange`). Add an offset r, one step of a linear congruential
  generator on the car's `Ordinal` v, so it repeats for the same car
  (measured: the hidden `FR06` and `HEADLINE_EVENT` runs give every
  car's offset from its `Ordinal`, 14 of 14):

  x = (214013 · v + 2531011) mod 2³² (unsigned 32-bit; 214013 =
  0x343FD, 2531011 = 0x269EC3)

  u = ⌊x / 2¹⁶⌋ mod 2¹⁵ (bits 16 to 30 of x, 0 to 32767)

  k = u mod 5; r = +k for odd k, −k for even k, so k = 0, 1, 2, 3, 4
  gives r = 0, +1, −2, +3, −4.

  Worked example (California, `Ordinal` 1062, `FR06`): x = 229,812,817
  (0x0DB2AA51), u = 3506, k = 1, r = +1; the base target was 507, and
  the logged faked PI 0.65670 shows as 508. The 599XX (1171) gives
  x = 253,140,234, u = 3862, k = 2, r = −2, but its flag overrides it.
  A flag byte on the participant forces r = +5
  (set on one car per event in both runs: the Camaro ZL1 on `FR06`, the
  599XX on `HEADLINE_EVENT`; what sets it is open).
  Clamp to lo..hi;
- if P > C + 300: the target is C + 300;
- (a second form, without a player car: min(C + 300, hi), less k when
  a flag is set.)

So the field does not aim at the class cap: it aims at the player's
points pulled 5 inside the class, ±4. With the stock R34 (461 points) as
the player:

- on `FR01` (class C, 301 to 400) every AI aims at 395 (391 to 398);
- on `FR22` (class A, 501 to 600) every AI aims at 506 (502 to 509).

**2. The solve: one fraction per car, by bisection** (decoded,
confirmed). Six scales per car: mass, torque, and four tyre-friction
scales (two front, two rear). A car above its target moves down, one
below moves up, between two ends:

| | Low-PI end | High-PI end |
| --- | --- | --- |
| Up (target above the car) | stock | mass × 0.9, torque × 1.4, front and rear friction × 1.2 |
| Down (target below) | mass ÷ 0.9, torque ÷ 1.4, friction ÷ 1.2 | stock |

The solver first rates the far end with the PI lap (the virtual lap of
[the index](GARAGE_UPGRADES.md#the-index-of-a-car-with-parts), not a formula). If even the
far end does not reach the target, that end is the result. Otherwise
it bisects ten times (`Iterations`): the midpoint of the two ends,
component by component, is rated; if its PI is above the target it
becomes the high end, else the low end. All six scales move together;
there is no order between mass, torque and friction. One fraction t of
the way from stock covers it:

- up: mass 1 − 0.1t, torque 1 + 0.4t, friction 1 + 0.2t;
- down: mass 1 + 0.111t, torque 1 − 0.286t, friction 1 − 0.167t.

The resolution is 2⁻¹⁰ of the range. The rated PI is written back as the
car's PI.

Limits (decoded, probable): a per-event row can set a minimum mass, a
maximum mass and a power limit (zero means none). The mass limits bound
the far end; the power limit runs its own ten-step bisection on the
torque scale so the car's power stays under it. Which events set them
is open; the fits below need none.

**3. Per car**, not one scale for the field (confirmed): each car is
solved from its own PI to its own target.

**4. The oracle check: masses** (trace mass over `CurbWeight`; the
player's R34 traces at exactly its `CurbWeight`, so the scale is on the
curb weight). Torque and friction come from the capacity tables of the
same car stock and upgraded (the `ai.tables` dumps of
[the speed planner](#following-the-line); lateral and braking
divide by mass, so their ratio is the friction scale; forward over 7.5
to 20 m/s is torque × the mass ratio):

| Car | t from mass | Friction predicted, measured (lateral, braking) | Torque predicted, from forward |
| --- | --- | --- | --- |
| R34 445 (`FR22` AI against the player's stock car) | 0.19 | 1.038; 1.037, 1.037 | 1.074; 1.050 |
| Jeep 1554 (`FR22` AI against a stock free-roam Jeep) | 0.40 | 1.079; 1.076, 1.081 | 1.159; 1.147 |

Friction follows t (confirmed). Torque reads 1 to 2 % low, probably
because the forward query subtracts losses the scale does not touch;
take torque from t (probable).

| Event, car | Own points | Gap to target | Trace mass / curb | t |
| --- | --- | --- | --- | --- |
| `FR01` Corvette 312 | 400 | −5 | 1.0036 | down 0.03 |
| `FR01` Focus ST 1399 | 398 | −3 | 1.0033 | down 0.03 |
| `FR01` Jeep 1554 | 390 | +5 | 0.9972 | 0.03 |
| `FR01` FR-S 1548 | 375 | +20 | 0.9923 | 0.08 |
| `FR01` Charger 513 | 288 | +107 | 0.9552 | 0.45 |
| `FR01` Raptor 1460 | 245 | +150 | 0.9390 | 0.61 |
| `FR01` Firebird 1276 | 214 | +181 | 0.9254 | 0.75 |
| `FR22` RS4 419 | 535 | −29 | 1.0177 | down 0.16 |
| `FR22` R34 445 (two) | 461 | +45 | 0.9815 | 0.19 |
| `FR22` Sport Quattro 633, Evo VI 375 | 434, 423 | +72, +83 | 0.970, 0.965 (pair by mass) | 0.30, 0.35 |
| `FR22` Range Rover 1525 | 404 | +102 | 0.9598 | 0.40 |
| `FR22` Jeep 1554 | 390 | +116 | 0.9605 | 0.40 |

Every sign matches the rule, and t grows with the gap: about 1/240 per
point up (0.0039 to 0.0042 on eight of the nine upward cars) and about
1/170 per point down (gaps from the nominal targets 395 and 506;
the offset moves each by up to 4).

**Interim for the engine** (until it rates its own PI lap): per car,
compute the target as in step 1 from the player's car at run time
(offset 0; never a fixed 395 or 506), the gap g in points, and
t = min(1, g / 240) up or min(1, −g / 170) down; then apply the scales
above. On `FR01` this leaves the Corvette, Focus and Jeep stock within
1 % (the Corvette and Focus slightly slower than stock), the FR-S at
torque 1.03, the Charger at 1.18 and the Firebird at 1.30. So on
`FR01` the upgrade explains the Charger's, Raptor's and Firebird's pace,
not the Corvette's, Focus's or FR-S's.

### Contacts and resets (Q55)

**Resets in the oracle races: none** (measured). A reset moves the car
off its path, so it shows as a position jump larger than the speed ×
the step plus 3 m, or a stop from above 8 m/s in one sample (the
physics trace at about 18 Hz). Over the race window of `FR24`, `FR01`,
`NR02` and `EXHIBITION_FEST_003` there is no such jump on any race car:
0 resets on all 7, 7, 1 and 7 AI. The only jumps (one on `FR24`, one
on `NR02`) are the cars' return to free roam after the results.

**AI-to-AI contact is not ghosted** (measured): in the same traces two
race cars' centres come within 2.5 m in 2 (`FR24`), 3 (`FR01`) and 9
(the Mini event) AI-to-AI episodes and 2 to 4 player-to-AI ones, but
never closer than 1.5 m, so the cars push each other apart rather than
overlap. Every such contact ended without a reset.

**Contact response (from the tunables; names only, the code that reads
them is not decoded; probable).** `PhysicsSettings.ini` `[Collision]`
scales the turning (torque) part of a car-to-car impulse:

| Setting | Value | Reading |
| --- | --- | --- |
| `RaceCarTorqueScaleInRace` | 0.2 | race car against race car during a race: 20 % of the contact's yaw, pitch and roll |
| `RaceCarTorqueScaleVsTrafficInRace` | 0.05 | race car against traffic during a race |
| `RaceCarTorqueScale`, `TrafficTorqueScale` | 0.25 | outside a race |
| `PlayerTorqueScale` | 0.0 | the player's car |
| `CollisionBiasAIInRace` | 1.0 | (`CollisionBiasAI` and `…Traffic` 0.5) the share of the impulse, open |
| `CarObjObjCollTorqueScaleYaw`, `…Pitch`, `…Roll` | 0.05 | car against a movable object |
| `HumanCarAICarCollYawTorqueScale0` | 0.75 | player against AI, yaw |
| `CarCarResitution` | −0.1 | misspelt in the file: the title reads `CarCarRestitution`, so the default applies (`DefaultRestitution` 0.0, probable) |

So contacts between race cars keep their push but lose most of their
spin. Interim for the engine: no ghosting; scale the angular part of an
AI-to-AI contact impulse by 0.2 (0 for the player's own car), keep the
linear part, restitution 0. After a reset (`[HandOfGodReset]`), a car
does not collide for `PostResetNonCollideTime` 3 s (collisions off for
`CollisionsOffTime` 2 s, probable).

**The Mini event's AI are stock** (`EXHIBITION_FEST_003` has `UpgradeAI`
0): t = 0, and the AI cars ride on the stock suspension rows. See
[CAR_PHYSICS](CAR_PHYSICS.md#suspension).

## Traffic between cars (interim)

`AITemperaments` (10 rows, chosen by temperament) holds the passing
parameters: aggression 1.0 down to 0, trailing distance 5 to 9 m, pass
probabilities, car clearance 0.1 to 0.55 m and track-edge clearance 0.2 to
0.65 m. How they are used is not decoded. Interim, enough for a first race:

- each AI keeps its racing line while the car ahead is more than the
  trailing distance ahead;
- closer than that and faster, it moves off the line to the side with more
  room by up to half the road's half width plus the car clearance, and
  returns once past (the pack's measured spread off the line, up to 3.8 m,
  bounds this);
- it never steers further out than the half width minus the track-edge
  clearance;
- contact is left to the physics.

## Rates and timing

The controller runs every simulation step. The rubber-band state, the
gap and the skill re-roll are traced at 2 Hz and may update less often;
interim, every step.

## Unknowns

| Item | State | Interim |
| --- | --- | --- |
| Speed planning rule | decoded: tables, scalars, corner and braking passes; the capacity queries' inside, the point flags, the second estimate and the torque-only nemesis variant's size open | the rule above, the engine's tyre model for the tables |
| Lines 2 and 3 | not on the disc | one line |
| Overtaking and avoidance | parameters named only | the rule above |
| AI steering at speed | no speed-sensitive lock, angle bounded only by the full lock (steer controls measured on the Minis, wheel angles on the R34); the controller's form fitted, not decoded | δ = 0.27 α + 0.29 β, look-ahead 1.0 s × v ([Following the line](#following-the-line)) |
| AI contact response | tunable values; the code that applies them not decoded | 0.2 × the angular contact impulse between race cars, no ghosting |
| AI car upgrades | rule decoded (Q53 follow-up), friction and torque checked on two cars, the offset's seed is the `Ordinal`; what sets the +5 flag; the per-event mass and power limits | per car t from the PI gap ([AI car upgrades](#ai-car-upgrades)) |
| Slot order | faked PI, descending, on 13 of 14 cars ([SPEC-EVENTS](EVENTS.md#grid)); the flagged car on `FR06` and the tie order are open | faked PI descending, ties in row order |
| 1.0 and 1.25 skill values on leaders | seen, cause open | ignore |
| Reset of a stuck AI | [SPEC-EVENTS](EVENTS.md#wrong-way-resets-and-leaving-the-track) | that rule |

## Tolerances

The M5 gate (plan): **AI mean distance within 3 % and finishing-order
statistics** against the oracle. One stock oracle race gives the numbers
below; a repeat run of the same race gives its spread (see Tests): an
engine miss inside that spread is not a bug.

## Tests

Synthetic:

- Decoding a file with the layout above: n points, the closed flag, the
  trailer; the racing line = centre + offset × lateral.
- Rubber-band torque for row 6 at gaps of 100, 140, 200.5, 500 and 800 m:
  1, 1, 0.933, 0.6, 0.6.
- Skill and rubber-band assignment for `FR22` at Med: skills 50 (five
  drivers), 45 and 51; rubber-band rows 6, 5 and 6.
- Speed planner. Aero factor f(v) at 10, 15, 45.05, 60, 75.1 and 90 m/s:
  1, 1, 0.9842, 0.9267, 0.78, 0.78. Table index at 0, 2.4, 2.5 and
  120 m/s: 0, 0, 1, 39.
- Corner speed with μ = 1 (C × A_lat = 9.81 m/s²) and κ = 0.02 per m:
  22.15 m/s flat; 24.18 m/s with θ = 5°; 24.57 m/s flat with
  κ_v = 0.005 per m (a dip).
- Braking carry with a = −15 m/s²: 30 → 31.0 m/s; 8 → 11.136 m/s. The
  friction circle: B × A_brk = 14 m/s², v_lim 20 and v_c 25 m/s give
  8.4 m/s².
- Boost clamp: cornering 0.90 × 1.5 → 1.25; braking 0.84 × 1.5 → 1.0;
  cornering 1.30 × 1.5 → 1.30 (already above the cap); no boost leaves
  both unchanged. k_B: 0.96 for `DrivetypeID` 3, 0.94 for 1 and 2.

Disc (`tools/re/race.py line` on each file): 46 files decode; route 158:
577 points, closed, centre 1,164.4 m, racing line 1,147.1 m, half width
5.98 to 6.02 m, offsets −0.838 to 0.817.

Oracle race `FR22` (route 143, four laps, Med, stock rubber-banding, the
player's car under the title's AI from slot 05; `tools/re/race.py run
.local/runs/m5-fr22-a --game-root .local/game/base --route 143 --laps 4`):

| Measure | Oracle |
| --- | --- |
| AI race times (7 cars) | 157.22, 157.61, 161.29, 162.32, 163.55, 163.90, 164.79 s |
| AI mean race time | 161.53 s |
| AI mean distance from the grid to the finish | 4,637 m (4,607 to 4,670) |
| AI mean speed over the race | 28.6 to 30.0 m/s per car |
| Player's place and time | 3rd, 160.93 s |
| Winner's margin over the last car | 7.57 s |
| Grid slot of the winner, of the last | 0, 7 |

The engine's gate: replay the player's car from the oracle (its path by
time) so the rubber-banding sees the same gaps, then compare the AI mean
race time (within 3 %: 156.7 to 166.4 s), the AI mean distance over the
race, and the order statistics (the player's place within one, the
winner from the front three slots).

### Oracle races over ten events

The M5 gate runs over ten oracle races, one or more of each race type of
[SPEC-EVENTS](EVENTS.md#data-chain). All ran on multivac at Med, stock
rubber-banding, the stock R34 (car 445) under the title's AI as the
player (the single-make event gives the player its own car, the Mini
1566 of every opponent), each once:

| Event | Type, route, laps | Opponents | Player grid |
| --- | --- | --- | --- |
| `FR22` | festival circuit, ribbon 0, route 143, 4 | 7 | `PlayerGridPosition` 6 |
| `FR33` | festival circuit, ribbon 0, route 5 (track 324), 4 | 7 | 0 |
| `EXHIBITION_FEST_003` | showcase single make, ribbon 0, route 126, 3 | 7 | 0 |
| `HEADLINE_EVENT` | headline, ribbon 0, route 150, 5 | 7 | 0 |
| `FR16` | festival sprint, ribbon 2, route 154, 1 | 7 | 7 |
| `FR06` | festival sprint, ribbon 2, route 134, 1 | 7 | 7 |
| `FR24` | festival circuit on ribbon 2, route 111, `NumLaps` 3 (run once, [SPEC-EVENTS](EVENTS.md#laps-on-an-open-route-ribbon-2)) | 7 | 0 |
| `FR01` | festival sprint on ribbon 2, route 155, `NumLaps` 3 (run once) | 7 | 7 |
| `STREET_PLNS_002` | street, ribbon 6, route 186, checkpoints, traffic | 7 | 0 |
| `NR02` | nemesis, ribbon 6, route 61 (track 661), checkpoints, traffic | 1 | 0 |

Results (race clock from the start signal; distance from the grid to the
finish along each car's path; slots 0 = pole; the player's time is the
game's race record, except `FR22`, whose run has no record, where it is
the line crossing):

| Event | AI race times (s) | AI mean | AI mean distance (range) | Slots: winner, AI winner, last | Player slot | Player place, time | AI spread |
| --- | --- | --- | --- | --- | --- | --- | --- |
| `FR22` | 157.22, 157.61, 161.29, 162.32, 163.55, 163.90, 164.79 | 161.53 s | 4,638 m (4,607 to 4,670) | 0, 0, 7 | 5 | 3, 160.93 s | 7.56 s |
| `FR33` | 230.40, 231.82, 231.92, 233.11, 234.52, 235.27, 236.03 | 233.30 s | 6,977 m (6,949 to 6,996) | 7, 0, 3 | 7 | 1, 227.45 s | 5.63 s |
| `EXHIBITION_FEST_003` | 176.37, 177.14, 178.26, 178.82, 179.71, 180.61, 182.08 | 179.00 s | 4,991 m (4,973 to 5,018) | 7, 0, 6 | 7 | 1, 174.53 s | 5.71 s |
| `HEADLINE_EVENT` | 496.82, 503.24, 503.33, 505.30, 506.35, 506.45, 506.65 | 504.02 s | 22,569 m (22,555 to 22,588) | 0, 0, 7 | 7 | 8, 513.34 s | 9.83 s |
| `FR16` | 122.18, 122.26, 123.15, 124.35, 124.99, 125.27, 125.70 | 123.98 s | 4,101 m (4,078 to 4,127) | 1, 1, 7 | 6 | 5, 124.78 s | 3.52 s |
| `FR06` | 141.68, 142.73, 143.28, 143.67, 145.39, 145.68, 146.06 | 144.07 s | 5,566 m (5,541 to 5,603) | 2, 2, 7 | 6 | 5, 144.11 s | 4.37 s |
| `FR24` | 108.78, 109.81, 110.57, 111.03, 111.16, 111.61, 112.57 | 110.79 s | 3,511 m (3,488 to 3,541) | 7, 2, 6 | 7 | 1, 108.77 s | 3.79 s |
| `FR01` | 98.64, 101.05, 102.07, 102.35, 104.48, 104.67, 105.56 | 102.69 s | 3,926 m (3,900 to 3,954) | 0, 0, 7 | 6 | 3, 101.82 s | 6.92 s |
| `STREET_PLNS_002` | 120.31, 121.57, 123.47, 123.50, 124.65, 126.70, 128.70 | 124.13 s | 4,401 m (4,380 to 4,440) | 0, 0, 6 | 7 | 2, 121.06 s | 8.38 s |
| `NR02` | 130.71 | 130.71 s | 4,965 m (4,965 to 4,965) | 0, 0, 1 | 1 | 2, 133.94 s | 0.00 s |

Finishes: the start line at crossing `NumLaps` on ribbon 0; on ribbon 2
the sprint finish plane, moved along its normal so that the player's
crossing equals the record (the offset is not one constant, see
[SPEC-EVENTS](EVENTS.md#sprint-finish)); on ribbon 6 the last
checkpoint's plane, fitted the same way. The player won three of the ten
from the last slot (the R34 under the title's AI is quicker than these
opponents on `FR33`, `FR24` and the Mini event), so the gate's order
statistics use the AI winner's slot as well as the overall winner's.

**Exports for the engine** (`tools/re/race.py export`, in
`shift-engine/out/oracle`, not committed): `<event>-player.csv` with the
columns t, x, y, z, heading, distance, odometer, speed, one row each
2 frames (about 15 a second) from 2 s before the start to 10 s after the
player's finish, and `<event>-results.json` with the table above per car,
keyed by grid slot. Heading is the direction of travel from successive
positions (degrees, yaw from +z towards +x; the trace has no body yaw, so
it includes the slip angle). Distance is along the route's AI centre line
from the start line, unwrapped over laps, or along the polyline grid slot
00 → checkpoints on a route with no line.

The gate per event: the engine replays the player's path from the CSV,
runs the AI and compares the AI mean race time (3 %), the AI mean distance
(3 %), the player's place (within one) and the AI winner's slot (the
oracle's was 0 on seven events, 1 on one and 2 on two: within the front
three). One run each; no repeat spread is measured, so treat a miss just
outside 3 % as open, not as a bug, until a second run exists.

Observations for the rubber-banding: on the headline race the opponents
were in a rubber-band mode on 85 % of their AI-trace samples (the R34
finished last, 6.7 s behind the last AI over 22.6 km); with the player
in front catch-up was on for 18 % (`FR33`), 26 % (the Mini event) and 6 %
(`FR24`) of the samples.

### Oracle grids and the tail on `FR06` (Q53 follow-up)

**Slot to car** (measured 2026-11-21). Each car's start slot, finish
and trace mass come from `tools/re/race.py run`; the car is the event
participant whose `CurbWeight` × the upgrade's mass scale
([AI car upgrades](#ai-car-upgrades)) gives that mass. Two pairs share
a curb weight or come close; they are split by the rule that the car
further above the target is detuned more (probable for those two rows
on each event). Slot 0 is pole.

`FR06` (class A, target 506 points; the player's R34 in slot 6):

| Slot | Car | Mass / curb | Upgrade t | Finish (s), place |
| --- | --- | --- | --- | --- |
| 0 | Ferrari California 1062 | 1.021 | down 0.19 | 142.65, 2 |
| 1 | Lotus Exige 240 454 | 1.016 | down 0.15 | 143.19, 3 |
| 2 | Camaro ZL1 1419 | 1.053 | down 0.47 | 141.60, 1 |
| 3 | 370Z 1103 | 1.003 | down 0.03 | 143.58, 4 |
| 4 | Ford GT 348 | 1.066 | down 0.60 | 145.31, 6 |
| 5 | TVR Sagaris 433 | 1.058 | down 0.53 | 145.59, 7 |
| 6 | the player | 1 | — | 144.02, 5 |
| 7 | Diablo SV 325 | 1.047 | down 0.42 | 145.97, 8 |

`HEADLINE_EVENT` (class R1, target 906; the player in slot 7, finish
513.33 s, 8th):

| Slot | Car | Mass / curb | Upgrade t | Finish (s), place |
| --- | --- | --- | --- | --- |
| 0 | Ferrari 599XX 1171 | 0.988 | up 0.12 | 496.82, 1 |
| 1 | Ferrari FXX 1006 | 1.004 | down 0.03 | 503.24, 2 |
| 2 | Pagani Zonda R 1175 | 1.046 | down 0.41 | 506.65, 7 |
| 3 | Radical SR8 LM 1247 | 1.037 | down 0.33 | 506.35, 5 |
| 4 | Maserati MC12 Corsa 1539 | 1.062 | down 0.56 | 503.33, 3 |
| 5 | Ferrari F40 Competizione 1023 | 1.043 | down 0.39 | 506.45, 6 |
| 6 | Ferrari F50 GT 1020 | 1.064 | down 0.58 | 505.30, 4 |

The pairs that share a weight are split by the order the cars' tables
are built in, which follows the participant list on both events
(measured 2026-11-21 with the faked-PI log; this moved the Ford GT to
slot 4 on `FR06`, against the earlier probable split).

So the detuned cars are not the tail: on `FR06` the third most
detuned, the Camaro (t −0.47), won, and the 370Z and Exige finished ahead
of the player.

**Where the `FR06` field ran.** The player started 7th of 8 and
finished 5th, so most of the field ran ahead of it, not behind: five
of the seven AI were never more than 20 m behind the player, and the two
leaders spent 159 and 66 of about 270 samples (2 Hz) in the torque cut.
Only two AI went more than 60 m behind: one for 90 samples (catch-up on
105), one for 39 (catch-up on 19). Torque was below 1 only on the
leaders. A tail that spends the whole race in far-behind maxima or
catch-up is not what the oracle did.

**Pace per car** (mean speed, m/s, over each 500 m of the car's own
path from its grid; the last part to the finish left out):

| Slot | 0–500 | –1000 | –1500 | –2000 | –2500 | –3000 | –3500 | –4000 | –4500 | –5000 | –5500 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 0 | 31.4 | 35.4 | 37.2 | 46.1 | 47.2 | 50.0 | 38.7 | 30.4 | 41.2 | 41.1 | 39.0 |
| 1 | 31.2 | 33.2 | 37.5 | 43.9 | 49.2 | 52.8 | 39.5 | 31.4 | 38.8 | 43.7 | 38.0 |
| 2 | 29.0 | 33.7 | 39.4 | 45.3 | 53.7 | 50.9 | 38.1 | 33.2 | 40.3 | 41.3 | 39.9 |
| 3 | 28.7 | 33.8 | 37.8 | 45.8 | 46.9 | 50.7 | 40.0 | 33.4 | 38.0 | 43.2 | 38.9 |
| 4 | 28.2 | 33.0 | 38.2 | 46.4 | 44.3 | 50.3 | 37.1 | 34.2 | 38.9 | 42.8 | 38.5 |
| 5 | 28.0 | 32.8 | 38.3 | 43.2 | 46.7 | 46.8 | 40.2 | 32.7 | 36.8 | 44.6 | 41.5 |
| 6 (player) | 28.2 | 32.4 | 39.3 | 45.1 | 45.5 | 49.5 | 42.2 | 35.6 | 36.0 | 44.8 | 38.9 |
| 7 | 28.4 | 30.2 | 38.7 | 45.6 | 47.4 | 46.1 | 38.6 | 35.4 | 37.2 | 43.5 | 41.6 |

**Nothing else lifts a tail car's pace** (decoded):

- catch-up writes only the planner's two scalars (b′, c′); it does not
  touch the tyre's AI grip factor;
- the planner takes C = c′ × 1.0, so a catch-up cornering above 1 (1.14
  for skill 50 at its maximum) plans corners above the car's own
  capacity table, at √1.14 ≈ 1.07 × its speed; the physics then decides.
  The boost clamp applies only while a code-only boost is on;
- the torque cut needs the AI ahead of the player past
  `StartTorqueCutDistance`, so a car behind never has it;
- a car above its target is detuned (t < 0): heavier, less torque,
  less grip. This is intended and does not keep it at the back.

### Corner speeds per car (Q53)

No trace logs the planned speed. The check for the planner is each car's
cornering in the oracle runs, measured with `tools/re/race.py corners
RUN`. It takes the median of v²κ over part-throttle samples in curves,
with κ from the car's own path (the circle through the samples 6 before
and 6 after, κ > 0.012 per m, v > 8 m/s). Cars are matched by mass
(trace mass ≈ 0.96 to 0.98 of `CurbWeight` on `UpgradeAI` events):

| Run | Car (`Data_Car.Id`, drivetrain, trace mass) | v²κ median, m/s² (samples) |
| --- | --- | --- |
| `FR22` | 445 R34, AWD, 1,531 kg (two cars) | 10.8 (743), 10.7 (729) |
| `FR22` | 1554, AWD, 2,294 kg | 11.2 (855) |
| `FR22` | 1525, AWD, 2,476 kg | 11.5 (1,107) |
| `FR22` | 419, AWD, 1,679 kg | 10.2 (748) |
| `FR22` | 375 and 633, AWD, 1,237 and 1,235 kg | 10.7 (575), 10.9 (782) |
| `FR22` | the player's R34 under the title's AI | 13.4 (746) |
| `FR16` | 445 R34, AWD, 1,531 kg | 9.7 (110) |
| `FR16` | 1103, 461 (RWD) and 1323 (AWD), 1,486 to 1,489 kg | 9.8, 10.3, 9.4 (92 to 104) |
| `FR16` | 441, 424, 427 (RWD), 1,187 to 1,253 kg | 10.0 (85), 8.9 (59), 9.9 (105) |
| `FR16` | the player's R34 under the title's AI | 12.1 (59) |
| `NR02` | 1557, RWD, 1,882 kg (nemesis rival) | 11.1 (28) |
| `NR02` | the player's R34 under the title's AI | 14.4 (13) |

(On `FR16` the three 1,486 to 1,489 kg cars cannot be told apart by
mass.)

The gate for the planner: the engine's AI cars, measured the same way on
the replayed races, within 10 % of the row for their car. The spread
between cars on one route is under 15 %, and between routes for the same
car (the R34: 9.7 against 10.8) about 10 %. So a constant
corner acceleration per skill can pass on one route and fail on another.
The 14 m chords, the bank, the vertical curvature and the three-point
mean set this per route.
