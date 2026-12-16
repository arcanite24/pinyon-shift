# Profile: the player's save, as the engine imports it for M6

| | |
| --- | --- |
| Spec ID | `FORMAT-PROFILE` |
| Status | draft for M6: the profile directory, the `cmss` container, the secure-file envelope and key derivation, the profile body, the class-serialised tail and the 19 `PlayerDatabase` tables confirmed by decrypting both reference trees offline (2026-11-20); the 1000 Club record probable (SPEC-V4-CONTENT); the livery key, the paint inside a livery, the tail's challenge, dialogue and sponsorship payloads and the `V0`..`V6` words open with interims |
| Written | 2026-11-20, specification role ([CLEAN_ROOM.md](../CLEAN_ROOM.md)) |
| Records | [saves findings](../../site/findings/saves.toml): "Save files" (profile directory files, a v4 save is one-way, car card thumbnails), "Encryption and loading" (secure file envelope and key derivation), "Profile values" (ForzaProfile body layout, class-serialised tail blocks, collectible records, 1000 Club record, v4-only profile fields, DLC ownership is not in the profile, upgrade discount, wristband fields); [SPEC-FREEROAM-COLLECTIBLES](../specs/FREEROAM_COLLECTIBLES.md) and [SPEC-EVENT-REWARDS](../specs/EVENT_REWARDS.md) for the records they own |
| Implements it | `shift-engine` save import (not yet), for plan item M6 |

M6's gate is "the reference save imports and shows the same progress
(signs, cars, DLC)". This page says where that progress is stored, how to
open it and which records hold it. It rests on our own reading of the
player's files: two private copies of the reference state, decrypted with
[`tools/re/profile-export.py`](../../tools/re/profile-export.py). Values
here are names, counts and layouts ([LEGAL.md](../LEGAL.md)); no key
material, profile bytes or game data are reproduced.

## Summary

- A profile is a **folder of about ten files**. Two of them are secure:
  `ForzaProfile` (the player's values and the career's object states) and
  `PlayerDatabase` (a deflated SQLite database: garage, parts, results,
  unlocks).
- A secure file is an **HMAC-SHA256 digest, a size header and an
  AES-128-CBC body**. Both keys come from 96 bytes of the executable and
  the profile owner's XUID, so a save opens on any machine that has the
  player's executable.
- The `ForzaProfile` body is a **self-describing field tree** (`Main/*`
  counters and the options) followed by **class-serialised records**
  (signs, barns, challenges, the 1000 Club, Rally).
- **DLC ownership is not in the profile**: it is the set of installed
  content packages beside the profile.
- The import surface is the two plaintext files (the profile body and the
  SQLite database). How the engine obtains them is an interim (see
  Unknowns).

## Where the save is

A Pinyon Shift state root holds two user trees: `user` (the player's own
profile) and `user-modded` (the isolated profile the game plays while
cheats or mods are on, [SAVE_SYNC.md](../SAVE_SYNC.md)). Inside a tree,
and the installed content, which is only under `user` whichever profile
tree is played (`user-modded` has no content folder):

```text
<tree>/<XUID>/4D5309C9/00000001/ForzaProfile/   the profile folder
<tree>/<XUID>/4D5309C9/Headers/00000001/ForzaProfile.header
<tree>/<XUID>/4D5309C9/00000001/marketplace/, photo/
user/0000000000000000/4D5309C9/00000002/<package>/   installed DLC
user/0000000000000000/4D5309C9/Headers/00000002/<package>.header
```

`<XUID>` is the profile owner's 64-bit id as 16 hex digits, and it is an
input to the key derivation. `4D5309C9` is the title. The engine searches
`<tree>/*/4D5309C9/00000001/ForzaProfile/ForzaProfile` and takes the XUID
from the folder name.

**Which tree is the reference save.** On the reference state (the AppData
0.1.0 preview root, 2026-11-20) the two trees differ:

| Tree | Written by | Last written | Role |
| --- | --- | --- | --- |
| `user` | base (VersionFlags 0) | 2026-10-12 | the player's own profile; the path the M6 gate names |
| `user-modded` | v4 (VersionFlags 2) | 2026-11-16 | the profile the game has played since cheats were turned on (`pinyon_shift_cheats = true`); 1000 Club and Rally progress live only here |

The engine imports either. The tests give both, separately.

## The profile folder

