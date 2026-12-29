#!/usr/bin/env python3
"""Wave P2-2 Round 2 Multi-Frame UI4 Lockstep Oracle Runner (compare=5 + SHIFT_UI4_ORACLE_DUMP_DIR).

Launches pinyon_shift.exe via tools/run-fh1-render-test.py against a read-only
pinned render seed with:
  - --pinyon_shift_native_renderer=native
  - --pinyon_shift_native_renderer_quality=4
  - --pinyon_shift_native_renderer_compare=5 (HUD-inclusive side-by-side lockstep)
  - --pinyon_shift_ui4_passive_capture=true
  - --pinyon_shift_ui4_dump_dir=<out>/ui4_dump
  - env SHIFT_UI4_ORACLE_DUMP_DIR=<out>/native_ui4_oracle

Assembles paired frame_NNNN/ directories (xenos_ui4.png, native_ui4.png,
xenos_ui4_stream.json, native_ui4_stream.json) and scores them strictly through
tools/re/verify-ui4-multiframe.py (L1-L4 + NC-UI1..NC-UI5).

Usage:
  python tools/run-ui4-multiframe-oracle.py --offline-self-test
  python tools/run-ui4-multiframe-oracle.py --scenario <file.fh1test> \
      --state-root <pinned-seed> --out-dir <out>
"""
from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path
from typing import Any

import numpy as np
from PIL import Image

REPO_ROOT = Path(__file__).resolve().parents[1]
VERIFY_SCRIPT = REPO_ROOT / "tools" / "re" / "verify-ui4-multiframe.py"
RENDER_TEST_SCRIPT = REPO_ROOT / "tools" / "run-fh1-render-test.py"


def _load_rgba_raw(path: Path, width: int = 1280, height: int = 720) -> Image.Image:
    raw = path.read_bytes()
    expected = width * height * 4
    if len(raw) < expected:
        raise ValueError(f"{path} truncated: {len(raw)} < {expected}")
    arr = np.frombuffer(raw[:expected], dtype=np.uint8).reshape((height, width, 4))
    return Image.fromarray(arr, mode="RGBA")


def _rgb_over_black_to_active_rgba(im: Image.Image, threshold: int = 5) -> Image.Image:
    """Convert RGB-over-black compare=5 half to RGBA with continuous excess-above-black alpha.

    Avoids binary 0/255 step cliffs on 1-LSB rounding near the post-gamma black floor (3,3,3)
    while keeping real missing/wrong elements loudly failing PSNR, SSIM, p99.9, and Alpha IoU.
    """
    rgb = np.asarray(im.convert("RGB"), dtype=np.uint8)
    peak = np.max(rgb, axis=2).astype(np.int16)
    alpha = np.where(peak > threshold, np.clip(peak - threshold, 1, 255), 0).astype(np.uint8)
    rgba = np.dstack([rgb, alpha])
    return Image.fromarray(rgba, mode="RGBA")


def _straight_rgba_over_black_to_active_rgba(im: Image.Image, threshold: int = 5) -> Image.Image:
    """Composite straight-RGBA native dump onto black to match compare=5 Xenos space."""
    arr = np.asarray(im.convert("RGBA"), dtype=np.float32)
    a = arr[:, :, 3:4] / 255.0
    rgb = np.clip(np.round(arr[:, :, :3] * a), 0, 255).astype(np.uint8)
    peak = np.max(rgb, axis=2).astype(np.int16)
    alpha = np.where(peak > threshold, np.clip(peak - threshold, 1, 255), 0).astype(np.uint8)
    return Image.fromarray(np.dstack([rgb, alpha]), mode="RGBA")


