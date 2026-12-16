# Spec: the Autoshow, paint and the liveries an imported car needs

| | |
| --- | --- |
| Spec ID | `SPEC-AUTOSHOW-PAINT` |
| Status | draft for M6: the Autoshow's lists, filters, price and hidden cars confirmed from the database and the executable's queries; car prices not discounted by signs (one capture); the garage colour index and where a paint-shop colour is stored probable; the finish files and their technique overrides confirmed as files, their use per finish probable; the paint shop's colour grids, two-tone formula, token prices and the livery format open with interims |
| Written | 2026-11-20, specification role ([CLEAN_ROOM.md](../CLEAN_ROOM.md)) |
| Records | [content findings](../../site/findings/content.toml), groups "Cars" (make list query, M1 car denominator, Autoshow price and affordable list, Autoshow tutorial list, showroom unlock rewards) and "Upgrades, colours and liveries" (a car's factory colours, paint and caliper colours in the shader, factory stripes, Autoshow showroom colour, factory liveries, livery files, paint finish files, paint shop colour sets, garage paint record) |
| Depends on | [FORMAT-CARS](../formats/CARS.md) (paint inputs, stripes, factory liveries, livery masks), [FORMAT-PROFILE](../formats/PROFILE.md) (`Career_Garage`), [AUTOSHOW_REFERENCE.md](../formats/AUTOSHOW_REFERENCE.md) (car denominator, list order), SPEC-GARAGE-UPGRADES (`docs/specs/GARAGE_UPGRADES.md`, the purchase and the garage) |
| Implements it | `shift-engine` (not yet) |

Our own reading of the player's database, string tables, car files and
saves, of the executable's query strings and of earlier route captures.
No disassembly, decompiled code or game data is reproduced here
([LEGAL.md](../LEGAL.md)); values are names and counts.

## What it is

The **Autoshow** is the festival's car dealer: a make carousel, a car
list per make, and a showroom that shows one car with its price and a
colour bar. Buying a car adds a garage row (SPEC-GARAGE-UPGRADES); the
colour picked in the showroom goes into that row.

The **paint shop** repaints an owned car: factory colours, plain,
metallic and matte colour grids, special (two-tone) colours, and the
vinyl and decal editor. What it writes lands in the car's livery file,
not in the garage row.

For M6 the gate is that the reference save imports and shows the same
progress. For paint that means: every owned car shows the colour the
save gives it, and the 15 factory-livery cars show their atlas livery.
The vinyl editor and player livery rendering are out of scope (open,
below).

Inputs:

| Input | Where | Used for |
| --- | --- | --- |
| `Data_Car` (merged: the disc or v4 copy, then packages; FORMAT-CARS) | database | lists, filters, price, flags |
| `List_CarMake` | database | make carousel, names, logos |
| `PowerTrains` | database | a car without a powertrain row is not listed |
| `ContentOffers`, `ContentOffersMapping`, package licence masks | database, package headers | whether a package car is visible (AUTOSHOW_REFERENCE) |
| `Combo_Colors`, `Combo_Colors_Exceptions` | database | the colour bar, the stored colour, stripes |
| `List_ColorFinish`, `List_SpecialColors` | database | finish names, special colours |
| `Shared/ShaderSettings/Normal.xml`, `Metallic.xml`, `Matte.xml`, `ui.xml` | the `Shared` car folder on the disc | finish parameters of the paint techniques |
| `Career_Garage` (`DefaultManufacturerColorIndex`, `LiveryFileName`), `Main/Credits` | the profile (FORMAT-PROFILE) | stored colour, livery file, the affordable list |
| string tables `Livery.str`, `Paint.str`, `carflow.str`, `List_SpecialColors.str` | `StringTables/<lang>.zip` | labels |

## The Autoshow

### Screens

```text
make carousel  --A-->  car list (one make, or all affordable)  --A-->  showroom
   one row               one row                                      price, colour bar
   [All affordable]      sorted by class, then index                  A: buy  B: back
   then makes by name
```

AUTOSHOW_REFERENCE gives the navigation and the showroom's timing. This
spec adds what fills each screen.

### Which cars are listed

A car is listed when all of these hold (confirmed: the executable's
list and make queries, and the M1 routes landed on every predicted car):

1. `IsDrivable` = 1 and `IsSelectable` = 1;
2. `IsUnicorn` = 0;
3. its `PowertrainID` names a `PowerTrains` row (the make count joins
   it; the car list does not, but no listed car lacks one);
4. it is visible: a row no offer maps is always visible; a row an offer
   maps is visible when that offer's package is installed and the
   package's licence mask covers the offer's mask, or the offer's mask
   is 0 (AUTOSHOW_REFERENCE).

The executable also leaves out the cars of `Rewards_ShowroomUnlocks`
from one list. Its two rows name car ids that no database (disc, v4 or
any package) defines, so the rule removes nothing (confirmed; negative
result). An engine may ignore the table.

A make is shown when it has at least one listed car. The make carousel
sorts by the make's localised display name, case-insensitive; its first
entry is **All affordable**, the listed cars whose `BaseCost` is at or
below the player's credits. When no listed car is affordable the entry
shows a "no affordable cars" message (string ids only; probable).

Counts over the player's disc (confirmed; `tools/re/car-list.py` for
the last column, the same rule over the single databases for the
others):

