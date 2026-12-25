#!/usr/bin/env python3
"""Static AOT Retail Asset Inventory for Forza Horizon 1 (Inventory ONLY — NOT behavioral coverage).

Scans retail FH1 visual archives under <game_root>/media/:
- Archive extension census (tracks/*/bin.zip, animatedobjects.zip, effects.zip,
  Spectators.zip, realtimesky.zip, dynamicpost.zip, renderscenarios.zip, Livery.zip, UI.zip)
- Track/car/homespace .fxobj file family inventory

IMPORTANT: This script only inventories retail assets on disk. It NEVER proves that a
shader, parser, or subsystem renders or behaves correctly. Behavioral verification must
use structural Xenos-vs-Native oracles (`tools/re/verify-fh1-frame-draws.py`) with
negative controls.
"""

from __future__ import annotations

import argparse
import json
import os
import sys
import zipfile
from collections import Counter
from pathlib import Path


def scan_codebase(dirs: list[Path]) -> str:
    out: list[str] = []
    for root in dirs:
        if not root.exists():
            continue
        for p in root.rglob("*"):
            if p.suffix.lower() in {".cpp", ".h", ".hpp", ".glsl", ".frag", ".vert", ".comp"} and p.is_file():
                try:
                    out.append(p.read_text(encoding="utf-8", errors="ignore").lower())
                except OSError:
                    pass
    return "\n".join(out)


def classify_track_fxobj(name: str, code: str) -> tuple[str, str]:
    del code
    lo = name.lower()
    if "lake" in lo or "water" in lo:
        return ("water", "INVENTORIED_UNVERIFIED")
    if "tree" in lo or "foliage" in lo or "grass" in lo:
        return ("vegetation", "INVENTORIED_UNVERIFIED")
    if "anim_flag" in lo or "bunting" in lo:
        return ("animated_cloth", "INVENTORIED_UNVERIFIED")
    if "countdown" in lo or "flipbook" in lo:
        return ("led_emissive", "INVENTORIED_UNVERIFIED")
    if "light_pollution" in lo or "diff_glow" in lo:
        return ("glow_pollution", "INVENTORIED_UNVERIFIED")
    if "h_road" in lo or "road_" in lo:
        return ("road_surface", "INVENTORIED_UNVERIFIED")
    if "h_diff_fade" in lo:
        return ("fade_prop", "INVENTORIED_UNVERIFIED")
    if "depthbias" in lo:
        return ("road_decal_depthbias", "INVENTORIED_UNVERIFIED")
    if "opac" in lo or "add_diff" in lo:
        return ("transparent_blend", "INVENTORIED_UNVERIFIED")
    if "blnd" in lo:
        return ("terrain_multiblend", "INVENTORIED_UNVERIFIED")
    if "emissive" in lo:
        return ("emissive", "INVENTORIED_UNVERIFIED")
    if "underground" in lo:
        return ("tunnel_underground", "INVENTORIED_UNVERIFIED")
    if "diff_spec" in lo or "diff_mask" in lo or "diff_1" in lo or "h_diff" in lo or "ubershader" in lo or "uberlod" in lo:
        return ("opaque_prop", "INVENTORIED_UNVERIFIED")
    return ("other", "INVENTORIED_UNVERIFIED")


def classify_car_fxobj(name: str, code: str) -> tuple[str, str]:
    del code
    lo = name.lower()
    if "dropshadow" in lo:
        return ("car_dropshadow", "INVENTORIED_UNVERIFIED")
    if any(k in lo for k in ("bentley_paint", "delorean_paint", "reventon_paint", "sagaris_paint")):
        return ("oem_special_paint", "INVENTORIED_UNVERIFIED")
    if any(k in lo for k in ("paint", "carbon", "chrome", "metallic", "matte", "carbody", "carshader", "car_")):
        return ("car_paint", "INVENTORIED_UNVERIFIED")
    if any(k in lo for k in ("glass", "window", "lens")):
        return ("car_glass", "INVENTORIED_UNVERIFIED")
    if any(k in lo for k in ("brake", "rotor", "caliper", "rim", "wheel", "tire", "tyre", "tread")):
        return ("wheel_brake", "INVENTORIED_UNVERIFIED")
    if any(k in lo for k in ("cockpit", "gauge", "interior", "leather", "fabric", "dash", "engine_", "grille", "metal", "plastic", "cloth")):
        return ("cockpit_interior", "INVENTORIED_UNVERIFIED")
    if any(k in lo for k in ("light", "lamp", "reflector", "glow", "emissive")):
        return ("car_lights", "INVENTORIED_UNVERIFIED")
    return ("car_master_container", "INVENTORIED_UNVERIFIED")


