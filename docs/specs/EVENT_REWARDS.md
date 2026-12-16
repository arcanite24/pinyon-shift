# Spec: event rewards and the saved result

| | |
| --- | --- |
| Spec ID | `SPEC-EVENT-REWARDS` |
| Status | first draft for M5: career credits, wristband points, the profile's result records and stat counters confirmed from the records; Rewind assist difficulty bonus (`+20%` OFF / `+0%` ON, excluded in session mode `3`) confirmed; the results screen's banner and buttons seen on one oracle race; the bonus breakdown's values, remaining assist difficulty bonuses, driver-level XP outside the career and popularity open with interim rules |
| Written | 2026-11-22, specification role ([CLEAN_ROOM.md](../CLEAN_ROOM.md)) |
| Records | [systems findings](../../site/findings/systems.toml), group "Race rewards" (career prize split, prize rounding, wristband points, race and event result records, profile stats on a finished race, prize cars, results screen and breakdown, rewind assist difficulty bonus) |
| Implements it | `shift-engine` events module (not yet) |

## What it is

What a finished career race gives the player and what it writes to the
profile, so that the engine can award a race and save it. It follows the
finish order of [SPEC-EVENTS](EVENTS.md#finish-and-results). Inputs:

- the event's row in `Events` (`CashPrize`, `Level`, `CareerEventStyle`,
  `NumberOfRaces`) and its mode's `WinningsDistribution` in
  `CareerRaceModes.xml`;
- the number of racers N (player plus AI) and the player's place p,
  counted from 1;
- the player's state at the finish (finished, or one of the two
  not-finished states);
- `WristbandScoring` (points per level and place), `CareerWristbandLevels`
  (the point thresholds) and `Rewards_EventPrizes` (prize cars);
- the profile's `Career_RaceResults` and `Career_EventResults` tables and
  its `Main/*` counters.

## Credits

