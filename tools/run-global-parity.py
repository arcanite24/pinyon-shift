#!/usr/bin/env python3
"""Global Parity Battery Orchestrator for Native ForzaTech vs Xenos (v2).

Runs the 5-suite Colorado Golden Battery on a read-only pinned render seed:
  - suite_01_freeroam: Open road, all 4 cameras & 5-frame driving flicker burst (compare_mode=3)
  - suite_02_festival: Main Horizon Festival Hub, Bose stage, Dak's Garage & Noon/Sunset/Night ToD (compare_mode=3)
  - suite_03_biomes:   Redrock, Finlay Dam, Maintown (Golden + Midnight), Brekenridge Dawn (compare_mode=3)
  - suite_04_race:     The Gauntlet Festival Race (grid, barriers, crowds, AI, driving line; compare_mode=3)
  - suite_05_hud:      Stage 4 Native HUD vs Xenos HUD exact-frame masked diff (compare_mode=5)

Computes a single anti-gaming `global_parity_loss` in [0.0, 1.0], enforces runtime integrity hard gates
(DLL load, zero ABI mismatch, zero identical fallback frames, zero black frames, zero stalls),
and automatically emits ROI-ranked `defect_backlog.json` and `defect_backlog.md` pointing straight
to the worst hotspot crop montages and HUD quadrants across all suites.

Usage:
  python tools/run-global-parity.py ^
    --state-root .local/render-seed-quarantine/appdata-2026-09-27-cpu-capture-20260928 ^
    --out-dir .local/global-parity-v2/baseline

Fast targeted subset (e.g., while iterating on Festival + HUD):
  python tools/run-global-parity.py ^
    --state-root .local/render-seed-quarantine/appdata-2026-09-27-cpu-capture-20260928 ^
    --suites suite_02_festival,suite_05_hud ^
    --out-dir .local/global-parity-v2/iter1 ^
    --baseline .local/global-parity-v2/baseline/global_parity_report.json
"""

from __future__ import annotations

import argparse
import json
import statistics
import subprocess
import sys
from dataclasses import dataclass
from datetime import datetime, timezone
from pathlib import Path
from typing import Any


@dataclass(frozen=True)
class SuiteSpec:
    name: str
    kind: str  # "visual_3d" or "hud"
    scenario_rel: str
    weight: float
    needs_cheats: bool
    timeout: int = 240


DEFAULT_SUITES: tuple[SuiteSpec, ...] = (
    SuiteSpec("suite_01_freeroam", "visual_3d", "config/render-tests/parity/suite_01_freeroam_cameras.fh1test", 0.25, True, 240),
    SuiteSpec("suite_02_festival", "visual_3d", "config/render-tests/parity/suite_02_festival_hub_tod.fh1test", 0.25, True, 240),
    SuiteSpec("suite_03_biomes", "visual_3d", "config/render-tests/parity/suite_03_colorado_biomes_tod.fh1test", 0.25, True, 300),
    SuiteSpec("suite_04_race", "visual_3d", "config/render-tests/fh1-native-race-parity.fh1test", 0.25, False, 240),
    SuiteSpec("suite_05_hud", "hud", "config/render-tests/parity/suite_05_stage4_hud.fh1test", 1.00, False, 240),
)