| | Disc alone | Disc plus v4 | v4 and the 21 official packages |
| --- | ---: | ---: | ---: |
| `Data_Car` rows | 176 | 191 | 250 |
| listed in the Autoshow | 127 | 127 | 200 |
| makes in the carousel (plus All affordable) | 50 | 50 | 57 |
| unicorns (garage only, never listed) | 16 | 16 | 16 |
| drivable but not selectable (traffic, placeholder, showcase variants) | 23 | 23 | 23 |
| v4 Rally event-only twins (not selectable) | — | 10 | 10 |
| mapped to an offer whose package is absent (hidden) | 10 | 15 | 0 |
| mapped to an offer the installed package does not license (hidden) | — | — | 1 (the Season Pass Focus SVT) |

The 10 hidden disc rows are base cars sold through the Pre-Order, VIP
and single-car packs; the 5 extra in the v4 column are v4's selectable
Rally cars, whose models are in the Rally pack. Wristband level and
career progress lock no Autoshow car (probable: none of the
executable's Autoshow list queries has such a condition).

### The tutorial list

One query lists exactly two cars (ids 1323 and 1009, the two first-car
choices) with the same visibility filters, sorted by class and index.
It is the Autoshow's list while the festival's opening asks the player
to buy a first car (probable: the ids, the reference save owns 1009 as
its third garage row). Engine: show it only when the career has not yet
bought a car; an imported save skips it.

### Car list order and display

- Order: `ClassID`, then `PerformanceIndex`, both ascending; ties keep
  the database's order (AUTOSHOW_REFERENCE lists six tied pairs; order
  them by id).
- Each tile shows `Data_Car.Thumbnail`, year, make and model, and the
  class letter with the listed index (`PerformanceIndex` shown as
  FORMAT-CARS and the content record "a clone car in game" say: linear
  within the class, rounded up).
- An owned car is still listed (one can own several of the same model).

### Price

The price is `Data_Car.BaseCost` in credits, shown as "N Cr" with
thousands separators (confirmed: XKR-S 120,000 Cr on a save whose
`UpgradeDiscount` was 85; the price equals `BaseCost`). **Discount signs
do not reduce car prices** (confirmed for one car; this answers the item
SPEC-FREEROAM-COLLECTIBLES left unchecked). The showroom shows the price,
an optional token price, and "Available: N Cr", the player's credits.

`BaseCost` is 0 on 7 rows, all traffic rows that are never listed.

