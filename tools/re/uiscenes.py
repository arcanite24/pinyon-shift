#!/usr/bin/env python3
"""Counts behind docs/formats/UI_SCENES.md (FORMAT-UISCENES).

Reads the UI4 scenes of `media/UI.zip` (`Scenes/ui4/<name>.{bgf,bsg,fbf}`)
from the player's disc, read-only, and prints names and counts only:

    python -I tools/re/uiscenes.py stats [--scene 947_HUD --scene ...]

For every scene: whether each member parses to its last byte (the BGF
through tools/fh1-ui-scene-insert.py's strict section parser, the BSG
through tools/fh1-ui-fbf.py, the FBF through the versioned record rule
below), the object kinds, the cross-file ID checks, the text boxes' fonts
and sizes, and how many texture paths resolve to a member of
`media/ui/textures/Horizon.zip` or `media/ui/Textures.zip`. With
`--scene`, the same counts for the named scenes only, plus their node
counts by kind. Method-21 members need the project's LZX extractor.
"""
from __future__ import annotations

import argparse
import collections
import importlib.util
import re
import struct
import sys
import zipfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
FIXED = {2: 64, 3: 24, 4: 8, 5: 104, 6: 104}
FBF_KINDS = {0: "group", 1: "text", 2: "camera", 3: "layer", 4: "model", 5: "material", 6: "light", 7: "texture"}
TEXTURE_ROOT = "game:\\media\\ui\\textures\\"


def load(name: str, path: str):
    spec = importlib.util.spec_from_file_location(name, REPO / path)
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


UI = load("inspect_fh1_ui", "tools/inspect-fh1-ui.py")
BGF = load("fh1_ui_scene_insert", "tools/fh1-ui-scene-insert.py")
BSG = load("fh1_ui_fbf", "tools/fh1-ui-fbf.py")


class FbfError(ValueError):
    pass


def parse_fbf(data: bytes) -> dict:
    """Versioned FBF records (1006, 1007, 1008) and the geometry trailer."""
    cursor = 0

    def take(size: int) -> bytes:
        nonlocal cursor
        if size < 0 or cursor + size > len(data):
            raise FbfError(f"truncated at {cursor}")
        chunk = data[cursor:cursor + size]
        cursor += size
        return chunk

    def word() -> int:
        return struct.unpack(">I", take(4))[0]

    def string() -> bytes:
        return take(word())

    version, count = word(), word()
    if version not in (1006, 1007, 1008):
        raise FbfError(f"version {version}")
    records = []
    for _ in range(count):
        kind, identity, name = word(), word(), string()
        record = {"kind": kind, "id": identity, "name": name.decode("latin-1")}
        if kind == 1:
            take(4)
            string()
            string()
            take(8)
            record["font"] = string().decode("latin-1").lower()
            fields = struct.unpack(">8I", take(32))
            record["size"] = fields[0]
            record["align"] = fields[1]
            take(1)
            if version >= 1008:
                record["width"] = struct.unpack(">f", take(4))[0]
            if version >= 1007 and take(1) != b"\0":
                take(59)
        elif kind in FIXED:
            body = take(FIXED[kind])
            if kind == 4:
                record["geometry"] = struct.unpack_from(">I", body)[0]
        elif kind == 7:
            record["owner"] = word()
            record["path"] = string().decode("latin-1")
            take(64 + 52)
        elif kind != 0:
            raise FbfError(f"object kind {kind}")
        records.append(record)
    geometry, extra, gpu = word(), word(), word()
    take(geometry * 96 + extra)
    take(gpu)
    if cursor != len(data):
        raise FbfError("bytes left over")
    return {"version": version, "records": records, "geometry": geometry, "gpu": gpu}


def texture_member(path: str, horizon: set[str], textures: set[str]) -> str | None:
    lower = path.replace("/", "\\").lower()
    if not lower.startswith(TEXTURE_ROOT):
        return None
    rest = lower[len(TEXTURE_ROOT):].rsplit(".", 1)[0].replace("\\", "/") + ".xds"
    if rest.startswith("horizon/") and rest[len("horizon/"):] in horizon:
        return "Horizon.zip"
    if rest in textures:
        return "Textures.zip"
    return None


