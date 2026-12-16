# Spec: skills, the skill chain and popularity

| | |
| --- | --- |
| Spec ID | `SPEC-SKILLS-POPULARITY` |
| Status | first draft (Q59): the skill list, every skill's grades and points, the chain's cancel thresholds, the multiplier's steps, the popularity ladder and its unlocks confirmed from the data; the banking rule probable; the detectors' inside and the bank timing open; the saved points field a guess |
| Written | 2026-11-21, specification role ([CLEAN_ROOM.md](../CLEAN_ROOM.md)), static only (tunables, generated code, Ghidra) |
| Records | systems findings, "Gameplay systems" (skills, popularity); saves findings, "Profile values" |
| Implements it | the engine's skills module (947_HUD `DrivingSkill` and `PopularityBar`, [SPEC-UI-LAYOUTS](UI_LAYOUTS.md)) |

## What it is

While the player drives, a set of skill detectors watches the car
(drifting, drafting, air, near misses, passes, smashing objects). Each
skill that completes pays a fixed number of points by its grade. Skills
done one after another form a chain; the chain's total, times a
multiplier that grows with the number of skills in it, is banked when
the chain ends and adds to the player's popularity points. Popularity
points place the player on a ladder from 250th to 1st; the rank gates
the showcase events and pays the "Fame" sponsor's credits.

Inputs: `HorizonFeats.xml` (skills, points, chain thresholds),
`Fame.xml` (the ladder), `SponsorshipChallenges.xml` (sponsor rewards),
`Events.PopularityPointsReq` (event gates), all in
`media/gametunablesettings.zip` on the disc (v4's
`gametunablesettings/horizonfeats.xml` differs only by an added
`RallyMinRaceTime` 10.0 on `Pass`). The profile's `Options/PopularitySkills`
(1) and `Options/RaceFeats` (1) switch the feature on.

`RaceFeats.xml` is a separate, older table (race grades `Drift`,
`Draft`, `Turn`, `Pass`, `TopSpeed` with credit payouts and
`MaxCreditsPerRace` 5000); nothing here uses it, and whether any mode
pays it is open.

## The skill list

The game knows 54 skill types, in this id order (the order of the names
the reader walks; each has a block of the same name in
`HorizonFeats.xml`). Ids 0 to 14 are the free-roam and race skills, 15 to
25 the online playground modes' skills, 26 the multiplier, 27 to 45 the
combinations, 46 to 53 the specials.

| Ids | Skills |
| --- | --- |
| 0-9 | Burnout, Donut, Turn180, JTurn, Air, Drift, EDrift, Draft, TwoWheels, CleanSpeed |
| 10-14 | NearMiss, SketchyOvertake, TradingPaint, Pass, Destruction |
| 15-25 | Infection, King, KingHolder, LastManStanding, NearMissInfection, NearMissKing, NearMissMouse, Beatdown, BeatdownRecovery, DoubleInfection, DoubleKing |
| 26 | Multiplier |
| 27-45 | MultipleBeatdown, DareDevil, Stuntman, Weaver, Superman, QuickOffTheMark, Kangaroo, TriplePass, SideSwipe, ESideSwipe, CrashLanding, ShowOff, EShowOff, EbisuStyle, EEbisuStyle, LuckyEscape, ELuckyEscape, SlingShot, WreckingBall |
| 46-53 | Over9000, Landscaping, GoingPostal, RoadOpen, Trashman, Lumberjack, FruitSalad, Waterworks |

Every skill block has `RetriggerDelay` (s, the time before the same
skill can pay again) and `AwardDelay` (s), then four grades, best
first. A skill pays the best grade whose measure it reached; the grade's
`LocString` is the HUD's skill name (`IDS_Drift3` and so on) and `Fame`
its points.

**Driving skills** (grades 4, 3, 2, 1: the measure reached, then the
points):

