# Spec: race AI for the first M5 race

| | |
| --- | --- |
| Spec ID | `SPEC-RACE-AI` |
| Status | first playable draft for M5: the AI line format, line source and line adherence confirmed; difficulty, skill rolls, rubber-banding and catch-up confirmed from the records and checked on one oracle circuit race; target speeds, braking and overtaking are measured fits or interim; AI car upgrades and the slot order open |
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

**Speed (measured fit, guess-level rule).** The line has no speed, so the
controller plans one:

- **Corner speed:** v = √(a_c / κ), κ the racing line's curvature
  (from points 4 either side). On route 143, at the samples where an AI was
  in a curve (κ > 0.012 per m) and neither braking nor at full gas, v²κ had
  a median of 10.2 to 12.0 m/s² per car (the eight cars), and on route 158
  the player's car under the title's AI 13 to 15 m/s². Interim:
  a_c = cornering × 1.7 × g, with cornering the skill's rolled value
  (below; 0.63 to 0.70 for skill 50) and 1.7 the R34's peak lateral
  force over load
  ([CAR_PHYSICS](CAR_PHYSICS.md#what-the-ais-controls-mean)); for skill 50
  that is 10.5 to 11.7 m/s².
- **Braking:** plan the speed backwards from each corner at a deceleration
  of braking × 2.0 × g (the rolled braking value 0.69 to 0.76 gives
  13.5 to 14.9 m/s²; the AI cars' 90th-percentile deceleration under
  brake was 13.3 to 15.7 m/s²).
- **Throttle:** full gas below the planned speed, lift or brake above it;
  the AI's gas jumps between 1 and near 0 within a step
  ([CAR_PHYSICS](CAR_PHYSICS.md#what-the-ais-controls-mean)).
- **Grip on dirt:** the AI-only grip factor of CAR_PHYSICS applies to AI
  cars on dirt.

Which code turns the skill scalars into these targets is not decoded:
these constants are fits to make the first race run at the oracle's pace,
and the M5 gate tests the result, not the rule.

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

**Catch-up** (while no mode is on and the player leads): on above
`StartCatchUpDistance` + `CatchUpGapPerPosition` × places behind, off
below `StopCatchUpDistance` + the same; while on, `CatchUpFactor` pulls
braking towards 1.0 and cornering towards 1.25. No torque.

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
- **Upgrades (open).** Events with `UpgradeAI` 1 (110 of 119 races) seem
  to tune the AI cars (`AIAutoUpgrades` in the tunables: minimum mass
  scale 0.9, torque up to 1.4, tyre friction up to 1.2, 10 iterations, a
  faked PI range of 5 and +300). On `FR22` the AI cars' masses were 0.96
  to 0.98 of their `CurbWeight` (the two R34s 1,531 kg against 1,560) and
  one 1.02. Interim: stock cars at stock mass.
- **Slots:** [SPEC-EVENTS](EVENTS.md#grid) (open; interim by row order).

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
| Speed planning rule | measured fit | corner and braking rule above |
| Lines 2 and 3 | not on the disc | one line |
| Overtaking and avoidance | parameters named only | the rule above |
| AI car upgrades | masses 0.96 to 1.02 of stock | stock cars |
| Slot order | not rows, not PI | rows by `ID` |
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