Tokens were a paid Xbox LIVE currency ("N Cr or M Tokens"; XKR-S 3
tokens; a car repriced to 1,000 Cr showed 1 token). The token price is
not in the disc database (v4's `ContentRestrictions.TokenCost` is empty)
and the service is gone. **Engine: no tokens.** Show credits only.

### Buying

A opens a confirmation ("Do you want to buy this car for N Cr?").
With enough credits the purchase goes to SPEC-GARAGE-UPGRADES, which
owns credits, the new garage row and the garage limit. This spec hands
it:

| Field | Value |
| --- | --- |
| car | the listed `Data_Car.Id` |
| price | `BaseCost` |
| colour | the `Sequence` of the swatch highlighted in the colour bar (below) |

Without enough credits the game shows "INSUFFICIENT CR!" and buys
nothing. The new row's `DefaultManufacturerColorIndex` is the colour,
`LiveryFileName` empty (probable: the executable's garage insert names
those columns, and every bought row in both reference trees has an empty
livery name).

## Paint

### The colour bar and the stored colour

The showroom's colour bar has one swatch per `Combo_Colors` row of the
car, in `Sequence` order (confirmed: a clone given seven rows showed
seven swatches). The first swatch (lowest `Sequence`) is highlighted
when the showroom opens (probable, three cars; AUTOSHOW_REFERENCE).

`Career_Garage.DefaultManufacturerColorIndex` stores the colour as the
**`Sequence` value** of the car's row, not a position (probable):

- every executable query that reads one colour keys it by car and
  `Sequence`;
- in the reference trees 57 garage rows name a `Sequence` that exists
  for their car, 8 of them not 1, and one is 10 on a car with exactly 10
  rows (a 0-based index would be out of range);
- the hero Corrado (garage row 1, index 2) is drawn red in its
  thumbnail, which is its `Sequence`-2 row; its stock thumbnail is its
  black `Sequence`-1 row.

One car's sequences skip a number (car 1131: 1 to 15 without 9), so a
position and a `Sequence` differ there. If no row has the stored
`Sequence`, use the lowest `Sequence` and log the car.

### Paint-shop colours are not in the garage row

A paint-shop session that changed a car (seed `ac2-nd-v4-painted`
against `ac2-nd-v4-owned`, garage row 7) set its `LiveryFileName` and
left `DefaultManufacturerColorIndex` unchanged (confirmed for that
row). So a colour chosen in the paint shop, and any vinyl, live in the
livery file, whose key and format are open (FORMAT-PROFILE). The
online share table's columns (`CarColorRGB`, `IsMetallic`,
`SpecialColorIndex`, `ManufacturerColorIndex`) suggest what a livery
holds besides layers: one RGB colour with a metallic flag, a special
colour id, or a factory colour (guess, names).

### The paint shop's picker

From the string tables and the data-source class names (confirmed as
names; content probable):

| Picker | Source | Finish |
| --- | --- | --- |
| Manufacturer colors | the car's `Combo_Colors` rows | the row's `Metallic` flag |
| Normal colors | a colour grid with hue, saturation and brightness fine tuning | normal (gloss) |
| Metallic colors | the same grid | metallic |
| Matte colors | the same grid | matte |
| Special colors | `List_SpecialColors`, 102 rows | the row's `Finish` (all 102 rows: 1, Metallic) with a two-tone secondary |
| Previous colors | colours this player used before | as used |

Paint regions: body, hood, rear wing, mirrors, rims (aftermarket,
non-chrome rims only; stock and chrome rims cannot be painted) and
window tint, each with its own refusal message when the car lacks it.
The grid's contents are not in any data file (no table or UI file holds
them); they come from code (open).

**Prices.** Painting is free: no colour, finish or paint table has a
price column, and no paint-shop string names a cost (probable). The
only prices in the paint shop's strings are for buying designs on the
online storefront, which is gone.

### Finishes and the shader's inputs