def compute_global_summary(
    suite_reports: dict[str, dict[str, Any]],
    suite_specs: dict[str, SuiteSpec],
    out_dir: Path,
) -> tuple[dict[str, Any], list[dict[str, Any]]]:
    v3d_losses: list[tuple[float, float, str]] = []
    hud_losses: list[float] = []
    temporal_losses: list[float] = []
    integrity_failures: list[str] = []
    integrity_warnings: list[str] = []
    defects: list[dict[str, Any]] = []

    for sname, rep in suite_reports.items():
        spec = suite_specs[sname]
        integ = rep.get("integrity", {}) or {}
        if not integ.get("integrity_ok", True):
            for fail in integ.get("failures", []):
                integrity_failures.append(f"{sname}: {fail}")
        for warn in integ.get("warnings", []):
            integrity_warnings.append(f"{sname}: {warn}")

        agg = rep["aggregate"]
        if spec.kind == "visual_3d":
            v3d_losses.append((spec.weight, float(agg["parity_loss"]), sname))
            temp = rep.get("temporal", {}) or {}
            if temp.get("temporal_loss") is not None:
                temporal_losses.append(float(temp["temporal_loss"]))
                for b in temp.get("bursts", []):
                    if b["temporal_loss"] >= 0.05:
                        defects.append(
                            {
                                "suite": sname,
                                "frame": b["burst"],
                                "defect_class": "TEMPORAL_FLICKER_OR_FIREFLY",
                                "severity": round(b["temporal_loss"] * 45.0, 2),
                                "summary": (
                                    f"excess_flicker_mad={b['excess_flicker_mad']:.2f}, "
                                    f"firefly_spike={b['firefly_spike_pct']:.3f}%"
                                ),
                                "artifact": str((out_dir / sname / "parity_report.json").as_posix()),
                            }
                        )
            for f in rep.get("frames", []):
                # White wall / black crush frame-level alarms get boosted priority.
                for hs in f.get("hotspots", [])[:2]:
                    boost = 1.35 if hs["defect_class"] in ("WHITE_CLIP_WALL", "MISSING_GEOMETRY_OR_PROP") else 1.0
                    defects.append(
                        {
                            "suite": sname,
                            "frame": f["frame"],
                            "defect_class": hs["defect_class"],
                            "severity": round(float(hs["severity"]) * boost, 2),
                            "tile_xy": [hs["x"], hs["y"]],
                            "de00_mean": hs["de00_mean"],
                            "ssim_mean": hs["ssim_mean"],
                            "frame_loss": f["parity_loss"],
                            "summary": (
                                f"tile({hs['x']},{hs['y']}) dE00={hs['de00_mean']:.1f} "
                                f"SSIM={hs['ssim_mean']:.3f} (frame loss={f['parity_loss']:.4f}, "
                                f"shift={f['shift_dx_px']:+.1f},{f['shift_dy_px']:+.1f}px)"
                            ),
                            "artifact": str((out_dir / sname / f"hotspots_{f['frame']}.png").as_posix()),
                        }
                    )
        else:
            hud_losses.append(float(agg["parity_loss"]))
            for f in rep.get("frames", []):
                for qname, q in (f.get("quadrants") or {}).items():
                    if q["active_px_xenos"] < 40 and q["active_px_native"] < 40:
                        continue
                    q_err = (1.0 - float(q["iou"])) * 35.0 + float(q["de00_masked"]) * 0.45
                    defects.append(
                        {
                            "suite": sname,
                            "frame": f["frame"],
                            "defect_class": f"HUD_QUADRANT_{qname.upper()}",
                            "severity": round(q_err, 2),
                            "frame_loss": f["parity_loss"],
                            "summary": (
                                f"IoU={q['iou']:.3f} dE00={q['de00_masked']:.1f} "
                                f"X_px={q['active_px_xenos']} N_px={q['active_px_native']}"
                            ),
                            "artifact": str((out_dir / sname / f"side_by_side_{f['frame']}.png").as_posix()),
                        }
                    )

    # Anti-gaming weighted aggregation: 70% weighted mean + 30% worst-suite across 3D suites.
    if v3d_losses:
        wsum = sum(w for w, _, _ in v3d_losses)
        v3d_mean = sum(w * l for w, l, _ in v3d_losses) / max(wsum, 1e-6)
        v3d_worst = max(l for _, l, _ in v3d_losses)
        v3d_worst_name = max(v3d_losses, key=lambda t: t[1])[2]
        visual_3d_loss: float | None = 0.70 * v3d_mean + 0.30 * v3d_worst
    else:
        v3d_mean = v3d_worst = 0.0
        v3d_worst_name = ""
        visual_3d_loss = None

    hud_loss: float | None = float(statistics.mean(hud_losses)) if hud_losses else None
    temporal_loss: float | None = float(statistics.mean(temporal_losses)) if temporal_losses else None

    # Dynamically re-normalize weights across active pillars so partial --suites runs still produce a valid [0,1] scalar.
    pillar_weights = []
    if visual_3d_loss is not None:
        pillar_weights.append((0.62, visual_3d_loss))
    if hud_loss is not None:
        pillar_weights.append((0.26, hud_loss))
    if temporal_loss is not None:
        pillar_weights.append((0.12, temporal_loss))
    pw_sum = sum(w for w, _ in pillar_weights)
    global_loss = sum(w * v for w, v in pillar_weights) / max(pw_sum, 1e-6) if pw_sum > 0 else 1.0

    defects.sort(key=lambda d: d["severity"], reverse=True)
    top_defects = defects[:20]

    summary = {
        "global_parity_loss": round(global_loss, 5),
        "visual_3d_loss": round(visual_3d_loss, 5) if visual_3d_loss is not None else None,
        "visual_3d_mean": round(v3d_mean, 5) if visual_3d_loss is not None else None,
        "visual_3d_worst": round(v3d_worst, 5) if visual_3d_loss is not None else None,
        "visual_3d_worst_suite": v3d_worst_name,
        "hud_loss": round(hud_loss, 5) if hud_loss is not None else None,
        "temporal_loss": round(temporal_loss, 5) if temporal_loss is not None else None,
        "integrity_ok": len(integrity_failures) == 0,
        "integrity_failures": integrity_failures,
        "integrity_warnings": integrity_warnings,
        "per_suite": {
            sname: {
                "kind": suite_specs[sname].kind,
                "parity_loss": rep["aggregate"]["parity_loss"],
                "frame_count": rep["aggregate"]["frame_count"],
                "integrity_ok": rep["integrity"]["integrity_ok"],
            }
            for sname, rep in suite_reports.items()
        },
    }
    return summary, top_defects


