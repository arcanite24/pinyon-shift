#!/usr/bin/env python3
"""Multi-Scenario Xenos Pass-Family & Lockstep Visual AOT Diff Harness.

Runs a canonical scenario matrix via tools/run-fh1-render-test.py (--collect-pass-inventory)
and tools/compare-native-renderer.py (--lockstep) on a pinned read-only render seed, then
aggregates every remaining Xenos pass family (draws, GPU ms) and lockstep visual parity_loss
into a ranked gap report.
"""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
from pathlib import Path

DEFAULT_SCENARIOS = [
    ("free_roam", "config/render-tests/fh1-free-roam.fh1test"),
    ("race_parity", "config/render-tests/fh1-native-race-parity.fh1test"),
    ("garage", "config/render-tests/fh1-hidden-car-garage.fh1test"),
    ("paint_entry", "config/render-tests/fh1-hidden-car-paint-entry.fh1test"),
]


def run_scenario(
    repo_root: Path,
    name: str,
    script: str,
    state_root: Path,
    build_dir: Path,
    out_root: Path,
    lockstep: bool,
) -> dict:
    script_path = repo_root / script
    if not script_path.exists():
        return {"scenario": name, "script": script, "status": "skipped_missing_script"}
    out_dir = out_root / name
    cmd = [
        sys.executable,
        str(repo_root / "tools" / "run-fh1-render-test.py"),
        str(script_path),
        "--state-root",
        str(state_root),
        "--output",
        str(out_dir),
        "--build-directory",
        str(build_dir),
        "--collect-pass-inventory",
        "--game-argument=--pinyon_shift_native_renderer=native",
        "--game-argument=--pinyon_shift_perf_trace=true",
    ]
    proc = subprocess.run(cmd, capture_output=True, text=True)
    res_json = out_dir / "result.json"
    entry: dict = {"scenario": name, "script": script, "exit_code": proc.returncode}
    if res_json.exists():
        data = json.loads(res_json.read_text(encoding="utf-8"))
        entry["result"] = data.get("result")
        entry["pass_families"] = data.get("fh1_pass_families", [])
        perf = data.get("performance", {})
        entry["median_fps"] = perf.get("frames", {}).get("derived_fps", {}).get("median")
        entry["guest_gpu_us"] = perf.get("native_renderer_gpu_timing", {}).get("mean_microseconds", {}).get("guest_frame")
    if lockstep:
        ls_dir = out_root / f"{name}_lockstep"
        ls_cmd = [
            sys.executable,
            str(repo_root / "tools" / "compare-native-renderer.py"),
            "--lockstep",
            "--scenario",
            str(script_path),
            "--state-root",
            str(state_root),
            "--build-dir",
            str(build_dir),
            "--out-dir",
            str(ls_dir),
        ]
        ls_proc = subprocess.run(ls_cmd, capture_output=True, text=True)
        entry["lockstep_exit_code"] = ls_proc.returncode
        score_path = ls_dir / "score.json"
        if score_path.exists():
            sc = json.loads(score_path.read_text(encoding="utf-8"))
            entry["lockstep_aggregate_loss"] = sc.get("aggregate_parity_loss")
            entry["lockstep_frames"] = sc.get("frames", [])
    return entry


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--state-root", type=Path, required=True)
    ap.add_argument("--build-dir", type=Path, default=Path("out/build/win-amd64-release"))
    ap.add_argument("--out-dir", type=Path, default=Path(".local/aot-render-pass-audit"))
    ap.add_argument("--scenarios", nargs="*", default=None, help="Filter scenario names")
    ap.add_argument("--lockstep", action="store_true")
    args = ap.parse_args()

    repo_root = Path(__file__).resolve().parents[1]
    out_root = args.out_dir.resolve()
    out_root.mkdir(parents=True, exist_ok=True)
    selected = [
        (n, s) for n, s in DEFAULT_SCENARIOS if not args.scenarios or n in args.scenarios
    ]
    results = [
        run_scenario(repo_root, n, s, args.state_root.resolve(), args.build_dir.resolve(), out_root, args.lockstep)
        for n, s in selected
    ]
    report = {"schema": "pinyon-shift.xenos-vs-native-pass-audit.v1", "scenarios": results}
    out_file = out_root / "pass_audit_summary.json"
    out_file.write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(f"Wrote {out_file}")
    for r in results:
        print(
            f"  {r['scenario']:14s} result={r.get('result', r.get('status'))} "
            f"fps={r.get('median_fps')} pass_families={len(r.get('pass_families', []))} "
            f"lockstep_loss={r.get('lockstep_aggregate_loss')}"
        )
    return 0


if __name__ == "__main__":
    sys.exit(main())
