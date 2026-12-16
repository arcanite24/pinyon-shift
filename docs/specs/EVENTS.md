# Spec: events, race routes and the race flow for the first M5 race

| | |
| --- | --- |
| Spec ID | `SPEC-EVENTS` |
| Status | first playable draft for M5: the event-to-route chain, route files, grid, start/finish line, laps, countdown and finish confirmed or measured on two oracle races (one circuit, one festival sprint); ten oracle races over every race type for the M5 gate (SPEC-RACE-AI Tests); the player's grid slot for `PlayerGridPosition` 0 measured; checkpoint races (pass rule and finish probable, measured on a street and a nemesis race), wrong-way and reset rules, the results screen's contents are interim; rewards are in SPEC-EVENT-REWARDS |
| Written | 2026-11-20, specification role ([CLEAN_ROOM.md](../CLEAN_ROOM.md)) |
| Records | [content findings](../../site/findings/content.toml), group "Events and career" (event definition, routes and AI lines, race route files, race grid and start, race countdown, race finish); [systems findings](../../site/findings/systems.toml), "race statistics and finish" |
| Implements it | `shift-engine` events module (not yet) |

## What it is

A race is a row of the game database plus one route file. The player
enters an event, the cars are put on a grid, a countdown runs, the race
clock starts, cars race the route for a number of laps (circuit) or from
start to finish (sprint), and each car's finish time and place are shown on
a results screen. Opponents are the AI of [SPEC-RACE-AI](RACE_AI.md); the
cars drive with [SPEC-CAR-PHYSICS](CAR_PHYSICS.md); which cars may enter is
[SPEC-EVENT-RESTRICTIONS](EVENT_RESTRICTIONS.md).

The first playable race needs two route types, both festival races in
Colorado with an AI line:

| Use | Event | Track row | Route | Type | Laps | Length (`Tracks.Length`) | Opponents | Player grid |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| circuit | `FR22` | 143 | 143 | festival circuit | 4 | 1,206 m | 7 | 6 |
| sprint | `FR16` | 154 | 154 | festival point-to-point | 1 | 3,767 m | 7 | 7 |

Both are class B events (`TargetClass` 5) that the oracle's stock R34 (car
445, class B) may enter. Everything below is measured on these two, the
counts on the whole disc.

## Data chain

