# Spec: the garage, buying cars and upgrades

| | |
| --- | --- |
| Spec ID | `SPEC-GARAGE-UPGRADES` |
| Status | first draft for M6: the dealer list, the owned-car record, part slots, part prices with the sign discount, the parts value, the mass rule, the class bands and the shown index confirmed from the database and two profile copies; the index of an upgraded car is a virtual lap whose time-to-index map is confirmed and whose lap model is open (interim below); selling, the Auto Upgrade search and the garage size open with interim rules |
| Written | 2026-11-20, specification role ([CLEAN_ROOM.md](../CLEAN_ROOM.md)) |
| Records | [content findings](../../site/findings/content.toml), groups "Cars" (a clone car in game, a bought car's index, performance index from a virtual lap, owned index equals the listed one for stock cars, car selling values) and "Upgrades, colours and liveries" (upgrade part slots and tables, purchased parts and the parts value, upgraded mass, engine part torque scales, Auto Upgrade tables); [saves findings](../../site/findings/saves.toml), "upgrade discount on the reference save"; event restriction records in [content findings](../../site/findings/content.toml), "event class" and "car selector ignores the Rally upgrade flag" in [UI findings](../../site/findings/ui.toml) |
| Implements it | `shift-engine` garage module (not yet) |

## What it is

The garage loop of the career: buy a car at the Autoshow, keep it in the
garage, pick the car to drive, and buy and fit upgrade parts that change
its physics, its performance index (PI) and its class. Events then admit
or refuse the car by class ([SPEC-EVENT-RESTRICTIONS](EVENT_RESTRICTIONS.md)).

Inputs:

- the game database: `Data_Car`, `CarClasses`, `Powertrains`, the 43
  `List_Upgrade*` tables, `UpgradeTypes`, `UpgradeAreas`, `Upgrades`,
  `UpgradeWizardParts`, `UpgradeWizardPartsRemoval`,
  `UpgradeWizardPowerRemoval`; `CarPartsList.xml` beside it;
- `physics.zip` member `PI.xml` (the virtual lap) and
  `GameTunableSettings.ini` (`CarValueScales\*`, `UpgradeWizard\*`);
- the profile ([FORMAT-PROFILE](../formats/PROFILE.md)): `Main/Credits`,
  `Main/CareerCar`, `Main/UpgradeDiscount`, the `Career_Garage`,
  `Career_PurchasedParts` and `LastUsedGarageId` tables;
- DLC visibility: the installed packages and their offers (the
  Autoshow reference's rule, [AUTOSHOW_REFERENCE.md](../formats/AUTOSHOW_REFERENCE.md#which-screen-shows-a-car)).

Outputs: the profile rows above, and the per-car physics parameters of
[SPEC-CAR-PHYSICS](CAR_PHYSICS.md) with the fitted parts applied.

Which database: base-disc counts use the disc's `gamedb.slt` (176 car
rows); "merged" counts use v4's database with the 21 official packages
merged over it (250 car rows), as the reference save plays.

## Buying cars (the Autoshow)

### The dealer list

A car is listed when its row is drivable (`IsDrivable = 1`, or the
game's drivable override, which the disc does not use), `IsSelectable
= 1`, `IsUnicorn = 0`, it has a `Powertrains` row, and it is visible:
a base row with no offer is always visible; a row sold through an offer
is visible only when an installed package's licence covers the offer
(the Autoshow reference's rule, confirmed against the live entitlement
cache for all 84 rows the packages touch). The raw `IsPurchased` column
is not ownership (finding "IsPurchased is not ownership").

The Autoshow opens on a make carousel (the all-affordable entry first,
then the makes that have a listed car, by localised name), and a make
opens its cars ordered by `ClassID`, then `PerformanceIndex`. The
all-affordable entry lists cars whose price is at most the player's
credits, with the price at `BaseCost` (finding "Autoshow price and the
affordable list"). Gift and reward cars (`Rewards_LoyaltyCars`,
`Rewards_EventPrizes`) are ordinary rows and are listed like any other
when they pass the filter; `Rewards_ShowroomUnlocks` names no existing
car (finding "showroom unlock rewards name no car"); the 16 unicorn rows
(nine barn finds, seven gifts) are never listed. The festival's first
purchase offers a two-car list (finding "Autoshow tutorial list").

| Field the list shows | Source |
| --- | --- |
| Name, make, year | `Data_Car.DisplayName`, `MakeName`, `Year` (string keys) |
| Price | `Data_Car.BaseCost`, credits |
| Class and PI | `Data_Car.ClassID` and `PerformanceIndex`, shown as in [Class bands](#class-bands-and-the-shown-index) |
| Ratings bars | `SpeedRating`, `AccelerationRating`, `LaunchRating`, `BrakingRating`, `HandlingRating` (0 to 10) |
| Specs | `SimPeakPower`, `SimPeakTorque`, the database's weight, drive type, aspiration |

Tokens (the Marketplace currency) are a second way to pay; the engine
leaves them out.

### A purchase

Buying car c for colour k:

1. Refuse when `Credits` < `BaseCost`(c) ("not enough CR"). Discount
   signs do not lower car prices (finding "Autoshow price and the
   affordable list", one car checked); the engine charges `BaseCost`.
2. `Credits` ← `Credits` − `BaseCost`(c).
3. Add a `Career_Garage` row: `Id` = `LastUsedGarageId` + 1 (probable,
   FORMAT-PROFILE) and update `LastUsedGarageId`; `CarId` = c; every
   part slot set to that table's `IsStock = 1` row for the car (below);
   `PartsValue` 0; `NumOwners` 1, `OriginalOwner` the player,
   `CurOwnerPurchaseDate` now, the history counters 0;
   `DefaultManufacturerColorIndex` = k; the cached stats copied from
   `Data_Car` (for a stock car the game's own value equals the database's,
   [Tests](#tests)); the tune at the car's defaults.
4. The new car becomes `Main/CareerCar` (probable: the game drives the
   bought car out of the Autoshow).

The purchase cutscene runs partly on wall time (finding "car purchase
timing"); the engine may skip it.

Some cars arrive with parts: on the pinned seed (85 signs) the 61
`Career_PurchasedParts` rows of price 0 are the first rows of four cars,
written before any paid row of that car (20 for the hero Corrado, 9, 21
and 12 for three others), and the starter-car recovery also wrote 20.
These are parts delivered with the car, not discounted purchases.
Which cars come with parts, and which parts, is open; a car bought from
the Autoshow list comes with none (interim).

### Selling

The Autoshow has a SELL CAR screen listing garage cars (except a set the
query excludes, probable: the current car) with a confirmation "sell
your car for an amount". Its list is ordered by a sale value =
`PartsValue` + the car value, and the tunables hold
`CarValueScales\SellValueScale` = 0.5, `TradeValueScale` = 0.95,
`RestockingValueScale` = 0.5 and `RewardCarsValue` = 100. Which scale
the payout uses was not traced. Interim (guess):

```text
payout = floor(SellValueScale × (BaseCost + PartsValue))
```

then remove the row and its `Career_PurchasedParts` rows, increment
nothing else, and refuse to sell `CareerCar` and the last car. The
upgrade shop also has a sell-part action; interim: not offered.

## The garage

### The owned-car record

`Career_Garage` (FORMAT-PROFILE, "`Career_Garage`") is the garage, one
row per owned car, with 120 columns. What the engine must keep:

| Columns | Role in this spec |
| --- | --- |
| `Id`, `CarId` | garage instance and model |
| 45 part slots, `Engine` … `WheelStyle` | the fitted part of each slot, below |
| `PerformanceIndex`, `ClassID` | the car's index and class with its parts; events filter on them |
| `PartsValue` | the sum of `PricePaid` over the car's `Career_PurchasedParts` rows (every car on two profile copies) |
| `CurbWeight`, `WeightDistribution` | mass in 100 kg and front share, with parts (the mass rule below) |
| `*Rating`, `SimPeak*`, `SimRedlineAngVel`, `PeakIntakePSI`, `MirroredPerformanceIndex` | cached results the upgrade screen shows; recompute with the index |
| `DefaultManufacturerColorIndex`, `LiveryFileName` | paint (FORMAT-CARS, the paint spec) |
| `Tuning_*` | the tune |
| history columns | kept as imported |

`Career_PurchasedParts` (`GarageId`, `PartEnum`, `PartId`,
`ManufacturerId`, `PricePaid`) keeps every part ever bought for a car,
also after it is replaced: on the pinned seed, 103 of 122 rows are the
fitted part and 19 are parts bought earlier and since swapped out. A part
in this table can be refitted without paying again (the shop's install
action); a part not in it must be bought.

### The active car and switching

`Main/CareerCar` holds the garage `Id` of the car the player drives (a
garage id, not a model id; finding "invalid selected garage ID invokes
starter-car recovery"). The garage screen lists the rows ordered by
group, `ClassID`, then `PerformanceIndex`; choosing a car sets
`CareerCar`, and the next drive spawns it. A race starts in `CareerCar`
unless the event's car select picks another owned, eligible car, which
then becomes `CareerCar` (probable).

The starting car: the reference save's first garage row is the hero
1995 VW Corrado (`Data_Car` 309) with 20 delivered parts and a livery
file (finding "garage paint record"), the same model the title supplies
when `CareerCar` names no row; the first Autoshow purchase follows.
Interim: a new career starts with car 309 as garage `Id` 1, stock parts
(the delivered set is open).

### Limits

The game has a garage-full state ("Your garage is full"; gifts are then
paid out as their value). The count was not found. Interim: no limit.

## Upgrades

### Areas, slots and tables

`UpgradeTypes` (46 rows, 43 distinct part enums from 0 to 44; 3 and 26,
the empty motor and quad-turbo families, have no row) gives each part
enum its menu area (`UpgradeAreas`). For enums 0 to 42 the part enum is
also the position of the slot among `Career_Garage`'s 45 part columns,
in column order; enum 43 is the wheel style (its purchased row names
the part the `WheelStyle` column holds), the `TireBrand` column has no
enum and is empty on every row, and enum 44 is a conversion menu entry
with no column (probable: the aspiration conversion). A slot holds the
`Id` of a row in the matching table (every fitted part on two profile
copies resolves this way):

| Enum | Slot | Table (`List_Upgrade…`) | Keyed by | Area |
| ---: | --- | --- | --- | --- |
| 0 | `Engine` | `Engine` | car (`Ordinal`) | conversion: engine swap |
| 1 | `Drivetrain` | `Drivetrain` | car | conversion: drivetrain swap (no non-stock row on the disc) |
| 2 | `CarBody` | `CarBody` | car | conversion: body (stock only) |
| 3 | `Motor` | `Motor` | car | electric motor, empty |
| 4 | `Brakes` | `Brakes` | car | platform and handling |
| 5 | `SpringDamper` | `SpringDamper` | car | platform and handling |
| 6, 7 | `AntiSwayFront`, `…Rear` | `AntiSwayFront`, `…Rear` | car | platform and handling |
| 8 | `TireCompound` | `TireCompound` | car | rims and tyres |
| 9 | `RearWing` | `RearWing` | car | aero and appearance |
| 10, 11 | `RimSizeFront`, `…Rear` | `RimSizeFront`, `…Rear` | car | rims and tyres |
| 12 to 23 | `Camshaft`, `Valves`, `Displacement`, `PistonsCompression`, `FuelSystem`, `Ignition`, `Exhaust`, `Intake`, `Flywheel`, `Manifold`, `RestrictorPlate`, `OilCooling` | `EngineCamshaft` … `EngineOilCooling` | engine (`EngineID`) | engine |
| 24 to 29 | `SingleTurbo`, `TwinTurbo`, `QuadTurbo`, `SuperchargerCSC`, `SuperchargerDSC`, `Intercooler` | `EngineTurboSingle`, `…Twin`, `…Quad`, `EngineCSC`, `EngineDSC`, `EngineIntercooler` | engine | engine; on a car without that induction stock, the level-1 row is an aspiration conversion (area "conversion") |
| 30 to 33 | `Clutch`, `Transmission`, `Driveline`, `Differential` | `DrivetrainClutch` … `…Differential` | drivetrain (`DrivetrainID`) | drivetrain |
| 34 to 37 | `FrontBumper`, `RearBumper`, `Hood`, `SideSkirts` | `CarBodyFrontBumper`, `…RearBumper`, `…Hood`, `…SideSkirt` | body (`CarBodyID`) | aero and appearance |
| 38, 39 | `TireWidthFront`, `…Rear` | `CarBodyTireWidthFront`, `…Rear` | body | rims and tyres |
| 40 | `WeightReduction` | `CarBodyWeight` | body | platform and handling |
| 41 | `ChassisStiffness` | `CarBodyChassisStiffness` | body | platform and handling |
| 42 | `MotorParts` | `MotorParts` | motor | empty |
| 43 | `WheelStyle` (column 44) | wheel styles | | rims and tyres (FORMAT-CARS wheels) |
| none | `TireBrand` (column 43) | | | empty on every garage row |
| 44 | (no column) | | | conversion; probable aspiration conversion |

Keys follow [SPEC-CAR-PHYSICS](CAR_PHYSICS.md#how-a-stock-cars-rows-are-found):
the car's `List_UpgradeEngine`, `…Drivetrain` and `…CarBody` rows give
`EngineID`, `DrivetrainID` and `CarBodyID`, and the sub-part tables are
selected by those. The parts offered for a slot are that table's rows
with the slot's key; the stock part is the row with `IsStock = 1`, and a
level is the row's `Level` (0 or 1 is stock; up to 3 for performance
parts, more for widths, rims and aero variants). `CarPartsList.xml`
gives a default level cap per part family (3 for most, 1 for widths,
side skirts and hoods, 0 for engine swaps, −1 for rear lenses and the
two superchargers); how the shop uses it is open, and the engine offers
every row of the table.

**Engine swap.** Fitting a non-stock `List_UpgradeEngine` row changes
`EngineID`, so every engine sub-part slot (12 to 29) is re-keyed: the
engine moves each slot to the new engine's stock row (probable).
Purchased sub-parts of the old engine stay in `Career_PurchasedParts`
and come back if the old engine is refitted.

### Prices and the sign discount

A part's list price p is its row's `Price` (credits; stock rows are 0
on all but a few rows, which are never charged). The price charged is
the discounted price of SPEC-FREEROAM-COLLECTIBLES, with d =
`Main/UpgradeDiscount` / 100:

```text
p' = floor((1 − d) · p + 0.5)     when d > 0
p' = p                            when d = 0
```

computed in single precision. Buying writes a `Career_PurchasedParts`
row with `PricePaid` = p', adds p' to the car's `PartsValue`, subtracts
p' from `Credits`, and fits the part. Refitting an owned part costs 0
and writes nothing new. Every nonzero `PricePaid` on the pinned seed
(60 rows) equals this rule for a whole sign count (0, 54, 70, 83 or 85
signs at the time of purchase); the 61 rows at 0 are delivered parts
(above).

| Case | Price |
| --- | --- |
| Level-3 brakes listed 7,400, no signs | 7,400 |
| Same, 83 signs (d = 0.83) | floor(0.17 × 7,400 + 0.5) = 1,258 |
| Tyre compound listed 2,000, 83 signs | 340 (observed `PricePaid`) |
| Exhaust listed 1,600, 83 signs | 272 (observed) |
| Any part, 100 signs | 0 |

### What a part changes

Each fitted row replaces the stock row of its table in the parameter
chain of [SPEC-CAR-PHYSICS](CAR_PHYSICS.md#car-parameters-item-4); the
parameters keep their meaning and units. On top of that, the rows'
delta columns combine:

| Column | Rule | Evidence |
| --- | --- | --- |
| Mass | mass = the fitted `CarBodyWeight` row's `Mass` + Σ `MassDiff` over every other fitted row (kg); `CurbWeight` = mass / 100 | equals the stored `CurbWeight` to 4 decimals on 4 of 5 upgraded cars and both stock cars of the pinned seed; one car is 6.7 kg lighter than the sum (open) |
| Torque | the engine parts' scales add as increments: S = 1 + Σ (`TorqueScale` − 1) over the fitted rows of `Valves`, `Displacement`, `PistonsCompression`, `FuelSystem`, `Ignition`, `Exhaust`, `Intake`, `Manifold` and `OilCooling` (stock rows included; most are 1); engine torque = S × the fitted camshaft row's curve (its `List_TorqueCurve.TorqueScale` × samples). Boost rows and the intercooler's `MaxScaleScale` scale the boost multipliers | confirmed: the game's combine of two records' `TorqueScale` is (a − 1) + (b − 1) + 1, not a product. Check on car 1566 (no boost): increments give S = 1.893 (the product would be 2.333), times the camshaft curve ratio 112.50 / 107.20 = 1.049 gives 1.987, against the game's peak torque ratio 2.1297 / 1.07 ≈ 1.99 (within the rounding of the base value); the product would give 2.45. The garage cars agree within 0.6 % |
| Redline, curve | the fitted camshaft row's `RedlineRPM`, `TorqueCurveFullThrottleID` | the chain of SPEC-CAR-PHYSICS |
| Inertia | flywheel, transmission and driveline `MomentInertia` | same |
| Gearing, clutch, differential | the fitted drivetrain rows | same; the Rally transmission also cuts `GearShiftTime` (finding "Rally upgrade parts and compound 9") |
| Weight share | `WeightDistDiff` added to the front share | probable from the names |
| Centre of mass | `CMHeightDiff` is not used: the executable never names the column, and it is 1.0 on all 623 chassis-stiffness rows (stock and upgraded, merged database). Leave `CMHeight` unchanged (multiplying by it is the same) | confirmed |
| Grip | the fitted compound's friction curves; chassis stiffness's four `…FrictionScale` columns | SPEC-CAR-PHYSICS tyre section |
| Tyre and rim size | `FrontTireWidth`/`RearTireWidth` (mm), `FrontWheelDiameter`/`RearWheelDiameter` (in) replace the `Data_Car` sizes | probable |
| Drag | Π `DragScale` over fitted rows, on `GameDragScale` | probable (SPEC-CAR-PHYSICS drag row) |
| Aero | rear wing and front bumper `AeroPhysicsID`; rear bumper downforce columns | SPEC-CAR-PHYSICS aero rows |
| Brakes, springs, anti-roll bars | the fitted rows' physics IDs and sliders | SPEC-CAR-PHYSICS |
| `WindInstabilityScale` | not used by the engine (open) | |

### Class bands and the shown index

`PerformanceIndex` is a raw value in (0, 1]. `CarClasses` holds 11
bands, Id 0 to 10 (F, E, D, C, B, A, S, R3, R2, R1, X by their names),
each with a raw ceiling `MaxPerformanceIndex` and a shown ceiling
`MaxDisplayPerformanceIndex`:

| Class | F | E | D | C | B | A | S | R3 | R2 | R1 | X |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Id | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 10 |
| Shown up to | 99 | 200 | 300 | 400 | 500 | 600 | 700 | 800 | 900 | 999 | 999 |

The class is the lowest Id whose raw ceiling is at or above the index
(all 250 `Data_Car` rows and all 40 garage rows of two profile copies).
The shown index interpolates linearly inside the band, from the previous
band's two ceilings (0 and 0 below class F) to this band's:

```text
shown = D(k−1) + (P − R(k−1)) / (R(k) − R(k−1)) × (D(k) − D(k−1))
```

with R the raw and D the shown ceilings; the screen rounds it up (0.72
shows as A 579; an Auto Upgrade to the top of class A shows A 600;
probable for exact integers, which showed one higher once). Event class
limits compare the raw index with the band's raw ceiling: a class-B
event compiles a ceiling of 0.6505 (finding "car selector ignores the
Rally upgrade flag"). `CareerMinEligiblePI` gives a shown floor per band
(201 for A … 901 for R1 and X); its use is open.

### The index of a car with parts

The game rates a car by a virtual lap, not by a formula over the
database columns (a linear fit of the index over the five ratings or the
`Sim*` columns of the 250 cars leaves 0.03 rms, about 20 shown points).
`PI.xml` describes the lap:

- a track of 15 segments, each a straight of given length into a corner
  of given radius and angle, and a track width (`Track/Segment`,
  `Misc/TrackWidthMeters`); the comments name real Colorado corners;
- drive-type friction factors for accelerating while cornering and while
  straight (FWD, RWD, AWD), and a lap-time factor per drive type;
- a reference gearbox of 8 forward gears given by their redline speeds
  (`Gears/Gear/RedlineSpeedMPH`), probable: so the car's own gearing and
  tune do not move the index;
- the time range T_min = `MinPITimeSeconds` and T_max =
  `MaxPITimeSeconds`.

The lap time T maps to the index linearly, clamped (confirmed from the
conversion):

```text
T' = min(max(T, T_min), T_max)
P  = max(0, P0 + (1 − P0) × (T_max − T') / (T_max − T_min))
```

where P0 is a floor passed in by the caller (probable 0: the lowest band
ceiling is 0.005 and the lowest car 0.0486). A lap at T_min rates 1.0
(the top of class X), one at T_max rates P0. How T is computed from the
car (corner speed from grip and downforce, acceleration from the torque
curve and mass, braking) is **open**; the game evaluates it on the car
with its parts and repeats the evaluation a few times (probable).

Interim for M6, so that classes stay consistent with the game:

1. An imported car keeps its stored `PerformanceIndex` and `ClassID`.
2. A bought car takes `Data_Car.PerformanceIndex` (15 of 15 stock garage
   cars on the reference save carry exactly the database value, within
   2·10⁻⁴).
3. After a part change, the engine runs its own point-mass lap on the
   `PI.xml` track twice, with the stock and the fitted parameters, and
   moves the stock index by the time difference:
   P = P_stock + (1 − P0) × (T_stock − T_fitted) / (T_max − T_min),
   clamped to [0.005, 1]. Removing every part returns exactly
   P_stock.

### Auto Upgrade

The upgrade shop and the event car select offer an automatic fit to a
target class ("INSTALL UPGRADES to fit the car to D 299 (765 Cr)",
finding "event class"); it runs as an asynchronous search. Its tables:

| Table or setting | Holds |
| --- | --- |
| `UpgradeWizardParts` | 83 (part enum, level, order) rows over 30 enums: the parts it may fit |
| `UpgradeWizardPartsRemoval` | 30 enums with an order: parts it may take off to drop a class |
| `UpgradeWizardPowerRemoval` | 17 engine enums with an order: power parts it removes first |
| `UpgradeWizard\OptimizePIRange` | 0.003 raw: how close under the ceiling it aims |

Observed results sit just under a class ceiling (the reference save's
upgraded cars show 597, 599.7, 699.2, 891.8, 964.5…; five clones reached
D 241, C 400, B 497, A 595 and A 600). The search order is open.
Interim: add parts in `UpgradeWizardParts` order while the index stays
at or under the target ceiling, cheapest first on ties; to go down a
class, take parts off in the removal tables' order until it fits.

## Rates and timing

Event-driven: on purchase, part buy or fit, sale, car switch and import.
The index is recomputed after every part change and before the shop
shows the result; nothing runs per frame.

## Unknowns

| Item | State | Engine meanwhile |
| --- | --- | --- |
| The virtual lap's model (how T follows from the car) | structure and time map confirmed, lap model open | stored index, stock index, or the delta interim above |
| The floor P0 | probable 0 | 0 |
| Sale payout and which cars cannot be sold | tunables and the screen known, rule not traced | floor(0.5 × (BaseCost + PartsValue)); not the current or last car |
| Garage size | a full state exists, the count not found | no limit |
| The cached index and stats of an imported car | FORMAT-PROFILE says recompute; that needs the lap model | trust the stored values until the lap model exists |
| Parts a car is delivered with (0-price rows) | seen on four cars, rule open | none for an Autoshow purchase; stock parts for the starter |
| One upgraded car 6.7 kg off the mass rule | open (a part's `MassDiff` not counted, or a stale cache) | apply the rule |
| Stock rows with `TorqueScale` ≠ 1 (a few) and whether the database's stock values already include them | open | apply every fitted row's increment |
| `CarPartsList.xml` caps, `CareerMinEligiblePI`, `WindInstabilityScale` | open | ignore |
| Auto Upgrade search order | tables known | the interim above |
| Which car becomes `CareerCar` after a purchase or a car-select pick | probable: the new or picked car | set it |
| Selling a part (`RestockingValueScale` 0.5) | open | not offered |

## Tolerances

Credits, prices, `PricePaid` and `PartsValue` are integers and must match
exactly. Mass to 0.1 kg. Class must match the stored class for every
imported car; the shown index to 1 point for a stored index. The
interim index of an upgraded car is not checked against the game until
the lap model is decoded.

## Tests

**Disc counts (base disc database):**

| Quantity | Value |
| --- | ---: |
| `Data_Car` rows, drivable | 176, 176 |
| Drivable, selectable, not unicorn, with powertrain | 137 |
| Of these listed on a base disc with no DLC (10 sold through offers) | 127 |
| Listed with the 21 official packages (merged) | 200 of 250 rows |
| Unicorn rows (never listed) | 16 |
| Listed cars by class E, D, C, B, A, S, R3, R2, R1 (base, before offers) | 4, 17, 16, 22, 31, 24, 10, 7, 6 |
| `CarClasses` rows | 11 |
| `UpgradeTypes` rows, distinct part enums | 46, 43 (0 to 44 without 3 and 26) |
| `List_Upgrade*` tables, with rows | 43, 39 (`Motor`, `MotorParts`, `EngineRestrictorPlate`, `EngineTurboQuad` empty) |
| Non-stock part rows, all tables | 10,904 (merged 16,585) |
| Cars with an engine swap; swap rows | 81; 114 (merged 116; 162) |
| Non-stock drivetrain rows | 0 |
| `UpgradeWizardParts`, `…PartsRemoval`, `…PowerRemoval` rows | 83, 30, 17 |
| `PI.xml` track segments | 15 |

**Parts per table (base disc): rows, stock rows, upgrade rows and
levels.** Every car has one stock row per performance table;
the width tables have a few cars with more than one stock row, and the
induction tables hold stock rows only for cars with that induction.

| Table | Rows | Stock | Upgrades | Levels |
| --- | ---: | ---: | ---: | --- |
| `Brakes` | 468 | 176 | 292 | 0..3 |
| `SpringDamper` | 470 | 176 | 294 | 0..3 |
| `AntiSwayFront`, `…Rear` | 445, 453 | 176, 176 | 269, 277 | 0..3 |
| `CarBodyWeight` | 553 | 176 | 377 | 0..3 |
| `CarBodyChassisStiffness` | 435 | 176 | 259 | 0..3 |
| `TireCompound` | 611 | 176 | 435 | 0..3 |
| `CarBodyTireWidthFront`, `…Rear` | 797, 913 | 203, 208 | 594, 705 | 0..9, 0..11 |
| `RimSizeFront`, `…Rear` | 662, 661 | 176, 176 | 486, 485 | 0..7 |
| `RearWing` | 404 | 176 | 228 | 0..4 |
| `CarBodyFrontBumper`, `…RearBumper` | 461, 281 | 176, 176 | 285, 105 | 0..4 |
| `CarBodyHood`, `…SideSkirt` | 217, 250 | 176, 176 | 41, 74 | 0..1 |
| `Engine` (swaps) | 290 | 176 | 114 | 0..3 |
| `EngineCamshaft` | 501 | 176 | 325 | 0..3 |
| `EngineValves` | 486 | 176 | 310 | 0..3 |
| `EngineDisplacement` | 489 | 176 | 313 | 0..3 |
| `EnginePistonsCompression` | 435 | 176 | 259 | 0..3 |
| `EngineFuelSystem` | 453 | 176 | 277 | 0..3 |
| `EngineIgnition` | 477 | 176 | 301 | 0..3 |
| `EngineExhaust` | 472 | 176 | 296 | 0..3 |
| `EngineIntake` | 490 | 176 | 314 | 0..3 |
| `EngineFlywheel` | 571 | 176 | 395 | 0..3 |
| `EngineManifold` | 285 | 108 | 177 | 1..3 |
| `EngineOilCooling` | 461 | 176 | 285 | 0..3 |
| `EngineTurboSingle`, `…Twin` | 202, 198 | 29, 27 | 173, 171 | 1..3 |
| `EngineDSC`, `EngineCSC` | 148, 125 | 11, 1 | 137, 124 | 1..3 |
| `EngineIntercooler` | 422 | 71 | 351 | 1..3 |
| `DrivetrainClutch` | 519 | 176 | 343 | 0..3 |
| `DrivetrainTransmission` | 506 | 176 | 330 | 0..3 |
| `DrivetrainDriveline` | 562 | 176 | 386 | 0..3 |
| `DrivetrainDifferential` | 493 | 176 | 317 | 0..3 |

**Index checks against values the game computed** (the reference save's
`user-modded` garage, 38 cars, and the pinned seed's garage):

| Check | Result |
| --- | --- |
| Class of each stored index by the band rule | 38 of 38 rows (reference save) and 7 of 7 (pinned seed) match `ClassID` |
| Stock cars: stored index = `Data_Car.PerformanceIndex` | 15 of 15 (e.g. Lancer Evo X 0.61666, B 437 by the shown rule; car 1023 0.94186, R1 942; Skyline 445 stock 0.62982, B 461) |
| Upgraded cars differ from the database value | 23 of 23 (by the shown rule, e.g. the Corrado 309 from D 282 to A 598, the Miata 1110 from D 216 to A 600, the Skyline 445 from B 461 to S 700); no shown value was read in game for these |
| Listed index 0.72 | A 578.53, shown 579 |
| Raw 0.6505 (the B ceiling) | B 500; 0.6506 is A |

**Garage and price checks (pinned seed, 6 and 7 cars):**

| Check | Result |
| --- | --- |
| Every fitted slot resolves to a row of its table | all slots of all cars |
| `PartsValue` = Σ `PricePaid` | every car of the pinned seed and of the reference save's `user` tree (19 cars, 10 with parts) |
| Mass rule | 6 of 7 distinct cars exact (two stock, four upgraded); one 6.7 kg off |
| Nonzero `PricePaid` = discounted list price for a whole sign count | 60 of 60 |

**Synthetic cases:**

| Case | Expected |
| --- | --- |
| Buy a 52,000 car with 60,000 credits | credits 8,000; new garage row `Id` = last + 1; every slot its stock row; `PartsValue` 0 |
| Buy with 51,999 credits | refused, nothing written |
| Buy a part listed 10,000 at 85 signs | 1,500 charged; `PricePaid` 1,500; `PartsValue` + 1,500 |
| Refit a part bought earlier | 0 charged, no new row |
| Fit a weight-reduction row of `Mass` 1,150 on a car whose other parts sum to +12 kg | mass 1,162 kg, `CurbWeight` 11.62 |
| Index 0.5975 | C 400 (class C, top) |
| Lap time T_min | index 1.0; T_max: P0; 300 s: P0 (clamped) |
| Interim index with no part changed | exactly the stock index |