The prize C is the event's `CashPrize`. Events of career style 6 use a
fixed 50,000 instead when a profile condition holds (probable: the
style's first win). The player's share depends on the mode's
`WinningsDistribution`:

| Distribution | Modes on the disc | Share for place p of N |
| --- | --- | --- |
| default | festival circuits and sprints, exhibitions | C × (N − p + 1) / N, truncated to an integer |
| `WinnerTakesAll` (1) | headline races | C for p = 1, else 0 |
| `TopThreeFinish` (2) | street races | C, C/2, C/4 for places 1 to 3, else 0 |

A race with N = 1 pays 0. A racer whose finish state is not-finished
(retired or disqualified) gets 0. The share is then rounded to two
significant figures, half up; a share under 10 becomes 0:

```text
s = 10^(floor(log10 x) - 1)
rounded = floor(x / s + 0.5) × s        (x >= 10)
```

The result is multiplied by an online-session multiplier, 1.0 offline,
and truncated. A debug flag can replace the whole amount with a fixed
number; the engine ignores it.

Not used by the career award: the `EventScoring` table and
`Events.CreditsMultiplier` (no code reads either; the multiplier is 1.0
on every row), and `RaceWinnings` in `GameTunableSettings.ini` (credits
per mile and a per-race cap, probable: the free-play and online path).
`EventBonuses` gives every event the same single bonus record; what pays
it is open.

**Difficulty and assist bonus (confirmed for Rewind).** The difficulty
bonus sums per-assist percentage sources across the player's active
assists:

- **Rewind (`Main/Rewind`):** awards **`+20%`** (`0.20`) when Rewind is
  **OFF** (`1`) and **`+0%`** (`0.00`) when Rewind is **ON** (`0`, the
  Career default); using Rewind during a race incurs no additional
  per-use penalty ([SPEC-REWIND](REWIND.md#7-difficulty-bonus--rewards)).
  This Rewind bonus check is skipped in a specific non-standard session
  mode (session mode flag `3`).
- **Remaining assists** (ABS, TCS, STM, steering, shifting, driving
  line): their per-assist bonus percentages remain open (interim `0%`).

## Wristband points

Only festival races (career style 1) give points. With L the event's
`Level` (a negative level counts as 0), a place is worth
`WristbandScoring[L][p]`. Only an improvement counts:

```text
awarded = max(0, points(L, p) - points(L, previous best place))
```

where the previous best place comes from `Career_EventResults` (no row:
0 points). The awarded points go to the wristband total; the level is
the highest `CareerWristbandLevels` row whose point threshold the total
has reached. Repeating a race at the same or a worse place gives
nothing.

## Saving the result

After a finished race, in this order:

1. **Race record.** `Career_RaceResults(RaceId, Place)`: insert a row
   when none exists; otherwise lower `Place` only when the new place is
   better.
2. **Event record.** The event's place is the worst of its races' best
   places, 9 when one of its races has no record (every event on the disc
   has one race, so it is that race's place). `Career_EventResults(EventId,
   Place, RivalsBeaten)`: insert `(id, place, 0)` and mark the event's
   first completion when no row exists; otherwise lower `Place` when
   better. Place 1 marks the event won.
3. **Counters** in the profile's `Main/` section:

| Counter | Change |
| --- | --- |
| `Credits`, `TotalWinnings` | + credits earned |
| `OnlineWinnings` | + credits earned, online only |
| `NumRaces` | + 1 when the player finished |
| `NumVictories` | + 1 for place 1 |
| `NumPodiums` | + 1 for places 1 to 3, in the modes that rank podiums (not all; which ones is open) |
| `TimeInStreetRaces`, `TimeInFestivalRaces`, `TimeInExhibitionRaces` | + the race time, by the event's mode |
| `TotalRepairs` | + repairs paid |
| `DistanceDriven` | + distance |
| `TopSpeed`, `LongestJump` | the maximum of old and new |

`Credits` is clamped to 999,999,999. The wristband points are added
after the counters. The count of distinct events won drives an
achievement.

4. **Prize car.** `Rewards_EventPrizes` gives a car for 17 events, once,
   for place 1 (one event also pays it for place 2). The car goes to the
   garage the first time the condition holds.

## Results screen

Seen on the FR22 oracle race (m5-fr22-a): the banner `FINISHED <n>TH
PLACE` over the race, with four buttons:

| Button | Action |
| --- | --- |
| A | Continue |
| Y | Restart |
| X | Race Results (the table of places, times, drivers and cars from SPEC-EVENTS) |
| B | View Replay |

The game also builds a reward breakdown with these line headings, in
the order it builds them (probable screen order): Finished bonus, Bounty,
Mileage, Session size, Skills, Nemesis, Difficulty, Wristband, then a
total. When it is shown, and which lines show for zero, is open; the
engine shows the credits and the wristband points after Continue.

## Rates and timing

Once per finished race. Whether the award is committed before the
results screen, and whether Restart takes it back, is open; the engine
awards on Continue and not on Restart or Replay.

## Unknowns

| Item | State | Engine meanwhile |
| --- | --- | --- |
| Difficulty and assist bonus (a per-assist percentage, multiplier at least 1) | Rewind bonus confirmed (`+20%` when Rewind OFF, `+0%` when Rewind ON, skipped in session mode `3`; [SPEC-REWIND](REWIND.md#7-difficulty-bonus--rewards)); remaining assist percentages (ABS, TCS, STM, steering, shifting, driving line) open | apply `+20%` (`+0.20`) when Rewind is OFF (`0%` when ON, skipped in session mode `3`); `0%` interim for the other assists |
| Bounty, Mileage, Session size, Skills, Nemesis lines | headings only; Nemesis reads `CareerWristbandLevels.NemesisBonus` (probable) | show 0 |
| Free-play and online XP: (base + bonus) × three multipliers, rounded | probable structure, values open | not awarded |
| Driver level (`PlayerLevelDef`, 1,000 levels; level-up cars in `Rewards_DriverLevelv3`) and how it relates to wristband points | open | not awarded |
| Popularity (`Fame.xml` ranks) | open | not awarded |
| Style 6 fixed-prize condition | probable | pay `CashPrize` |
| Which modes count podiums | open | count every mode |
| `RivalsBeaten` | written 0 by the event record; filled elsewhere | write 0 |

## Tolerances

Credits and points are integers and must match exactly.

## Tests

Synthetic cases; the engine reads the tables, so none depends on their
values.

| Case | Expected |
| --- | --- |
| Default split, C = 10,000, N = 8, p = 3 | 7,500 |
| Default split, C = 10,000, N = 8, p = 2 | 8,750 rounds to 8,800 |
| Default split, C = 10,000, N = 8, p = 8 | 1,250 rounds to 1,300 |
| `TopThreeFinish`, C = 10,000, p = 2 | 5,000; p = 4 gives 0 |
| `WinnerTakesAll`, p = 2 | 0 |
| N = 1, any place | 0 |
| Share 9 | 0 |
| Not-finished racer | 0 credits, `NumRaces` unchanged |
| Wristband: best place 3, now place 5 | 0 points, records unchanged |
| Wristband: best place 3, now place 1 | points(1) − points(3) |
| Event record exists with place 2, new place 4 | place stays 2 |
| Disc counts | 17 events with a prize car; every event has `NumberOfRaces` 1 |