| File | Format | Import |
| --- | --- | --- |
| `ForzaProfile` | `cmss`, secure | yes: the body below |
| `PlayerDatabase` | `cmss`, secure, deflated SQLite | yes: the tables below |
| `VersionFlags` | `cmss`, plain | yes: the save version (0 or empty: base; 2: v4) |
| `GameplayLog` | `cmss`, empty on both trees | ignore |
| `NeedsAA` | empty file, written by v4 | ignore |
| `Liveries/<n>.liv` | secure, no `cmss` wrapper | open (see Unknowns) |
| `Thumbnails/Thumbnail_<n>.xdc` | `cxds` car card (findings: car card thumbnails) | optional: the engine renders its own cards |
| `rally-progress.toml` | Pinyon Shift's own ledger for the retired base-disc Rally adapter, not a game file; v4 ignores it | ignore |
| `ForzaProfile.pre-rexglue-0.10.0.bak` | an old copy kept by a host migration | ignore |
| `ForzaProfile.header`, `marketplace/`, `photo/` | host content header, store scratch file, photo mode | ignore |

### The `cmss` container

| Field | Size |
| --- | --- |
| tag `cmss` | 4 |
| payload length L, big-endian | 4 |
| payload | L |
| zero slack | to the preallocated file size |

The files are preallocated: `ForzaProfile` 51,200 bytes plus the 8-byte
prefix, `PlayerDatabase` 6 MiB plus 8, `GameplayLog` 1 MiB plus 8 and
`VersionFlags` 128 plus 8; every slack byte read was zero. An empty file
has L = 0. `VersionFlags`' payload is one big-endian word: 2 on a
v4-written save; a base save has L = 0 (findings: a v4 save is one-way).

### Secure files

A secure payload (the `cmss` payload, or the whole `.liv` file) is:

| Field | Size | Meaning |
| --- | --- | --- |
| digest | 32 | HMAC-SHA256 of header and cipher text |
| header | 20 | five big-endian words w0..w4 |
| cipher text | n rounded up to 16 | AES-128-CBC |

The plaintext size is n = w0 XOR w1 XOR w2 XOR w3 XOR w4, and the CBC
initialisation vector is the header's last 16 bytes (w1..w4). The
plaintext is the first n bytes of the decrypted text; the rest is
padding, 0xBB on every file read, which the game clears after decrypting
and the importer ignores. There is no compression at this level and no
other checksum.

**Keys.** Both keys are derived from a 96-byte table T (read-only data in
the player's executable; the findings give its location in the base and
v4 images, which hold the same bytes) and the XUID's 8 bytes x0..x7,
most significant first:

```text
key[i] = ((T[w + i] XOR x[(i - s) mod 8]) + 2i) mod 256
```

The window w and shift s per key:

| File | HMAC key (32 bytes) | AES key (16 bytes) |
| --- | --- | --- |
| `ForzaProfile` | w = 32 r, s = 4, with r = 0 on a base-written save and 2 on a v4-written save | w = 32, s = 2 |
| `PlayerDatabase` | w = 48, s = 1 | w = 80, s = 5 |

The console-specific key obscuring of the Xbox 360 cancels out, so a save
is not tied to a console. The row r follows the save version (probable:
it was 0 and 2 on the two saves and VersionFlags reads 0 and 2). An
importer tries rows 0, 2 and 1 and takes the one whose digest matches;
the AES key does not depend on r. A digest that matches no row means the
wrong XUID, the wrong executable or a damaged file: refuse the import.

### `PlayerDatabase` plaintext

| Field | Size |
| --- | --- |
| uncompressed size U, big-endian | 4 |
| compressed size C | 4 |
| U again | 4 |
| raw DEFLATE (no zlib header) | C |

Inflating gives exactly U bytes of SQLite 3 (100 KiB on `user`, 128 KiB
on `user-modded`). Refuse a file whose two U words differ or whose
inflated length is not U.

## The profile body

### The self-describing fields

The body opens with a field tree (findings: ForzaProfile body layout):
a big-endian count, then per field a length-prefixed ASCII name, the
words 0x20 and 0, a type byte and the value. Types: bool and u8 (1
byte), u32, i32 and float (4), u64 (8), and struct (a count and nested
fields). All values are big-endian. `tools/fh1-profile.py` reads it and
round-trips both reference bodies byte for byte.

Exact sizes (confirmed: both reference bodies round-trip byte for byte):

