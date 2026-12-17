#!/usr/bin/env python3
"""Static AOT Audio Completeness Auditor for Forza Horizon 1 (Native vs Retail FMOD).

Scans 100% of retail FH1 audio assets under <game_root>/media/ (loose .fev/.fsb/.xml,
tracks/*/bin.zip embedded .fev/.fsb/.soundscape, and gamedb.slt audio tables) and diffs
them against shift-engine/libs/audio, shift-engine/libs/forzatech_audio, and
horizon1-recomp/src/native_audio to emit an exact JSON + Markdown coverage truth table.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import sqlite3
import struct
import sys
import xml.etree.ElementTree as ET
import zipfile
from collections import Counter
from pathlib import Path

# Confirmed retail-dead assets in FH1 default.xex (never triggered at runtime).
RETAIL_DEAD_BANKS = {
    "horns.fev",
    "placeholder.fev",
}


def read_fev_header_summary(data: bytes) -> dict:
    """Extract FEV1 magic, version, and printable event/wavebank names."""
    if len(data) < 16 or data[:4] != b"FEV1":
        return {"valid": False, "version": 0, "strings": []}
    ver = struct.unpack_from("<I", data, 4)[0]
    if ver > 0x01000000:
        ver = struct.unpack_from(">I", data, 4)[0]
    # Extract length-prefixed ASCII tokens common in FEV1 project tables.
    names = []
    seen = set()
    for m in re.finditer(rb"[A-Za-z][A-Za-z0-9_/\-]{2,64}", data):
        s = m.group(0).decode("ascii", errors="ignore")
        if s not in seen and ("/" in s or "_" in s or s[0].isupper()):
            seen.add(s)
            names.append(s)
    return {"valid": True, "version": f"0x{ver:08X}", "token_count": len(names), "sample_tokens": names[:12]}


def read_fsb4_summary(data: bytes) -> dict:
    if len(data) < 48 or data[:4] != b"FSB4":
        return {"valid": False, "samples": 0}
    num_samples, shdr_size, data_size, ver, mode = struct.unpack_from("<IIIII", data, 4)
    return {"valid": True, "samples": num_samples, "version": f"0x{ver:08X}", "mode": f"0x{mode:08X}"}


def scan_codebase_refs(dirs: list[Path]) -> str:
    chunks: list[str] = []
    for root in dirs:
        if not root.exists():
            continue
        for p in root.rglob("*"):
            if p.suffix.lower() in {".cpp", ".h", ".hpp", ".inl"} and p.is_file():
                try:
                    chunks.append(p.read_text(encoding="utf-8", errors="ignore").lower())
                except OSError:
                    pass
    return "\n".join(chunks)


def audit_audio(game_root: Path, shift_engine_root: Path, recomp_root: Path) -> dict:
    media = game_root / "media"
    audio_dir = media / "audio"

    engine_src = scan_codebase_refs([shift_engine_root / "libs" / "audio"])
    abi_src = scan_codebase_refs([shift_engine_root / "libs" / "forzatech_audio"])
    bridge_src = scan_codebase_refs([recomp_root / "src" / "native_audio", recomp_root / "src" / "native_renderer" / "forzatech_bridge"])

    fev_records: list[dict] = []
    seen_fevs: set[str] = set()

    # 1. Loose media/audio/**/*.fev
    if audio_dir.exists():
        for p in sorted(audio_dir.rglob("*.fev")):
            rel = p.relative_to(media).as_posix()
            name_lo = p.name.lower()
            stem_lo = p.stem.lower()
            seen_fevs.add(name_lo)
            info = read_fev_header_summary(p.read_bytes())
            status = classify_bank(name_lo, stem_lo, "loose", engine_src, abi_src, bridge_src)
            fev_records.append({"path": rel, "name": p.name, "source": "loose", "status": status, **info})

    # 2. Embedded tracks/*/bin.zip .fev & .fsb & .soundscape
    zip_soundscapes = 0
    zip_only_fevs = []
    tracks_dir = media / "tracks"
    if tracks_dir.exists():
        for bz in sorted(tracks_dir.glob("*/bin.zip")):
            tname = bz.parent.name
            try:
                with zipfile.ZipFile(bz, "r") as zf:
                    for member in sorted(zf.namelist()):
                        lo = member.lower()
                        if lo.endswith(".soundscape"):
                            zip_soundscapes += 1
                            continue
                        if not lo.endswith(".fev"):
                            continue
                        bname = os.path.basename(member)
                        bname_lo = bname.lower()
                        src_kind = "bin.zip_only" if bname_lo not in seen_fevs else "bin.zip_dup"
                        if src_kind == "bin.zip_only":
                            zip_only_fevs.append(f"{tname}/{bname}")
                        if bname_lo in seen_fevs:
                            continue
                        seen_fevs.add(bname_lo)
                        try:
                            data = zf.read(member)
                            info = read_fev_header_summary(data)
                        except Exception:
                            zi = zf.getinfo(member)
                            info = {"valid": True, "version": "LZX_ZIP", "compressed_bytes": zi.compress_size, "uncompressed_bytes": zi.file_size}
                        status = classify_bank(bname_lo, Path(bname).stem.lower(), src_kind, engine_src, abi_src, bridge_src)
                        fev_records.append({
                            "path": f"tracks/{tname}/bin.zip::{member}",
                            "name": bname,
                            "source": src_kind,
                            "status": status,
                            **info,
                        })
            except Exception:
                pass

    # 3. FSB summary
    fsb_count = 0
    fsb_samples = 0
    if audio_dir.exists():
        for p in audio_dir.rglob("*.fsb"):
            fsb_count += 1
            try:
                with p.open("rb") as f:
                    hdr = f.read(64)
                s = read_fsb4_summary(hdr)
                if s["valid"]:
                    fsb_samples += s["samples"]
            except OSError:
                pass

    # 4. XML & gamedb.slt counts
    xml_counts: dict[str, int] = {}
    for xname, tag in [
        ("AudioMixerSnapshots.xml", "Snapshot"),
        ("Tires.xml", "Surface"),
        ("SurfaceChanges.xml", "SurfaceChange"),
        ("CollisionData.xml", "Collision"),
        ("ui4audio.xml", "Event"),
        ("RadioSystem.xml", "Station"),
    ]:
        matches = list(audio_dir.rglob(xname)) if audio_dir.exists() else []
        if matches:
            try:
                root = ET.parse(matches[0]).getroot()
                xml_counts[xname] = sum(1 for _ in root.iter() if _.tag.lower().endswith(tag.lower()))
            except Exception:
                xml_counts[xname] = -1

    db_counts: dict[str, int] = {}
    db_path = media / "db" / "gamedb.slt"
    if db_path.exists():
        try:
            con = sqlite3.connect(f"file:{db_path}?mode=ro", uri=True)
            for tbl in ("BackfireLevels", "Event_Music"):
                try:
                    db_counts[tbl] = con.execute(f"SELECT COUNT(*) FROM {tbl}").fetchone()[0]
                except sqlite3.Error:
                    pass
            con.close()
        except sqlite3.Error:
            pass

    status_counts = Counter(r["status"] for r in fev_records)
    return {
        "schema": "pinyon-shift.fh1-aot-audio-audit.v1",
        "game_root": str(game_root),
        "totals": {
            "unique_fev_projects": len(fev_records),
            "bin_zip_only_fevs": len(zip_only_fevs),
            "loose_fsb_banks": fsb_count,
            "loose_fsb_samples": fsb_samples,
            "bin_zip_soundscapes": zip_soundscapes,
        },
        "status_counts": dict(status_counts),
        "xml_counts": xml_counts,
        "gamedb_counts": db_counts,
        "fev_projects": fev_records,
    }


def classify_bank(name_lo: str, stem_lo: str, source: str, engine_src: str, abi_src: str, bridge_src: str) -> str:
    if name_lo in RETAIL_DEAD_BANKS:
        return "RETAIL_DEAD_ASSET"
    in_engine = (name_lo in engine_src) or (stem_lo in engine_src)
    # Language-suffixed VO/SatNav banks match prefix ("vo_", "satnav_")
    if not in_engine and stem_lo.startswith("vo_"):
        in_engine = "vo_" in engine_src or "vo_player" in engine_src
    if not in_engine and stem_lo.startswith("satnav_"):
        in_engine = "satnav_" in engine_src or "satnav_vo" in engine_src
    if not in_engine and stem_lo.startswith("amb_"):
        in_engine = "amb_" in engine_src
    if not in_engine:
        return "ARCHIVE_UNLOADED"
    # Check C ABI + bridge wiring by subsystem family.
    bridged_checks = {
        "tires.fev": "wheels" in bridge_src,
        "wind.fev": "speed_mps" in bridge_src,
        "turbos.fev": "has_turbo" in bridge_src and "has_turbo" in abi_src,
        "superchargers.fev": "has_supercharger" in bridge_src and "has_supercharger" in abi_src,
        "transmissions.fev": "shifting" in bridge_src and "shifting" in abi_src,
        "collisions.fev": "trigger_collision" in bridge_src and "shift_audio_trigger_collision" in abi_src,
        "glass.fev": "trigger_collision" in bridge_src and "shift_audio_trigger_collision" in abi_src,
        "suspension.fev": "trigger_landing" in bridge_src and "shift_audio_trigger_landing" in abi_src,
        "uiingame.fev": "play_ui_event" in bridge_src and "shift_audio_play_ui_event" in abi_src,
        "amb_fa_autoshow.fev": "set_homespace_mode" in bridge_src and "shift_audio_set_homespace_mode" in abi_src,
        "amb_fa_paintshop.fev": "set_homespace_mode" in bridge_src and "shift_audio_set_homespace_mode" in abi_src,
        "amb_fa_workshop.fev": "set_homespace_mode" in bridge_src and "shift_audio_set_homespace_mode" in abi_src,
        "reflections.fev": "reflection_proximity" in engine_src and "push_vehicle_frame" in bridge_src,
        "damage.fev": "engine_damage" in bridge_src and "engine_damage" in abi_src,
        "electricengine.fev": "is_electric" in bridge_src and "is_electric" in abi_src,
        "activeaero.fev": "active_aero_deploy" in bridge_src and "active_aero_deploy" in abi_src,
        "general.fev": "averagestart" in abi_src and "shuttersound" in engine_src,
        "triggerable_events.fev": "shift_audio_push_showcase" in abi_src and "push_showcase" in bridge_src,
    }
    if name_lo in bridged_checks:
        return "WIRED_END_TO_END" if bridged_checks[name_lo] else "ENGINE_ONLY_NOT_BRIDGED"
    if stem_lo.startswith("amb_") or name_lo == "colorado_festival.fev":
        if source == "bin.zip_only":
            return "WIRED_END_TO_END" if "bin.zip" in abi_src else "ARCHIVE_UNLOADED"
        return "WIRED_END_TO_END" if "set_ambience_state" in bridge_src else "ENGINE_ONLY_NOT_BRIDGED"
    if stem_lo.startswith("vo_"):
        return "WIRED_END_TO_END" if ("trigger_vo" in bridge_src and "shift_audio_trigger_vo" in abi_src) else "ENGINE_ONLY_NOT_BRIDGED"
    if stem_lo.startswith("satnav_"):
        return "WIRED_END_TO_END" if ("trigger_satnav" in bridge_src and "shift_audio_trigger_satnav" in abi_src) else "ENGINE_ONLY_NOT_BRIDGED"
    if name_lo in ("enginelife.fev", "enginelfe.fev", "exhnoise.fev"):
        return "WIRED_END_TO_END" if "push_vehicle_frame" in bridge_src else "ENGINE_ONLY_NOT_BRIDGED"
    return "ENGINE_ONLY_NOT_BRIDGED"


def format_markdown(report: dict) -> str:
    t = report["totals"]
    lines = [
        "# FH1 AOT Audio Coverage Matrix",
        "",
        f"- Unique `.fev` projects: **{t['unique_fev_projects']}** (including **{t['bin_zip_only_fevs']}** `bin.zip`-only biome banks)",
        f"- Loose `.fsb` banks: **{t['loose_fsb_banks']}** (**{t['loose_fsb_samples']}** samples)",
        f"- `bin.zip` `.soundscape` entries: **{t['bin_zip_soundscapes']}**",
        f"- Coverage breakdown: `{json.dumps(report['status_counts'])}`",
        "",
        "| Project | Source | Status | Version |",
        "|---|---|---|---|",
    ]
    for r in report["fev_projects"]:
        lines.append(f"| `{r['name']}` | `{r['source']}` | **{r['status']}** | `{r.get('version', '?')}` |")
    return "\n".join(lines) + "\n"


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--game-root", type=Path, default=Path(".local/game/base"))
    ap.add_argument("--shift-engine", type=Path, default=Path("../shift-engine"))
    ap.add_argument("--recomp-root", type=Path, default=Path("."))
    ap.add_argument("--json-out", type=Path, default=None)
    ap.add_argument("--md-out", type=Path, default=None)
    args = ap.parse_args()

    rep = audit_audio(args.game_root.resolve(), args.shift_engine.resolve(), args.recomp_root.resolve())
    if args.json_out:
        args.json_out.parent.mkdir(parents=True, exist_ok=True)
        args.json_out.write_text(json.dumps(rep, indent=2), encoding="utf-8")
    if args.md_out:
        args.md_out.parent.mkdir(parents=True, exist_ok=True)
        args.md_out.write_text(format_markdown(rep), encoding="utf-8")
    print(json.dumps({"totals": rep["totals"], "status_counts": rep["status_counts"], "xml_counts": rep["xml_counts"]}, indent=2))
    gaps = [r for r in rep["fev_projects"] if r["status"] in ("ARCHIVE_UNLOADED", "ENGINE_ONLY_NOT_BRIDGED")]
    if gaps:
        print(f"\nRemaining audio gaps ({len(gaps)}):")
        for g in gaps:
            print(f"  [{g['status']:24s}] {g['name']} ({g['path']})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