| Skill | Trigger (attributes) | Measure | Grade 4 | Grade 3 | Grade 2 | Grade 1 |
| --- | --- | --- | --- | --- | --- | --- |
| Burnout | wheel spin over `WheelSpinThreshold` 10 at under `MaxSpeed` 5; retrigger 5 s | time (s) | 5.0: 500 | 3.5: 250 | 2.0: 150 | 0.5: 100 |
| Turn180 | start above 30, end above 22, never below 8 during, heading change at least 140°; retrigger 10 s | time to turn (s), shorter is better | 3.5: 500 | 4.5: 250 | 5.5: 150 | 6.5: 100 |
| JTurn | start and end above 20, at least 120°, initial yaw rate at most 10 | time (s), shorter is better | 2: 500 | 3: 250 | 4: 150 | 5: 100 |
| Air | all wheels off the ground | time (s) | 0.8: 500 | 0.6: 250 | 0.4: 150 | 0.2: 100 |
| Drift | slip angle 15° to 110° above `MinSpeed` 25 | distance (m) | 100: 1,000 | 70: 500 | 40: 250 | 10: 100 |
| EDrift | as Drift, begun with at least 1 s of handbrake | distance (m) | 100: 1,000 | 70: 500 | 40: 250 | 10: 100 |
| Draft | draft factor above 0.1 at above 50 | time (s) | 6.0: 500 | 4.5: 250 | 3.0: 150 | 1.5: 100 |
| TwoWheels | above 45 | time (s) | 0.65: 1,000 | 0.5: 500 | 0.35: 250 | 0.2: 100 |
| CleanSpeed | above `SpeedThreshold` 100, one award per 450 m | speed (mph) | 200: 1,000 | 175: 250 | 150: 150 | 100: 100 |
| NearMiss | another car within 4 m at a player speed of at least 50 mph | speed (mph) | 200: 1,000 | 150: 500 | 100: 250 | 50: 100 |
| Pass | an overtake; `PenaltyAgeThreshold` 4, `PassResetTime` 4 | speed difference (mph) | 20: 500 | 15: 250 | 10: 150 | 0: 100 |
| Destruction | smashables chained within 4 s of each other | objects | 7: 500 | 5: 250 | 3: 150 | 1: 100 |
| Donut | (no measure: every grade's distance is 0) | — | 500 | 250 | 150 | 100 |
| SketchyOvertake, TradingPaint | a pass with contact, contact within 3.2 m | — | 50 | 50 | — | — |

Speeds without a unit in their name (`MinSpeed`, `MinSpeedToStart`,
`SpeedThreshold`) are probably mph like the named ones; not checked in
code.

**Combinations** pay their own points when the listed skills complete
within `ComboWindowDuration` (in that order when `InOrder` is true):

| Skill | Skills | Window (s) | In order | Points |
| --- | --- | ---: | --- | ---: |
| DareDevil | NearMiss × 3 | 10 | no | 1,000 |
| Stuntman | Air, NearMiss | 2.5 | no | 1,000 |
| Weaver | (no list) | 0.8 | — | 1,000 |
| Superman | Air, Pass | 2.5 | no | 1,000 |
| QuickOffTheMark | Burnout, CleanSpeed | 35 | yes | 1,000 |
| Kangaroo | Air × 3 | 5 | no | 1,000 |
| TriplePass | Pass × 3 | 2 | no | 1,000 |
| SideSwipe, ESideSwipe | Drift or EDrift, Destruction | 3 | yes | 1,000 |
| CrashLanding | Air, Destruction | 1.5 | no | 1,000 |
| ShowOff, EShowOff | Drift or EDrift, Pass | 2.5 | yes | 1,000 |
| EbisuStyle, EEbisuStyle | Drift or EDrift (grade 2 or better), Air (grade 1 or better) | 0.5 | no | 1,000 |
| LuckyEscape, ELuckyEscape | Drift or EDrift, NearMiss | 2.5 | yes | 1,000 |
| SlingShot | Draft, Pass | 5 | yes | 1,000 |
| WreckingBall | Destruction × 8 | 15 | no | 1,000 |

**Specials**: Over9000 pays 1,000 when a chain reaches 9,000 (`target`);
Landscaping (Fence), GoingPostal (Mailbox), RoadOpen (RoadClosedSign),
Trashman (TrashCan), Lumberjack (LogPiles), FruitSalad (FruitCart) and
Waterworks (FireHydrant) pay 1,000 for one object of that type within
5 s. The playground skills (ids 15 to 25 and MultipleBeatdown) pay 200
to 5,000 and are online only.

## The chain

State: the chain's points P (the sum of the skills' points), its skill
count n, the multiplier m and the time since the last skill.

- **Adding.** Each completed skill adds its grade's points to P and 1 to
  n. A combination or special adds its own points and counts as a skill.
- **Multiplier** (the `Multiplier` block; steps confirmed from the data,
  their use probable): m = 1 for n < 3, 2 for 3 ≤ n < 6, 3 for n ≥ 6. The
  HUD shows it as `×1.0` (`IDS_MultiplierFormat`).
- **Banking.** When the chain ends normally its value
  B = m × P (probable) is added to the popularity points, the HUD shows
  the banked total and the rank disc ([SPEC-UI-LAYOUTS](UI_LAYOUTS.md),
  skill chain banked). The time without a new skill that ends a chain is
  not in the data (open).
- **Breaking** (`HorizonFeats.xml` root, confirmed as data, use
  probable): a collision with the world or another car above
  `WorldCollisionThreshold` / `CarCollisionThreshold` 12, or the speed
  falling under `MinSpeedToCancelFeats` 10, cancels the chain: nothing is
  banked, the "PlayerLosesSkillChain" line plays once, and no skill can
  start for `DelayAfterCancelling` 3 s. `TagAwardInterval` 0.3 s is the
  shortest time between two awards (probable).