| Part | Size | Value |
| --- | --- | --- |
| Top-level field count | u32 | fields that follow at depth 0 |
| Name length | u32 | 1 to 256 |
| Name | that many bytes | ASCII, no terminator |
| Header word 1 | u32 | always 0x20 |
| Header word 2 | u32 | always 0 |
| Type | u8 | see below |
| Struct count | u32, right after the type | its nested fields follow at once |

| Type byte | Kind | Value size |
| --- | --- | --- |
| 0x00 | bool | 1 |
| 0x01 | u8 | 1 |
| 0x03 | u32 | 4 |
| 0x04 | u64 | 8 |
| 0x07 | i32 | 4 |
| 0x09 | float | 4 |
| 0x0F | struct | u32 count, then that many fields |

Any other type byte is an error (reject the body). Nesting never goes
deeper than a few levels on the reference saves. The field tree ends after
the top-level count's last field; the record blocks start right there.

The record blocks after it repeat until the 0xBB padding or the end:
a block is u32 version and u32 record count, then per record a u32 name
length and name, a u32 class-name length and class name, a u32 version, a
u32 payload size and the payload. A record whose payload holds child
records (`Colorado`) starts with a u32 child count (no version word), then
the children in the same record layout.

Top level, in order: the option structs `BristolOptions`, `Main`,
`HeadTracking`, `ControllerOptions`, `WheelAdvancedOptions`, `Options`,
`WheelOptions`, `BristolAdvancedOptions`, `ControllerAdvancedOptions`,
then seven u64 values `V6` down to `V0`. `Main` has 124 fields on a base
save and 134 on a v4 save (findings: v4-only profile fields lists the ten
added fields; none is removed).

The import reads these `Main` fields:

| Field | Meaning | Import |
| --- | --- | --- |
| `Credits` | the balance | as is (u32; the game clamps at 999,999,999) |
| `XP` | wristband points: the meter reads this field | as is |
| `WristbandLevel` | bands received minus one (zero-based) | as is; the level the engine shows is the value plus one band |
| `Level`, `LastRewardedLevel` | driver level, kept as saved, not derived from XP | as is |
| `UpgradeDiscount` | the discount-sign percentage, equal to the signs found | recompute from the sign records and compare; a mismatch is logged |
| `CareerCar` | the selected car, a `Career_Garage.Id` (not a car model) | as is; when no garage row has that Id, select the lowest Id |
| `TotalWinnings`, `NumRaces`, `NumVictories`, `NumPodiums`, `TimeIn*Races`, `DistanceDriven`, `TotalDistanceDriven`, `TimeDriven`, `TopSpeed`, `LongestJump`, `TotalRepairs`, `NumCreditsEarned`, `NumCreditsSpent` | career statistics (SPEC-EVENT-REWARDS updates them) | as is |
| `NumRaceEncountersWon`, `NumEncountersWon`, `FunctionalLocationsVisited` | achievement counters | as is |
| `ShowroomCar`, `CurrentStatsCar`, `ShowroomCarColor` | front-end state | ignore |
| v4: `NumRallies`, `NumRallyStages`, `NumRallyVictories`, `RallyWinnings`, `RallyXP`, `RallyWristbandLevel`, `NumOnlineRallyWins` | Horizon Rally statistics | as is when present, else 0 |
| v4: `FastTravelAnywhere` | the token-store fast travel unlock | as is when present, else false |
| v4: `CoDriver` | Rally co-driver calls on | as is when present |

Everything else in `Main` and the option structs is a setting (assists,
audio, camera, photo mode, controller dead zones), an online counter or a
front-end tutorial flag. The engine may map the assists and units it
already has and ignores the rest.

### The class-serialised tail

After the field tree the body is a list of **blocks** that runs to the
end of the body (findings: class-serialised tail blocks):

| Block field | Size |
| --- | --- |
| version (2 on both saves) | 4 |
| record count k | 4 |
| k records | |

and every record is

| Record field | Size |
| --- | --- |
| name length, name (ASCII, no terminator) | 4 + length |
| class name length, class name | 4 + length |
| version | 4 |
| payload size p | 4 |
| payload | p |