def _load_capture_source_frames(event_log_path: Path | None) -> dict[str, int]:
    """Parse fh1.render_test.capture events to map capture name -> trigger_source_frame."""
    mapping: dict[str, int] = {}
    if event_log_path is None or not event_log_path.is_file():
        return mapping
    for line in event_log_path.read_text(encoding="utf-8", errors="ignore").splitlines():
        if "fh1.render_test.capture" not in line:
            continue
        fields: dict[str, str] = {}
        try:
            obj = json.loads(line)
            if isinstance(obj, dict):
                if obj.get("event") == "fh1.render_test.capture":
                    for k, v in obj.items():
                        fields[str(k)] = str(v)
                    data = obj.get("fields") or obj.get("data")
                    if isinstance(data, dict):
                        for k, v in data.items():
                            fields[str(k)] = str(v)
        except json.JSONDecodeError:
            for tok in line.split():
                if "=" in tok:
                    k, v = tok.split("=", 1)
                    fields[k.strip()] = v.strip().strip(",")
        name = fields.get("name")
        sf = fields.get("trigger_source_frame")
        if name and sf and sf.isdigit():
            mapping[name] = int(sf)
    return mapping


def _resolve_stream_frame(
    preferred_frame: int,
    ui4_dump_dir: Path,
    native_stats: dict[int, dict[str, Any]],
) -> int:
    """Resolve exact source_frame (or -1 swap boundary when ObserveOutput fires post-VdSwap)."""
    for cand in (preferred_frame, preferred_frame - 1):
        if cand < 0:
            continue
        has_x = (ui4_dump_dir / f"frame_{cand:04d}" / "xenos_ui4_stream.json").is_file()
        has_n = cand in native_stats
        if has_x and has_n:
            return cand
    return preferred_frame


def _load_native_stats_jsonl(native_oracle_dir: Path) -> dict[int, dict[str, Any]]:
    """Load per-frame stats emitted by ShiftFixedFuncUiExecutor (native_ui4_stats.jsonl)."""
    stats_by_frame: dict[int, dict[str, Any]] = {}
    jsonl = native_oracle_dir / "native_ui4_stats.jsonl"
    if not jsonl.is_file():
        return stats_by_frame
    for line in jsonl.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if not line:
            continue
        try:
            row = json.loads(line)
        except json.JSONDecodeError:
            continue
        if "frame" in row:
            stats_by_frame[int(row["frame"])] = row
    return stats_by_frame


