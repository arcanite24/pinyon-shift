# String tables: localized text and the `_&N` references

| | |
| --- | --- |
| Spec ID | `FORMAT-STRINGTABLES` |
| Status | complete for English resolution: container, header, entries, the id rule and the encoding confirmed over all 113 disc tables, v4's 35 and the 21 official packages; every database reference but three resolves; the merge order confirmed by counts, its whole-table granularity probable; markup token shapes observed, their rendering open; the game's handling of a missing id and of `stringtables.xml` open |
| Written | 2026-11-21, specification role ([CLEAN_ROOM.md](../CLEAN_ROOM.md)) |
| Records | `site/findings/files.toml` group "String tables" ("LSB2 string table format"); `site/findings/content.toml` "localized string tables"; `site/findings/ui.toml` "language selection and string tables" |
| Implements it | `shift-engine` (not yet), for car, make and event names (M1, M5, M6) |

Our own reading of the player's files. No game text is reproduced here
beyond table names ([LEGAL.md](../LEGAL.md)); values are names, counts and
synthetic examples. The reader is
[`tools/re/stringtables.py`](../../tools/re/stringtables.py), built on
[`tools/fh1-strings.py`](../../tools/fh1-strings.py) (the mod tool that
rebuilds tables byte-identical).

## Summary

- Database text columns (`Data_Car.DisplayName` and `ModelShort`,
  `List_CarMake.DisplayName`, `Events.Name`; 67 columns in the merged
  database) hold a
  reference `_&N`, N a decimal number. N's high 16 bits name the table,
  its low 16 bits the key inside it.
- The **table half** is a 16-bit hash of the table's name; the **key** is
  the same hash of the string's `IDS_` name. The tables store the key, so
  the engine never needs the names: it hashes each table's file name once,
  then finds the key in that table's sorted entry list.
- A table is a big-endian `LSB2` file of four chunks: strings, names,
  optional translator notes, name order. Only the strings chunk is needed
  to resolve text.
- Text is **UTF-16 big-endian**, NUL-terminated, inside the Basic
  Multilingual Plane in English (largest code point U+2026). The only
  control character is U+000A (line break). Format strings carry `{0}` to
  `{5}` parameters, font and colour tags in braces, and unit-conversion
  tags in square brackets.
- Text sources load in order: the disc's language archive, v4's
  replacements, then each DLC package's replacement tables in ascending
  priority. A later table replaces an earlier table of the same name.

## Files

| File | Where | What | Confidence |
| --- | --- | --- | --- |
| `<LANG>.zip`, 22 archives | `media/stringtables/` on the disc | one archive per language, flat members `<Table>.str` | confirmed |
| `stringtables/<lang>/<table>.str` | v4 `media.zip` | 35 tables in each of 20 languages, all names lower case | confirmed |
| `StringTables_pri_<q>.zip` | each package's `Media/DLCZips/` | replacement tables, members `<LANG>/<Table>.str` | confirmed |
| `stringtables.xml` | beside it | the list of tables the package replaces | confirmed (file); role open |