all big-endian. A record whose class is `CHorizonLocationState` has a
payload of a child count and that many child records of the same form.
An importer skips any record by its payload size, so an unknown class or
version never stops the import. The blocks run to the end of the
plaintext (size n). A body taken from a save-trace snapshot instead of
the file still carries the 0xBB padding after the last block, so the
walk stops at fewer than 8 remaining bytes or at a 0xBB word.

Block 1 (both builds):

| Record | Class | Import |
| --- | --- | --- |
| `Colorado` | `CHorizonLocationState` v2, 191 children | signs, barns and the rest below |
| `ColoradoDirt` | `CHorizonLocationState` v2, 23 children | road discovery and speed cameras of the Rally map; preserve |
| `CareerState` | `CCareerState` v1, 4 bytes | preserve |
| `Player0` | `CPlayerState` v13, 51 bytes | probably the free-roam return point (findings: profile resume data); the layout is open: spawn at the festival |
| `CCarChallengeState` (v4 only) | `CCarChallengeState` v4 | the 1000 Club, below |
| 20 route and speed challenges, 3 skill challenges, `Drive8000Miles` | `CBasicChallengeState` (1 byte), `CSkillsFreeRoamChallengeState`, `CDistanceDrivenChallengeState` | preserve; their meaning is open |
| `DialoguesState`, `SponsorshipState` | `CHorizonDialoguesState`, `CHorizonSponsorshipState` | preserve |

Block 2 exists only on a v4-written save: Horizon Rally's own world and
player. It holds `ColoradoDirt` (38 children: activities, average-speed
and speed-camera states), `Player0` (`Rally::CPlayerState` v8),
`RallyAIState` (`Rally::CRallyAIState`) and `User`
(`Rally::CRallyDriverState`). The engine preserves the block and reads
Rally statistics from `Main`.

`Colorado`'s children:

| Class | Count | Payload | Import |
| --- | ---: | --- | --- |
| `CFlyerState` v1 | 100 | 2 bytes: revealed (Treasure Map), found | the discount signs ([SPEC-FREEROAM-COLLECTIBLES](../specs/FREEROAM_COLLECTIBLES.md#profile-record)) |
| `CBarnFindState` v3 | 9 | 15 bytes: revealed, discovered, collected, two f32 distances, u32 status | barn finds; status 2 is found and delivered (same spec, States) |
| `CMissionState` v1 | 30 | 2 bytes | preserve |
| `CSpeedCameraState` v1 | 22 | 6 bytes | preserve (speed traps and zones) |
| `CGasStationState` v1 | 10 | 1 byte | preserve |
| `CAverageSpeedState` v1 | 9 | 6 bytes | preserve |
| `CActivityState` v1 | 6 | 1 byte | preserve |
| `CStreetRaceHubState` v1 | 3 | 2 bytes | preserve |
| `CFirstTimeCareerState` v1 | 1 | 5 bytes: active, stage (findings: CFirstTimeCareerState) | preserve; which stage ends the opening career is open |
| `CRoadDiscovery` v2 | 1 | 1,512 bytes | preserve (roads driven; layout open) |

A sign or barn without a record is not found, as the collectibles spec
says.

### 1000 Club

`CCarChallengeState` (v4), checked against the 1000 Club package's
challenge files ([SPEC-V4-CONTENT](../specs/V4_CONTENT.md#the-profile-record),
probable):

| Field | Size |
| --- | --- |
| car count m | 4 |
| m cars: car model id (`Data_Car`), challenge count c, then c challenges | 8 + … |
| challenge: a 32-bit key, flag A, flag B, blob length b, blob | 10 + b |
| trailing bytes, open | 4 |

The challenges are in the order of the car's `carchallenges_<car>.xml`
(c equals the file's count on all 9 cars). The key is an opaque hash of
the challenge's definition (algorithm open). The blob holds the saved
counts of the challenge's `save_progress` nodes, 8 bytes per node. Flag A
is completed, flag B the online confirmation (TU-7 of
[TITLE_UPDATE_V4_BACKLOG.md](../TITLE_UPDATE_V4_BACKLOG.md)). The import
counts a challenge as done when flag A is 1, matches challenges by index,
and preserves the record whole.

## `PlayerDatabase` tables

Nineteen tables, the same on both builds:

| Table | Key | Holds | Import |
| --- | --- | --- | --- |
| `Career_Garage` | `Id` (garage instance) | one row per owned car | yes, below |
| `Career_PurchasedParts` | (none) `GarageId`, `PartEnum`, `PartId`, `ManufacturerId`, `PricePaid` | every part bought, per car | yes: owned parts |
| `Career_EventResults` | `EventId` | best place per event, `RivalsBeaten` | yes (SPEC-EVENT-REWARDS) |
| `Career_RaceResults` | `RaceId` | best place per race | yes |
| `CareerEventUnlocks` | `EventId` | events opened | yes |
| `CareerHubUnlocks` | `HubId` | festival hubs opened | yes |
| `LastUsedGarageId` | one row | the highest garage Id handed out (equal to the largest `Career_Garage.Id` on both trees, probable: the next car gets one more) | yes |
| `Career_AIHistory` | `AIPlayerId` | the AI drivers' career statistics | preserve |
| `CarExperienceUnlocks`, `CarExperienceRevealsSeen` | `CarID` | car experience screens seen | preserve |
| `ContentSeen` | type and id packed in one integer | new-content badges seen | preserve |
| `GameplayAggregate` | `EntryType` | two or three running totals | preserve |
| `ChangeTracking` | (none) | a log of row changes per table | ignore |
| `BadgeTitleProgress`, `BadgeTitleUnlocks`, `CarPointsOfInterestProgress`, `Career_Affinity`, `Career_CarGroups`, `Career_TrackUsage` | | empty on both trees | ignore |

### `Career_Garage`

| Columns | Meaning | Import |
| --- | --- | --- |
| `Id` | garage instance id; `Main/CareerCar` and parts refer to it | key |
| `CarId` | the `Data_Car` model (base disc or DLC database) | the car; a model the engine cannot load is kept but hidden, as the game keeps a disabled DLC car (findings: missing DLC car falls back to Corrado) |
| `PerformanceIndex`, `ClassID`, `PartsValue`, the five `*Rating` columns, `CurbWeight`, `WeightDistribution`, `AspirationTypeId`, `SimPeak*`, `SimRedlineAngVel`, `PeakIntakePSI`, `MirroredPerformanceIndex` | cached results of the car with its parts | recompute; the stored value is a check |
| `DistanceDriven`, `TimeDriven`, `TotalWinnings`, `TotalRepairs`, `NumVictories`, `NumPodiums`, `NumRaces`, `NumOwners`, `NumTimesSold`, `CurOwner*`, `OriginalOwner` | per-car history | as is |
| 45 part slots, `Engine` to `WheelStyle` (engine, drivetrain, body, brakes, springs, anti-roll bars, tyres, wheels, aero, induction, the conversions…) | probably the part installed in each slot: a part id, or -1 for none (188 of the 654 positive values on `user` are parts that car bought; the rest are probably stock parts); `TireBrand` is empty on every row | as is; the parts spec (Q54 item 3) gives the ids' meaning |
| 36 `Tuning_*` | the tune: pressures, gear ratios, alignment, anti-roll bars, springs, ride height, damping, aero, brakes, differential | as is |
| `DefaultManufacturerColorIndex` | the factory colour, an index into the model's colours | the paint, while liveries are open |
| `LiveryFileName`, `Guid`, `Thumbnail` | the livery file (relative to the profile folder), an id, and the card image (a disc thumbnail or the profile's own `.xdc`) | livery: see Unknowns; thumbnail: ignore |
| `Flags`, `CarGroup`, `SharedID` | open | preserve |

On the `user` tree 7 rows name a profile thumbnail but only 3 of those
files exist; the game shows an empty card for a missing one, so a missing
file is not an error.

## DLC

The profile does not record which packs are owned (findings: DLC
ownership is not in the profile; `Main/IsVip` reads 0 with the VIP pack
installed). Ownership is the set of package folders under
`user/0000000000000000/4D5309C9/00000002`, whichever profile tree is
played (`user-modded` has no content folder), each with a
matching header under `Headers/00000002`; a package moved under
`Disabled/00000002` is installed but off. The profile depends on DLC only
through garage cars from DLC databases, `ContentSeen` rows and the v4
records. The engine shows a pack as owned when its package folder and
header are present and enabled, and reads the packs' contents through
[FORMAT-CARS](CARS.md) and [SPEC-V4-CONTENT](../specs/V4_CONTENT.md#dlc-packages).

## What the engine must ignore or default

| Item | Engine |
| --- | --- |
| A key row that does not verify | refuse the import, naming the file |
| A missing `PlayerDatabase` | refuse: the game itself falls back to a starter car without it |
| A missing `VersionFlags` | treat as base |
| Unknown fields in `Main` or the option structs | keep, do not interpret |
| Unknown tail classes, versions or a second tail block | keep the bytes, skip by size |
| `V0`..`V6` | keep as read |
| A garage car whose model is missing | keep the row, hide the car, select another if it was `CareerCar` |
| `rally-progress.toml`, `GameplayLog`, `NeedsAA`, backups, `marketplace`, `photo` | ignore |
| Front-end, photo, audio and controller settings | defaults of the engine |

## Unknowns

| Item | State | Engine meanwhile |
| --- | --- | --- |
| How the engine gets the plaintext | the 96-byte table is in the player's executable; the engine has no executable loader and may not carry a guest address | import the export of `tools/re/profile-export.py` (`ForzaProfile.body`, `PlayerDatabase.sqlite`, `export.json`), made from the player's own copy; reading the table itself later needs its location passed in as data |
| Where the row r comes from | probable: the save version | try rows 0, 2, 1 |
| The livery key and format | the files use the same envelope; no tried key verifies | paint from `DefaultManufacturerColorIndex`, no livery |
| 1000 Club key and trailing bytes | open (layout probable, SPEC-V4-CONTENT) | count flag A, match by index; preserve the record |
| `Player0` (`CPlayerState` v13) layout | open | spawn at the festival |
| Challenge, dialogue, sponsorship, mission, speed camera and road records | names and counts only | preserve |
| `Career_Garage.Flags`, `CarGroup`, `SharedID`; `V0`..`V6` | open | preserve |
| Rally block 2 payloads | names only | read `Main/*Rally*`, preserve |

## Tolerances

Counts and integers match exactly. Recomputed garage ratings and
performance index are compared within the parts spec's tolerance once it
exists; until then the stored values are used.

## Tests

Counts from private copies of the reference state, 2026-11-20, produced
by `profile-export.py export` and `summary` (every row below is a
`summary` key). The engine's import of the same tree must reproduce
them.

**`user` tree (base-written, the path the M6 gate names):**

| Quantity | Value |
| --- | ---: |
| `VersionFlags` | 0 (base); HMAC row 0 |
| `Main` fields | 124 |
| Tail blocks | 1, of 30 records |
| Discount signs: records, found | 100, 100 |
| `Main/UpgradeDiscount` | 100 |
| Barn finds: records, found (status 2) | 9, 6 |
| `Main/WristbandLevel` | 4 (five bands) |
| Garage rows, distinct models | 19, 19 |
| `CareerCar` names an owned garage row | yes |
| `LastUsedGarageId` equals the largest `Id` | yes (19) |
| Purchased parts, cars with parts | 254, 10 |
| Event results, won (place 1) | 36, 33 |
| Race results | 36 |
| Event unlocks, hub unlocks | 63, 2 |
| 1000 Club record, Rally block, Rally fields | absent |

**`user-modded` tree (v4-written, the profile the game plays now):**

| Quantity | Value |
| --- | ---: |
| `VersionFlags` | 2 (v4); HMAC row 2 |
| `Main` fields | 134 |
| Tail blocks | 2, of 31 and 4 records |
| Discount signs: records, found | 100, 100 |
| Barn finds: records, found | 9, 8 |
| `Main/WristbandLevel` | 6 (seven bands) |
| Garage rows, distinct models | 38, 37 |
| Purchased parts, cars with parts | 445, 23 |
| Event results, won | 119, 118 |
| Race results | 119 |
| Event unlocks, hub unlocks | 139, 3 |
| 1000 Club: cars, challenges, flag A set | 9, 49, 8 |
| `Main/NumRallies`, `NumRallyStages` | 1, 1 |

**Content tree (`user/0000000000000000`, used with either profile):** 22 installed packages (21 official,
including the Rally and 1000 Club expansions, plus the community UDLC
pack), each with a header, none disabled.

**Synthetic cases:**

| Case | Expected |
| --- | --- |
| Header words XOR to n = 23,779 | cipher text 23,792 bytes, plaintext the first 23,779 |
| A `cmss` file with L = 0 | empty payload, no error |
| `PlayerDatabase` with differing U words | refused |
| A tail record of an unknown class | skipped by its size; the next record parses |
| A barn with no record | not found, status 3 |
| `CareerCar` naming no garage row | the lowest `Id` is selected |
