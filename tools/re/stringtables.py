#!/usr/bin/env python3
"""Counts behind docs/formats/STRINGTABLES.md (FORMAT-STRINGTABLES).

Reads the player's string tables read-only and prints names and counts
only, never text:

- every `media/stringtables/<language>.zip` of the disc (members, tables);
- the English tables: header constants, entries, key order, name hashes,
  markup token kinds;
- v4's `media.zip` `stringtables/<lang>/` tables and the official DLC
  packages' `StringTables_pri_<q>` archives, merged in the order the spec
  gives (base, v4, packages by ascending q, whole tables);
- how many `_&N` references of a database resolve against that merge.

    python -I tools/re/stringtables.py stats [--state-root <preview>] [--db <gamedb.slt>]

`--db` defaults to the merged database `tools/re/car-list.py` caches
(`.local/re/cars/db/merged.slt`). Archive members compressed with method
21 need the project's LZX extractor.
"""
from __future__ import annotations

import argparse
import collections
import importlib.util
import re
import sqlite3
import struct
import zipfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
UDLC = "4D5309C900000729"
CONTENT = Path("user/0000000000000000/4D5309C9/00000002")
REFERENCE = re.compile(r"_&(\d+)")


def strings_module():
    spec = importlib.util.spec_from_file_location("fh1_strings", REPO / "tools" / "fh1-strings.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


FS = strings_module()


def table_of(member: str) -> str:
    return member.replace("\\", "/").rsplit("/", 1)[-1][:-4]


def archive_tables(archive: Path, extractor: Path, folder: str | None) -> list[tuple[str, bytes]]:
    """(table, bytes) for the .str members directly under `folder` (None: top level)."""
    out = []
    for info in zipfile.ZipFile(archive).infolist():
        name = info.filename
        if not name.lower().endswith(".str"):
            continue
        parent = name.rsplit("/", 1)[0].lower() if "/" in name else None
        if parent != (folder.lower() if folder else None):
            continue
        out.append((table_of(name), FS.read_archive_entry(archive, name, extractor)))
    return out


def overlay(text: dict[int, str], tables: list[tuple[str, bytes]]) -> None:
    """Replace each table whole: drop its old keys, insert the new ones."""
    for table, data in tables:
        high = FS.table_hash(table)
        for key in [k for k in text if k >> 16 == high]:
            del text[key]
        for key, value in FS.parse(data):
            text[(high << 16) | key] = value


def stats(args) -> int:
    game, extractor = args.game, args.extractor
    folder = game / "media/stringtables"
    print("## Languages on the disc")
    listing: dict[str, list[str]] = {}
    for archive in sorted(folder.glob("*.zip"), key=lambda p: p.stem.lower()):
        infos = zipfile.ZipFile(archive).infolist()
        names = sorted(i.filename.lower() for i in infos if i.filename.lower().endswith(".str"))
        print(f"- {archive.stem}: {len(infos)} members, {len(names)} tables")
        listing[archive.stem] = names
    same = [lang for lang, names in listing.items() if names == listing["EN"]]
    print(f"- same table names as EN: {len(same)} archives ({', '.join(same)})")

    english = archive_tables(folder / "EN.zip", extractor, None)
    methods = collections.Counter(i.compress_type for i in zipfile.ZipFile(folder / "EN.zip").infolist())
    header = collections.Counter()
    entries = empty = ordered = names = named = optional_notes = order_chunks = 0
    tokens = collections.Counter()
    sizes = {}
    widest = 0
    for table, data in english:
        magic, a, b, first, pointers = struct.unpack_from(">4sIIII", data, 0)
        chunks = [struct.unpack_from(">I", data, 20 + 4 * i)[0] for i in range(pointers)]
        header[(magic, a, b, first, pointers)] += 1
        optional_notes += bool(chunks[2])
        order_chunks += bool(chunks[3])
        parsed = FS.parse(data)
        keys = [k for k, _ in parsed]
        ordered += keys == sorted(set(keys))
        entries += len(parsed)
        sizes[table] = len(parsed)
        for key, name in FS.parse_names(data):
            names += 1
            named += FS.string_key(name) == key
        for _, value in parsed:
            empty += not value
            widest = max([widest] + [ord(c) for c in value])
            tokens["U+000A"] += value.count("\n")
            tokens["other C0"] += sum(1 for c in value if ord(c) < 0x20 and c != "\n")
            tokens["{N}"] += len(re.findall(r"(?<!\{)\{\d+\}", value))
            tokens["{{tag}}"] += len(re.findall(r"\{\{[a-z_]+(?:='[^']*')?\}\}", value))
            tokens["{tag} single"] += len(re.findall(r"(?<!\{)\{[a-z_]+(?:='[^']*')?\}(?!\})", value))
            tokens["[UI.Flow.<x>,<unit>]"] += len(re.findall(r"\[UI\.Flow\.[A-Za-z]+\d+,[A-Za-z]+\]", value))
    print("\n## English tables")
    print(f"- {len(english)} tables, compression methods {dict(methods)}")
    print(f"- headers (magic, +4, +8, +12, +16): {dict(header)}")
    print(f"- {entries} entries, {empty} empty; {ordered} tables in strictly ascending key order")
    print(f"- {named} of {names} IDS_ names hash to their key; {optional_notes} tables with notes, {order_chunks} with a key-order chunk")
    print(f"- largest code point U+{widest:04X}; markup {dict(tokens)}")
    for table in ("Data_Car", "List_CarMake", "Events", "Tracks", "PauseMenu"):
        print(f"- {table}: {sizes.get(table)} entries, table hash 0x{FS.table_hash(table):04X}")
    hashes = collections.Counter(FS.table_hash(t) for t, _ in english)
    print(f"- table-hash collisions: {sum(n > 1 for n in hashes.values())}")

    text: dict[int, str] = {}
    overlay(text, english)
    if args.state_root:
        media = args.state_root / "title-update-v4/media.zip"
        v4 = archive_tables(media, extractor, "stringtables/en")
        base_names = {t.lower() for t, _ in english}
        print(f"\n## v4: {len(v4)} English tables, {sum(t.lower() not in base_names for t, _ in v4)} new")
        overlay(text, v4)
        packages = []
        for package in [] if args.no_packages else sorted((args.state_root / CONTENT).iterdir()):
            for source in (package / "Media/DLCZips").glob("StringTables_pri_*"):
                packages.append((int(source.stem.split("_")[-1]), package.name, source))
        print(f"\n## Packages: {len(packages)} string-table sources")
        winners = {}
        udlc = None
        for q, package, source in sorted(packages):
            if source.is_dir():
                tables = [(table_of(f.name), f.read_bytes()) for f in source.glob("*/*.str")
                          if f.parent.name.lower() == "en"]
            else:
                tables = archive_tables(source, extractor, "en")
            listed = source.parent / "stringtables.xml"
            count = len(re.findall(r'Name="', listed.read_text("utf-8", "replace"))) if listed.exists() else None
            print(f"- q {q}: {len(tables)} English tables, stringtables.xml lists {count}"
                  + (" (UDLC, not merged)" if package == UDLC else ""))
            if package == UDLC:
                udlc = tables
                continue
            overlay(text, tables)
            for table, data in tables:
                winners[table] = (q, len(FS.parse(data)))
        print("- winning table (q, entries): " + ", ".join(f"{t} {w}" for t, w in sorted(winners.items())))
        if udlc:
            print("- UDLC tables (entries): " + ", ".join(f"{t} {len(FS.parse(d))}" for t, d in udlc))

    if args.db.exists():
        db = sqlite3.connect(f"file:{args.db}?mode=ro", uri=True)
        total = resolved = to_empty = 0
        missing = collections.Counter()
        for (table,) in db.execute("SELECT name FROM sqlite_master WHERE type='table'"):
            for column in [r[1] for r in db.execute(f'PRAGMA table_info("{table}")')]:
                for (value,) in db.execute(f'SELECT "{column}" FROM "{table}" WHERE typeof("{column}")=\'text\''):
                    match = REFERENCE.fullmatch(value)
                    if not match:
                        continue
                    total += 1
                    number = int(match.group(1))
                    if number in text:
                        resolved += 1
                        to_empty += text[number] == ""
                    else:
                        missing[f"{table}.{column}"] += 1
        print(f"\n## {args.db.name}: {total} references, {resolved} resolve ({to_empty} to empty text); unresolved {dict(missing)}")
        for table, columns in (("Data_Car", ("DisplayName", "ModelShort")), ("List_CarMake", ("DisplayName",))):
            rows = list(db.execute(f"SELECT {', '.join(columns)} FROM {table}"))
            counts = [sum(1 for row in rows if REFERENCE.fullmatch(row[i] or "") and int(row[i][2:]) in text)
                      for i in range(len(columns))]
            print(f"- {table}: {len(rows)} rows; " + ", ".join(f"{c} {n}" for c, n in zip(columns, counts)))
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = parser.add_subparsers(dest="command", required=True)
    command = sub.add_parser("stats", help="print the spec's counts")
    command.add_argument("--game", type=Path, default=REPO / ".local/game/base")
    command.add_argument("--state-root", type=Path, help="preview state root with title-update-v4/ and user/")
    command.add_argument("--no-packages", action="store_true", help="stop after v4's tables")
    command.add_argument("--db", type=Path, default=REPO / ".local/re/cars/db/merged.slt")
    command.add_argument("--extractor", type=Path,
                         default=REPO / "out/build/win-amd64-release/pinyon_shift_fh1_archive_extract.exe")
    args = parser.parse_args(argv)
    return stats(args)


if __name__ == "__main__":
    raise SystemExit(main())