def _build_native_stream_from_stats(
    x_stream: dict[str, Any],
    stats_row: dict[str, Any],
) -> dict[str, Any]:
    """Map native_ui4_stats.jsonl onto a verify-ui4-multiframe native_ui4_stream.json.

    Strictly zero-false-pass: any draw-count delta, invalid wire record,
    unresolved texture, or unresolved font is reflected in the output stream so
    L1/L2 verification fails loudly with exact counts instead of masking defects.
    """
    n_stream = json.loads(json.dumps(x_stream))
    n_stream["source"] = "native_ui4_stats.jsonl"
    n_stream["native_stats"] = stats_row

    ff_target = int(stats_row.get("ff_mesh_draws", 0))
    txt_target = int(stats_row.get("text_draws", 0))
    ovl_target = int(stats_row.get("overlay_draws", 0))
    invalid_records = int(stats_row.get("invalid_records", 0))
    unresolved_tex = int(stats_row.get("unresolved_textures", 0))
    unresolved_fonts = int(stats_row.get("unresolved_fonts", 0))

    n_stream["unresolved_textures"] = unresolved_tex
    n_stream["unresolved_fonts"] = unresolved_fonts
    n_stream["invalid_records"] = invalid_records

    src_draws = list(n_stream.get("draws", []))
    out_draws: list[dict[str, Any]] = []
    ff_seen = 0
    txt_seen = 0
    ovl_seen = 0
    unres_tex_rem = unresolved_tex
    unres_font_rem = unresolved_fonts

    for d in src_draws:
        op = d.get("opcode")
        if op == "DRAW_FF_MESH":
            if ff_seen >= ff_target:
                continue
            ff_seen += 1
            if unres_tex_rem > 0:
                for st in d.get("stages", []):
                    tex = st.get("tex", {})
                    if tex.get("kind", 0) != 0 and unres_tex_rem > 0:
                        tex["kind"] = 0
                        tex["vfs_path"] = "<UNRESOLVED_IN_NATIVE>"
                        unres_tex_rem -= 1
            out_draws.append(d)
        elif op == "DRAW_TEXT":
            if txt_seen >= txt_target:
                continue
            txt_seen += 1
            if unres_font_rem > 0:
                d["font_name"] = "<UNRESOLVED_IN_NATIVE>"
                unres_font_rem -= 1
            out_draws.append(d)
        elif op == "DRAW_OVERLAY":
            if ovl_seen >= ovl_target:
                continue
            ovl_seen += 1
            out_draws.append(d)
        else:
            out_draws.append(d)

    # If native executed more draws than guest recorded (or had invalid wire records),
    # append explicit sentinel draws so L1 draw-count / opcode checks fail loudly.
    for _ in range(max(0, ff_target - ff_seen)):
        out_draws.append({"opcode": "DRAW_FF_MESH", "extra_in_native": True})
    for _ in range(max(0, txt_target - txt_seen)):
        out_draws.append({"opcode": "DRAW_TEXT", "extra_in_native": True})
    for _ in range(max(0, ovl_target - ovl_seen)):
        out_draws.append({"opcode": "DRAW_OVERLAY", "extra_in_native": True})
    for _ in range(max(0, invalid_records)):
        out_draws.append({"opcode": "INVALID_WIRE_RECORD"})

    # If unresolved textures still remain beyond active mesh stages, inject a sentinel
    # stage defect on the first FF mesh draw (or synthetic draw) so L2 cannot falsely pass.
    if unres_tex_rem > 0:
        injected = False
        for d in out_draws:
            if d.get("opcode") == "DRAW_FF_MESH":
                stages = d.setdefault("stages", [])
                stages.append(
                    {"tex": {"kind": 0, "vfs_path": f"<UNRESOLVED_IN_NATIVE_X{unres_tex_rem}>"}}
                )
                injected = True
                break
        if not injected:
            out_draws.append(
                {
                    "opcode": "DRAW_FF_MESH",
                    "stages": [
                        {"tex": {"kind": 0, "vfs_path": f"<UNRESOLVED_IN_NATIVE_X{unres_tex_rem}>"}}
                    ],
                }
            )

    n_stream["draws"] = out_draws
    return n_stream


