# Spec: the 1000 Club, Horizon Rally and the DLC packs for M6

| | |
| --- | --- |
| Spec ID | `SPEC-V4-CONTENT` |
| Status | draft for M6: package layout, mounts, merge sources and the licence rule confirmed from the 22 installed packages; 1000 Club challenge files, their grammar and counts confirmed, the check of each condition probable from the files and their strings, medals probable; the profile's 1000 Club record upgraded from a guess (order, blob and completed flag probable, the key's algorithm open); Rally events, stages, routes, splits, classes, unlock chain and AI field confirmed from v4's database and the files; Rally scoring, XP and the stage finish (`FinishLine` of the track's progress range) probable or interim; Rally block 2 payloads open |
| Written | 2026-11-20, specification role ([CLEAN_ROOM.md](../CLEAN_ROOM.md)) |
| Records | [content findings](../../site/findings/content.toml): groups "Downloadable content" (Marketplace package set, DLC database merge, DLC car files, package mounts and merge sources, car-pack database contents), "Entitlements and licences" (ContentOffersMapping and licence masks), "Rally expansion" (Rally package contents, car roster, championships and stage routes, Rally tables in v4, Rally stage timing data, Rally twins), "Title update content" (car challenge data is local, 1000 Club challenge files, achievement ID ranges); [saves findings](../../site/findings/saves.toml), "Profile values" (1000 Club record, v4-only profile fields, DLC ownership is not in the profile) |
| Depends on | [FORMAT-PROFILE](../formats/PROFILE.md) (the save), [SPEC-EVENTS](EVENTS.md) (routes, grid, start line, progress), [SPEC-EVENT-RESTRICTIONS](EVENT_RESTRICTIONS.md) (class limits), [SPEC-EVENT-REWARDS](EVENT_REWARDS.md) (credits, results), [SPEC-AUTOSHOW-PAINT](AUTOSHOW_PAINT.md) (which DLC cars are listed), [SPEC-FREEROAM-COLLECTIBLES](FREEROAM_COLLECTIBLES.md) (speed cameras, signs), SPEC-GARAGE-UPGRADES (`docs/specs/GARAGE_UPGRADES.md`, parts and the garage), [FORMAT-CARS](../formats/CARS.md) (a pack's car files) |
| Implements it | `shift-engine` content loader, 1000 Club and Rally modules (not yet) |

Our own reading of the player's files: the disc and v4 databases, v4's
`media.zip`, the 22 installed packages under the reference state
(read-only) and a private, decrypted copy of the `user-modded` profile
([FORMAT-PROFILE](../formats/PROFILE.md)). No disassembly, decompiled code
or game data is reproduced ([LEGAL.md](../LEGAL.md)); values are names,
counts, enumerations and units. Per-car targets, split times, point
tables and AI skills stay in the player's files, and the engine reads
them from there.

## What it is

Title update 4 (v4) adds two features that need content packages, and
the packages add cars:

- **The 1000 Club**: per-car challenges (1,145 over 218 cars) checked
  while the player drives in free roam. Completing them earns medals on
  that car, and medals across cars unlock ten achievements. The code and
  the menus are in v4; the challenge definitions are in the 1000 Club
  package.
- **Horizon Rally**: a second world (`ColoradoDirt`) with seven
  four-stage championships against a timed field of 49 AI drivers, its
  own XP, wristband and statistics. The events, scoring and flows are in
  v4; the world, routes, cars and co-driver audio are in the Rally
  package.
- **DLC car packs**: 21 official packages and one community package
  (UDLC) that add car rows, car files, AI opponents in existing events
  and string tables to the databases. A car pack adds no events or
  routes.

For M6 ("the reference save imports and shows the same progress: signs,
cars, DLC"), the engine needs the package loader and the merge (cars),
the ownership rule, and the 1000 Club and Rally progress the profile
holds. Driving a 1000 Club challenge or a Rally stage is later work; this
page specifies both so the import keeps their meaning.

## DLC packages

### Where they are and what is installed

Packages live in the content tree of [FORMAT-PROFILE](../formats/PROFILE.md#dlc),
`user/0000000000000000/4D5309C9/00000002/<package>/`, one folder per
package named by its 42-hex-digit package id (UDLC uses the short id
`4D5309C900000729`), each with a header under `Headers/00000002`. A
folder moved under `Disabled/00000002` is installed but off. The
installer also keeps a record per package in the state root's
`dlc/<package>.json` (display name, licence mask, hashes); that record
is the project's own, and the engine may read the licence mask from it
or from the package header.

A package folder holds:

| Item | Role |
| --- | --- |
| `Media/<offer>.puboffer` | names the package's publication (offer) number, for example 1600 for Rally; the file's content is a 3-byte placeholder: the number is the file name |
| `Media/DLCZips/<offer>_pri_<p>.zip` | the content archive: cars (`media/cars/<MediaName>/`), wheels, UI textures, audio and the merge database; overlays the game's `media` tree at priority p |
| `Media/DLCZips/<offer>_pri_<p>/` | a loose folder with the same role, `Media/...` below it (loose audio, the 1000 Club's challenge files, Rally's flows, AI lines and textures, UDLC's merge database) |
| `Media/DLCZips/zipmount.xml` | further archives or folders, each mounted at a stated game path (cameras, string tables, engine and harmonic tuning, burbles, model tuning, LOD1 sound banks, Rally's `ColoradoDirt` world) |
| `Media/DLCZips/stringtables.xml` | the string tables the pack replaces (whole tables, per language) |
| `StringTables_pri_<q>.zip` | those replacement tables, mounted at `Media/StringTables`; higher q wins |
| `spa.bin` | achievements and their icons (Rally and 1000 Club only; Rally's repeats v4's 60, 1000 Club's adds 216 to 225) |

Every official content archive uses priority 65; string-table archives
use 1,152 to 2,850; UDLC uses 99 for its content and 99,729 for its
strings. Archive members are compressed with methods 21 (LZX, the
project's extractor), 8 or 0.

### The merge

A package's database rows are a SQLite file `media/db/patch/<n>_merge.slt`
inside the content archive or the loose folder. The file name does not
follow the offer number (1300's is `55296000_merge.slt`, 1100's
`13312000_merge.slt`), so the engine looks for any `*_merge.slt` under
that path. Over the installed set:

| | Count |
| --- | ---: |
| Official packages | 21 |
| with a merge database | 15 |
| without one (the five single-car promotions and the smaller VIP package) | 6 |
| tables a merge database defines | 48 to 62 |
| `Data_Car` rows in the 15 (distinct ids; ids in more than one pack) | 96 (84; 12) |
| of the 84, ids v4's database lacks | 59 |
| `ContentOffers`, `ContentOffersMapping` rows | 65, 139 |
| `EventParticipants` rows (AI opponents with DLC cars in disc and Rally events) | 71, over 41 events |
| `Events`, `Races` rows | 0, 0 |
| `Tracks` and `Environments` rows (Rally only) | 34 and 1 |
| `Rewards_DriverLevelv3` rows (8 packs) | 14 |
| UDLC: `Data_Car` rows (replace a v4 row; new ids) | 113 (16; 97), mask 0, merge as a loose file |

**Rule** (probable; the collision order is the open point of the
finding "DLC database merge"). Start from v4's `db/gamedb.slt` (v4 reads
only its own copy, not the disc's) with v4's
`db/patch/1401000_merge.slt` applied. Then, for each enabled package in
ascending content priority and then package id, insert every row of
every table the main database also has, replacing a row with the same
primary key, over the columns both tables share. A pack table the main
database lacks is ignored. Merging the 21 official packages this way
gives 250 `Data_Car` rows and 240 car models
([SPEC-AUTOSHOW-PAINT](AUTOSHOW_PAINT.md#which-cars-are-listed)), and
every merged `MediaName` has a car folder. The game merges shortly after
Start (0.1 to 0.6 s with all 21), before the profile loads.

String tables: a pack's `StringTables_pri_<q>` replaces each table its
`stringtables.xml` lists, whole, for every language it ships; among
several packs the highest q wins. Text is resolved through the `_&N`
references as on the disc (findings "localized string tables").

Files: a pack's archive and loose folder overlay `media`. Where a car
folder exists in several packs (12 models) the copies are identical, so
the order does not matter for cars; 19 pack car folders duplicate disc
cars byte for byte (findings "DLC car files").

### Ownership: offers and licence masks

Ownership is not in the profile and not the raw `Data_Car.IsPurchased`
flag. A car row that a `ContentOffersMapping` row maps (content type 1;
type 3 maps an environment, Rally's `ColoradoDirt`) to an offer is owned
and visible when the offer's package is installed and enabled and the
package's licence mask shares a bit with the offer's `LicenseMask`, or
the offer's mask is 0; one owned mapping is enough when a car has
several (findings "ContentOffersMapping and licence masks"). A car no
offer maps is always available. The listing rule built on this is
[SPEC-AUTOSHOW-PAINT](AUTOSHOW_PAINT.md#which-cars-are-listed).

Licence masks of the installed set: `FFFFFFFF` on 8 packages, `00000001`
on 13, `00000000` on UDLC. With them the Season Pass Focus SVT (offer
mask 4, only in Rally's merge) is the one installed but unowned car.
Two package pairs only work together: the two VIP packages (each
supplies part of the five VIP cars) and the November variants (a
mask-2 copy owns only one of its five cars).

### What the engine must do

1. Enumerate the package folders of the content tree; skip disabled and
   headerless ones; read each one's offer number, licence mask and
   priority.
2. Mount: the content archive and loose folder over `media`, then the
   `zipmount.xml` entries at their paths, then the string tables.
3. Merge every `*_merge.slt` into the v4 database as above, before the
   profile loads; build the ownership set from offers and masks.
4. Import the profile: a garage row whose `CarId` the merged database
   lacks, or whose car is unowned, is kept and hidden
   ([FORMAT-PROFILE](../formats/PROFILE.md#what-the-engine-must-ignore-or-default)).
5. Show a pack as owned when its folder and header are present and
   enabled. The 1000 Club and Rally features need their packages (and the
   v4 database); without them the pause rows are absent and their
   profile records are preserved untouched.

The base disc alone has no Rally or 1000 Club code or tables; the engine
always uses v4's database when it is present.

## The 1000 Club

### Data

| Source | Holds |
| --- | --- |
| 1000 Club package, loose `Media/carchallenges/carchallenges_<car>.xml` | 218 files, one per `Data_Car` id: the challenges, in order |
| v4 `CarChallenges` | 218 rows, `CarId` and `Total` (the challenge count; 5 on 163 cars, 6 on 55; sum 1,145) |
| v4 `CarChallengeTitles` | 1,145 rows, (`CarId`, `ChallengeIndex` 0 to 5) and `LocHash`, the 16-bit string key of the challenge's title id |
| v4 `media.zip`: `carchallenges/named_transforms.xml` | 30 named locations (below) |
| v4 string tables `carchallenges`, `carchallengetitles`, `carchallengedescriptions`, `carchallengehints`, `carchallengeprogress`, `carchallengetransforms`, `carchallengetitlesid` | screen text, titles, descriptions with `{n}` parameters, hints |
| 1000 Club package `spa.bin` | achievements 216 to 225 and their icons |
| v4 `gamemodes/car_challenge_menus.xml`, `_tutorial.xml`, `_intro.xml` | the screens and the first-medal tutorial |

217 of the 218 file ids are selectable cars in the merged database (all
217 selectable cars, the 16 unicorns among them); id 1686 is in no
database (disc, v4, any pack, UDLC): an orphan the engine skips. Each
file's challenge count equals `CarChallenges.Total`, and its titles hash
to `CarChallengeTitles.LocHash` in order (checked on 9 cars).

### Challenge grammar

A file is a `car_challenges` element whose children alternate: a
`display` element, then the challenge it describes. `display` carries
`title`, `description` (string ids; `desc_paramN` attributes elsewhere in
the challenge name which attribute fills `{N}`) and up to two hints. The
challenge is one root node:

| Root | Count | Meaning |
| --- | ---: | --- |
| `pass_when` | 472 | a single condition set |
| `group` | 502 | a combination of nodes |
| `a_to_b` | 171 | a timed trip between two named locations |

Nodes:

| Node | Attributes | Meaning |
| --- | --- | --- |
| `pass_when` | `pass_count` N (1 to 30), `pass_interval` T s (7 to 180), `save_progress` | passes when its conditions hold; with N, after N occurrences; with T, N occurrences within T seconds; with `save_progress`, the count survives a restart (it is the record's blob) |
| `fail_when` | | the attempt fails when its condition holds |
| `fail_unless` | | the attempt fails when its condition stops holding |
| `group` | `type` `and` (316), `then` (294), `or` (86); optional `pass_count`, `save_progress` | `and`: every child `pass_when` passed while no `fail_*` fired; `then`: children pass in order, each starting when the previous passed; `or`: any child passes |
| `a_to_b` | `start_loc`, `end_loc` | starts at A, passes on reaching B; its `fail_when` (a timer) and `pass_when` children (a skill count on the way) apply to the trip |
| `hud` | `activate`, `progress`, `show_child_pass_count` | presentation: show the challenge prompt when it starts, a progress meter, a child count |

Conditions (the measured quantity is the engine's):

| Condition | Attributes | Quantity and test |
| --- | --- | --- |
| `skills` | `type` (one of 16, case-insensitive: drift, edrift, burnout, nearmiss, jturn, turn180, daredevil, air, tradingpaint, sideswipe, esideswipe, quickoffthemark, destruction, cleanspeed, weaver, draft), `min_grade`, `max_grade` | one skill of that type is scored with a grade g in [`max_grade`, `min_grade`], where 0 is Ultimate, 1 Awesome, 2 Great, 3 Standard; a missing bound is open on that side. One file misspells `max_grade` as `max_grad`: ignore the unknown attribute |
| `skill_points` | `is`, `value` (0 to 25,000) | points of the current skill chain |
| `num_skill_chains` | `is`, `value` | chains completed since the attempt started (used as a fail: more than one chain) |
| `smashables` | `type` (sign, fence, pole, camera, picnic, cone, flower, bin) or none | one smashable of that type (any when absent) broken |
| `speed_camera` | `type` trap or zone, `name` (one of 31 speed traps and zones) or none, `min_speed`, `max_speed`, `unique` | a speed-trap reading or speed-zone average, mph, within the bounds, at that camera or any; `unique`: a camera counts once per attempt |
| `speed` | `is`, `value` (1 to 250) | the car's speed, mph |
| `timer` | `is`, `value` (3 to 270) | seconds since the enclosing node started |
| `distance` | `is`, `value` (10 to 30) | the length of a single jump (unit open, interim metres) |
| `gear` | `is`, `value` | the selected gear; 0 is reverse |
| `in_air`, `is_drifting`, `collided` | | the car is airborne; is drifting; had a serious collision |
| `location` | `mode` inside or outside, `loc_name` | the car's position against a named location |
| `event_started`, `event_restarted`, `event_completed` | `min_finish_place` (1 to 3) | a career event starts, is restarted, is finished at or above the place |
| `event_id`, `event_hub`, `career_event_style` | `is`, `value` (an `Events.Id`); `id` (gladstone, carson, redrock); `id` (none, street, festival) | which event, hub or style the current event is |
| `encounter_started`, `encounter_completed` | `min_finish_place` 1 | a free-roam race encounter starts, is won |
| `race_progress` | `is`, `value`, `mode` furthest | the race's progress |

Comparators `is`: `equal_to`, `not_equal_to`, `more_than`, `more_equal`,
`less_than`, `less_equal`.

A `speed_camera` under a `pass_when` with `pass_count` N and no
`pass_interval` is a combined total: N different cameras whose readings
sum to at least `min_speed` (the description reads "a combined speed of",
probable). With `pass_interval` it is N cameras within T seconds.

**Named locations** (`named_transforms.xml`): each name has one or more
`Transform` points, most with a `radius` (68 radii over 70 points).
Interim: a location is the union of its circles on the horizontal plane;
`inside` holds when the car is within any circle. `a_to_b` starts when
the car enters the first circle of `start_loc` and passes on entering
`end_loc` (probable; outposts and the festival are the trip ends).

### Checking during driving

Only the current car's challenges are active, and only after the player
chose BEGIN CHALLENGES IN THIS CAR on the 1000 Club screen (the free-roam
prompt then reads CURRENT CAR CHALLENGES). Each active, incomplete
challenge runs independently: its root starts at once (or, for `a_to_b`,
at A), its conditions are evaluated on the car's state and on game
events (skills, smashes, cameras, events, collisions) every simulation
step, a failure resets that challenge's attempt (and its counts unless
`save_progress`), and a pass marks it complete. Completed challenges stay
complete across events, screen changes and restarts (TU-7, played
2026-10-07). The car must be one of the player's garage cars, not a
loaned or event car.

Entry: the feature needs the 1000 Club package and the green wristband
(the second band, `WristbandLevel` ≥ 1 in FORMAT-PROFILE's zero-based
count; from the screen's text).

The original game asked an online service to confirm each completion
and to serve leaderboards; an offline engine completes the challenge
locally (Pinyon Shift's offline mode commits it about two seconds later,
the delay the service's answer had). The engine has no service and
commits at once.

### Rewards

The challenge files and strings carry no credits, XP or cars. Completing
challenges earns **medals** on the car: one per completed challenge
(probable: a car shows "{n} MEDALS AVAILABLE", the HUD has six medal
slots, and a car has at most six challenges); the first completed
challenge on a car is its first medal. Medals feed ten achievements
(216 to 225, from the package's `spa.bin`): a first medal; a medal in N
different cars; and a medal in N different Fords, Ferraris, Shelbys,
Lamborghinis, Nissans, BMWs, British cars, and cars worth at least one
million credits. The counts are in the achievement texts; "a medal in a
car" is at least one completed challenge on that car.

### The profile record

`CCarChallengeState` version 4 in tail block 1
([FORMAT-PROFILE](../formats/PROFILE.md#1000-club)), corrected here from
one save and the challenge files:

| Field | Size |
| --- | --- |
| car count m | 4 |
| per car: `Data_Car` id, challenge count c | 4 + 4 |
| per challenge: key, flag A, flag B, blob length b, blob | 4 + 1 + 1 + 4 + b |
| trailing bytes (open) | 4 |

- **Which cars**: a car has a record once challenges were begun in it
  (probable: the save holds 9 of its 37 eligible garage cars, every one
  a garage car). A car with no record has no progress.
- **Order**: the challenges are in the file's order: on all 9 cars c
  equals the file's count, and the keys shared between cars sit at the
  file index of the same challenge.
- **Key**: an opaque 32-bit hash of the challenge's definition, not of
  its title: identical definitions on different cars share a key (3
  pairs), while challenges with the same title and description but
  different targets do not. The algorithm is open; the engine matches by
  index and keeps the key.
- **Blob**: the saved count of each `save_progress` node, 8 bytes per
  node (0 when the challenge has none; 16 bytes on the one saved
  `group`); the blobs sit exactly on the 7 challenges with
  `save_progress`.
- **Flag A** is completed and **flag B** the online confirmation
  (probable): the confirmation finds the challenge by key and sets B, on
  a stored car's record only when A is already set, on the current car's
  challenge without that test. One record on the save has B without A,
  on a challenge whose key another car completed: probably that
  current-car path running for a delayed offline commit (this profile
  was written with cheats and that commit on). The import counts A
  only.
- The trailing 4 bytes are all ones on the save; preserve them.

## Horizon Rally

### Data

Rally needs both v4's database and the Rally package:

| Source | Holds |
| --- | --- |
| v4 `Events`, `Races` | 36 Rally events of career type 9, one race each, 1 lap: 28 stages (`RALLY_1A` to `_7D`), 7 championships (`MS_RALLY_01` to `07`) and `RALLY_HEATS` |
| v4 `MultiStageSeriesEvents` (7) and `MultiStageSeriesRaces` (28) | the championships in hub order, and each one's four stages by `StageIndex` |
| v4 and Rally `Tracks` | 34 tracks in environment 111 (`ColoradoDirt`), ribbon configuration 8 (two of them are free roam and a test track) |
| v4 `SplitPoints` | 4 split fractions per stage track (112 rows) |
| v4 `RallyScoring` | points by final place, places 1 to 50, one wristband level |
| v4 `RallyWristbandLevels` | 2 Rally levels with their XP thresholds |
| v4 `Rewards_EventUnlock` | 6 Rally rows: each championship unlocks the next |
| v4 `EventRestrictions` | all 36 Rally events: class plus the Rally-upgrade flag (`0x84`) |
| v4 `OptionalRallyUpgrades` (23), `RallyUpgraded` (2) | optional Rally body parts for the five Rally cars; the Rally-upgrade label |
| v4 `media.zip` | the Rally flows (`game_rally_free_roam_flow`, `_intro_flow`, `_race_flow`, `game_start_rally*`), `rallytracktimings.xml`, `rallyaidifficulty.xml`, `rally.str` |
| Rally package | the `ColoradoDirt` world (`ColoradoDirt_pri_65.zip` mounted at `Media/Tracks/ColoradoDirt/bin`, 27,378 members), 36 route files `Media/Tracks/ColoradoDirt/Ribbon_00/TrackRouteNNN.xml`, 29 AI lines `Media/AIOpenWorld/coloradodirt/Ribbon_00/route_NNN.owt`, the activities under `Media/gamemodes/ColoradoDirt`, 16 car rows and their files, co-driver audio |

Rally world records in the profile (`ColoradoDirt` in both tail blocks)
show it has its own speed cameras (22), average-speed zones (9) and
activities (6).

### Events and routes

Each championship is four stages; its row in `Events` carries the prize
and the AI field, and its own race row is not driven (three of them name
routes 100 to 102, which no stage uses). The stages, routes and classes
(findings "Rally championships and stage routes"; classes by
`CarClasses`: `TargetClass` 4 is B, 5 A, 6 S, 7 R3):

| Hub order | Championship | Name | Class | Stage routes |
| ---: | --- | --- | --- | --- |
| 1 | `MS_RALLY_05` | Beaumont | B | 7, 8, 9, 43 |
| 2 | `MS_RALLY_04` | Montano Plains | A | 19, 20, 21, 47 |
| 3 | `MS_RALLY_03` | North Plains | B | 4, 5, 6, 42 |
| 4 | `MS_RALLY_01` | Rockies | A | 11, 10, 12, 44 |
| 5 | `MS_RALLY_06` | Kettle Hills | S | 16, 17, 18, 46 |
| 6 | `MS_RALLY_07` | Red Rock | R3 | 1, 2, 3, 41 |
| 7 | `MS_RALLY_02` | Clear Springs | S | 13, 14, 15, 45 |

`RALLY_HEATS` is the first-run stage on route 24, driven in the Rally
WRX twin (its `PlayerCarId`), 15 drivers. The seven championships are
entered from trigger zones of 25 m radius (entry under 150 mph) in
`rally_event_activations.xml`, one per championship.

**Which spec covers the races.** A Rally stage is not one of
[SPEC-EVENTS](EVENTS.md)' race types; it reuses that spec's parts:

| Part | Rally stage |
| --- | --- |
| route file | the `ColoradoDirt` route: `start_location_00` to `_07`, `start_gantry_cannon_00`, `route_waypoint_NN` (7 to 30), `post_race_location_00`, and the `RallyCall` gates of the co-driver (findings "Rally pace-note route data"); no checkpoints, no finish cannons |
| grid and start | one car, the player, on slot 00 (stages have no `EventParticipants`; `PlayerGridPosition` 1 puts the player on slot 00 by SPEC-EVENTS' rule); the start line is the gantry's plane as in SPEC-EVENTS |
| mode | career type 9 is race mode 10, Mission: no traffic, end condition laps, Rally grid ordering (`careerracemodes.xml`; the type-to-mode offset of one is SPEC-EVENTS', probable) |
| finish | the stage ends when the race's progress p reaches the track's `FinishLine` (below); there is no finish gantry, transform or trigger in the route file, and the AI line runs on past that point |
| splits | split k is passed when p reaches `StartLine` + (`FinishLine` − `StartLine`) × the stage's k-th `SplitPoints` fraction (4 per stage, between 0.18 and 0.85), giving 5 split times; the HUD shows SPLIT TIME |
| clock and countdown | SPEC-EVENTS' |

**Where a stage ends.** A track's progress range is [`StartLine`,
`FinishLine`] from the v4 `Tracks` row: 0 and 0.9821 on the Rally
tracks (the 28 stages and the heats); festival tracks have their own
values (sprints 0.99).
The game builds the range when the track loads and places the split
markers inside it by the equation of the table, so the last split ends
where the range ends:

```text
p        = s / Length              (s: metres along the route's AI line
                                    from the start line; Length from Tracks)
split k  : p ≥ StartLine + (FinishLine − StartLine) × Split_k
finish   : p ≥ FinishLine          (Rally: 0.9821 × Length from the start)
```

The range and the split placement are read from the code; that p is
distance along the AI line over `Length` is probable (SPEC-EVENTS' race
fits on festival routes: a measured finish of 3,522 m against
0.99 × 3,552 = 3,516 m, 5,356 m against 5,331 m), not traced on a
Rally stage. An engine that ends the run at the gantry's start line
plus `FinishLine` × `Length` along the line implements this rule.

**The heats.** `RALLY_HEATS` (track 1137) is the road of stage track
1132: the same route waypoints, post-race location and AI line (the two
line files are identical), the same `Length` (4,548 m) and the same
range, so it ends at the same place, about 4,467 m from the start; it
does not end earlier. Its `rallytracktimings.xml` row is the odd one:
five best splits summing to 86.1 s, the first only 1.1 % of the total,
an average of 187 km/h against 128 to 183 km/h for the stages, and the
track has no `SplitPoints` rows although its `NumSplitPoints` is 4 (the
28 stages are the other way round: rows, and −1). About 130 s for the
4,467 m (124 km/h) is a normal stage pace, so the driven time is
right and the row is placeholder data, not a sign of a shorter run.
Interim: the heats shows no split times, and its AI times come from
the row's total by the equation below; the save's heats result (place
25) does not settle how the game ranks it.

### The AI field and times

Rally has no opponent cars on the road. The field is 49 named AI drivers
(`rallyaidifficulty.xml`, `AIDrivers`: an `AIPlayers` id and a skill
from 0 to 1 each, with one `SkillVariance`) plus the player, 50 places,
matching `RallyScoring`'s 50 places. `rallytracktimings.xml` gives a
best time for each of the five splits of 29 tracks (the 28 stages and
the heats), and `GlobalDifficulty` four (Min, Max) fractions of the best
time, one per difficulty (Easy to Pro), "higher generates faster";
`TrackDifficultyOverride` repeats them per stage (7 of 28 differ).

Interim rule (probable in form, the constants are the files'): for
difficulty d, driver i with skill k_i and a draw u_i uniform in [−1, 1]
per stage,

```text
q_i   = clamp(k_i + u_i × SkillVariance, 0, 1)
f_i   = Min_d + (Max_d − Min_d) × q_i
t_i,s = best_s / f_i            (each split s; the stage time is the sum)
```

The championship result is the order of total times over its four
stages (TOTAL TIME and STAGE RESULTS screens); a stage alone is ranked
the same way among 50. Ties are open. The save's `RALLY_HEATS` result,
place 25 of an event with 15 named drivers, fits a 50-place ranking.

### Progression and rewards

| Item | Rule | Confidence |
| --- | --- | --- |
| Entry | Rally needs its package, v4's database and the yellow wristband (the first band) | confirmed from `rally.str` |
| First visit | the intro flow, then `RALLY_HEATS`; afterwards the 28 stages, the first championship (`MS_RALLY_05`) and the heats are unlocked | confirmed on the save's unlocks (30 Rally rows) |
| Next championship | finishing a championship unlocks the next by `Rewards_EventUnlock`; the last (`MS_RALLY_02`) also needs Rally XP at least `UnlockPointsReq`, which equals the second Rally level's threshold | the chain confirmed from the database; "finishing" (any place) interim |
| Car | a championship takes a car of its class with Rally upgrades fitted (restriction flag `0x80`, which the disc's car selector ignores); interim: a car is Rally-upgraded when its fitted tyre is the Rally compound (9) | flag confirmed; the test a guess |
| Credits | a championship's `CashPrize` (10,000 to 50,000) is shared by [SPEC-EVENT-REWARDS](EVENT_REWARDS.md#credits)' default distribution with N = 50; stages pay 0 | guess (the save's `RallyWinnings` is not reproduced by it) |
| Rally XP | at the end of a championship, `RallyScoring` points for the final place are added to `Main/RallyXP`; stages and the heats add none (the save's stage win left XP at 0) | probable |
| Rally level | `Main/RallyWristbandLevel` is the highest `RallyWristbandLevels` row whose XP the player reached | probable |
| Statistics | `NumRallies`, `NumRallyStages`, `NumRallyVictories`, `RallyWinnings` count championships, stages, championship wins and Rally credits | names; the save's values (1, 1, 0) fit the heats and one stage |
| End | after the last championship the end sequence and champion dialogue play once (a profile flag) | names in the flow |
| Results | Rally events write `Career_EventResults` like other events (EventId, Place); no `Career_RaceResults` rows on the save | confirmed on the save |

### Rally cars and their twins

The Rally package's merge has 16 `Data_Car` rows (findings "Rally car
roster"). Six are selectable: the Escort RS Cosworth, Lancia 037, Celica,
Lancer, WRX (owned through the mask-1 offer) and the Season Pass Focus
SVT (mask 4, unowned with this package). Ten are **event-only twins**
(ids 1626 to 1635, not selectable, mapped to the mask-1 offer): copies
of other cars' models (the WRX, a Mini, a Sprinter, a 205 T16, a Delta
S4, an RS4, an RS200, an Aventador, an Ultima and an FXX) with their own
physics rows. The WRX twin is the heats' player car and the RS4 twin
drives one AI entry; the others are referenced by no event (probable:
the loan garage of Rally Rivals, "You can borrow cars for Rivals from
this garage"). The engine loads twins as cars but never lists them in
the Autoshow or garage (SPEC-AUTOSHOW-PAINT counts them).

### The v4 Rally block

Tail block 2 of a v4 profile ([FORMAT-PROFILE](../formats/PROFILE.md#the-class-serialised-tail))
holds `ColoradoDirt` (38 children: 22 speed cameras, 9 average-speed
zones, 6 activities and a 4-byte road discovery on the save),
`Player0` (`Rally::CPlayerState` v8, 11 bytes), `RallyAIState` (4 bytes)
and `User` (`Rally::CRallyDriverState`, 4 bytes). Their layouts are
open. Rally progress the engine needs is elsewhere: `Main`'s Rally
fields, `Career_EventResults` and `CareerEventUnlocks`. The engine
preserves block 2 whole.

## State

| State | Owner | Saved in |
| --- | --- | --- |
| enabled packages, mount order, merged database, ownership set | content loader | not saved (rebuilt at Start) |
| per car: challenge completed flags, saved counts | 1000 Club | `CCarChallengeState` |
| the current car's active challenges, their running counts and timers | 1000 Club | not saved (except `save_progress` counts) |
| Rally XP, level, statistics | Rally | `Main` |
| Rally results, unlocks | Rally | `Career_EventResults`, `CareerEventUnlocks` |
| Rally world and player records | Rally | tail block 2 (preserved) |

## Rates and timing

The merge runs once at Start, before the profile. Challenge conditions
are evaluated every simulation step and on game events; `timer` and
`pass_interval` count simulation seconds and pause with the game (interim).
Rally split and stage times are race-clock times (SPEC-EVENTS).

## Unknowns

| Item | State | Engine meanwhile |
| --- | --- | --- |
| Merge collision order between packs | probable: ascending priority, then id | as stated; identical car folders make it moot for cars |
| 1000 Club key algorithm | open | match by index, keep the key |
| Trailing 4 bytes of `CCarChallengeState` | open | preserve |
| When a car record is created | probable: on BEGIN CHALLENGES | create on begin |
| Medal per challenge | probable | one medal per completed challenge |
| `distance` unit, location shape | open, interim | metres; horizontal circles |
| Per-condition timing of `then` groups and resets | probable from the names | as stated |
| Rally stage finish | probable: progress reaches `FinishLine` (0.9821) of [`StartLine`, `FinishLine`]; the progress curve not traced on a Rally stage | the gantry's start line plus `FinishLine` × `Length` along the AI line |
| Heats splits and AI times | interim: its timing row is placeholder data | no splits; AI times from the row's total |
| Rally AI time formula | probable form | the equation above |
| Rally credits, unlock condition, tie order | guess or interim | as stated |
| Rally-upgraded test | guess | Rally tyre fitted |
| Rally block 2 layouts | open | preserve |
| Achievements' exact trigger (per medal or per completion) | probable | count distinct cars with a medal |

## Tolerances

Counts and integers match exactly. Rally times have no oracle yet; the
engine's generated times need only lie in [best/Max, best/Min] per split.

## Tests

Counts over the player's files (2026-11-20; v4 `media.zip` and database,
the 22 packages of the reference state, read-only):

| Quantity | Value |
| --- | ---: |
| Packages installed (official; UDLC) | 22 (21; 1), all with headers, none disabled |
| Official packages with a merge database | 15 |
| Merged `Data_Car` rows, models (v4 plus 21 packs) | 250, 240 |
| Pack `Data_Car` rows, distinct ids, ids new to v4 | 96, 84, 59 |
| Pack `ContentOffers`, `ContentOffersMapping`, `EventParticipants` rows | 65, 139, 71 |
| Pack `Events` and `Races` rows | 0 |
| UDLC `Data_Car` rows, replacing v4 rows | 113, 16 |
| Installed but unowned car with the 21 packs | 1 (346) |
| 1000 Club files, challenges, cars with 5 / 6 | 218, 1,145, 163 / 55 |
| Challenge roots `pass_when` / `group` / `a_to_b` | 472 / 502 / 171 |
| Group types `and` / `then` / `or` | 316 / 294 / 86 |
| Nodes with `save_progress` (`pass_when`; `group`) | 166; 25 |
| Files whose car no database has | 1 (1686) |
| Named locations; points; with radius | 30; 70; 68 |
| v4 Rally events (stages, championships, heats) | 36 (28, 7, 1) |
| Rally tracks, route files, AI lines | 34, 36, 29 |
| Split fractions per stage; split times per track; timed tracks | 4; 5; 29 |
| Rally AI drivers, scoring places | 49, 50 |
| Rally unlock rows, Rally levels | 6, 2 |
| Rally pack car rows (selectable, twins) | 16 (6, 10) |

From the `user-modded` profile (`tools/re/profile-export.py summary` on
a private copy, v4-written):

| Quantity | Value |
| --- | ---: |
| 1000 Club cars, challenges | 9, 49 |
| completed (flag A) | 8 |
| flag B set | 9 |
| challenges with a blob (8 bytes; 16 bytes) | 7 (6; 1) |
| each car's challenge count equals its file's | yes (9 of 9) |
| record cars among the garage's eligible cars | 9 of 37 |
| `Main/NumRallies`, `NumRallyStages`, `NumRallyVictories`, `RallyXP`, `RallyWristbandLevel` | 1, 1, 0, 0, 0 |
| Rally event results (stage `RALLY_4B` place 1; heats place 25) | 2 |
| Rally event unlocks | 30 |
| Tail block 2 records | 4 |

The `user` tree (base-written) has no 1000 Club record, no block 2 and
no Rally fields; importing it must leave all three empty.

Synthetic cases:

| Case | Expected |
| --- | --- |
| A challenge `pass_when pass_count=3 pass_interval=10` with smashes at 0, 4 and 12 s | not passed at 12 s (only two within any 10 s); passed by a third smash before 14 s |
| `skills type=jturn min_grade=1 max_grade=0`, a Great (2) J-turn | not counted |
| A `then` group whose second child fails | the group's attempt resets to its first child |
| A profile challenge with A = 0, B = 1 | not completed |
| A package moved under `Disabled` | its rows are not merged; its garage cars hidden |
| A car mapped to an offer of mask 4 with the package's mask 1 | not owned, not listed |
| A pack table the main database lacks | ignored |