`List_ColorFinish` names three finishes: 0 Normal, 1 Metallic,
2 CarbonFiber. No colour row uses 2, and there is no chrome or pearl
paint: special colours are the two-tone set below (confirmed: counts).

A finish is a set of technique parameters. The title loads
`Shared/ShaderSettings/Normal.xml` (the base for every car technique)
and, for a painted car, adds one overlay: `Metallic.xml` for a metallic
colour, `Matte.xml` for a matte one, nothing for normal (confirmed as
the executable's two file lists "Normal; Matte" and "Normal; Metallic";
probable as the per-finish rule). `ui.xml` is a third overlay used in
menus (its header says so). The overlays only override parameters:

| File | Techniques it overrides | Parameters |
| --- | --- | --- |
| `Metallic.xml` | `body`, `body_2`, `body_3`, `body_simple`, `headlight_paint` | `SpecularCubeScalar`, `PaintScale`, `SpecularAmount2`, `SpecularPower2`, `SpecularAmount3`, `SpecularPower3` |
| `Matte.xml` | `body`, `body_2`, `body_3`, `body_simple` (not `headlight_paint`) | `FresnelIndex`, `FresnelScalar`, `SpecularCubeScalar`, `SpecularAmount`, `SpecularPower`, the two further specular lobes, `MetalColor`, `MetalPower`, `MetalBias`, `MetalScale` |
| `ui.xml` | `body`, `body_2`, `body_3`, `body_sh` | `MinShadowValue` |

`Normal.xml` defines 286 techniques; its `body` entry has 39 parameters,
among them `PaintColor`, `PaintScale`, three specular lobes, Fresnel,
`MetalColor`/`Power`/`Bias`/`Scale` and `TwoToneColor`/`Power`/`Bias`/
`Scale`. The cars' own `ShaderSettings.xml` (177 base folders; 171
parse as XML, 5 do not) override lamps, gauges and interior techniques
but never `body` or `body_2`, so a car does not change its paint finish
(confirmed: census).

**Engine.** Read the three files from the player's disc at run time;
do not bake their values into the engine. For each paint draw:

```text
params   = Normal.xml[technique]
         ⊕ (Metallic.xml[technique] if finish = metallic)
         ⊕ (Matte.xml[technique]    if finish = matte)
         ⊕ (ui.xml[technique]       if drawn in a menu; whether the showroom counts is open)
paint    = PaintColor input := linear(colour)        (FORMAT-CARS, Paint)
two-tone = TwoToneColor := linear(secondary), TwoToneScale/Bias/Power from the special colour
```

where ⊕ replaces the named parameters and linear(c) is the sRGB
decoding of each channel / 255:

```text
linear(x) = x / 12.92                    if x ≤ 0.04045
          = ((x + 0.055) / 1.055)^2.4    otherwise
```

The M1 showroom's inputs map as follows: its paint tint is `PaintColor`
(already linear(colour)); its metallic flag selects the Metallic overlay
instead of the engine's own metal share; its stripe input and the
factory-livery flag stay as FORMAT-CARS defines them. How the shader
combines these parameters (the lighting equations) is FORMAT-SHOWROOM-
LIGHTING's open item; this spec fixes which values reach it.

### Special colours

`List_SpecialColors` has 102 rows, the same on the disc and in v4: each
has a primary and a secondary RGB (both valid on all 102), a finish
(1 on all), and `TwoToneScale`, `TwoToneBias` and `TwoTonePower`
(18 distinct triples; 3 rows all zero, 87 with scale and power, 12 with
all three). On 30 rows one of the two colours has bit 24 set above the
RGB (29 secondaries, 1 primary); its meaning is open, mask it off
(guess: an effect flag; the internal names of some rows end in
"Effects"). 84 rows have an empty display string and 10 a placeholder
name: the picker shows swatches, not names.

Mapping: primary → `PaintColor`, secondary → `TwoToneColor`, the three
two-tone values → the parameters of the same names; finish metallic.
The two-tone blend itself is open; interim, a view-angle blend