def scene_stats(name: str, members: dict[str, bytes], horizon: set[str], textures: set[str]) -> dict:
    out = collections.Counter()
    bgf, bsg, fbf = (members.get(name + ext) for ext in (".bgf", ".bsg", ".fbf"))
    fbf_ids: set[int] = set()
    if fbf is not None:
        try:
            parsed = parse_fbf(fbf)
            out[f"fbf version {parsed['version']}"] += 1
            out["fbf parsed"] += 1
            out["geometry records"] += parsed["geometry"]
            for record in parsed["records"]:
                out[f"fbf {FBF_KINDS[record['kind']]}"] += 1
                fbf_ids.add(record["id"])
                if record["kind"] == 1:
                    out[f"font {record['font']}"] += 1
                    out[f"text size {record['size']}"] += 1
                if record["kind"] == 7:
                    where = texture_member(record["path"], horizon, textures)
                    out[f"texture in {where}" if where else "texture unresolved"] += 1
        except FbfError as error:
            out[f"fbf error {error}"] += 1
    if bsg is not None:
        try:
            graph = BSG.parse_bsg(bsg)
            out["bsg parsed"] += 1
            out["bsg nodes"] += len(graph["nodes"])
            out["bsg pool"] += len(graph["pool"])
            ids = {n["identity"] for n in graph["nodes"]} | {p["identity"] for p in graph["pool"]}
            if fbf_ids:
                out["bsg ids == fbf ids"] += ids == fbf_ids
            for node in graph["nodes"]:
                values = struct.unpack_from(">24f", bsg, node["start"])
                low, high = values[15:18], values[18:21]
                if low == (-50.0, -50.0, 0.0) and high == (50.0, 50.0, 0.0):
                    out["bsg 100-unit quad bounds"] += 1
        except Exception as error:  # noqa: BLE001 - census: count, do not stop
            out[f"bsg error {str(error)[:40]}"] += 1
    if bgf is not None:
        try:
            identity = BGF.parse_identity_section(bgf)
            section = BGF.parse_section(bgf, identity.end)
            BGF.check_section_counts(bgf, section)
            BGF.parse_relations(bgf, section.end)
            out["bgf parsed"] += 1
            out["bgf items"] += len(section.items)
            out["bgf properties"] += section.properties
            out["bgf strings"] += len(identity.records)
            for item in section.items:
                out[f"bgf kind {item.kind}"] += 1
                if item.kind in (1, 2, 3, 4, 5, 6, 7) and fbf_ids:
                    out["bgf refs resolved" if item.value in fbf_ids else "bgf refs unresolved"] += 1
            text = bgf.decode("latin-1")
            out["string ids in bgf"] += len(re.findall(r"IDS_[A-Za-z0-9_]+|_&\d+", text))
        except Exception as error:  # noqa: BLE001
            out[f"bgf error {str(error)[:40]}"] += 1
    return out


def stats(args) -> int:
    archive = args.game / "media/UI.zip"
    infos = [i for i in zipfile.ZipFile(archive).infolist()
             if i.filename.lower().startswith("scenes/ui4/") and not i.is_dir()]
    horizon = {i.filename.lower() for i in zipfile.ZipFile(args.game / "media/ui/textures/Horizon.zip").infolist()}
    textures = {i.filename.lower() for i in zipfile.ZipFile(args.game / "media/ui/Textures.zip").infolist()}
    wanted = {s.upper() for s in args.scene}
    members: dict[str, bytes] = {}
    names = set()
    for info in infos:
        stem = info.filename.rsplit("/", 1)[-1]
        base = stem.rsplit(".", 1)[0]
        if wanted and base.upper() not in wanted:
            continue
        members[base + "." + stem.rsplit(".", 1)[1].lower()] = UI.extract_entry(
            archive, info, args.extractor, "auto", 1 << 26)
        names.add(base)
    ext = collections.Counter(k.rsplit(".", 1)[1] for k in members)
    print(f"{len(names)} scenes, members {dict(ext)}; Horizon.zip {len(horizon)} textures, Textures.zip {len(textures)}")
    total = collections.Counter()
    for name in sorted(names):
        counts = scene_stats(name, members, horizon, textures)
        total.update(counts)
        if wanted:
            print(f"- {name}: " + ", ".join(f"{k} {v}" for k, v in sorted(counts.items())))
    print("totals: " + ", ".join(f"{k} {v}" for k, v in sorted(total.items()) if not k.startswith(("font ", "text size "))))
    fonts = {k[5:]: v for k, v in total.items() if k.startswith("font ")}
    print("text fonts: " + ", ".join(f"{k} {v}" for k, v in sorted(fonts.items(), key=lambda x: -x[1])))
    sizes = sorted(((int(k[10:]), v) for k, v in total.items() if k.startswith("text size ")))
    print("text sizes: " + ", ".join(f"{k} {v}" for k, v in sizes))
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = parser.add_subparsers(dest="command", required=True)
    command = sub.add_parser("stats", help="print the spec's counts")
    command.add_argument("--game", type=Path, default=REPO / ".local/game/base")
    command.add_argument("--scene", action="append", default=[], help="limit to these scene names")
    command.add_argument("--extractor", type=Path,
                         default=REPO / "out/build/win-amd64-release/pinyon_shift_fh1_archive_extract.exe")
    return stats(parser.parse_args(argv))


if __name__ == "__main__":
    raise SystemExit(main())