| Step | Source | Rule |
| --- | --- | --- |
| event | `Events` (119 rows) | one race each: `NumberOfRaces` is 1 on every row |
| race | `Races` (119 rows) | `EventId` → the event; `TrackId`, `NumLaps` |
| track | `Tracks` (150 rows) | `Races.TrackId` = `Tracks.id`. The route number is **`Tracks.RouteId`, not `Tracks.id`**: they differ on 39 rows (for example ids 322 to 330 use routes 2 to 10, 660 to 666 routes 60 to 66, 115 route 11) |
| route file | `media/tracks/colorado/Ribbon_00/TrackRoute<RouteId, 3 digits>.xml` | 243 files; all 85 routes the disc's races use exist |
| AI line | `aiopenworld.zip`, member `colorado/Ribbon_00/route_<RouteId, 3 digits>.owt` | 46 files; format in [SPEC-RACE-AI](RACE_AI.md#the-ai-line) |
| opponents | `EventParticipants` (742 rows, 112 events) | per row: `AIPlayerID` → `AIPlayers`, and the car: the column named `Ordinal` holds the car's `Data_Car.Id` (confirmed: the eight cars loaded for `FR22` are exactly its seven rows' cars and the player's) |
| difficulty | `Events.AISkill*`, `AITemperament*`, `AIRubberband*` | [SPEC-RACE-AI](RACE_AI.md#difficulty-and-rubber-banding) |
| grid | `Events.PlayerGridPosition` and the route file's start slots | below |
| prizes | `Events.CashPrize`, `CareerRaceModes.xml`, `WristbandScoring`, `Rewards_EventPrizes` | [SPEC-EVENT-REWARDS](EVENT_REWARDS.md) |
| collision | the active route of [FORMAT-COLLISION](../formats/COLLISION.md#route-groups) | R = `Tracks.RouteId` (probable, not re-checked here) |

**Race type.** `Events.CareerTypeId` names the type (`CareerEventTypes`
and its English strings) and `Tracks.RibbonConfiguration` the route's
shape. Over the 119 races:

| Career type | Races | Ribbon | AI line | Checkpoints | Laps | Opponents |
| --- | ---: | --- | --- | --- | --- | --- |
| 1 festival point-to-point | 27 | 2 (25), 0 (1), −1 (1, the free-roam event) | yes, except the free-roam event | none on 25, on 2 | 1 (24), 3 (5) | 7 |
| 2 festival circuit | 42 | 0 (37), 2 (5) | yes | none | 1 to 5 | 7 |
| 4 street point-to-point | 30 | 6 | no | yes | 1 | 7 |
| 7 showcase single make | 3 | 0, 2 | yes | none | 1, 3 | 7 |
| 8 showcase airborne | 7 | 2 | 6 of 7 | yes | 1 | 0 |
| 11 nemesis point-to-point | 7 | 6 | no | yes | 1 | 1 |
| 12 headline | 1 | 0 | yes | none | 5 | 7 |

Ribbon 0 is a closed loop (every ribbon-0 AI line is marked closed; the
start slots stand 12 to 58 m behind the start line). Ribbon 2 is open: its
AI line runs past both ends. A race on a ribbon-2 route is one run to the
sprint finish whatever its `NumLaps` ([laps on an open route](#laps-on-an-open-route-ribbon-2)):
the 5 circuits and 4 three-lap sprints there are sprints in practice. Street and nemesis races (ribbon 6)
have no AI line and run on checkpoints ([below](#checkpoint-races-street-and-nemesis)).

## Route files

A route file is XML: a list of named transforms, each a position
(`pos.x/y/z`, the game frame of [FORMAT-COLLISION](../formats/COLLISION.md#coordinate-frame-and-units))
and a horizontal facing (`facing.x/z`, `facing.y` 0), with an optional
`width` (912 transforms) or `tag` (57). 7,877 transforms over the 243
files. One file (route 1) also has a `GameObjects` block. Names end in a
two-digit index, sometimes with a letter.

| Kind | Count | Files | Use for a race |
| --- | ---: | ---: | --- |
| `start_location_NN` | 1,803 | 243 (8 slots in 223, 1 in 19) | grid slots, in place order |
| `start_gantry_cannon_00` | 46 | 46 | the start line, and the finish line of a circuit |
| `end_race_cannon_trigger` | 46 | 46 | width 50: a sprint's finish (below) |
| `end_race_cannon_left_NN`, `_right_NN` | 230 each | 46 | finish-line effects (two rows of five); presentation only |
| `post_race_location_00` | 94 | 94 | where the player's car is put after the race (interim: not needed for the first race) |
| `route_checkpoint_NN` | 866 | 45 raced routes hold 692 | gates with width 50 on street, airborne and two festival routes |
| `route_checkpoint_indicator_NN[a-z]` | 996 | | checkpoint markers, presentation only |
| `route_waypoint_NN` | 1,852 | | the route as the map and GPS draw it (5 on route 158); not the AI line |
| `route_boundary_NN`, `mission_*`, `anim_*` | | | PR stunts, photo missions and crowd animations; not races |

### Start line and lap gate

The line is the vertical plane through `start_gantry_cannon_00`'s
position, normal to the **start slots' facing** (horizontal), crossed in
that direction. Do not take the normal from the gantry's own facing: on
39 of the 46 files it faces the other way (towards the grid), on 7 the
same way. Slot 00 stands 0.7 to 21.7 m behind the gantry along that
facing (median 10.9 m). The plane has no width; a car counts when its body
reference point crosses it within 60 m of the gantry (the analysis tool's
test; every crossing measured was within 15 m).

On route 158 the M3 lap measured the line exactly here
([CAR_PHYSICS](CAR_PHYSICS.md#the-race), within one physics step). On
route 143 every car's fifth crossing is its finish (4 laps, grid behind
the line), and the order of those crossings is the order the game's finish
screen and HUD report (below).

### Sprint finish

The finish is the vertical plane through the midpoint of the **last
finish cannon pair** (`end_race_cannon_left_04` and `_right_04`), normal
to the pair's facing, moved **3.5 m forward** along that facing, crossed
forwards (probable on route 154; the offset varies by route, below).
Measured on route 154: the player's race time from the game's own race
record (124.775 s) matches the car's crossing of that plane to 0.002 s;
the unmoved plane is 0.065 s early.

Not the finish:

- `end_race_cannon_trigger` (width 50): every car crosses it about
  1.09 s before its clock stops. It starts the finish effects.
- `Tracks.Length` (3,767 m on route 154): cars drive 4,079 to 4,142 m from
  their slots to the finish. Do not use it for distance or progress.

Three more sprints (2026-11-20) show that **3.5 m is not a constant**:
the plane that matches the player's race record lies +4.3 m from the last
pair on route 134 (`FR06`), +10.3 m on route 111 (`FR24`) and −14.0 m on
route 155 (`FR01`). Routes 154 and 155 share the same start and the same
cannons yet finish 17.5 m apart, so the finish is not tied to the cannons
alone; the AI line differs between them, which points at a distance along
the line (open). The race clock's link to the trace is good to ±0.05 s
(2 to 3 m) on these runs. Interim: the last pair's plane moved 3.5 m
forward; the oracle exports carry each race's fitted plane.

### Laps on an open route (ribbon 2)

Seven races put more than one lap on a ribbon-2 route, whose AI line is
open: the circuits `FR17` and `FR25` (4 laps) and `FR24` (3; the ribbon-2
circuits `FR29` and `FR69` have 1), and the sprints `FR01`, `FR15`, `FR21`
and `FR66` (3 laps each). Measured on `FR24` (circuit, route 111,
`NumLaps` 3) and `FR01` (sprint, route 155, `NumLaps` 3):

- **The lap count is not used.** Each race is one run from the grid to the
  [sprint finish](#sprint-finish), like a one-lap sprint: every car
  crossed the start line once, the race ended for the player at 108.77 s
  (`FR24`) and 101.82 s (`FR01`) at that finish, and the finish screen
  read "FINISHED 1ST PLACE" on `FR24`. No car turned round, and the
  opponents stopped after their finish (on a ribbon-0 circuit they keep
  lapping).
- **The HUD** shows PROGRESS as a percentage of the run (43 % at 50.1 s on
  `FR24`, 44 % at 47.5 s on `FR01`) and no lap counter; a ribbon-0 circuit
  shows `n/N LAPS`.
- The race's progress value (the AI trace) is linear in the distance along
  the AI line from the start line, reaching 1 at the finish: on `FR24`
  progress = (s − 4 m) / 3,522 m, on `FR06` (a one-lap sprint) (s −
  184 m) / 5,356 m, residuals 0.3 to 0.4 % (s from the start line).

Rule for the engine (probable for all seven, confirmed on two): the lap
count follows the route's shape. On a ribbon-0 route a race has
`NumLaps` laps over the start line; on a ribbon-2 route it is one run to
the sprint finish whatever `NumLaps` says, and the HUD shows progress
instead of laps. Which field the game reads to make that choice was not
decoded; `Tracks.RibbonConfiguration` separates the two cases on the
whole disc. The one ribbon-0 sprint with laps (`FR37`, 3 laps) was not
run; interim, it laps like a circuit.

### Checkpoint races (street and nemesis)

Street (career type 4, 30 races) and nemesis races (type 11, 7) run on
ribbon-6 routes: no AI line, no start gantry and no finish cannons. The
race is defined by the route file's checkpoints; `CareerRaceModes.xml`
gives these modes the end condition `Checkpoint` and traffic on (the
festival and showcase modes: `NumLaps`, no traffic). Measured on two
oracle races, `STREET_PLNS_002` (route 186, 18 checkpoints, 7 opponents)
and `NR02` (route 61, 13 checkpoints, 1 opponent).

**Data.** `route_checkpoint_NN`, numbered from 00 with no gaps on all 45
routes that have them (4 to 50 a route, 13 to 18 on the two measured);
the race reads them in number order. Each is a position, a facing and a
`width`: 50 m on 513 of the 624 street and nemesis checkpoints and on all
of the two measured routes, 6.5 to 48.9 m on the other 111. Checkpoint
00 stands 59 to 799 m from grid slot 00. The
`route_checkpoint_indicator_NN` markers are presentation; every route's
last checkpoint has a pair of them (`NN` and `NNb`, tag `e`), one on
each side of it.

**Pass rule** (probable). A car passes checkpoint k when its body
reference point crosses the vertical plane through the checkpoint's
position, within half its width of it, and only after it has passed
checkpoint k − 1 (the grid before 00). Take the plane's normal from the
facing, but accept a crossing in either direction: the facing points
backwards (cosine below −0.9 against the line from the checkpoint before)
on 7 routes' last checkpoints, `NR02`'s among them, and at 16 other
checkpoints it is 91 to 135° off that line, at bends. Measured: all 8
cars on route 186 and both on route 61 passed every checkpoint in order,
within 6.6 m of its position (median 2 m); no car missed one, so the
**missed-checkpoint rule is open**. Interim: a car that skips a gate is
not counted past it and falls under the off-route reset of the table
below.

**Finish** (probable). The race ends for a car when it passes the last
checkpoint. The player's time in the game's race record against the
crossing of that plane: 121.064 s against 121.141 s on route 186 (the
record 0.08 s, 4 m, early), 133.938 s against 133.921 s on route 61
(0.02 s late); both inside the ±0.1 s that the trace timing allows. The
last checkpoint's crossings ordered the eight finishers exactly as the
AI trace's final places did (the player 2nd), and the race's progress
value reaches 1.0 there.

**Distance.** Cars drove 4,383 to 4,444 m from the grid on route 186
(`Tracks.Length` 4,426 m) and 4,965 and 4,984 m on route 61 (5,024 m):
on these routes `Tracks.Length` is within 1 to 2 % of the driven
distance, unlike the festival sprints.

**Grid.** As for the other races (slots 00 to 07); `PlayerGridPosition` is
0 on all 37 and the player started on the last slot (07 of 8, 01 of 2).
Traffic spawns when the countdown ends (16 traffic cars around the race on
route 186, 21 on route 61).

**The AI's path** on these routes is [SPEC-RACE-AI](RACE_AI.md#routes-with-no-ai-line).

## Grid

| | |
| --- | --- |
| Slots | `start_location_00` to `_07` of the route file, in grid order: 00 is pole. On route 143 slots alternate sides, 6.3 to 6.7 m apart along the facing, 3.9 m across; on 154, 6.5 m and 4.0 m. Every car settled exactly on its slot's x and z (within 1 cm), facing the slot's facing |
| The player | `PlayerGridPosition` p from 1 to 8 puts the player on slot p − 1 (measured: p = 6 gave slot 05 on route 143, p = 7 slot 06 on routes 154, 134 and 155). On the disc p is 0 on 98 races, 6 on 4, 7 on 11, 8 on 6. **p = 0 puts the player on the last slot** (slot = number of cars − 1): measured on six oracle races (`FR33`, `FR24`, `EXHIBITION_FEST_003`, `HEADLINE_EVENT` and `STREET_PLNS_002` gave slot 07 of 8, `NR02` slot 01 of 2), as `CareerRaceModes.xml`'s grid ordering `PIWithPlayerLast` names it |
| Opponents | the other slots, one car per `EventParticipants` row. `CareerRaceModes.xml` sets `GridOrderingType` `PIWithPlayerLast` on every career race mode but one (`Random`); the game's order types are None, PI, LobbyPoints, HeatsPoints, SeriesPoints, LastFinishingPosition, Random, PIWithPlayerLast and AIDriverRank, with `GridOrderingAscending`, `GridOrderingGroupByBucket` and `GridOrderingInterleaveTeams` options. **Rule (measured on two hidden runs, 2026-11-21, with a log of each participant's faked PI):** the AI are ordered by their faked PI ([SPEC-RACE-AI](RACE_AI.md#ai-car-upgrades)), **highest on pole**, and fill the slots the player does not take, in order; with `PlayerGridPosition` p from 1 to 8 the AI below p − 1 go behind the player (on `FR06`, p = 7, the slowest-rated AI, the Diablo, starts on slot 07 behind the player), and with p = 0 ("PlayerLast") all AI are ahead. The faked PI is the shared target plus the offset r from the car's `Ordinal` (0, +1, −2, +3 or −4; +5 on a flagged participant), so the order follows r. `HEADLINE_EVENT` follows the rule on all seven AI (+5, +3, 0, 0, −4, −4, −4 from pole). `FR06` follows it on six of seven (+1, +1, 0, 0, −2, then the player, −4); the seventh, the flagged Camaro (+5, the highest), started on slot 02 behind the two +1 cars, not on pole (open). **Ties** (equal faked PI, exactly): not row order (`FR06`: California before Exige is row order, 370Z before Ford GT is the reverse; `HEADLINE_EVENT`: MC12, F40, F50 are rows 1, 4, 0), and no field of the participant entry explains them (open). **Fixed per event**: each run's grid and AI masses matched the earlier oracle run's on both events, and two `FR22` runs matched. Interim: faked PI descending, ties in row order |
| Count | `NumberOfDrivers` opponents (7 on 105 races, 1 on 7, 0 on 7), so 8 cars, 2 or 1. `StartGridPositions` (68 sets of 16) is not used by these races: its set 37 (every race's `DefaultStartGridPositionsId`) is 8 m apart and does not match the measured slots |
| Settling | cars are dropped on their slots while the race loads and stand still, engines idling at 800 rpm in first gear, until the start |

**Measured grids** (slot 0 = pole; car by trace mass over `CurbWeight`
and the upgrade rule; the player started with the stock R34):

| Event | Slots 0 to 7 |
| --- | --- |
| `FR01` | Raptor 1460, Jeep 1554, FR-S 1548, Firebird 1276, Charger 513, Corvette 312, the player, Focus ST 1399 |
| `FR06` | California 1062, Exige 454, Camaro ZL1 1419, 370Z 1103, Ford GT 348, TVR 433, the player, Diablo SV 325 |
| `FR22` | Sport Quattro 633 or Evo VI 375, Jeep 1554, Range Rover 1525, R34 445, R34 445, the player, RS4 419, the other of 633 and 375 |
| `HEADLINE_EVENT` | 599XX 1171, FXX 1006, Zonda R 1175, SR8 LM 1247, MC12 1539, F40 Competizione 1023, F50 GT 1020, the player |

Where two cars share a weight, the order the AI's tables are built in
(the participant list) splits them; on `FR06` and `HEADLINE_EVENT` this
was checked against the faked-PI log. The other oracle races' grids are not resolved
by mass (several cars of near-equal weight).

## Race flow

The states from entering the event to the results, with times measured on
the circuit run (host clock; the game ran at about 23 frames a second in
the hidden run, so screen changes are known to one capture interval,
about 0.4 s):

| State | What happens | Time | Evidence |
| --- | --- | --- | --- |
| load | the event's world, cars and grid load; cars settle on the slots | | runs |
| event card | the event's name over a crowd shot | | captures |
| pre-race menu | START RACE, DIFFICULTY, OPTIONS, QUIT RACE; the oracle presses START RACE | | captures |
| flash | a black frame, then a white flash | about 0.4 s | captures |
| countdown cutscene | `prerace_countdown` (or the track's own `prerace_countdown_<track>`, same timing), 8.0 s long: a close shot of the player's car for 3.0 s, then the chase camera with the race HUD (laps 0/N, place p/8, the standings) | 0 at the cutscene's start | the cutscene file; captures |
| countdown | the start gantry counts down; opponents rev from 3.09 s before the start signal (all seven on the same step) | from about 3.0 s | captures; traces |
| **start signal** | "GO!" on screen; the race clock starts at 0; the player may drive | **about 6.0 s after the cutscene starts** (± 0.4 s), 3.09 s after the chase camera | captures; traces |
| race | laps and places update on the HUD | | captures |
| finish | each car's clock stops as it crosses the finish; after the player finishes, the title's AI keeps driving the player's car and the opponents keep lapping a circuit | | traces |
| finish screen | "FINISHED <place>" over the finish-line cutscene | | captures |
| results | the results screen (`ShowPostRaceFinishPositionScreen`), then rewards | | flow file |

The cutscene's own events are at 1.3 s (`StartCountdown`) and 2.75 s
(`Countdown`, which lets the flow move on and start the race state). For
the engine: start the 8.0 s countdown when the player confirms; show the
chase camera and HUD at 3.0 s; show 3, 2, 1 at 3.0, 4.0 and 5.0 s
(interim: the exact digits were not caught between captures); the start
signal at 6.0 s.

**At the start signal:** the opponents' clutches drop at once (they move
0.29 s after it, from their pre-revved engines, all on the same step); the
player's car launches from idle (0.82 s to move on route 143 under the
title's AI; 0.52 s on route 158 in M3).

## Laps, places and the clock

- **Race clock:** one clock for the race, from the start signal. A car's
  race time is the clock when it crosses the finish
  ([systems finding "race statistics and finish"](../../site/findings/systems.toml)).
- **Laps:** a circuit lap counts each time the car crosses the start line
  forwards. The grid stands behind the line, so the first crossing (2.9 to
  8.3 s after the start on route 143) begins lap 1, and the car finishes
  on its (`NumLaps` + 1)th crossing. The HUD shows `0/4 LAPS` on the grid.
  A sprint, and any race on a ribbon-2 route whatever its `NumLaps`,
  finishes at the sprint finish above; its start-line crossing is not
  counted, and the HUD shows progress in percent instead of laps.
- **Place:** a car ahead in laps is ahead; within a lap, the one further
  along the route. Interim progress measure: the index of the nearest AI
  line point, with the line's length for each lap. The game keeps a
  per-car progress value and place (read by the AI trace) but its rule was
  not decoded.
- **Finish order:** by race time. On route 143 the HUD's final place for
  the player (3rd) equals its rank among the eight finish crossings.

## Finish and results

Measured on the circuit (`FR22`, route 143, 4 laps; t from the start
signal):

| Place | Car (driver) | Grid slot | Race time | Laps 1 to 4 (crossing to crossing) |
| --- | --- | --- | --- | --- |
| 1 | AI | 0 | 157.22 s | 37.45, 39.34, 39.16, 39.91 |
| 2 | AI (skill 45) | 2 | 157.61 s | 36.94, 39.26, 39.18, 40.11 |
| 3 | player (title's AI) | 5 | 160.93 s | 38.94, 39.83, 38.63, 39.43 |
| 4 | AI | 1 | 161.29 s | 38.17, 40.83, 40.17, 40.43 |
| 5 | AI | 4 | 162.32 s | 39.49, 40.64, 39.92, 39.38 |
| 6 | AI | 3 | 163.55 s | 37.71, 42.46, 39.42, 41.42 |
| 7 | AI | 6 | 163.90 s | 39.20, 40.95, 39.94, 40.27 |
| 8 | AI | 7 | 164.79 s | 38.94, 41.54, 38.56, 40.53 |

The first column of laps runs from the first crossing to the second, so
it is a flying lap; the race time adds the run from the grid to the first
crossing (4.5 to 8.3 s). The finish screen read "FINISHED 3RD PLACE".

**Results data** for each car: place, race time, best lap (circuits), the
driver's name and car. Interim for anything else the screen shows.

**Rewards:** credits by place and mode, wristband points, the saved
result and the profile counters are in
[SPEC-EVENT-REWARDS](EVENT_REWARDS.md) (Q50, 2026-11-20). Rewards are
not part of the first race's gate.

## Wrong way, resets and leaving the track

Not measured. The tunables file holds the automatic reset ("hand of God")
rules; their names give this interim rule, which applies to every car (the
AI included):

| Condition | Threshold | Then |
| --- | --- | --- |
| facing the wrong way: cos(angle between the car's heading and the route) below 0.342 (70°) while faster than 40 mph | 3 s | reset |
| no progress: slower than 5 mph | 3 s | reset |
| off the route by more than 5 m | 6 s | reset |
| off the route by more than 15 m | 3 s | reset |

A reset fades out over 2 s, puts the car back on the AI line at the last
point it passed, at 0.5 × the line's target speed there
(`OptimalSpeedScale`), fades in over 1 s, and the car does not collide
with other cars for 3 s (`PostResetNonCollideTime`; `CollisionsOffTime`
is 2). No surface sets the "trigger surface" flag on the disc. A
`NoHandOfGodReset` developer option exists. The player's wrong-way
warning and manual rewind are not specified; rewind is out of the first
race.

## Rates and timing

The race clock advances by the simulation's dt. Measured on route 154: the
game's running race record, bounded against the host clock, starts at the
same host instant to 1 ms and runs at the host's rate over the whole race,
so the oracle's clock, frame rate aside, is the simulation clock. Lap and
finish crossings are interpolated within a step.

## Unknowns

| Item | State | Interim |
| --- | --- | --- |
| AI slot assignment | not the rows' order or PI | rows by `ID` from pole |
| Laps on a ribbon-2 route | one run, measured on 2 of 7 races; the deciding field not decoded | one run when `RibbonConfiguration` is 2 |
| Laps on the ribbon-0 sprint `FR37` | not run | laps like a circuit |
| Missed checkpoint | never happened on the two runs | not counted past it; off-route reset |
| Route the AI takes between checkpoints | on nav roads (measured) | shortest road-graph path |
| Place rule within a lap | not decoded | nearest AI-line point |
| Countdown digits | between captures | 1 s steps from 3.0 s |
| Resets and wrong way | names only | the table above |
| Rewards, XP, results contents | in [SPEC-EVENT-REWARDS](EVENT_REWARDS.md); its bonus lines open | that spec |
| Collision route R during an event | probable (data) | `Tracks.RouteId` |

## Tolerances

- Grid: each car within 0.05 m of its slot and 1° of its facing.
- Start: the start signal 6.0 s ± 0.4 s after the countdown cutscene
  starts.
- Lap and finish times: within one simulation step of the crossing of the
  plane.

## Tests

Counts over the disc (`tools/re/race.py census --game-root .local/game/base --lines <aiopenworld colorado/Ribbon_00>`):

- 243 route files, 7,877 transforms; 46 AI lines (25 closed, 21 open,
  every trailer valid); 119 events, 119 races, 150 tracks.
- The race-type table above (types, ribbons, lines, checkpoints, laps,
  opponents, player grid values).
- The route chain resolves for all 119 races through `Tracks.RouteId`.

Synthetic:

- The line test: a car moving from 1 m behind to 1 m ahead of the plane
  along the slot facing crosses once; moving along the gantry's own facing
  on route 143 it does not cross forwards.
- `PlayerGridPosition` 6 on route 143 puts the player on slot 05.

Oracle (`tools/re/race.py run`, below and in [SPEC-RACE-AI](RACE_AI.md#tests)):

- The finish table above: the engine's own race on route 143 must give
  each car a crossing count of 5 by the finish, and the player's race time
  is compared at the M5 gate.
- The countdown: start signal 6.0 s after the cutscene starts.

Oracle runs (multivac, one game at a time, hidden, private seed copies):

- `tools/create-oracle-lap-seed.py --seed .local/render-seeds/acc9-stock --output .local/render-seeds/m5-fr22 --source-event FR22 --grid --track 143 --laps 4`
  (and `m5-fr16` with `FR16`, track 154, 1 lap), then
  `tools/run-fh1-render-test.py config/render-tests/fh1-oracle-race.fh1test --state-root <seed> --hidden --no-performance-gate`
  with `--game-argument=` for `--pinyon_shift_physics_trace=2`,
  `--pinyon_shift_ai_trace=true` and `--fh1_render_test_log_file_opens=true`;
  then `tools/re/race.py run <run> --game-root .local/game/base --route 143 --laps 4`.
- The eight further races of [SPEC-RACE-AI](RACE_AI.md#oracle-races-over-ten-events)
  the same way, with `--source-event` and `--track` (the `Tracks.id`, not
  the route: 324 for `FR33`, 661 for `NR02`) and the event's own laps.
  Races longer than about 200 s need the route's results presses and
  `stop` moved past the last car's finish (about 3,950 + 30 frames per
  race second, then 2,600 frames of presses). `race.py run` and `export`
  take `--route` (the `RouteId`) and `--gate cannons` for a ribbon-2
  race, `--gate checkpoint` for a street or nemesis race.