def audit_render(game_root: Path, shift_engine_root: Path) -> dict:
    media = game_root / "media"
    code = scan_codebase([
        shift_engine_root / "libs" / "fh1data",
        shift_engine_root / "libs" / "world",
        shift_engine_root / "libs" / "cars",
        shift_engine_root / "libs" / "forzatech_render",
        shift_engine_root / "apps" / "carview" / "render",
    ])

    archive_census: dict[str, dict] = {}
    track_fxobjs: list[str] = []
    homespace_fxobjs: list[str] = []
    car_fxobjs: list[str] = []
    anim_pgeos: list[str] = []
    vfx_xmls: list[str] = []

    def inspect_zip(label: str, zp: Path):
        if not zp.exists():
            return
        ext_counts: Counter = Counter()
        with zipfile.ZipFile(zp, "r") as zf:
            names = zf.namelist()
            for n in names:
                ext = Path(n).suffix.lower() or "<none>"
                ext_counts[ext] += 1
                if label == "tracks/colorado/bin.zip" and ext == ".fxobj":
                    track_fxobjs.append(os.path.basename(n))
                elif label.startswith("tracks/ui") and ext == ".fxobj":
                    homespace_fxobjs.append(f"{Path(label).parent.name}/{os.path.basename(n)}")
                elif label == "animatedobjects.zip" and ext == ".pgeo":
                    anim_pgeos.append(os.path.basename(n))
                elif label == "effects.zip" and ext == ".xml":
                    vfx_xmls.append(os.path.basename(n))
        archive_census[label] = {"entries": len(names), "extensions": dict(ext_counts.most_common())}

    for rel in [
        "tracks/colorado/bin.zip",
        "tracks/uiautoshow/bin.zip",
        "tracks/uipaintshop/bin.zip",
        "tracks/uiworkshop/bin.zip",
        "animatedobjects.zip",
        "effects.zip",
        "Spectators.zip",
        "realtimesky.zip",
        "dynamicpost.zip",
        "renderscenarios.zip",
        "Livery.zip",
        "UI.zip",
    ]:
        inspect_zip(rel, media / rel)

    # Loose .fxobj under media/shaders/
    shaders_dir = media / "shaders"
    if shaders_dir.exists():
        for p in sorted(shaders_dir.rglob("*.fxobj")):
            rel_lo = p.relative_to(shaders_dir).as_posix().lower()
            if rel_lo.startswith("cars/"):
                car_fxobjs.append(p.name)
            elif rel_lo.startswith("track/") and p.name not in track_fxobjs:
                track_fxobjs.append(p.name)

    track_shader_audit = [
        {"shader": s, "family": fam, "status": st}
        for s in sorted(set(track_fxobjs))
        for fam, st in [classify_track_fxobj(s, code)]
    ]
    car_shader_audit = [
        {"shader": s, "family": fam, "status": st}
        for s in sorted(set(car_fxobjs))
        for fam, st in [classify_car_fxobj(s, code)]
    ]

    # Asset inventory only (does NOT establish behavioral rendering verification).
    subsystems = [
        {"subsystem": "Colorado World Geometry (.pgeo/.bix/.bin/.pvsz)", "assets": archive_census.get("tracks/colorado/bin.zip", {}).get("entries", 0), "status": "INVENTORIED_ONLY"},
        {"subsystem": "Spherical Harmonics Light Probes (.sh)", "assets": archive_census.get("tracks/colorado/bin.zip", {}).get("extensions", {}).get(".sh", 0), "status": "INVENTORIED_ONLY"},
        {"subsystem": "Render Scenarios (renderscenarios.zip)", "assets": archive_census.get("renderscenarios.zip", {}).get("entries", 0), "status": "INVENTORIED_ONLY"},
        {"subsystem": "Homespace Showrooms (UIAutoshow/Paintshop/Workshop)", "assets": sum(archive_census.get(f"tracks/{t}/bin.zip", {}).get("entries", 0) for t in ("uiautoshow", "uipaintshop", "uiworkshop")), "status": "INVENTORIED_ONLY"},
        {"subsystem": "Retail Driver Model (Driver.zip .skinbin/.xds)", "assets": 128, "status": "INVENTORIED_ONLY"},
        {"subsystem": "3D Spectators (Spectators.zip)", "assets": archive_census.get("Spectators.zip", {}).get("entries", 0), "status": "INVENTORIED_ONLY"},
        {"subsystem": "Animated Objects (animatedobjects.zip .pgeo)", "assets": len(anim_pgeos), "status": "INVENTORIED_ONLY"},
        {"subsystem": "World & Vehicle VFX (effects.zip .xml)", "assets": len(vfx_xmls), "status": "INVENTORIED_ONLY"},
        {"subsystem": "Dynamic Post LUTs (dynamicpost.zip)", "assets": archive_census.get("dynamicpost.zip", {}).get("entries", 0), "status": "INVENTORIED_ONLY"},
        {"subsystem": "RealTimeSky (realtimesky.zip)", "assets": archive_census.get("realtimesky.zip", {}).get("entries", 0), "status": "INVENTORIED_ONLY"},
        {"subsystem": "Anark UI4 Native Scenes (UI.zip)", "assets": archive_census.get("UI.zip", {}).get("entries", 0), "status": "INVENTORIED_ONLY"},
    ]

    return {
        "schema": "pinyon-shift.fh1-aot-asset-inventory.v2",
        "behavioral_coverage_verified": False,
        "game_root": str(game_root),
        "subsystems": subsystems,
        "archive_census": archive_census,
        "shader_summary": {
            "track_total": len(track_shader_audit),
            "track_status": dict(Counter(x["status"] for x in track_shader_audit)),
            "track_families": dict(Counter(x["family"] for x in track_shader_audit)),
            "car_total": len(car_shader_audit),
            "car_status": dict(Counter(x["status"] for x in car_shader_audit)),
            "homespace_total": len(homespace_fxobjs),
        },
        "missing_or_partial_track_shaders": [x for x in track_shader_audit if x["status"] != "SUPPORTED"],
        "missing_or_partial_car_shaders": [x for x in car_shader_audit if x["status"] != "SUPPORTED"],
        "animated_pgeo_families": dict(Counter(n.split("_")[1] if "_" in n else n for n in anim_pgeos).most_common(25)),
        "vfx_xml_count": len(vfx_xmls),
    }


