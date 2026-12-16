#!/usr/bin/env python3
"""Counts behind docs/formats/FONTS.md (FORMAT-FONTS).

Reads `media/ui/Fonts.zip` from the player's disc read-only and prints
names and counts only, never glyph data:

    python -I tools/re/fonts.py stats [--game <disc root>]

For every `*_vector_aa.dt`: the CAFF sections, the vfont header, the
code-point table rule (slot = code point, table size = largest code point
+ 1), the metrics block, the glyph records' constant fields, the mesh
buffers and their encoding classes, and whether the Cyrillic variants are
supersets of the Latin fonts. Method-21 members need the project's LZX
extractor.
"""
from __future__ import annotations

import argparse
import collections
import importlib.util
import struct
import sys
import zipfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
DATA = 0x190          # start of the .data section in every font
RECORD = struct.Struct(">IfIIIIIfff")


def ui_module():
    spec = importlib.util.spec_from_file_location("inspect_fh1_ui", REPO / "tools" / "inspect-fh1-ui.py")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


def half(bits: int) -> float:
    sign = -1.0 if bits & 0x8000 else 1.0
    exponent, mantissa = (bits >> 10) & 31, bits & 0x3FF
    if exponent == 0:
        return sign * mantissa * 2.0 ** -24
    return sign * (mantissa | 0x400) * 2.0 ** (exponent - 25)


def u32(data: bytes, at: int) -> int:
    return struct.unpack_from(">I", data, at)[0]


def parse(data: bytes) -> dict:
    gpu = DATA + u32(data, 0x60)
    count, default, typeface, count2, table_at, table_size = struct.unpack_from(">IIIIII", data, DATA + 0x34C)
    after = DATA + table_at + 4 * table_size
    metrics_at, records_at = struct.unpack_from(">II", data, after)
    metrics = DATA + metrics_at
    vertex_bytes, vertex_count, index_count = struct.unpack_from(">III", data, metrics + 8)
    table = [struct.unpack_from(">HH", data, DATA + table_at + 4 * i) for i in range(table_size)]
    records = [RECORD.unpack_from(data, DATA + records_at + 40 * i) for i in range(count)]
    return {
        "gpu": gpu, "count": count, "count2": count2, "default": default >> 16, "typeface": typeface,
        "table_at": table_at, "table_size": table_size, "after": after - DATA,
        "metrics_at": metrics_at, "records_at": records_at, "table": table, "records": records,
        "vertex_bytes": vertex_bytes, "vertex_count": vertex_count, "index_count": index_count,
        "metrics": struct.unpack_from(">IIIIIfffIIIiiiiiiI", data, metrics),
        "data_size": u32(data, 0x44), "length": len(data),
    }


def stats(args) -> int:
    ui = ui_module()
    archive = args.game / "media/ui/Fonts.zip"
    infos = [i for i in zipfile.ZipFile(archive).infolist() if i.filename.endswith("_vector_aa.dt") and "/" not in i.filename]
    fonts = {}
    for info in infos:
        data = ui.extract_entry(archive, info, args.extractor, "auto", 1 << 26)
        fonts[info.filename[:-len("_vector_aa.dt")]] = (data, parse(data))
    print(f"{len(fonts)} vector fonts in Fonts.zip")
    header = collections.Counter()
    for name, (data, font) in sorted(fonts.items()):
        records, table = font["records"], font["table"]
        codes = [r[0] for r in records]
        direct = sum(table[c % font["table_size"]] == (c, i) for i, c in enumerate(codes))
        stray = sum(1 for slot, (code, _) in enumerate(table) if code == slot and slot not in set(codes))
        contiguous = all(r[3] == 8 * sum(q[4] for q in records[:i]) and r[5] == 3 * sum(q[6] for q in records[:i])
                         for i, r in enumerate(records))
        triangles = sum(r[6] for r in records)
        m = font["metrics"]
        mixed = 0
        canonical = 0
        for r in records:
            base = font["gpu"] + r[3]
            vertices = [struct.unpack_from(">4H", data, base + 8 * k) for k in range(r[4])]
            indices = struct.unpack_from(f">{3 * r[6]}H", data, font["gpu"] + font["vertex_bytes"] + 2 * r[5])
            for t in range(r[6]):
                corner = [vertices[indices[3 * t + j]] for j in range(3)]
                signs = {half(v[0]) > 0 for v in corner}
                mixed += len(signs) > 1
                uv = sorted((half(v[2]), half(v[3])) for v in corner)
                canonical += uv == [(-1.0, 1.0), (0.0, -1.0), (1.0, 1.0)]
        header[(font["typeface"], font["default"], m[0], m[1], m[6], m[8], font["table_at"],
                font["metrics_at"] - font["after"], font["records_at"] - font["metrics_at"])] += 1
        print(f"- {name}: {font['count']} glyphs U+{min(codes):04X}..U+{max(codes):04X}; table size {font['table_size']}"
              f" (largest code + 1: {font['table_size'] == max(codes) + 1}), ascending {codes == sorted(set(codes))}, {direct} found at slot = code, {stray} stray self-slots;"
              f" {font['vertex_count']} vertices, {triangles} triangles, {font['index_count']} indices"
              f" (= 3 x triangles: {font['index_count'] == 3 * triangles}), records contiguous {contiguous};"
              f" {mixed} mixed-sign triangles, {canonical} canonical curve triangles;"
              f" space width {m[5]:.4f} em, baseline {m[7]:.4f}, ascent/descent/em {m[9]}/{m[10]}/{m[17]};"
              f" +8 high half 0xFFFF on {sum(r[2] >> 16 == 0xFFFF for r in records)}, +32 = 0 on {sum(r[8] == 0 for r in records)},"
              f" +36 = 1 on {sum(r[9] == 1 for r in records)};"
              f" data {font['data_size']} = records end {font['records_at'] + 40 * font['count'] == font['data_size']},"
              f" gpu bytes {font['length'] - font['gpu']} = buffers {font['vertex_bytes'] + 2 * font['index_count'] == font['length'] - font['gpu']}")
    print(f"- total glyphs {sum(font['count'] for _, font in fonts.values())}")
    print("- header constants (typeface, default char, metrics +0, +4, design size, bytes per vertex, table offset,"
          " table-to-metrics gap, metrics size):", dict(header))
    for target in ("a", "b", "d", "e"):
        if target in fonts and target + "ru" in fonts:
            latin = {r[0]: r for r in fonts[target][1]["records"]}
            cyrillic = {r[0]: r for r in fonts[target + "ru"][1]["records"]}
            same = sum(latin[c][1] == cyrillic[c][1] and latin[c][4] == cyrillic[c][4] and latin[c][6] == cyrillic[c][6]
                       for c in latin if c in cyrillic)
            extra = sorted(cyrillic.keys() - latin.keys())
            print(f"- {target}ru: superset of {target} {latin.keys() <= cyrillic.keys()}, {same} same advance and mesh size,"
                  f" {len(extra)} extra U+{extra[0]:04X}..U+{extra[-1]:04X}")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = parser.add_subparsers(dest="command", required=True)
    command = sub.add_parser("stats", help="print the spec's counts")
    command.add_argument("--game", type=Path, default=REPO / ".local/game/base")
    command.add_argument("--extractor", type=Path,
                         default=REPO / "out/build/win-amd64-release/pinyon_shift_fh1_archive_extract.exe")
    return stats(parser.parse_args(argv))


if __name__ == "__main__":
    raise SystemExit(main())