```text
t = clamp(TwoToneBias + TwoToneScale · (1 − N·V)^TwoTonePower, 0, 1)
colour = mix(primary, secondary, t)      (guess)
```

Special colours matter for M6 only through liveries (no garage row can
hold one), so the interim has no effect on the gate.

### Stripes on the stored colour

Unchanged from FORMAT-CARS: the stored `Sequence` selects the
`Combo_Colors_Exceptions` row and the `BaseTexture` atlas. In the
reference trees 6 of 38 owned cars (v4 tree; 5 of 19 base) have a
stripe exception on their stored colour and 4 (2) a non-default atlas,
so the import must select by the stored `Sequence`, not the first row.

`StripeColors` (243 rows on 36 car ids, only 12 of which exist) and its
`MetallicAmount` (non-zero on 25 rows) are read by the executable next
to the colour finish; their use is open (guess: the paint shop's stripe
recolouring). Not needed for M6.

## Liveries and vinyls for M6

| Case | Count in the reference trees (base / v4) | What M6 shows |
| --- | --- | --- |
| Factory livery (`HasRaceLivery` = 1) | 0 / 2 owned | the atlas livery, no paint (FORMAT-CARS, Factory liveries); needed |
| Garage row with a livery file | 1 / 1 (row 1, the hero Corrado) | the paint of its stored colour; the file is not read |
| Vinyl groups, decals, player designs | none known | out of scope |

The hero car's `Liveries/1.liv` (516 bytes) is byte-identical in all
237 copies on this machine, the reference save's included: it is the
design the title writes at the start of every career, not the player's
work. Its thumbnail shows a plain red car on aftermarket wheels, which
the stored colour (index 2) and the parts reproduce. So the M6 gate
needs no livery decoding: paint every owned car from its stored
`Sequence`, draw factory-livery cars from their atlas, and ignore
`LiveryFileName` (log rows that name a file other than this default).

Livery masks (`LiveryMasks/`) and the vinyl library (`Livery.zip`) are
not needed for M6.

## State

| State | Kept in | Read by |
| --- | --- | --- |
| a garage car's colour (`Sequence`) | `Career_Garage.DefaultManufacturerColorIndex` | garage, races, free roam, the car's draws |
| a garage car's livery file name | `Career_Garage.LiveryFileName` | preserved; open |
| the Autoshow's highlighted swatch | screen state (resets to the lowest `Sequence` per car) | the purchase |
| credits | `Main/Credits` | the All affordable entry, the purchase |

## Rates and timing

Menu logic only: lists are queried when a screen opens; no per-frame
rule. The showroom's camera and phases are AUTOSHOW_REFERENCE's.

## Unknowns

