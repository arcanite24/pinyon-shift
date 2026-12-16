#!/usr/bin/env python3
"""Quantitative visual parity scorer & hitch profiler for Native ForzaTech vs Xenos.

Produces a single scalar `parity_loss` in [0.0, 1.0] (lower is better; 0.0 = identical)
alongside MS-SSIM, CIE Lab Delta-E, Sobel edge correlation, luminance/contrast bias,
sky/horizon/road band diagnostics, split-screen PNGs, and perceptual error heatmaps.

Usage (end-to-end automated capture + scoring):
  python tools/compare-native-renderer.py ^
    --scenario config/render-tests/fh1-modern-rendering-parked.fh1test ^
    --state-root .local/render-seeds/spva-open-road-seed ^
    --out-dir .local/native-parity

Usage (score two existing capture folders):
  python tools/compare-native-renderer.py ^
    --xenos-dir .local/run-xenos --native-dir .local/run-native --out-dir .local/native-parity
"""

from __future__ import annotations

import argparse
import csv
import glob
import json
import math
import os
import statistics
import subprocess
import sys
from pathlib import Path
from typing import Any

import numpy as np
from PIL import Image


def load_rgb_f32(path: Path) -> np.ndarray:
    return np.asarray(Image.open(path).convert("RGB"), dtype=np.float32)


def srgb_to_lab(rgb255: np.ndarray) -> np.ndarray:
    """Fast vectorized sRGB [0..255] -> CIE L*a*b* (D65)."""
    c = np.clip(rgb255 / 255.0, 0.0, 1.0)
    lin = np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)
    r, g, b = lin[..., 0], lin[..., 1], lin[..., 2]
    x = (r * 0.4124564 + g * 0.3575761 + b * 0.1804375) / 0.95047
    y = (r * 0.2126729 + g * 0.7151522 + b * 0.0721750) / 1.00000
    z = (r * 0.0193339 + g * 0.1191920 + b * 0.9503041) / 1.08883
    eps = 216.0 / 24389.0
    kap = 24389.0 / 27.0

    def f(t: np.ndarray) -> np.ndarray:
        return np.where(t > eps, np.cbrt(np.maximum(t, 0.0)), (kap * t + 16.0) / 116.0)

    fx, fy, fz = f(x), f(y), f(z)
    L = 116.0 * fy - 16.0
    a = 500.0 * (fx - fy)
    bb = 200.0 * (fy - fz)
    return np.stack([L, a, bb], axis=-1)


def box_blur_2d(img: np.ndarray, radius: int = 4) -> np.ndarray:
    """Separable O(N) box blur via cumulative sums for fast SSIM."""
    k = 2 * radius + 1
    p = np.pad(img, ((radius, radius), (radius, radius)), mode="edge")
    cs = np.cumsum(p, axis=0, dtype=np.float64)
    cs = np.vstack([np.zeros((1, cs.shape[1]), dtype=np.float64), cs])
    v = (cs[k:, :] - cs[:-k, :]) / k
    cs2 = np.cumsum(v, axis=1, dtype=np.float64)
    cs2 = np.hstack([np.zeros((cs2.shape[0], 1), dtype=np.float64), cs2])
    return ((cs2[:, k:] - cs2[:, :-k]) / k).astype(np.float32)


def ssim_single_scale(x: np.ndarray, y: np.ndarray) -> tuple[float, float]:
    """Returns (ssim, cs) over 2D luminance arrays in [0..255]."""
    c1 = (0.01 * 255.0) ** 2
    c2 = (0.03 * 255.0) ** 2
    mu_x = box_blur_2d(x, 4)
    mu_y = box_blur_2d(y, 4)
    mu_x2 = mu_x * mu_x
    mu_y2 = mu_y * mu_y
    mu_xy = mu_x * mu_y
    sig_x2 = np.maximum(box_blur_2d(x * x, 4) - mu_x2, 0.0)
    sig_y2 = np.maximum(box_blur_2d(y * y, 4) - mu_y2, 0.0)
    sig_xy = box_blur_2d(x * y, 4) - mu_xy
    lum = (2.0 * mu_xy + c1) / (mu_x2 + mu_y2 + c1)
    cs = (2.0 * sig_xy + c2) / (sig_x2 + sig_y2 + c2)
    return float(np.mean(lum * cs)), float(np.mean(np.clip(cs, 0.0, 1.0)))