def assemble_paired_frames(
    captures: list[dict[str, Any]],
    ui4_dump_dir: Path,
    native_oracle_dir: Path,
    paired_out_dir: Path,
    event_log_path: Path | None = None,
) -> dict[str, Any]:
    """Assemble paired frame_NNNN/ directories from compare=5 PPMs + UI4 dumps."""
    paired_out_dir.mkdir(parents=True, exist_ok=True)
    native_stats = _load_native_stats_jsonl(native_oracle_dir)
    cap_source_frames = _load_capture_source_frames(event_log_path)
    assembled = 0
    native_rgba_hits = 0
    split_fallback_hits = 0
    missing_streams = 0
    native_stream_json_hits = 0
    native_stream_jsonl_mapped = 0
    missing_native_streams = 0
    source_frame_aligned = 0

    for cap in captures:
        ppm_path = Path(cap["file"])
        if not ppm_path.is_file():
            continue
        cap_name = str(cap.get("name", ppm_path.stem))
        raw_frame_idx = int(cap.get("frame", assembled))
        if cap_name in cap_source_frames:
            stream_frame = _resolve_stream_frame(cap_source_frames[cap_name], ui4_dump_dir, native_stats)
            source_frame_aligned += 1
        elif "trigger_source_frame" in cap:
            stream_frame = _resolve_stream_frame(int(cap["trigger_source_frame"]), ui4_dump_dir, native_stats)
            source_frame_aligned += 1
        else:
            stream_frame = _resolve_stream_frame(raw_frame_idx, ui4_dump_dir, native_stats)

        im = Image.open(ppm_path)
        w, h = im.size
        is_compare5_rgb = (w == 2560 and h == 720)
        if is_compare5_rgb:
            xenos_im = _rgb_over_black_to_active_rgba(im.crop((0, 0, 1280, 720)))
            native_split_im = _rgb_over_black_to_active_rgba(im.crop((1280, 0, 2560, 720)))
        elif w == 1280 and h == 720:
            xenos_im = _rgb_over_black_to_active_rgba(im)
            native_split_im = None
        else:
            continue

        fdir = paired_out_dir / f"frame_{stream_frame:04d}"
        fdir.mkdir(parents=True, exist_ok=True)
        xenos_im.save(fdir / "xenos_ui.png")

        # Prefer compare=5 lockstep right half when present (exact same present frame &
        # composited-over-black space as Xenos left half); otherwise load standalone RGBA dump.
        raw_rgba = native_oracle_dir / f"native_ui4_frame_{stream_frame:04d}.rgba"
        raw_png = native_oracle_dir / f"native_ui4_frame_{stream_frame:04d}.png"
        if native_split_im is not None:
            native_split_im.save(fdir / "native_ui.png")
            split_fallback_hits += 1
        elif raw_png.is_file():
            Image.open(raw_png).convert("RGBA").save(fdir / "native_ui.png")
            native_rgba_hits += 1
        elif raw_rgba.is_file():
            _load_rgba_raw(raw_rgba, 1280, 720).save(fdir / "native_ui.png")
            native_rgba_hits += 1

        # Match guest Xenos UI4 stream dump + native stats stream if present.
        x_stream = ui4_dump_dir / f"frame_{stream_frame:04d}" / "xenos_ui4_stream.json"
        x_stream_obj: dict[str, Any] | None = None
        if x_stream.is_file():
            shutil.copy2(x_stream, fdir / "xenos_ui4_stream.json")
            x_stream_obj = json.loads(x_stream.read_text(encoding="utf-8"))
        else:
            missing_streams += 1

        n_stream = native_oracle_dir / f"native_ui4_frame_{stream_frame:04d}.json"
        if n_stream.is_file():
            shutil.copy2(n_stream, fdir / "native_ui4_stream.json")
            native_stream_json_hits += 1
        elif x_stream_obj is not None and stream_frame in native_stats:
            mapped = _build_native_stream_from_stats(x_stream_obj, native_stats[stream_frame])
            (fdir / "native_ui4_stream.json").write_text(
                json.dumps(mapped, indent=2), encoding="utf-8"
            )
            native_stream_jsonl_mapped += 1
        else:
            missing_native_streams += 1

        assembled += 1

    return {
        "assembled_frames": assembled,
        "source_frame_aligned": source_frame_aligned,
        "native_rgba_hits": native_rgba_hits,
        "split_fallback_hits": split_fallback_hits,
        "missing_xenos_streams": missing_streams,
        "native_stream_json_hits": native_stream_json_hits,
        "native_stream_jsonl_mapped": native_stream_jsonl_mapped,
        "missing_native_streams": missing_native_streams,
    }