- **Best chain.** `Main/MaxSkillsScore` keeps the best banked chain and
  `Main/MaxSkillsCarOrdinal` the car it was made in (25,850 in car 1392 on
  the reference save).

## Popularity

Popularity points F only grow. The rank is the best rank whose target
F has reached; below 15,000 the player is 250th. `Fame.xml` lists the
249 targets (selected rows; the file is the source):

| Rank | Points | Rank | Points | Rank | Points |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 250 | 0 | 150 | 551,902 | 50 | 1,428,652 |
| 249 | 15,000 | 125 | 728,902 | 25 | 1,718,152 |
| 225 | 127,140 | 100 | 934,027 | 10 | 1,913,452 |
| 200 | 254,715 | 75 | 1,167,277 | 1 | 2,042,782 |
| 175 | 396,277 | | | | |

The step between neighbours starts at 4,500 (249 to 248) and grows by
15 points a rank to rank 220, by 22.5 (alternating 22 and 23) from 219 to
150, by 45 from 149 to 25 and by 112.5 from 24 to 1.

What a rank does:

| Rank reached | Effect | Source |
| --- | --- | --- |
| 250, 225, 200, 175, 150, 125, 100, 75, 50, 1 | one showcase event each becomes available: `Events.PopularityPointsReq` holds the rank (10 events, `CareerEventStyle` 3: 101 at 250, 223 at 225, 211 at 200, 168 at 175, 246 at 150, 214 at 125, 172 at 100, 222 at 75, 59 at 50, 220 at 1); 999 and 99,999 on the six career-type-9 rows (never reached by rank); 0 on the rest | the column's values (probable: rank, not points) |
| 225, 200, 175, 150, 125, 100, 75, 50, 25, 1 | the "Fame" sponsor (`FameRankChallenge`) pays 5,000, 10,000, 15,000, 20,000, 25,000, 30,000, 35,000, 40,000, 50,000 and 100,000 credits | `SponsorshipChallenges.xml` |
| 249, 240, 230, 155, 105, 55, 13, 6, 1 | a dialogue line (`dialogueEvent`) | `Fame.xml` |
| 175, 150, 125, 100, 75, 50, 25, 1 | a radio festival update (`radioFestivalUpdate`) | `Fame.xml` |

The HUD's level-up (`Hud_FameLevelUp`) plays once for each rank passed
when banked points cross targets. `OnlineFame.xml` (ranks 2 to 5 at 500,
1,500, 4,000 and 10,000) is the online ladder.

## The save

- **Popularity points (guess):** the last 32-bit float of the
  `Player0` record (`CPlayerState`, version 13, 51-byte payload) in the
  profile's class-serialised tail ([FORMAT-PROFILE](../formats/PROFILE.md#the-class-serialised-tail)).
  It read 33,649.07 and 37,561.42 on the two exported saves (rank 245 on
  both). `Main` has no popularity field (saves finding "no fields for
  popularity rank, roads or speed traps"). Not yet checked against a
  rank the game shows.
- `Main/XP` is the wristband points, not popularity
  ([SPEC-EVENT-REWARDS](EVENT_REWARDS.md)); `Main/MaxSkillsScore` and
  `Main/MaxSkillsCarOrdinal` the best chain.
- The sponsor challenges' progress, including the skill sponsors
  (`Air`, `AnySkill`, `CleanSpeed`, `Daredevil`, `Draft`, `Drift`,
  `EDrift`, `Fame`, ...), is one `CSponsorshipChallengeState` record each
  under `SponsorshipState`.

## Unknowns

| What | Known | Interim |
| --- | --- | --- |
| Skill list, grades, points, combos | confirmed (data and the reader's id table) | as above |
| Each detector's exact measure (slip angle source, draft factor, near-miss geometry, pass test) | named by the attributes only | the measures in the table, speeds in mph |
| Multiplier use | steps confirmed as data; m × P at bank probable | m = 1, 2, 3 at 0, 3, 6 skills |
| Time without a skill that banks the chain | not in the data | bank after 3 s without a new skill |
| Chain cancel | thresholds confirmed as data; units of the collision thresholds open | cancel on an impact above 12 m/s or under 10 mph, 3 s lockout |
| Popularity points in the save | guess (`CPlayerState` last float) | read and write it there |
| `Events.PopularityPointsReq` as rank | probable | unlock when rank ≤ the value |
| `RaceFeats.xml` | not used by the career | ignore |

## Tolerances

Points, grades, the multiplier steps and the ladder are exact integers
from the data and must match exactly.