| What | Confidence now | Engine meanwhile |
| --- | --- | --- |
| the livery file's key and format, so paint-shop colours and vinyls on imported cars | open (FORMAT-PROFILE) | paint from `DefaultManufacturerColorIndex`; log rows with a livery file other than the default design |
| the normal, metallic and matte colour grids (size, hues, brightness steps) and the fine-tune ranges | open; not in data files | any hue × brightness grid with HSV fine tuning; the result is one RGB colour and a finish |
| the two-tone blend and the bit-24 flag of special colours | guess | the blend above; mask bit 24 |
| how `PaintScale`, the specular lobes and `MetalColor`/`Power`/`Bias`/`Scale` enter the paint shading (the finish's look) | open; no dump of a metallic or matte car is kept | the engine's showroom shading, fed the overlaid parameters; compare with a metallic reference when one is taken |
| whether the per-car `ShaderSettings.xml` applies before or after the finish overlay | open; no effect (no car overrides a paint technique) | after |
| the order of the six tied pairs in a car list | open | by id |
| the token price rule | gone with the service | no tokens |
| `StripeColors` use | guess | ignore |
| the paint shop's undo of a livery ("erase paint and decals" clears the file name) | probable (an executable update clears `LiveryFileName`) | out of scope |
| the vinyl and decal editor, vinyl groups and the FM4 import | out of scope | open; reject with a message |

## Tolerances

Lists, counts and orders match exactly. A price matches `BaseCost` to
the credit. A painted car matches its M1 Autoshow reference within the
FORMAT-CARS tolerance; the finish (metallic, matte) is visual until a
metallic reference with its frame dump exists.

## Tests

**Counts over the player's disc** (the table under "Which cars are
listed"), and:

| Test | Value |
| --- | --- |
| `Combo_Colors` rows / cars: disc, disc plus v4, merged with the 21 packages | 1,281 / 176; 1,363 / 191; 1,734 / 250 |
| colour rows with `Metallic` = 1 (same three sets) | 738; 775; 949 |
| colour rows per car | 1 to 31 |
| merged cars whose lowest-`Sequence` row is metallic | 117 of 250 |
| cars whose sequences are not 1..n | 1 (car 1131) |
| `ID` = car × 1000 + `Sequence` | all 1,734 rows |
| `List_ColorFinish` rows; colour rows using finish 2 | 3; 0 |
| `List_SpecialColors` rows; finish 1; distinct two-tone triples | 102; 102; 18 |
| `Rewards_ShowroomUnlocks` rows; of them naming a defined car | 2; 0 |
| rows with `BaseCost` 0; of them listed | 7; 0 |
| `Normal.xml` techniques; `body` parameters | 286; 39 |
| `Metallic.xml` / `Matte.xml` techniques | 5 / 4 |
| car `ShaderSettings.xml` that override `body` or `body_2` | 0 of 171 that parse |

**Reference save import** (FORMAT-PROFILE's two trees):

| Test | `user` (base) | `user-modded` (v4) |
| --- | ---: | ---: |
| garage rows whose stored `Sequence` exists for the car | 19 of 19 | 38 of 38 |
| stored colour not `Sequence` 1 | 3 | 5 |
| stored colour metallic | 7 | 15 |
| stored colour with a stripe exception / a non-default atlas | 5 / 2 | 6 / 4 |
| owned factory-livery cars | 0 | 2 |
| rows with a livery file; of them the default design | 1; 1 | 1; 1 |

**Paint mapping checks.** For each, the engine's paint input for the
draw must equal the expected value within 1/1000 per channel:

| Case | Expected `PaintColor` | Expected overlay |
| --- | --- | --- |
| synthetic row RGB (255, 128, 0), `Metallic` 0 | linear: (1.0, 0.2159, 0.0) | none |
| synthetic row RGB (0, 0, 255), `Metallic` 1 | (0.0, 0.0, 1.0) | Metallic |
| synthetic row RGB (128, 128, 128) | (0.2159, 0.2159, 0.2159) | none |
| garage row 1 of either tree (car 309, stored 2) | linear of the car's `Sequence`-2 row, not its `Sequence`-1 row | none (that row is not metallic) |
| garage row 9 (car 312, stored 10) | linear of its `Sequence`-10 row | Metallic (that row's flag) |
| v4 garage rows of the 2 factory-livery cars | paint uploaded but not shown (FORMAT-CARS) | as the stored row |
| synthetic car with sequences 1, 2, 4 and a stored 4 | the third row | its flag |
| synthetic stored `Sequence` that does not exist | the lowest row, and a log line | its flag |

**Autoshow cases:**

| Case | Expected |
| --- | --- |
| credits 0 | All affordable is empty and shows the message; makes unchanged |
| credits equal to a car's `BaseCost` | that car is affordable (at or below) |
| `UpgradeDiscount` 100 | every price equals `BaseCost` |
| the Season Pass Focus SVT with Rally installed | not listed |
| a v4 Rally car without the Rally pack | not listed |
| a unicorn the save owns | in the garage, not in the Autoshow |