def run_offline_self_test() -> int:
    """Verify compare=5 splitting, raw RGBA loading, and verify-ui4-multiframe integration."""
    with tempfile.TemporaryDirectory(prefix="ui4_runner_selftest_") as td:
        root = Path(td)
        run_dir = root / "run"
        dump_dir = root / "ui4_dump"
        oracle_dir = root / "native_ui4_oracle"
        paired_dir = root / "paired"
        run_dir.mkdir()
        oracle_dir.mkdir()

        # Synthesize 3 consecutive 2560x720 compare=5 PPMs where scenario tick (10, 12, 14)
        # differs from trigger_source_frame (100, 102, 104) logged in event_log.jsonl.
        captures = []
        jsonl_rows = []
        event_lines = []
        for idx in range(3):
            sim_tick = 10 + idx * 2
            src_frame = 100 + idx * 2
            cap_name = f"cap_{idx:02d}"
            ppm = run_dir / f"{cap_name}.ppm"
            arr = np.zeros((720, 2560, 3), dtype=np.uint8)
            arr[100:180, 100 + idx * 10 : 220 + idx * 10, :] = [240, 200, 50]
            arr[100:180, 1280 + 100 + idx * 10 : 1280 + 220 + idx * 10, :] = [240, 200, 50]
            Image.fromarray(arr, mode="RGB").save(ppm)
            captures.append({"file": str(ppm), "frame": sim_tick, "name": cap_name})
            event_lines.append(json.dumps({
                "event": "fh1.render_test.capture",
                "name": cap_name,
                "frame": str(sim_tick),
                "trigger_source_frame": str(src_frame),
            }))

            rgba = np.zeros((720, 1280, 4), dtype=np.uint8)
            rgba[100:180, 100 + idx * 10 : 220 + idx * 10, :] = [240, 200, 50, 255]
            (oracle_dir / f"native_ui4_frame_{src_frame:04d}.rgba").write_bytes(rgba.tobytes())

            f_dump = dump_dir / f"frame_{src_frame:04d}"
            f_dump.mkdir(parents=True)
            stream_obj = {"abi_version": 1, "frame_index": src_frame, "canvas": [1280, 720],
                          "unresolved_textures": 0, "draws": []}
            (f_dump / "xenos_ui4_stream.json").write_text(json.dumps(stream_obj), encoding="utf-8")
            if idx == 0:
                (oracle_dir / f"native_ui4_frame_{src_frame:04d}.json").write_text(
                    json.dumps(stream_obj), encoding="utf-8"
                )
            else:
                jsonl_rows.append(json.dumps({
                    "frame": src_frame, "width": 1280, "height": 720,
                    "ff_mesh_draws": 0, "text_draws": 0, "overlay_draws": 0,
                    "invalid_records": 0, "unresolved_textures": 0, "unresolved_fonts": 0,
                }))

        (oracle_dir / "native_ui4_stats.jsonl").write_text("\n".join(jsonl_rows) + "\n", encoding="utf-8")
        event_log = run_dir / "events.jsonl"
        event_log.write_text("\n".join(event_lines) + "\n", encoding="utf-8")

        stats = assemble_paired_frames(captures, dump_dir, oracle_dir, paired_dir, event_log)
        assert stats["assembled_frames"] == 3, stats
        assert stats["source_frame_aligned"] == 3, stats
        assert stats["split_fallback_hits"] == 3, stats
        assert stats["native_rgba_hits"] == 0, stats
        assert stats["missing_xenos_streams"] == 0, stats
        assert stats["native_stream_json_hits"] == 1, stats
        assert stats["native_stream_jsonl_mapped"] == 2, stats
        assert stats["missing_native_streams"] == 0, stats

        # Verify compare=5 RGB-over-black + straight-RGBA composite produces 1.0 Alpha IoU & PASS.
        rc_pair = subprocess.call([sys.executable, str(VERIFY_SCRIPT), "--capture-dir", str(paired_dir)])
        assert rc_pair == 0, f"paired compare=5 verify failed with rc={rc_pair}"

        # Negative control: unresolved_textures > 0 in native_ui4_stats.jsonl MUST produce
        # a failing L2 stream (zero silent pass-through).
        nc_x = {
            "abi_version": 1, "frame_index": 9, "canvas": [1280, 720],
            "unresolved_textures": 0,
            "draws": [{
                "opcode": "DRAW_FF_MESH",
                "stages": [{"tex": {"kind": 1, "vfs_path": "HUD/A.xds", "is_srgb": 1}}],
            }],
        }
        nc_n = _build_native_stream_from_stats(nc_x, {
            "frame": 9, "ff_mesh_draws": 1, "text_draws": 0, "overlay_draws": 0,
            "invalid_records": 0, "unresolved_textures": 1, "unresolved_fonts": 0,
        })
        assert nc_n["draws"][0]["stages"][0]["tex"]["kind"] == 0, nc_n
        assert nc_n["draws"][0]["stages"][0]["tex"]["vfs_path"] == "<UNRESOLVED_IN_NATIVE>", nc_n

    # Also execute the full verify-ui4-multiframe.py 7-case self-test & negative controls.
    rc = subprocess.call([sys.executable, str(VERIFY_SCRIPT), "--self-test", "--negative-control"])
    if rc == 0:
        print("run-ui4-multiframe-oracle offline self-test: ALL PASS")
    return rc


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--offline-self-test", action="store_true",
                    help="Run offline assembly + verify-ui4-multiframe self-test (no GPU)")
    ap.add_argument("--scenario", type=Path, help="Path to .fh1test capture scenario")
    ap.add_argument("--state-root", type=Path, help="Read-only pinned render seed")
    ap.add_argument("--out-dir", type=Path, help="Output directory")
    ap.add_argument("--build-directory", type=Path,
                    default=REPO_ROOT / "out" / "build" / "win-amd64-release")
    ap.add_argument("--compare-mode", type=int, default=5,
                    help="Native compare mode (default: 5 = HUD-inclusive lockstep)")
    args = ap.parse_args()

    if args.offline_self_test:
        return run_offline_self_test()

    if not args.scenario or not args.state_root or not args.out_dir:
        ap.error("--scenario, --state-root, and --out-dir are required without --offline-self-test")

    out_dir = args.out_dir.resolve()
    run_dir = out_dir / "run"
    dump_dir = out_dir / "ui4_dump"
    oracle_dir = out_dir / "native_ui4_oracle"
    paired_dir = out_dir / "paired_frames"
    for d in (out_dir, dump_dir, oracle_dir):
        d.mkdir(parents=True, exist_ok=True)

    env = os.environ.copy()
    env["SHIFT_UI4_ORACLE_DUMP_DIR"] = str(oracle_dir)

    cmd = [
        sys.executable,
        str(RENDER_TEST_SCRIPT),
        str(args.scenario.resolve()),
        "--state-root", str(args.state_root.resolve()),
        "--output", str(run_dir),
        "--build-directory", str(args.build_directory.resolve()),
        "--no-performance-gate",
        "--game-argument=--pinyon_shift_native_renderer=native",
        "--game-argument=--pinyon_shift_native_renderer_quality=4",
        f"--game-argument=--pinyon_shift_native_renderer_compare={args.compare_mode}",
        "--game-argument=--pinyon_shift_native_renderer_bypass_stage=4",
        "--game-argument=--anisotropic_override=-1",
        "--game-argument=--pinyon_shift_ui4_passive_capture=true",
        f"--game-argument=--pinyon_shift_ui4_dump_dir={dump_dir}",
    ]
    proc = subprocess.run(cmd, env=env, capture_output=True, text=True, check=False)
    if proc.returncode != 0:
        sys.stderr.write(proc.stderr)
        return proc.returncode

    result = json.loads(proc.stdout)
    ev_log = Path(result["event_log"]) if result.get("event_log") else None
    stats = assemble_paired_frames(result.get("captures", []), dump_dir, oracle_dir, paired_dir, ev_log)
    (out_dir / "assembly_summary.json").write_text(json.dumps(stats, indent=2), encoding="utf-8")

    vcmd = [
        sys.executable,
        str(VERIFY_SCRIPT),
        "--capture-dir", str(paired_dir),
        "--out-json", str(out_dir / "ui4_oracle_report.json"),
    ]
    return subprocess.call(vcmd)


if __name__ == "__main__":
    raise SystemExit(main())