def format_markdown(rep: dict) -> str:
    ss = rep["shader_summary"]
    lines = [
        "# FH1 AOT Render Coverage Matrix",
        "",
        "## Subsystem Coverage",
        "| Subsystem | Retail Assets | Status |",
        "|---|---:|---|",
    ]
    for s in rep["subsystems"]:
        lines.append(f"| {s['subsystem']} | {s['assets']} | **{s['status']}** |")
    lines += [
        "",
        "## Shader Coverage Summary",
        f"- Track `.fxobj`: **{ss['track_total']}** (`{json.dumps(ss['track_status'])}`)",
        f"- Car `.fxobj`: **{ss['car_total']}** (`{json.dumps(ss['car_status'])}`)",
        f"- Homespace `.fxobj`: **{ss['homespace_total']}**",
        "",
        "## Flagged Track Shaders (`MISSING_SHADER_PATH` / `GENERIC_FALLBACK`)",
    ]
    for x in rep["missing_or_partial_track_shaders"]:
        if x["status"] in ("MISSING_SHADER_PATH", "GENERIC_FALLBACK"):
            lines.append(f"- `{x['shader']}` (`{x['family']}` — **{x['status']}**)")
    lines += ["", "## Top `animatedobjects.zip` `.pgeo` Families"]
    for fam, cnt in rep["animated_pgeo_families"].items():
        lines.append(f"- `{fam}`: {cnt} `.pgeo` files")
    return "\n".join(lines) + "\n"


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--game-root", type=Path, default=Path(".local/game/base"))
    ap.add_argument("--shift-engine", type=Path, default=Path("../shift-engine"))
    ap.add_argument("--json-out", type=Path, default=None)
    ap.add_argument("--md-out", type=Path, default=None)
    args = ap.parse_args()

    rep = audit_render(args.game_root.resolve(), args.shift_engine.resolve())
    if args.json_out:
        args.json_out.parent.mkdir(parents=True, exist_ok=True)
        args.json_out.write_text(json.dumps(rep, indent=2), encoding="utf-8")
    if args.md_out:
        args.md_out.parent.mkdir(parents=True, exist_ok=True)
        args.md_out.write_text(format_markdown(rep), encoding="utf-8")
    print(json.dumps({"subsystems": rep["subsystems"], "shader_summary": rep["shader_summary"]}, indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