The disc archives: `EN`, `GB`, `FR`, `DE`, `IT`, `ES`, `MX`, `br`, `nl`,
`DA`, `NB`, `SV`, `FI`, `PL`, `cz`, `HU`, `RU`, `JP`, `KO`, `CHT`, plus
`DEV` and `LOC`. The first 20 are the player languages (the console
language and country pairs that pick each are in the findings, "language
selection and string tables"). `DEV` (112 tables) and `LOC` (109) are
development and localisation sets that no player setting selects; the
engine ignores them. Every player archive holds the same 113 table names
as `EN`.

Members are zip entries compressed with method 21 (LZX, 100 of `EN`'s
members) or stored (13). Method 21 is the one every game archive uses
(findings "Files and formats"); the project's extractor reads it. Table
names match case-insensitively everywhere: `Data_Car.str` on the disc is
`data_car.str` under v4, and the hash below lower-cases its input.

## Table file (`.str`)

All integers are big-endian. Offsets are from the start of the file.

| Offset | Size | Field | Value on the disc |
| --- | --- | --- | --- |
| 0 | 4 | magic | ASCII `LSB2` |
| 4 | 4 | unknown | bytes 01 00 00 00 in every table |
| 8 | 4 | unknown | bytes 02 00 00 00 in every table |
| 12 | 4 | offset of the strings chunk | 36 |
| 16 | 4 | P, number of chunk offsets | 4 |
| 20 | 4·P | chunk offsets: strings, names, notes, name order; 0 = absent | |

The header is therefore 20 + 4·P = 36 bytes in every table. The fields at
4 and 8 are constant; a reader checks nothing about them. Chunks follow
back to back with no alignment, in the order of their offsets.

Every chunk starts with u32 `size` (bytes, including these 8) and u32
`count`.

**Strings chunk** (offset S), the one the engine needs:

| Position | Content |
| --- | --- |
| S + 0 | u32 size |
| S + 4 | u32 count, C |
| S + 8 + 6·i, i = 0 … C | entry i: u16 key, u32 character offset into the pool |
| S + 8 + 6·(C + 1) | pool: UTF-16BE strings, each ended by a U+0000 |

Entries are in strictly ascending key order (all 113 tables). Entry C is
a sentinel with key `0xFFFF`, which points at a trailing empty string;
real keys are therefore 0 to `0xFFFE`. A string's bytes start at

```text
pool   = S + 8 + 6·(C + 1)
string = pool + 2·offset
```

and run to the next U+0000. A string can be empty (343 of the 10,415
English entries; 401 of the merged database's references point at one).

**Names chunk** (C entries of u16 key, u16 1-based position in the order
chunk, u32 byte offset into an ASCII pool of NUL-terminated `IDS_`
names), **notes chunk** (translator notes for some keys; in 53 tables)
and **order chunk** (C u16 keys in the order of the name pool; in 106
tables) are for tools. A reader that only resolves text skips them; a
writer that adds a key must update the strings, names and order chunks
together (`tools/fh1-strings.py` does).

## Keys and the id rule

The hash H of an ASCII name, taken over its lower-cased bytes c₁ … cₙ:

```text
h₀ = 0xFFFF
hₖ = rotl₁₆(hₖ₋₁ XOR cₖ, 7)          rotl₁₆(x, 7) = ((x · 2⁷) mod 2¹⁶) OR floor(x / 2⁹)
H(name) = hₙ
```

- A string's key is H of its `IDS_` name. All 10,415 names in the 113
  English tables hash to their stored key.
- A table's hash is H of its file name without the `.str` extension
  (`Data_Car`, `List_CarMake`). No two of the 113 disc names, nor the 9
  v4 or 13 package names, collide.
- The database reference is

```text
N = H(table) · 65536 + H(IDS_ name)          written "_&" followed by N in decimal
```

To resolve `_&N`: take T = floor(N / 65536) and K = N mod 65536; find the
loaded table whose name hashes to T; find the entry whose key is K (the
list is sorted, so a binary search, or any map); read its string. The
engine builds the T → table map once per language when it loads the
tables.

## Text and markup

- Encoding: UTF-16 big-endian, one or two units per code point. English
  stays inside the Basic Multilingual Plane; other languages are not
  checked for surrogate pairs, so the engine decodes UTF-16 in full.
- Control characters: U+000A is a line break (207 in English, in 111
  strings). No other C0 control occurs.
- Parameters: `{0}` to `{5}` are replaced by values the screen supplies
  (603 in English, in 432 strings). Which value each parameter takes
  belongs to the screen's spec, not to this one.
- Style tags, two shapes observed:
  - single braces, `{font='<target>'}`, `{font_pop}`,
    `{colour='<r> <g> <b> <a>'}` (48 in English), in strings that have no
    parameter;
  - doubled braces, `{{font='<target>'}}`, `{{font}}`, `{{font_pop}}`,
    `{{colour='<r> <g> <b> <a>'}}` (52), only in strings that also carry
    a parameter (20 of 20 strings).

  So a doubled brace is probably an escaped brace in a format string:
  after parameters are substituted, `{{` and `}}` become `{` and `}`, and
  the result is the single-brace tag (probable). `font` takes a target
  from `fontmap.xml` (`A` … `E`, `SYM`; docs/UI_ASSETS.md), `font_pop`
  and a bare `font` return to the previous font, and the colour is four
  bytes 0–255 (probable, by shape). The three tag names are UTF-16
  literals in the title beside its font-loading strings (findings "font
  name to file"), so the text renderer probably parses them;
  [FORMAT-FONTS](FONTS.md) covers the fonts.
- Unit tags: `[UI.Flow.<Kind><value>,<Unit>]`, with `<Kind>` `Weight` or
  `Power` and `<Unit>` `Mass` or `Power` (20 in English). They stand for
  a value shown in the player's units (probable, by shape).
- A literal `^` occurs twice; it is text.

Names the engine needs first (car, make, model, event) are plain text:
none of the `Data_Car` or `List_CarMake` strings carries a tag.

## Loading and overriding

For one language L, in this order, each later source replacing the
earlier table of the same name:

1. the disc's `media/stringtables/<L>.zip`: 113 tables;
2. v4's `media.zip` `stringtables/<l>/`: 35 tables, 26 replacing disc
   tables and 9 new (the 1000 Club's `carchallenge*` tables, `rally`,
   `rallyupgraded`). Against the disc, the replaced tables add 126 keys,
   change the text of 124 and drop one;
3. each installed, enabled DLC package's `StringTables_pri_<q>` archive,
   in ascending q (official packages 1,151 to 2,850), members
   `<L>/<Table>.str`.

The 35 v4 tables and the 13 package tables (`CareerEventTypes`,
`ContentOffers`, `Data_Car`, `Environments`, `EnvironmentTimeOfDay`,
`Events`, `List_BadgeAndTitleUnlocks`, `List_CarMake`, `List_Country`,
`List_FamilyModel`, `Livery_Decals`, `Subtitles`, `Tracks`) do not
overlap, so steps 2 and 3 commute.

Package tables are cumulative: each later package's table carries the
keys of the earlier ones, except one key of `List_FamilyModel` (q 1,550)
and four of `Tracks` (q 1,750) that no database row references. The
highest q wins every table: q 2,850 for nine of them, q 2,650 for
`Environments`, `EnvironmentTimeOfDay`, `List_Country` and `Tracks`,
q 2,750 for `Livery_Decals`.

**Granularity (probable).** The rule above replaces a table whole, as
SPEC-V4-CONTENT states. On the reference install a per-key overlay gives
the same text for every database reference, because the tables are
cumulative; the counts cannot tell the two apart. The engine replaces
whole tables.

**`stringtables.xml` (open).** Six packages (q 1,151 to 1,156) ship none;
q 1,450's lists 4 tables but its archive holds 9; the others list exactly
what they ship. Whether the game loads only listed tables is not known.
Interim: mount every table the archive holds. On the reference install
the result is the same either way.

**UDLC** (the community package, q 99,729, a loose folder rather than an
archive) ships `Data_Car` and `List_CarMake` only. It is not official
content and is left out of the counts below; if installed it is the
highest q and wins those two tables.

## What resolves

| Database | References | Resolve | `Data_Car` rows (DisplayName, ModelShort resolve) | `List_CarMake` rows resolve |
| --- | --- | --- | --- | --- |
| disc `gamedb.slt`, disc tables | 4,878 | 4,878 | 176 (176, 176) | 57 of 57 |
| v4 `gamedb.slt`, disc + v4 tables | 5,187 | 4,899 | 191 (176, 176) | |
| v4 + 21 packages merged (SPEC-V4-CONTENT), all three sources | 5,501 | 5,498 | 250 (250, 250) | 62 of 62 |

In the v4 database with the disc and v4 tables, the 288 unresolved
references are rows whose text only the packages carry: 15 package cars
(name and model), 36 Rally events (name, description, sponsor, short
name, restriction text), 34 Rally tracks (two names each), Rally's
environment (four columns), two content offers (two columns) and the two
`RallyWristbandLevels` names. With
everything merged, three references resolve nowhere: two
`RallyWristbandLevels.Name` (no table has that name's hash) and one
`Livery_Decals.DisplayName` (its key is in no `Livery_Decals` table).

## Unknowns and what to do

| Unknown | Interim |
| --- | --- |
| What the game shows for an unresolved reference | show an empty string and log the reference once |
| A table missing from the selected language | fall back to the `EN` table of that name, and log it |
| The bytes at 4 and 8 of the header | ignore |
| Whole-table or per-key override | whole table (identical results on the reference install) |
| Whether `stringtables.xml` limits what loads | load every table the archive holds |
| How style tags render (font change, colour, pop) | probable meanings above; a renderer that does not support a tag removes it |
| Unit-tag conversion | show the number with the metric unit until the settings spec defines it |

## Tolerances

Exact. A resolved string is the pool's UTF-16 sequence, unchanged.

## Tests

Synthetic (no game data):

| Input | Expected |
| --- | --- |
| H of the empty name | `0xFFFF` |
| H(`a`) | `0xCF7F` |
| H(`ab`) | `0x8EE7` |
| H(`A`), H(`DATA_CAR`) | equal to H(`a`), H(`Data_Car`): case-insensitive |
| H(`Data_Car`), H(`List_CarMake`), H(`PauseMenu`), H(`Events`), H(`Tracks`) | `0xCD49`, `0x3323`, `0x3739`, `0x0C15`, `0xC992` |
| H(`IDS_Multiplayer`) | `0xDD6B`, so its `PauseMenu` reference is `_&926539115` |
| H(`IDS_Make_PinyonMotors`) in `List_CarMake` | `0xFBDE`, reference `_&857996254` |
| `_&857996254` | T = 13,091 (`0x3323`), K = 64,478 (`0xFBDE`) |
| a table with S = 36, C = 2, entry 1's character offset 5 | pool at 36 + 8 + 18 = 62; string at 62 + 10 = 72 |
| the same table's sentinel | entry 2, key `0xFFFF`, at 36 + 8 + 12 = 56 |
| a pool `0041 0000` (`A`, end) | text "A", one character |
| an entry list not ascending, or without the sentinel | reject the table |

Counts over the player's disc and the reference install
(`tools/re/stringtables.py stats`):

- 22 archives in `media/stringtables`; 113 tables in each of the 20
  player languages, 112 in `DEV`, 109 in `LOC`.
- English: 113 tables, all with a 36-byte header of four chunk offsets
  and the constants above; 10,415 entries, 343 empty, keys strictly
  ascending in every table; 10,415 of 10,415 names hash to their key;
  notes in 53 tables, an order chunk in 106; largest code point U+2026.
- Entries: `Data_Car` 352, `List_CarMake` 114, `Events` 595, `Tracks`
  300, `PauseMenu` 66; the largest table `List_BadgeAndTitleUnlocks`
  (920 entries), the smallest `Benchmark` (1).
- Markup in English: 207 line breaks, 603 parameters, 48 single-brace
  and 52 doubled-brace tags, 20 unit tags.
- v4: 35 English tables, 9 new; 700 members over 20 languages.
- Packages: 22 string-table sources (21 archives, UDLC's folder); the
  winning tables' entry counts are `Data_Car` 500, `List_CarMake` 124,
  `Events` 775, `Tracks` 368, `ContentOffers` 152.
- Resolution: the table under "What resolves".

## Reproduce

```text
python -I tools/re/stringtables.py stats --state-root <preview state root>
python -I tools/re/stringtables.py stats --db .local/game/base/media/db/gamedb.slt
python -I tools/re/stringtables.py stats --state-root <preview state root> --no-packages --db .local/re/cars/db/v4-db_gamedb.slt
```

The merged database is the one `tools/re/car-list.py` caches.