def ms_ssim(y_ref: np.ndarray, y_test: np.ndarray) -> tuple[float, float]:
    """3-scale MS-SSIM + base-scale SSIM on luminance [0..255]."""
    weights = [0.25, 0.40, 0.35]
    a, b = y_ref, y_test
    base_ssim = 0.0
    prod = 1.0
    for idx, w in enumerate(weights):
        s, cs = ssim_single_scale(a, b)
        if idx == 0:
            base_ssim = s
        if idx == len(weights) - 1:
            prod *= max(s, 1e-6) ** w
        else:
            prod *= max(cs, 1e-6) ** w
            h, wd = (a.shape[0] // 2) * 2, (a.shape[1] // 2) * 2
            a = 0.25 * (a[0:h:2, 0:wd:2] + a[1:h:2, 0:wd:2] + a[0:h:2, 1:wd:2] + a[1:h:2, 1:wd:2])
            b = 0.25 * (b[0:h:2, 0:wd:2] + b[1:h:2, 0:wd:2] + b[0:h:2, 1:wd:2] + b[1:h:2, 1:wd:2])
    return float(np.clip(prod, 0.0, 1.0)), float(np.clip(base_ssim, 0.0, 1.0))


def sobel_edge_correlation(y_ref: np.ndarray, y_test: np.ndarray) -> float:
    """Normalized correlation of Sobel gradient magnitudes (geometry/camera alignment)."""
    def grad_mag(g: np.ndarray) -> np.ndarray:
        gx = (
            -g[:-2, :-2] + g[:-2, 2:]
            - 2.0 * g[1:-1, :-2] + 2.0 * g[1:-1, 2:]
            - g[2:, :-2] + g[2:, 2:]
        )
        gy = (
            -g[:-2, :-2] - 2.0 * g[:-2, 1:-1] - g[:-2, 2:]
            + g[2:, :-2] + 2.0 * g[2:, 1:-1] + g[2:, 2:]
        )
        return np.hypot(gx, gy)

    ga = grad_mag(y_ref)
    gb = grad_mag(y_test)
    ga -= np.mean(ga)
    gb -= np.mean(gb)
    denom = float(np.sqrt(np.sum(ga * ga) * np.sum(gb * gb)))
    if denom < 1e-6:
        return 1.0
    return float(np.clip(np.sum(ga * gb) / denom, 0.0, 1.0))


def make_heatmap_image(delta_e: np.ndarray, scale: float = 30.0) -> Image.Image:
    """False-color perceptual error heatmap: 0=navy, 15=yellow, 30+=red."""
    t = np.clip(delta_e / scale, 0.0, 1.0)
    r = np.clip(np.where(t < 0.5, t * 2.0, 1.0), 0.0, 1.0)
    g = np.clip(np.where(t < 0.5, 0.15 + t * 1.5, 0.90 - (t - 0.5) * 1.7), 0.0, 1.0)
    b = np.clip(np.where(t < 0.5, 0.45 * (1.0 - t * 2.0), 0.04), 0.0, 1.0)
    rgb = (np.stack([r, g, b], axis=-1) * 255.0).astype(np.uint8)
    return Image.fromarray(rgb, mode="RGB")


def save_split_and_side_by_side(ref: np.ndarray, test: np.ndarray, out_dir: Path, stem: str) -> None:
    h, w, _ = ref.shape
    mid = w // 2
    split = np.empty((h, w, 3), dtype=np.uint8)
    split[:, :mid, :] = ref[:, :mid, :].astype(np.uint8)
    split[:, mid:, :] = test[:, mid:, :].astype(np.uint8)
    split[:, max(0, mid - 1):min(w, mid + 2), :] = 245
    Image.fromarray(split, mode="RGB").save(out_dir / f"split_{stem}.png")

    sbs = np.concatenate([ref.astype(np.uint8), test.astype(np.uint8)], axis=1)
    Image.fromarray(sbs, mode="RGB").save(out_dir / f"side_by_side_{stem}.png")


def score_pair(ref: np.ndarray, test: np.ndarray, out_dir: Path | None, stem: str) -> dict[str, Any]:
    if ref.shape != test.shape:
        test_img = Image.fromarray(test.astype(np.uint8)).resize((ref.shape[1], ref.shape[0]), Image.BILINEAR)
        test = np.asarray(test_img, dtype=np.float32)

    diff = test - ref
    abs_diff = np.abs(diff)
    mae_rgb = float(np.mean(abs_diff))
    rmse_rgb = float(np.sqrt(np.mean(diff * diff)))
    psnr_db = float(20.0 * math.log10(255.0 / max(rmse_rgb, 1e-6)))

    y_ref = 0.2126 * ref[..., 0] + 0.7152 * ref[..., 1] + 0.0722 * ref[..., 2]
    y_test = 0.2126 * test[..., 0] + 0.7152 * test[..., 1] + 0.0722 * test[..., 2]

    msssim_val, ssim_val = ms_ssim(y_ref, y_test)
    edge_corr = sobel_edge_correlation(y_ref, y_test)

    lab_ref = srgb_to_lab(ref)
    lab_test = srgb_to_lab(test)
    delta_e_map = np.linalg.norm(lab_test - lab_ref, axis=-1)
    delta_e_mean = float(np.mean(delta_e_map))
    delta_e_p95 = float(np.percentile(delta_e_map, 95))

    luma_bias = float(np.mean(y_test) - np.mean(y_ref))
    contrast_ratio = float(np.std(y_test) / max(float(np.std(y_ref)), 1e-4))

    # Composite scalar objective to minimize: 0.0 = identical, 1.0 = worst.
    parity_loss = (
        0.35 * (1.0 - msssim_val)
        + 0.30 * min(1.0, delta_e_mean / 25.0)
        + 0.20 * (1.0 - edge_corr)
        + 0.15 * min(1.0, abs(luma_bias) / 64.0)
    )

    # Regional band breakdown (sky / horizon+car / road+shadows)
    h = ref.shape[0]
    b1, b2 = int(h * 0.30), int(h * 0.65)
    bands = {}
    for bname, s0, s1 in [("sky_top", 0, b1), ("horizon_mid", b1, b2), ("road_bot", b2, h)]:
        bands[bname] = {
            "delta_e": round(float(np.mean(delta_e_map[s0:s1, :])), 3),
            "mae_rgb": round(float(np.mean(abs_diff[s0:s1, :, :])), 3),
            "luma_bias": round(float(np.mean(y_test[s0:s1, :]) - np.mean(y_ref[s0:s1, :])), 3),
        }

    if out_dir is not None:
        save_split_and_side_by_side(ref, test, out_dir, stem)
        make_heatmap_image(delta_e_map).save(out_dir / f"heatmap_{stem}.png")

    return {
        "frame": stem,
        "parity_loss": round(float(parity_loss), 5),
        "ms_ssim": round(msssim_val, 5),
        "ssim": round(ssim_val, 5),
        "lab_delta_e": round(delta_e_mean, 3),
        "lab_delta_e_p95": round(delta_e_p95, 3),
        "edge_corr": round(edge_corr, 5),
        "mae_rgb": round(mae_rgb, 3),
        "rmse_rgb": round(rmse_rgb, 3),
        "psnr_db": round(psnr_db, 3),
        "luma_bias": round(luma_bias, 3),
        "contrast_ratio": round(contrast_ratio, 4),
        "bands": bands,
    }


def parse_hitch_stats(state_dir: Path) -> dict[str, Any] | None:
    csvs = sorted(glob.glob(str(state_dir / "logs" / "*.perf.csv")))
    if not csvs:
        return None
    rows = list(csv.DictReader(open(csvs[-1], encoding="utf-8", errors="ignore")))
    ft = [float(r["frame_time_us"]) / 1000.0 for r in rows if float(r.get("frame_time_us", 0)) > 0]
    if not ft:
        return None
    # Skip initial boot/load first 25% for steady-state hitch stats, but also report full max
    steady = ft[int(len(ft) * 0.35):]
    st_sorted = sorted(steady)
    hitches_35 = sum(1 for x in steady if x > 35.0)
    hitches_50 = sum(1 for x in steady if x > 50.0)
    return {
        "frames": len(ft),
        "steady_frames": len(steady),
        "median_ms": round(statistics.median(steady), 2),
        "p95_ms": round(st_sorted[int(len(st_sorted) * 0.95)], 2),
        "p99_ms": round(st_sorted[int(len(st_sorted) * 0.99)], 2),
        "max_steady_ms": round(max(steady), 2),
        "max_overall_ms": round(max(ft), 2),
        "hitches_over_35ms": hitches_35,
        "hitches_over_50ms": hitches_50,
    }


def run_capture(
    repo_root: Path,
    scenario: Path,
    state_root: Path,
    build_dir: Path,
    out_dir: Path,
    renderer: str,
    extra_args: list[str],
    timeout: int,
) -> None:
    cmd = [
        sys.executable,
        str(repo_root / "tools" / "run-fh1-render-test.py"),
        str(scenario),
        "--build-directory",
        str(build_dir),
        "--state-root",
        str(state_root),
        "--output",
        str(out_dir),
        "--timeout",
        str(timeout),
        f"--game-argument=--pinyon_shift_native_renderer={renderer}",
    ]
    for a in extra_args:
        cmd.append(f"--game-argument={a}")
    print(f"[compare] Running {renderer}: {out_dir}")
    res = subprocess.run(cmd, cwd=str(repo_root))
    if res.returncode != 0:
        raise SystemExit(f"Render test failed for {renderer} (exit {res.returncode})")


def collect_images(directory: Path) -> dict[str, Path]:
    found: dict[str, Path] = {}
    for ext in ("*.ppm", "*.png"):
        for p in sorted(directory.glob(ext)):
            found[p.stem] = p
    return found


def main() -> int:
    ap = argparse.ArgumentParser(description="Score Native ForzaTech vs Xenos visual parity & hitches.")
    ap.add_argument("--scenario", type=Path, help=".fh1test scenario to run on both renderers")
    ap.add_argument("--state-root", type=Path, help="Pinned render seed for --scenario")
    ap.add_argument("--build-directory", type=Path, default=Path("out/build/win-amd64-release"))
    ap.add_argument("--lockstep", action="store_true",
                    help="Single-run exact-frame lockstep capture (compare_mode=3, 2xW HUD-less Xenos|Native)")
    ap.add_argument("--lockstep-dir", type=Path,
                    help="Existing lockstep (2xW) capture directory to score without launching")
    ap.add_argument("--xenos-dir", type=Path, help="Existing Xenos capture directory")
    ap.add_argument("--native-dir", type=Path, help="Existing Native capture directory")
    ap.add_argument("--out-dir", type=Path, required=True, help="Output directory for report, splits & heatmaps")
    ap.add_argument("--baseline", type=Path, help="Optional previous parity_report.json to diff against")
    ap.add_argument("--extra-arg", action="append", default=[], help="Extra game argument for both runs")
    ap.add_argument("--native-arg", action="append", default=[], help="Extra game argument for native run only")
    ap.add_argument("--timeout", type=int, default=180)
    args = ap.parse_args()

    repo_root = Path(__file__).resolve().parent.parent
    args.out_dir.mkdir(parents=True, exist_ok=True)

    per_frame = []
    xenos_dir: Path | None = None
    native_dir: Path | None = None
    lockstep_dir: Path | None = None

    if args.lockstep_dir or (args.scenario and args.lockstep):
        if args.scenario:
            if not args.state_root:
                ap.error("--state-root is required when --scenario is set")
            lockstep_dir = args.out_dir / "lockstep_run"
            run_capture(
                repo_root,
                args.scenario,
                args.state_root,
                args.build_directory,
                lockstep_dir,
                "native",
                args.extra_arg + args.native_arg + ["--pinyon_shift_native_renderer_compare=3"],
                args.timeout,
            )
        else:
            lockstep_dir = args.lockstep_dir
        assert lockstep_dir is not None
        imgs = collect_images(lockstep_dir)
        if not imgs:
            raise SystemExit(f"No lockstep captures found in {lockstep_dir}")
        for stem in sorted(imgs.keys()):
            full = load_rgb_f32(imgs[stem])
            if full.shape[1] < 4 or (full.shape[1] % 2) != 0:
                raise SystemExit(f"Lockstep capture {imgs[stem]} width {full.shape[1]} is not even 2*W")
            half = full.shape[1] // 2
            m = score_pair(full[:, :half, :], full[:, half:, :], args.out_dir, stem)
            per_frame.append(m)
    elif args.scenario:
        if not args.state_root:
            ap.error("--state-root is required when --scenario is set")
        xenos_dir = args.out_dir / "xenos_run"
        native_dir = args.out_dir / "native_run"
        run_capture(repo_root, args.scenario, args.state_root, args.build_directory, xenos_dir, "xenos",
                    args.extra_arg, args.timeout)
        run_capture(repo_root, args.scenario, args.state_root, args.build_directory, native_dir, "native",
                    args.extra_arg + args.native_arg, args.timeout)
    else:
        if not args.xenos_dir or not args.native_dir:
            ap.error("Provide --scenario + --state-root, --lockstep-dir, or --xenos-dir + --native-dir")
        xenos_dir = args.xenos_dir
        native_dir = args.native_dir

    if not per_frame:
        assert xenos_dir is not None and native_dir is not None
        x_imgs = collect_images(xenos_dir)
        n_imgs = collect_images(native_dir)
        common = sorted(set(x_imgs.keys()) & set(n_imgs.keys()))
        if not common:
            raise SystemExit(f"No matching capture stems between {xenos_dir} and {native_dir}")
        for stem in common:
            m = score_pair(load_rgb_f32(x_imgs[stem]), load_rgb_f32(n_imgs[stem]), args.out_dir, stem)
            per_frame.append(m)

    agg = {
        "frame_count": len(per_frame),
        "parity_loss": round(statistics.mean(f["parity_loss"] for f in per_frame), 5),
        "ms_ssim": round(statistics.mean(f["ms_ssim"] for f in per_frame), 5),
        "ssim": round(statistics.mean(f["ssim"] for f in per_frame), 5),
        "lab_delta_e": round(statistics.mean(f["lab_delta_e"] for f in per_frame), 3),
        "edge_corr": round(statistics.mean(f["edge_corr"] for f in per_frame), 5),
        "mae_rgb": round(statistics.mean(f["mae_rgb"] for f in per_frame), 3),
        "psnr_db": round(statistics.mean(f["psnr_db"] for f in per_frame), 3),
        "luma_bias": round(statistics.mean(f["luma_bias"] for f in per_frame), 3),
        "contrast_ratio": round(statistics.mean(f["contrast_ratio"] for f in per_frame), 4),
    }

    report: dict[str, Any] = {
        "schema": "pinyon-shift.native-parity-report.v1",
        "mode": "lockstep" if lockstep_dir else "dual_run",
        "aggregate": agg,
        "frames": per_frame,
        "xenos_hitches": parse_hitch_stats(Path(str(xenos_dir) + ".state")) if xenos_dir else None,
        "native_hitches": parse_hitch_stats(Path(str(native_dir) + ".state")) if native_dir else None,
        "lockstep_hitches": parse_hitch_stats(Path(str(lockstep_dir) + ".state")) if lockstep_dir else None,
    }

    if args.baseline and args.baseline.exists():
        prev = json.loads(args.baseline.read_text(encoding="utf-8"))
        prev_loss = prev["aggregate"]["parity_loss"]
        delta = agg["parity_loss"] - prev_loss
        report["delta_vs_baseline"] = {
            "baseline_loss": prev_loss,
            "current_loss": agg["parity_loss"],
            "delta_loss": round(delta, 5),
            "improved": delta < 0.0,
        }

    report_path = args.out_dir / "parity_report.json"
    report_path.write_text(json.dumps(report, indent=2), encoding="utf-8")

    print("\n=== Native ForzaTech vs Xenos Visual Parity Report ===")
    print(f"{'Frame':18s} | {'Loss':>7s} | {'MS-SSIM':>7s} | {'dE Lab':>6s} | {'Edge':>6s} | {'MAE':>6s} | {'LumaB':>6s} | {'Sky dE':>6s} | {'Mid dE':>6s} | {'Road dE':>7s}")
    print("-" * 102)
    for f in per_frame:
        b = f["bands"]
        print(
            f"{f['frame']:18s} | {f['parity_loss']:7.4f} | {f['ms_ssim']:7.4f} | {f['lab_delta_e']:6.2f} | "
            f"{f['edge_corr']:6.4f} | {f['mae_rgb']:6.2f} | {f['luma_bias']:+6.1f} | "
            f"{b['sky_top']['delta_e']:6.2f} | {b['horizon_mid']['delta_e']:6.2f} | {b['road_bot']['delta_e']:7.2f}"
        )
    print("-" * 102)
    print(
        f"{'AGGREGATE':18s} | {agg['parity_loss']:7.4f} | {agg['ms_ssim']:7.4f} | {agg['lab_delta_e']:6.2f} | "
        f"{agg['edge_corr']:6.4f} | {agg['mae_rgb']:6.2f} | {agg['luma_bias']:+6.1f}"
    )
    if report["xenos_hitches"] and report["native_hitches"]:
        xh, nh = report["xenos_hitches"], report["native_hitches"]
        print(f"\nHitches (steady): Xenos  med={xh['median_ms']}ms p99={xh['p99_ms']}ms max={xh['max_steady_ms']}ms >35ms={xh['hitches_over_35ms']}")
        print(f"Hitches (steady): Native med={nh['median_ms']}ms p99={nh['p99_ms']}ms max={nh['max_steady_ms']}ms >35ms={nh['hitches_over_35ms']}")
    if "delta_vs_baseline" in report:
        d = report["delta_vs_baseline"]
        sign = "+" if d["delta_loss"] >= 0 else ""
        print(f"\nDelta vs baseline: {d['baseline_loss']:.5f} -> {d['current_loss']:.5f} ({sign}{d['delta_loss']:.5f})")
    print(f"\nWrote: {report_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