def write_defect_backlog_md(summary: dict[str, Any], defects: list[dict[str, Any]], out_path: Path) -> None:
    lines = [
        "# Global Parity Defect Backlog (Auto-Ranked by ROI)",
        "",
        f"- **Global Parity Loss:** `{summary['global_parity_loss']:.5f}`",
        f"- **Visual 3D Loss (70% mean + 30% worst):** `{summary['visual_3d_loss']}` (worst: `{summary['visual_3d_worst_suite']}` = `{summary['visual_3d_worst']}`)",
        f"- **Stage 4 HUD Loss:** `{summary['hud_loss']}`",
        f"- **Temporal Flicker Loss:** `{summary['temporal_loss']}`",
        f"- **Runtime Integrity:** `{'PASS' if summary['integrity_ok'] else 'FAIL'}`",
        "",
    ]
    if summary["integrity_failures"]:
        lines.append("## Integrity Failures (Must Fix First!)")
        for f in summary["integrity_failures"]:
            lines.append(f"- `{f}`")
        lines.append("")

    lines.extend([
        "## Top Ranked Hotspots",
        "",
        "| Rank | Suite | Frame | Defect Class | Severity | Details | Visual Artifact |",
        "|---:|---|---|---|---:|---|---|",
    ])
    for i, d in enumerate(defects, 1):
        lines.append(
            f"| {i} | `{d['suite']}` | `{d['frame']}` | `{d['defect_class']}` | "
            f"{d['severity']:.2f} | {d['summary']} | `{d['artifact']}` |"
        )
    out_path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def main() -> int:
    ap = argparse.ArgumentParser(description="Run the 5-suite Colorado Golden Global Parity Battery.")
    ap.add_argument("--state-root", type=Path, required=True, help="Read-only pinned render seed")
    ap.add_argument("--out-dir", type=Path, required=True, help="Output directory for global report & backlog")
    ap.add_argument("--build-directory", type=Path, default=Path("out/build/win-amd64-release"))
    ap.add_argument("--suites", type=str, default="all",
                    help="Comma-separated suite names or 'all' (default: all 5 suites)")
    ap.add_argument("--quality-preset", type=int, default=4,
                    help="Native quality preset (default: 4 = Retail Pure)")
    ap.add_argument("--baseline", type=Path, help="Optional previous global_parity_report.json to diff against")
    ap.add_argument("--extra-arg", action="append", default=[], help="Extra game arguments passed to every suite")
    ap.add_argument("--skip-existing", action="store_true",
                    help="Reuse existing <out-dir>/<suite>/parity_report.json if already present")
    args = ap.parse_args()

    repo_root = Path(__file__).resolve().parent.parent
    args.out_dir.mkdir(parents=True, exist_ok=True)
    spec_map = {s.name: s for s in DEFAULT_SUITES}

    if args.suites.strip().lower() == "all":
        selected = list(DEFAULT_SUITES)
    else:
        names = [s.strip() for s in args.suites.split(",") if s.strip()]
        unknown = [n for n in names if n not in spec_map]
        if unknown:
            raise SystemExit(f"Unknown suites: {unknown}. Available: {list(spec_map.keys())}")
        selected = [spec_map[n] for n in names]

    suite_reports: dict[str, dict[str, Any]] = {}
    for spec in selected:
        s_dir = args.out_dir / spec.name
        rep_path = s_dir / "parity_report.json"
        if args.skip_existing and rep_path.exists():
            print(f"[global-parity] Reusing existing {rep_path}")
        else:
            cmd = [
                sys.executable,
                str(repo_root / "tools" / "compare-native-renderer.py"),
                "--hud-lockstep" if spec.kind == "hud" else "--lockstep",
                "--scenario",
                str(repo_root / spec.scenario_rel),
                "--state-root",
                str(args.state_root),
                "--build-directory",
                str(args.build_directory),
                "--out-dir",
                str(s_dir),
                "--timeout",
                str(spec.timeout),
                f"--extra-arg=--pinyon_shift_native_renderer_quality={args.quality_preset}",
            ]
            if spec.needs_cheats:
                cmd.append("--extra-arg=--pinyon_shift_cheats=true")
            for ea in args.extra_arg:
                cmd.append(f"--extra-arg={ea}")
            print(f"\n[global-parity] === Running {spec.name} ({spec.kind}) ===")
            res = subprocess.run(cmd, cwd=str(repo_root))
            if res.returncode != 0:
                raise SystemExit(f"Suite {spec.name} failed with exit code {res.returncode}")
        suite_reports[spec.name] = json.loads(rep_path.read_text(encoding="utf-8"))

    summary, top_defects = compute_global_summary(suite_reports, spec_map, args.out_dir)

    global_report: dict[str, Any] = {
        "schema": "pinyon-shift.global-parity-report.v2",
        "utc": datetime.now(timezone.utc).isoformat(),
        "state_root": str(args.state_root),
        "quality_preset": args.quality_preset,
        "summary": summary,
        "top_defects": top_defects,
        "suites": {k: str((args.out_dir / k / "parity_report.json").as_posix()) for k in suite_reports},
    }

    if args.baseline and args.baseline.exists():
        prev = json.loads(args.baseline.read_text(encoding="utf-8"))
        prev_g = float(prev["summary"]["global_parity_loss"])
        cur_g = float(summary["global_parity_loss"])
        per_suite_delta = {}
        prev_ps = prev.get("summary", {}).get("per_suite", {})
        for sname, info in summary["per_suite"].items():
            if sname in prev_ps:
                per_suite_delta[sname] = round(info["parity_loss"] - prev_ps[sname]["parity_loss"], 5)
        global_report["delta_vs_baseline"] = {
            "baseline_loss": prev_g,
            "current_loss": cur_g,
            "delta_loss": round(cur_g - prev_g, 5),
            "improved": cur_g < prev_g,
            "per_suite_delta": per_suite_delta,
        }

    (args.out_dir / "global_parity_report.json").write_text(json.dumps(global_report, indent=2), encoding="utf-8")
    (args.out_dir / "defect_backlog.json").write_text(json.dumps(top_defects, indent=2), encoding="utf-8")
    write_defect_backlog_md(summary, top_defects, args.out_dir / "defect_backlog.md")

    print("\n================ GLOBAL PARITY REPORT (v2) ================")
    for sname, info in summary["per_suite"].items():
        st = "OK" if info["integrity_ok"] else "INTEGRITY FAIL"
        print(f"  {sname:22s} ({info['kind']:9s}): loss={info['parity_loss']:.5f}  frames={info['frame_count']:2d}  [{st}]")
    print("-----------------------------------------------------------")
    print(f"  Visual 3D Loss : {summary['visual_3d_loss']} (mean={summary['visual_3d_mean']}, worst={summary['visual_3d_worst']} @ {summary['visual_3d_worst_suite']})")
    print(f"  Stage 4 HUD    : {summary['hud_loss']}")
    print(f"  Temporal Burst : {summary['temporal_loss']}")
    print(f"  GLOBAL LOSS    : {summary['global_parity_loss']:.5f}  | Integrity: {'PASS' if summary['integrity_ok'] else 'FAIL'}")
    if "delta_vs_baseline" in global_report:
        d = global_report["delta_vs_baseline"]
        sign = "+" if d["delta_loss"] >= 0 else ""
        print(f"  Delta vs Base  : {d['baseline_loss']:.5f} -> {d['current_loss']:.5f} ({sign}{d['delta_loss']:.5f})")
    print(f"\nTop 5 ROI Defects:")
    for i, d in enumerate(top_defects[:5], 1):
        print(f"  {i}. [{d['suite']}/{d['frame']}] {d['defect_class']} (sev={d['severity']:.1f}): {d['summary']}")
    print(f"\nWrote: {args.out_dir / 'global_parity_report.json'}")
    print(f"Wrote: {args.out_dir / 'defect_backlog.md'}")

    return 0 if summary["integrity_ok"] else 2


if __name__ == "__main__":
    raise SystemExit(main())
