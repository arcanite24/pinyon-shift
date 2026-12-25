#!/usr/bin/env python3
"""Quantitative visual, HUD, temporal & integrity parity scorer for Native ForzaTech vs Xenos (v2).

Produces a strictly monotonic, tail-aware, non-cancelling scalar `parity_loss` in [0.0, 1.0]
(0.0 = identical) alongside:
  - 5-scale Gaussian MS-SSIM + 64x64 tiled worst-5% SSIM (`p05_tile_ssim`)
  - Exact vectorized CIEDE2000 (`de00_mean`, `de00_p95`, `de00_p99`)
  - Sobel edge correlation + 2D FFT phase-correlation subpixel shift (`shift_dx_px`, `shift_dy_px`)
  - Non-cancelling 3-band tone/contrast error + white-clip / black-crush excess alarms
  - Auto-classified Top-4 96x96 hotspot crop montages (`hotspots_<stem>.png`)
  - Consecutive-frame burst temporal flicker & firefly spike scorer (`burst_*_f*`)
  - Masked Stage 4 HUD lockstep scorer (`--hud-lockstep`, `compare_mode=5`, 5 quadrants + HUD IoU)
  - Hard anti-gaming & runtime integrity audit (DLL load, ABI mismatch, black/identical frames, stalls)

Usage (3D lockstep, compare_mode=3):
  python tools/compare-native-renderer.py --lockstep \
    --scenario config/render-tests/parity/suite_01_freeroam_cameras.fh1test \
    --state-root .local/render-seed-quarantine/appdata-2026-09-27-cpu-capture-20260928 \
    --out-dir .local/parity-v2/suite_01

Usage (Stage 4 HUD lockstep, compare_mode=5):
  python tools/compare-native-renderer.py --hud-lockstep \
    --scenario config/render-tests/parity/suite_05_stage4_hud.fh1test \
    --state-root .local/render-seed-quarantine/appdata-2026-09-27-cpu-capture-20260928 \
    --out-dir .local/parity-v2/suite_05

Usage (unit self-test):
  python tools/compare-native-renderer.py --self-test
"""

from __future__ import annotations

import argparse
import csv
import glob
import json
import math
import re
import statistics
import subprocess
import sys
from collections import defaultdict
from pathlib import Path
from typing import Any

import numpy as np
from PIL import Image, ImageDraw


# ---------------------------------------------------------------------------
# Color space & exact CIEDE2000 (vectorized ISO/CIE 11664-6:2014)
# ---------------------------------------------------------------------------

def load_rgb_f32(path: Path) -> np.ndarray:
    return np.asarray(Image.open(path).convert("RGB"), dtype=np.float32)


def srgb_to_lab(rgb255: np.ndarray) -> np.ndarray:
    """Vectorized sRGB [0..255] -> CIE L*a*b* (D65) in float64 precision."""
    c = np.clip(rgb255.astype(np.float64) / 255.0, 0.0, 1.0)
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


def ciede2000_map(lab1: np.ndarray, lab2: np.ndarray) -> np.ndarray:
    """Vectorized exact CIEDE2000 perceptual color difference map (H, W) float32."""
    L1, a1, b1 = lab1[..., 0], lab1[..., 1], lab1[..., 2]
    L2, a2, b2 = lab2[..., 0], lab2[..., 1], lab2[..., 2]

    C1 = np.hypot(a1, b1)
    C2 = np.hypot(a2, b2)
    C_bar = 0.5 * (C1 + C2)
    C_bar7 = C_bar ** 7
    G = 0.5 * (1.0 - np.sqrt(C_bar7 / (C_bar7 + 25.0 ** 7)))

    a1p = (1.0 + G) * a1
    a2p = (1.0 + G) * a2
    C1p = np.hypot(a1p, b1)
    C2p = np.hypot(a2p, b2)

    h1p = np.degrees(np.arctan2(b1, a1p)) % 360.0
    h2p = np.degrees(np.arctan2(b2, a2p)) % 360.0

    dLp = L2 - L1
    dCp = C2p - C1p

    c_prod = C1p * C2p
    dh_raw = h2p - h1p
    dhp = np.where(
        c_prod == 0.0,
        0.0,
        np.where(
            np.abs(dh_raw) <= 180.0,
            dh_raw,
            np.where(dh_raw > 180.0, dh_raw - 360.0, dh_raw + 360.0),
        ),
    )
    dHp = 2.0 * np.sqrt(np.maximum(c_prod, 0.0)) * np.sin(np.radians(0.5 * dhp))

    L_bar_p = 0.5 * (L1 + L2)
    C_bar_p = 0.5 * (C1p + C2p)

    h_sum = h1p + h2p
    h_diff = np.abs(h1p - h2p)
    h_bar_p = np.where(
        c_prod == 0.0,
        h_sum,
        np.where(
            h_diff <= 180.0,
            0.5 * h_sum,
            np.where(h_sum < 360.0, 0.5 * (h_sum + 360.0), 0.5 * (h_sum - 360.0)),
        ),
    )

    T = (
        1.0
        - 0.17 * np.cos(np.radians(h_bar_p - 30.0))
        + 0.24 * np.cos(np.radians(2.0 * h_bar_p))
        + 0.32 * np.cos(np.radians(3.0 * h_bar_p + 6.0))
        - 0.20 * np.cos(np.radians(4.0 * h_bar_p - 63.0))
    )

    d_theta = 30.0 * np.exp(-(((h_bar_p - 275.0) / 25.0) ** 2))
    C_bar_p7 = C_bar_p ** 7
    RC = 2.0 * np.sqrt(C_bar_p7 / (C_bar_p7 + 25.0 ** 7))
    L_term = (L_bar_p - 50.0) ** 2
    SL = 1.0 + (0.015 * L_term) / np.sqrt(20.0 + L_term)
    SC = 1.0 + 0.045 * C_bar_p
    SH = 1.0 + 0.015 * C_bar_p * T
    RT = -np.sin(np.radians(2.0 * d_theta)) * RC

    term_L = dLp / SL
    term_C = dCp / SC
    term_H = dHp / SH
    de00_sq = term_L * term_L + term_C * term_C + term_H * term_H + RT * term_C * term_H
    return np.sqrt(np.maximum(de00_sq, 0.0)).astype(np.float32)


# ---------------------------------------------------------------------------
# 5-scale Gaussian MS-SSIM, 64x64 tiled worst-case SSIM, Sobel & Phase Shift
# ---------------------------------------------------------------------------

def _gaussian_kernel_1d(radius: int = 5, sigma: float = 1.5) -> np.ndarray:
    xs = np.arange(-radius, radius + 1, dtype=np.float64)
    k = np.exp(-0.5 * (xs / sigma) ** 2)
    return k / np.sum(k)


_GAUSS11 = _gaussian_kernel_1d(5, 1.5)


def gaussian_blur_2d(img: np.ndarray) -> np.ndarray:
    """Separable 11x11 Gaussian filter (sigma=1.5) matching Wang et al. MS-SSIM."""
    k = _GAUSS11
    r = len(k) // 2
    p = np.pad(img.astype(np.float64), ((r, r), (0, 0)), mode="edge")
    # Vectorized 1D convolution along axis 0 then axis 1.
    v = np.zeros_like(img, dtype=np.float64)
    h = img.shape[0]
    for i, w in enumerate(k):
        v += w * p[i : i + h, :]
    p2 = np.pad(v, ((0, 0), (r, r)), mode="edge")
    out = np.zeros_like(img, dtype=np.float64)
    wd = img.shape[1]
    for i, w in enumerate(k):
        out += w * p2[:, i : i + wd]
    return out.astype(np.float32)


def ssim_maps(x: np.ndarray, y: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """Returns per-pixel (ssim_map, cs_map) over 2D luminance arrays in [0..255]."""
    c1 = (0.01 * 255.0) ** 2
    c2 = (0.03 * 255.0) ** 2
    mu_x = gaussian_blur_2d(x)
    mu_y = gaussian_blur_2d(y)
    mu_x2 = mu_x * mu_x
    mu_y2 = mu_y * mu_y
    mu_xy = mu_x * mu_y
    sig_x2 = np.maximum(gaussian_blur_2d(x * x) - mu_x2, 0.0)
    sig_y2 = np.maximum(gaussian_blur_2d(y * y) - mu_y2, 0.0)
    sig_xy = gaussian_blur_2d(x * y) - mu_xy
    lum = (2.0 * mu_xy + c1) / (mu_x2 + mu_y2 + c1)
    cs = (2.0 * sig_xy + c2) / (sig_x2 + sig_y2 + c2)
    return (lum * cs).astype(np.float32), np.clip(cs, 0.0, 1.0).astype(np.float32)


def ms_ssim_5scale(y_ref: np.ndarray, y_test: np.ndarray) -> tuple[float, float, np.ndarray]:
    """5-scale Gaussian MS-SSIM + base SSIM + base SSIM map."""
    weights = [0.0448, 0.2856, 0.3001, 0.2363, 0.1333]
    a, b = y_ref, y_test
    base_map: np.ndarray | None = None
    base_ssim = 0.0
    prod = 1.0
    used_w = 0.0
    for idx, w in enumerate(weights):
        if a.shape[0] < 16 or a.shape[1] < 16:
            break
        s_map, cs_map = ssim_maps(a, b)
        s = float(np.mean(s_map))
        cs = float(np.mean(cs_map))
        if idx == 0:
            base_map = s_map
            base_ssim = s
        is_last = (idx == len(weights) - 1) or (a.shape[0] < 32) or (a.shape[1] < 32)
        if is_last:
            rem_w = sum(weights[idx:])
            prod *= max(s, 1e-6) ** rem_w
            used_w += rem_w
            break
        prod *= max(cs, 1e-6) ** w
        used_w += w
        h, wd = (a.shape[0] // 2) * 2, (a.shape[1] // 2) * 2
        a = 0.25 * (a[0:h:2, 0:wd:2] + a[1:h:2, 0:wd:2] + a[0:h:2, 1:wd:2] + a[1:h:2, 1:wd:2])
        b = 0.25 * (b[0:h:2, 0:wd:2] + b[1:h:2, 0:wd:2] + b[0:h:2, 1:wd:2] + b[1:h:2, 1:wd:2])
    assert base_map is not None
    return float(np.clip(prod, 0.0, 1.0)), float(np.clip(base_ssim, 0.0, 1.0)), base_map


def grad_magnitude(g: np.ndarray) -> np.ndarray:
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


def sobel_edge_correlation(y_ref: np.ndarray, y_test: np.ndarray) -> tuple[float, np.ndarray, np.ndarray]:
    ga = grad_magnitude(y_ref)
    gb = grad_magnitude(y_test)
    ga0 = ga - np.mean(ga)
    gb0 = gb - np.mean(gb)
    denom = float(np.sqrt(np.sum(ga0 * ga0) * np.sum(gb0 * gb0)))
    corr = 1.0 if denom < 1e-6 else float(np.clip(np.sum(ga0 * gb0) / denom, 0.0, 1.0))
    return corr, ga, gb


def phase_correlation_shift(y_ref: np.ndarray, y_test: np.ndarray) -> tuple[float, float, float]:
    """2D FFT phase correlation with parabolic subpixel peak -> (dx_px, dy_px, peak_conf)."""
    h, w = y_ref.shape
    if h < 32 or w < 32:
        return 0.0, 0.0, 0.0
    # Downsample 2x for speed on 4K inputs while preserving 0.2 px accuracy.
    scale = 1.0
    a, b = y_ref.astype(np.float64), y_test.astype(np.float64)
    if w > 1400:
        a = a[::2, ::2]
        b = b[::2, ::2]
        scale = 2.0
    ah, aw = a.shape
    wy = np.hanning(ah)[:, None]
    wx = np.hanning(aw)[None, :]
    win = wy * wx
    fa = np.fft.rfft2((a - np.mean(a)) * win)
    fb = np.fft.rfft2((b - np.mean(b)) * win)
    cross = fb * np.conj(fa)
    denom = np.abs(cross)
    cps = cross / np.maximum(denom, 1e-9)
    corr = np.fft.irfft2(cps, s=(ah, aw))
    max_idx = int(np.argmax(corr))
    py, px = divmod(max_idx, aw)
    peak = float(corr[py, px])

    def subpix(arr: np.ndarray, idx: int, n: int) -> float:
        c0 = float(arr[(idx - 1) % n])
        c1 = float(arr[idx])
        c2 = float(arr[(idx + 1) % n])
        d = c0 - 2.0 * c1 + c2
        if abs(d) < 1e-12:
            return 0.0
        return float(np.clip(0.5 * (c0 - c2) / d, -0.5, 0.5))

    dy = (py if py <= ah // 2 else py - ah) + subpix(corr[:, px], py, ah)
    dx = (px if px <= aw // 2 else px - aw) + subpix(corr[py, :], px, aw)
    return float(np.clip(dx * scale, -48.0, 48.0)), float(np.clip(dy * scale, -48.0, 48.0)), round(peak, 4)


# ---------------------------------------------------------------------------
# Tiled worst-case stats & automatic root-cause hotspot extractor + montage
# ---------------------------------------------------------------------------

def tiled_ssim_stats(ssim_map: np.ndarray, de00_map: np.ndarray, tile: int = 64) -> dict[str, Any]:
    h, w = ssim_map.shape
    th = max(1, h // tile)
    tw = max(1, w // tile)
    hh, ww = th * tile, tw * tile
    s_tiles = ssim_map[:hh, :ww].reshape(th, tile, tw, tile).mean(axis=(1, 3))
    d_tiles = de00_map[:hh, :ww].reshape(th, tile, tw, tile).mean(axis=(1, 3))
    flat_s = s_tiles.ravel()
    flat_d = d_tiles.ravel()
    worst_i = int(np.argmin(flat_s))
    wy, wx = divmod(worst_i, tw)
    return {
        "p05_tile_ssim": float(np.clip(np.percentile(flat_s, 5), 0.0, 1.0)),
        "worst_tile_ssim": float(np.clip(flat_s[worst_i], 0.0, 1.0)),
        "worst_tile_xy": [int(wx * tile), int(wy * tile)],
        "p95_tile_de00": float(np.percentile(flat_d, 95)),
        "worst_tile_de00": float(np.max(flat_d)),
    }


def classify_hotspot_tile(
    ref_t: np.ndarray,
    test_t: np.ndarray,
    ga_t: np.ndarray,
    gb_t: np.ndarray,
    shift_mag: float,
) -> str:
    ref_y = 0.2126 * ref_t[..., 0] + 0.7152 * ref_t[..., 1] + 0.0722 * ref_t[..., 2]
    test_y = 0.2126 * test_t[..., 0] + 0.7152 * test_t[..., 1] + 0.0722 * test_t[..., 2]
    ref_white = float(np.mean((ref_t[..., 0] >= 250) & (ref_t[..., 1] >= 250) & (ref_t[..., 2] >= 250)))
    test_white = float(np.mean((test_t[..., 0] >= 250) & (test_t[..., 1] >= 250) & (test_t[..., 2] >= 250)))
    luma_delta = float(np.mean(test_y) - np.mean(ref_y))
    ea = float(np.mean(ga_t)) + 1e-3
    eb = float(np.mean(gb_t)) + 1e-3

    if test_white - ref_white >= 0.22 and luma_delta > 20.0:
        return "WHITE_CLIP_WALL"
    if luma_delta <= -32.0 and float(np.mean(test_y)) < 55.0:
        return "BLACK_CRUSH_OR_MISSING_EMISSIVE"
    if ea > 2.0 * eb and ea > 18.0:
        return "MISSING_GEOMETRY_OR_PROP"
    if eb > 2.0 * ea and eb > 18.0:
        return "EXTRA_OR_EXPLODED_GEOMETRY"
    if shift_mag >= 3.0 and abs(ea - eb) / max(ea, eb) < 0.35:
        return "SUBPIXEL_OR_CAMERA_SHIFT"
    return "COLOR_OR_TEXTURE_MISMATCH"


def extract_hotspots(
    ref: np.ndarray,
    test: np.ndarray,
    de00_map: np.ndarray,
    ssim_map: np.ndarray,
    ga: np.ndarray,
    gb: np.ndarray,
    shift_mag: float,
    tile: int = 96,
    stride: int = 32,
    top_k: int = 4,
) -> list[dict[str, Any]]:
    h, w, _ = ref.shape
    if h < tile or w < tile:
        return []
    # Pad gradient maps back to (H, W) for indexing.
    ga_p = np.pad(ga, ((1, 1), (1, 1)), mode="edge")
    gb_p = np.pad(gb, ((1, 1), (1, 1)), mode="edge")

    cands: list[tuple[float, int, int, float, float]] = []
    for y in range(0, h - tile + 1, stride):
        for x in range(0, w - tile + 1, stride):
            d_mean = float(np.mean(de00_map[y : y + tile, x : x + tile]))
            s_mean = float(np.clip(np.mean(ssim_map[y : y + tile, x : x + tile]), 0.0, 1.0))
            severity = d_mean * (0.5 + (1.0 - s_mean))
            cands.append((severity, x, y, d_mean, s_mean))
    cands.sort(key=lambda t: t[0], reverse=True)

    picked: list[dict[str, Any]] = []
    for sev, x, y, d_mean, s_mean in cands:
        if any(abs(x - p["x"]) < tile and abs(y - p["y"]) < tile for p in picked):
            continue
        tag = classify_hotspot_tile(
            ref[y : y + tile, x : x + tile],
            test[y : y + tile, x : x + tile],
            ga_p[y : y + tile, x : x + tile],
            gb_p[y : y + tile, x : x + tile],
            shift_mag,
        )
        picked.append(
            {
                "rank": len(picked) + 1,
                "x": x,
                "y": y,
                "size": tile,
                "severity": round(sev, 3),
                "de00_mean": round(d_mean, 3),
                "ssim_mean": round(s_mean, 4),
                "defect_class": tag,
            }
        )
        if len(picked) >= top_k:
            break
    return picked


def make_heatmap_rgb(delta_e: np.ndarray, scale: float = 30.0) -> np.ndarray:
    t = np.clip(delta_e / scale, 0.0, 1.0)
    r = np.clip(np.where(t < 0.5, t * 2.0, 1.0), 0.0, 1.0)
    g = np.clip(np.where(t < 0.5, 0.15 + t * 1.5, 0.90 - (t - 0.5) * 1.7), 0.0, 1.0)
    b = np.clip(np.where(t < 0.5, 0.45 * (1.0 - t * 2.0), 0.04), 0.0, 1.0)
    return (np.stack([r, g, b], axis=-1) * 255.0).astype(np.uint8)


def save_hotspots_montage(
    ref: np.ndarray,
    test: np.ndarray,
    de00_map: np.ndarray,
    hotspots: list[dict[str, Any]],
    out_path: Path,
) -> None:
    if not hotspots:
        return
    tile = int(hotspots[0]["size"])
    zoom = 2
    cell = tile * zoom
    hdr = 22
    pad = 8
    rows = len(hotspots)
    canvas_w = pad * 4 + cell * 3
    canvas_h = pad + rows * (hdr + cell + pad)
    canvas = Image.new("RGB", (canvas_w, canvas_h), (18, 20, 26))
    draw = ImageDraw.Draw(canvas)
    heat = make_heatmap_rgb(de00_map, 30.0)

    for idx, hs in enumerate(hotspots):
        x, y = int(hs["x"]), int(hs["y"])
        top = pad + idx * (hdr + cell + pad)
        label = (
            f"#{hs['rank']} ({x},{y}) {hs['defect_class']}  "
            f"dE00={hs['de00_mean']:.1f}  SSIM={hs['ssim_mean']:.3f}  [Xenos | Native | dE00]"
        )
        draw.text((pad, top + 3), label, fill=(235, 240, 248))
        crops = [
            ref[y : y + tile, x : x + tile].astype(np.uint8),
            test[y : y + tile, x : x + tile].astype(np.uint8),
            heat[y : y + tile, x : x + tile],
        ]
        for ci, crop in enumerate(crops):
            im = Image.fromarray(crop, mode="RGB").resize((cell, cell), Image.NEAREST)
            canvas.paste(im, (pad + ci * (cell + pad), top + hdr))
    canvas.save(out_path)


def save_split_and_side_by_side(ref: np.ndarray, test: np.ndarray, out_dir: Path, stem: str) -> None:
    h, w, _ = ref.shape
    mid = w // 2
    split = np.empty((h, w, 3), dtype=np.uint8)
    split[:, :mid, :] = ref[:, :mid, :].astype(np.uint8)
    split[:, mid:, :] = test[:, mid:, :].astype(np.uint8)
    split[:, max(0, mid - 1) : min(w, mid + 2), :] = 245
    Image.fromarray(split, mode="RGB").save(out_dir / f"split_{stem}.png")

    sbs = np.concatenate([ref.astype(np.uint8), test.astype(np.uint8)], axis=1)
    Image.fromarray(sbs, mode="RGB").save(out_dir / f"side_by_side_{stem}.png")


# ---------------------------------------------------------------------------
# 3D Scene Pair Scorer (v2)
# ---------------------------------------------------------------------------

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

    msssim_val, ssim_val, ssim_map = ms_ssim_5scale(y_ref, y_test)
    edge_corr, ga, gb = sobel_edge_correlation(y_ref, y_test)
    shift_dx, shift_dy, shift_peak = phase_correlation_shift(y_ref, y_test)
    shift_mag = math.hypot(shift_dx, shift_dy)

    lab_ref = srgb_to_lab(ref)
    lab_test = srgb_to_lab(test)
    de76_mean = float(np.mean(np.linalg.norm(lab_test - lab_ref, axis=-1)))
    de00_map = ciede2000_map(lab_ref, lab_test)
    de00_mean = float(np.mean(de00_map))
    de00_p95 = float(np.percentile(de00_map, 95))
    de00_p99 = float(np.percentile(de00_map, 99))

    tiles = tiled_ssim_stats(ssim_map, de00_map, tile=64)
    p05_tile_ssim = tiles["p05_tile_ssim"]

    luma_bias = float(np.mean(y_test) - np.mean(y_ref))
    contrast_ratio = float(np.std(y_test) / max(float(np.std(y_ref)), 1e-4))
    contrast_err = abs(math.log(max(0.25, min(4.0, contrast_ratio))))

    ref_white_pct = float(np.mean((ref[..., 0] >= 252) & (ref[..., 1] >= 252) & (ref[..., 2] >= 252)))
    test_white_pct = float(np.mean((test[..., 0] >= 252) & (test[..., 1] >= 252) & (test[..., 2] >= 252)))
    ref_black_pct = float(np.mean((ref[..., 0] <= 3) & (ref[..., 1] <= 3) & (ref[..., 2] <= 3)))
    test_black_pct = float(np.mean((test[..., 0] <= 3) & (test[..., 1] <= 3) & (test[..., 2] <= 3)))
    clip_white_excess = max(0.0, test_white_pct - ref_white_pct)
    clip_black_excess = max(0.0, test_black_pct - ref_black_pct)

    # Regional band breakdown (non-cancelling absolute bias!)
    h = ref.shape[0]
    b1, b2 = int(h * 0.30), int(h * 0.65)
    bands: dict[str, dict[str, float]] = {}
    band_abs_lumas: list[float] = []
    for bname, s0, s1 in [("sky_top", 0, b1), ("horizon_mid", b1, b2), ("road_bot", b2, h)]:
        b_luma = float(np.mean(y_test[s0:s1, :]) - np.mean(y_ref[s0:s1, :]))
        band_abs_lumas.append(abs(b_luma))
        bands[bname] = {
            "de00": round(float(np.mean(de00_map[s0:s1, :])), 3),
            "de00_p95": round(float(np.percentile(de00_map[s0:s1, :], 95)), 3),
            "mae_rgb": round(float(np.mean(abs_diff[s0:s1, :, :])), 3),
            "luma_bias": round(b_luma, 3),
        }
    band_abs_luma_mean = float(statistics.mean(band_abs_lumas))

    # Smooth, strictly monotonic, tail-aware, non-cancelling v2 objective in [0.0, 1.0].
    t_msssim = 1.0 - msssim_val
    t_tile = 1.0 - p05_tile_ssim
    t_de00 = de00_mean / (de00_mean + 18.0)
    t_de00_tail = de00_p95 / (de00_p95 + 35.0)
    t_edge = 1.0 - edge_corr
    t_tone = (band_abs_luma_mean / (band_abs_luma_mean + 32.0)) * 0.65 + (contrast_err / (contrast_err + 0.45)) * 0.35
    clip_sum = clip_white_excess + clip_black_excess
    t_clip = clip_sum / (clip_sum + 0.08)

    parity_loss_v2 = (
        0.24 * t_msssim
        + 0.16 * t_tile
        + 0.20 * t_de00
        + 0.14 * t_de00_tail
        + 0.12 * t_edge
        + 0.08 * t_tone
        + 0.06 * t_clip
    )

    legacy_loss_v1 = (
        0.35 * (1.0 - msssim_val)
        + 0.30 * min(1.0, de76_mean / 25.0)
        + 0.20 * (1.0 - edge_corr)
        + 0.15 * min(1.0, abs(luma_bias) / 64.0)
    )

    hotspots = extract_hotspots(ref, test, de00_map, ssim_map, ga, gb, shift_mag)

    if out_dir is not None:
        save_split_and_side_by_side(ref, test, out_dir, stem)
        Image.fromarray(make_heatmap_rgb(de00_map, 30.0), mode="RGB").save(out_dir / f"heatmap_{stem}.png")
        save_hotspots_montage(ref, test, de00_map, hotspots, out_dir / f"hotspots_{stem}.png")

    return {
        "frame": stem,
        "parity_loss": round(float(parity_loss_v2), 5),
        "legacy_loss_v1": round(float(legacy_loss_v1), 5),
        "ms_ssim": round(msssim_val, 5),
        "ssim": round(ssim_val, 5),
        "p05_tile_ssim": round(p05_tile_ssim, 5),
        "worst_tile_ssim": round(tiles["worst_tile_ssim"], 5),
        "worst_tile_xy": tiles["worst_tile_xy"],
        "de00_mean": round(de00_mean, 3),
        "de00_p95": round(de00_p95, 3),
        "de00_p99": round(de00_p99, 3),
        "lab_delta_e": round(de76_mean, 3),
        "edge_corr": round(edge_corr, 5),
        "shift_dx_px": round(shift_dx, 2),
        "shift_dy_px": round(shift_dy, 2),
        "shift_peak": shift_peak,
        "mae_rgb": round(mae_rgb, 3),
        "rmse_rgb": round(rmse_rgb, 3),
        "psnr_db": round(psnr_db, 3),
        "luma_bias": round(luma_bias, 3),
        "band_abs_luma_mean": round(band_abs_luma_mean, 3),
        "contrast_ratio": round(contrast_ratio, 4),
        "native_mean_luma": round(float(np.mean(y_test)), 3),
        "xenos_mean_luma": round(float(np.mean(y_ref)), 3),
        "clip_white_excess": round(clip_white_excess, 5),
        "clip_black_excess": round(clip_black_excess, 5),
        "terms": {
            "msssim": round(t_msssim, 4),
            "tile_p05": round(t_tile, 4),
            "de00": round(t_de00, 4),
            "de00_tail": round(t_de00_tail, 4),
            "edge": round(t_edge, 4),
            "tone": round(t_tone, 4),
            "clip": round(t_clip, 4),
        },
        "bands": bands,
        "hotspots": hotspots,
    }


# ---------------------------------------------------------------------------
# Stage 4 Masked HUD Lockstep Scorer (compare_mode=5)
# ---------------------------------------------------------------------------

def _dilate_mask(mask: np.ndarray, radius: int = 4) -> np.ndarray:
    m = mask.astype(np.uint8)
    k = 2 * radius + 1
    p = np.pad(m, ((radius, radius), (radius, radius)), mode="constant", constant_values=0)
    cs = np.cumsum(p, axis=0)
    cs = np.vstack([np.zeros((1, cs.shape[1]), dtype=cs.dtype), cs])
    v = (cs[k:, :] - cs[:-k, :]) > 0
    cs2 = np.cumsum(v.astype(np.uint8), axis=1)
    cs2 = np.hstack([np.zeros((cs2.shape[0], 1), dtype=cs2.dtype), cs2])
    return (cs2[:, k:] - cs2[:, :-k]) > 0


def score_hud_pair(ref: np.ndarray, test: np.ndarray, out_dir: Path | None, stem: str) -> dict[str, Any]:
    """Scores exact-frame isolated HUD layers (Xenos hud_trans_view vs Native Stage 4 HUD on black).

    Evaluates strictly over active HUD regions so 90%+ empty black background cannot inflate scores.
    """
    if ref.shape != test.shape:
        test_img = Image.fromarray(test.astype(np.uint8)).resize((ref.shape[1], ref.shape[0]), Image.BILINEAR)
        test = np.asarray(test_img, dtype=np.float32)

    y_ref = 0.2126 * ref[..., 0] + 0.7152 * ref[..., 1] + 0.0722 * ref[..., 2]
    y_test = 0.2126 * test[..., 0] + 0.7152 * test[..., 1] + 0.0722 * test[..., 2]

    m_ref = np.max(ref, axis=-1) > 10.0
    m_test = np.max(test, axis=-1) > 10.0
    inter = int(np.sum(m_ref & m_test))
    union_raw = int(np.sum(m_ref | m_test))
    ref_px = int(np.sum(m_ref))
    test_px = int(np.sum(m_test))

    hud_iou = 1.0 if union_raw == 0 else float(inter / union_raw)
    hud_recall = 1.0 if ref_px == 0 else float(inter / ref_px)
    hud_precision = 1.0 if test_px == 0 else float(inter / test_px)

    eval_mask = _dilate_mask(m_ref | m_test, radius=4)
    lab_ref = srgb_to_lab(ref)
    lab_test = srgb_to_lab(test)
    de00_map = ciede2000_map(lab_ref, lab_test)
    ssim_map, _ = ssim_maps(y_ref, y_test)

    if int(np.sum(eval_mask)) > 0:
        de00_masked = float(np.mean(de00_map[eval_mask]))
        de00_p95_masked = float(np.percentile(de00_map[eval_mask], 95))
        ssim_masked = float(np.clip(np.mean(ssim_map[eval_mask]), 0.0, 1.0))
        mae_masked = float(np.mean(np.abs(test - ref)[eval_mask]))
    else:
        de00_masked = 0.0
        de00_p95_masked = 0.0
        ssim_masked = 1.0
        mae_masked = 0.0

    # Per-quadrant breakdown (matches FH1 947_HUD layout)
    h, w, _ = ref.shape
    hy, hx = h // 2, w // 2
    quads_spec = [
        ("bottom_left_minimap", (hy, h, 0, int(w * 0.38))),
        ("bottom_right_speedo", (hy, h, int(w * 0.62), w)),
        ("top_left_race", (0, hy, 0, hx)),
        ("top_right_status", (0, hy, hx, w)),
        ("center_prompt", (int(h * 0.20), int(h * 0.78), int(w * 0.25), int(w * 0.75))),
    ]
    quadrants: dict[str, dict[str, Any]] = {}
    for qname, (y0, y1, x0, x1) in quads_spec:
        qr = m_ref[y0:y1, x0:x1]
        qt = m_test[y0:y1, x0:x1]
        qu = int(np.sum(qr | qt))
        qi = int(np.sum(qr & qt))
        qmask = eval_mask[y0:y1, x0:x1]
        q_de = float(np.mean(de00_map[y0:y1, x0:x1][qmask])) if int(np.sum(qmask)) > 0 else 0.0
        q_ss = float(np.clip(np.mean(ssim_map[y0:y1, x0:x1][qmask]), 0.0, 1.0)) if int(np.sum(qmask)) > 0 else 1.0
        q_iou = 1.0 if qu == 0 else float(qi / qu)
        quadrants[qname] = {
            "active_px_xenos": int(np.sum(qr)),
            "active_px_native": int(np.sum(qt)),
            "iou": round(q_iou, 4),
            "de00_masked": round(q_de, 3),
            "ssim_masked": round(q_ss, 4),
        }

    t_iou = 1.0 - hud_iou
    t_ssim = 1.0 - ssim_masked
    t_de00 = de00_masked / (de00_masked + 22.0)
    t_recall = 1.0 - hud_recall
    hud_loss = 0.35 * t_iou + 0.25 * t_ssim + 0.25 * t_de00 + 0.15 * t_recall

    if out_dir is not None:
        save_split_and_side_by_side(ref, test, out_dir, stem)
        Image.fromarray(make_heatmap_rgb(de00_map, 30.0), mode="RGB").save(out_dir / f"heatmap_{stem}.png")

    return {
        "frame": stem,
        "mode": "hud_lockstep",
        "parity_loss": round(float(hud_loss), 5),
        "hud_iou": round(hud_iou, 4),
        "hud_recall": round(hud_recall, 4),
        "hud_precision": round(hud_precision, 4),
        "ssim_masked": round(ssim_masked, 5),
        "de00_masked": round(de00_masked, 3),
        "de00_p95_masked": round(de00_p95_masked, 3),
        "mae_masked": round(mae_masked, 3),
        "active_px_xenos": ref_px,
        "active_px_native": test_px,
        "mae_rgb": round(float(np.mean(np.abs(test - ref))), 3),
        "native_mean_luma": round(float(np.mean(y_test)), 3),
        "xenos_mean_luma": round(float(np.mean(y_ref)), 3),
        "quadrants": quadrants,
    }


# ---------------------------------------------------------------------------
# Consecutive Burst Temporal Flicker & Firefly Scorer
# ---------------------------------------------------------------------------

_BURST_RE = re.compile(r"^(.*burst[^/\\]*)_f(\d+)$", re.IGNORECASE)


def score_temporal_bursts(pairs: dict[str, tuple[np.ndarray, np.ndarray]]) -> dict[str, Any]:
    groups: dict[str, list[tuple[int, str]]] = defaultdict(list)
    for stem in pairs:
        m = _BURST_RE.match(stem)
        if m:
            groups[m.group(1)].append((int(m.group(2)), stem))

    burst_reports: list[dict[str, Any]] = []
    for gname, items in sorted(groups.items()):
        items.sort(key=lambda t: t[0])
        if len(items) < 2:
            continue
        x_mads: list[float] = []
        n_mads: list[float] = []
        firefly_pcts: list[float] = []
        for i in range(1, len(items)):
            xr0, nr0 = pairs[items[i - 1][1]]
            xr1, nr1 = pairs[items[i][1]]
            dx = np.mean(np.abs(xr1 - xr0), axis=-1)
            dn = np.mean(np.abs(nr1 - nr0), axis=-1)
            x_mads.append(float(np.mean(dx)))
            n_mads.append(float(np.mean(dn)))
            # Pixels spiking >40 RGB in Native without corresponding motion/change in Xenos!
            ff = (dn > 40.0) & (dx < 20.0)
            firefly_pcts.append(float(np.mean(ff)))

        x_mad = float(statistics.mean(x_mads))
        n_mad = float(statistics.mean(n_mads))
        excess = max(0.0, n_mad - x_mad)
        deficit = max(0.0, x_mad - n_mad)
        # Penalize BOTH excess native flicker AND missing/frozen native motion (e.g. static windmills/rotors).
        temporal_delta = abs(n_mad - x_mad)
        ff_pct = float(statistics.mean(firefly_pcts))
        t_loss = (temporal_delta / (temporal_delta + 6.0)) * 0.55 + (ff_pct / (ff_pct + 0.01)) * 0.45
        burst_reports.append(
            {
                "burst": gname,
                "frames": len(items),
                "xenos_temporal_mad": round(x_mad, 3),
                "native_temporal_mad": round(n_mad, 3),
                "excess_flicker_mad": round(excess, 3),
                "frozen_motion_deficit_mad": round(deficit, 3),
                "firefly_spike_pct": round(ff_pct * 100.0, 4),
                "temporal_loss": round(float(t_loss), 5),
            }
        )

    if not burst_reports:
        return {"burst_count": 0, "temporal_loss": None, "bursts": []}
    return {
        "burst_count": len(burst_reports),
        "temporal_loss": round(float(statistics.mean(b["temporal_loss"] for b in burst_reports)), 5),
        "max_excess_flicker_mad": round(max(b["excess_flicker_mad"] for b in burst_reports), 3),
        "max_firefly_spike_pct": round(max(b["firefly_spike_pct"] for b in burst_reports), 4),
        "bursts": burst_reports,
    }


# ---------------------------------------------------------------------------
# Hitch Profiling & Hard Anti-Gaming Runtime Integrity Audit
# ---------------------------------------------------------------------------

def parse_hitch_stats(state_dir: Path) -> dict[str, Any] | None:
    csvs = sorted(glob.glob(str(state_dir / "logs" / "*.perf.csv")))
    if not csvs:
        return None
    with open(csvs[-1], encoding="utf-8", errors="ignore") as f:
        rows = list(csv.DictReader(f))
    ft = [float(r["frame_time_us"]) / 1000.0 for r in rows if float(r.get("frame_time_us", 0) or 0) > 0]
    if not ft:
        return None
    steady = ft[int(len(ft) * 0.35) :]
    st_sorted = sorted(steady)
    return {
        "frames": len(ft),
        "steady_frames": len(steady),
        "median_ms": round(statistics.median(steady), 2),
        "p95_ms": round(st_sorted[int(len(st_sorted) * 0.95)], 2),
        "p99_ms": round(st_sorted[int(len(st_sorted) * 0.99)], 2),
        "max_steady_ms": round(max(steady), 2),
        "max_overall_ms": round(max(ft), 2),
        "hitches_over_35ms": sum(1 for x in steady if x > 35.0),
        "hitches_over_50ms": sum(1 for x in steady if x > 50.0),
        "hitches_over_100ms": sum(1 for x in steady if x > 100.0),
    }


def audit_run_integrity(
    run_dir: Path | None,
    per_frame: list[dict[str, Any]],
    is_hud_mode: bool,
    is_lockstep: bool,
) -> dict[str, Any]:
    """Anti-gaming integrity audit: rejects silent Xenos fallbacks, ABI mismatches, black frames & stalls."""
    failures: list[str] = []
    warnings: list[str] = []
    details: dict[str, Any] = {}

    if run_dir is not None:
        state_dir = Path(str(run_dir) + ".state")
        rlog = state_dir / "logs" / "runtime.log"
        if rlog.exists():
            txt = rlog.read_text(encoding="utf-8", errors="ignore")
            loaded = "ForzaTech native renderer loaded" in txt
            details["native_dll_loaded"] = loaded
            if not loaded:
                failures.append("runtime.log missing 'ForzaTech native renderer loaded'")
            for bad_pat in (
                "ForzaTech native renderer create failed",
                "ABI version mismatch",
                "VK_ERROR_DEVICE_LOST",
                "device_lost",
            ):
                if bad_pat in txt:
                    failures.append(f"runtime.log error: {bad_pat}")
        else:
            warnings.append(f"runtime.log not found at {rlog}")

        res_json = run_dir / "result.json"
        if res_json.exists():
            try:
                rj = json.loads(res_json.read_text(encoding="utf-8"))
                perf = rj.get("performance", {}) or {}
                ct = (perf.get("frames", {}) or {}).get("counter_totals", {}) or {}
                xma = perf.get("xma_stall_counters", {}) or {}
                pres = (perf.get("presentation", {}) or {}).get("counters", {}) or {}
                stalls = int(ct.get("command_buffer_stalls", 0) or 0)
                xma_stalls = int(xma.get("xma_no_space_stalls", 0) or 0) + int(xma.get("xma_no_progress_stalls", 0) or 0)
                misses = int(pres.get("present_deadline_misses", 0) or 0)
                details["command_buffer_stalls"] = stalls
                details["xma_stalls"] = xma_stalls
                details["present_deadline_misses"] = misses
                if stalls > 0:
                    failures.append(f"command_buffer_stalls={stalls}")
                if xma_stalls > 0:
                    failures.append(f"xma_stalls={xma_stalls}")
                if misses > 0 and not is_lockstep:
                    failures.append(f"present_deadline_misses={misses}")
            except Exception as exc:
                warnings.append(f"failed to parse result.json: {exc}")

    # Frame-level anti-gaming checks
    identical_frames = []
    black_frames = []
    white_wall_frames = []
    for f in per_frame:
        stem = f["frame"]
        if not is_hud_mode:
            if f["mae_rgb"] < 0.001:
                identical_frames.append(stem)
            if f["native_mean_luma"] < 2.0 and f["xenos_mean_luma"] > 5.0:
                black_frames.append(stem)
            if f.get("clip_white_excess", 0.0) >= 0.12:
                white_wall_frames.append(f"{stem}(+{f['clip_white_excess']*100:.1f}%)")
        else:
            # In HUD lockstep, ensure Native actually drew HUD when Xenos drew HUD!
            if f.get("active_px_xenos", 0) > 500 and f.get("active_px_native", 0) == 0:
                black_frames.append(stem)

    if identical_frames:
        failures.append(f"trivially identical Xenos/Native frames (possible fallback): {identical_frames}")
    if black_frames:
        failures.append(f"all-black native capture frames: {black_frames}")
    if white_wall_frames:
        warnings.append(f"excess white-clipping detected: {white_wall_frames}")

    details["identical_frames"] = identical_frames
    details["black_frames"] = black_frames
    details["white_wall_warnings"] = white_wall_frames
    return {
        "integrity_ok": len(failures) == 0,
        "failures": failures,
        "warnings": warnings,
        "details": details,
    }


# ---------------------------------------------------------------------------
# Capture runner & CLI
# ---------------------------------------------------------------------------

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


def run_self_test() -> int:
    rng = np.random.default_rng(42)
    h, w = 256, 384
    y_grad = np.linspace(40, 210, h, dtype=np.float32)[:, None]
    x_grad = np.linspace(0, 40, w, dtype=np.float32)[None, :]
    base = np.stack(
        [
            np.clip(y_grad + 20 * np.sin(x_grad * 0.3), 0, 255),
            np.clip(y_grad * 0.85 + 15 * np.cos(y_grad * 0.1) + 0.0 * x_grad, 0, 255),
            np.clip(255 - y_grad * 0.7 + x_grad, 0, 255),
        ],
        axis=-1,
    ).astype(np.float32)

    # 1. Exact identity -> 0.00000
    r0 = score_pair(base, base.copy(), None, "ident")
    assert r0["parity_loss"] == 0.0, f"Identity loss != 0: {r0}"
    assert r0["ms_ssim"] == 1.0 and r0["de00_mean"] == 0.0

    # 2. Strict monotonicity even for severe defects (no saturation flatline!)
    l_sev = score_pair(base, np.clip(base + 140.0, 0, 255), None, "sev")["parity_loss"]
    l_big = score_pair(base, np.clip(base + 80.0, 0, 255), None, "big")["parity_loss"]
    l_med = score_pair(base, np.clip(base + 30.0, 0, 255), None, "med")["parity_loss"]
    l_sml = score_pair(base, np.clip(base + 8.0, 0, 255), None, "sml")["parity_loss"]
    assert l_sev > l_big > l_med > l_sml > 0.0, (l_sev, l_big, l_med, l_sml)

    # 3. Non-cancelling tone error (+60 top, -60 bottom -> global luma_bias ~0, band_abs_luma_mean > 30!)
    split_tone = base.copy()
    split_tone[: h // 2] = np.clip(split_tone[: h // 2] + 60.0, 0, 255)
    split_tone[h // 2 :] = np.clip(split_tone[h // 2 :] - 60.0, 0, 255)
    rt = score_pair(base, split_tone, None, "cancel")
    assert abs(rt["luma_bias"]) < 15.0 and rt["band_abs_luma_mean"] > 30.0, rt

    # 4. White-wall hotspot detection (simulates LIGHT_POLLUTION at Festival Hub!)
    wall = base.copy()
    wall[20:140, 100:260] = 255.0
    rw = score_pair(base, wall, None, "whitewall")
    assert rw["clip_white_excess"] > 0.15, rw
    assert any(hs["defect_class"] == "WHITE_CLIP_WALL" for hs in rw["hotspots"]), rw["hotspots"]

    # 5. Dark screen / black crush hotspot detection (simulates dark Bose LED screen!)
    dark = base.copy()
    dark[60:160, 120:220] = 5.0
    rd = score_pair(base, dark, None, "darkscreen")
    assert any(hs["defect_class"] == "BLACK_CRUSH_OR_MISSING_EMISSIVE" for hs in rd["hotspots"]), rd["hotspots"]

    # 6. Phase-correlation shift detection (shift by dx=+5, dy=-3)
    shifted = np.roll(np.roll(base, 5, axis=1), -3, axis=0)
    rs = score_pair(base, shifted, None, "shift")
    assert abs(rs["shift_dx_px"] - 5.0) < 1.0 and abs(rs["shift_dy_px"] - (-3.0)) < 1.0, rs

    # 7. Temporal burst firefly detection
    b_pairs = {}
    for k in range(4):
        n_img = base.copy()
        if k % 2 == 1:
            # 2% bright firefly spikes on alternating frames
            mask = rng.random((h, w)) < 0.02
            n_img[mask] = 255.0
        b_pairs[f"burst_road_f{k:02d}"] = (base, n_img)
    bt = score_temporal_bursts(b_pairs)
    assert bt["burst_count"] == 1 and bt["max_firefly_spike_pct"] > 1.0 and bt["temporal_loss"] > 0.3, bt

    # 8. Masked HUD scorer (missing speedometer must NOT score 0.98 because of black background!)
    hud_ref = np.zeros((256, 384, 3), dtype=np.float32)
    hud_ref[160:240, 280:360] = [240.0, 20.0, 100.0]  # speedo
    hud_ref[160:240, 20:100] = [230.0, 230.0, 230.0]  # minimap
    hud_test = hud_ref.copy()
    hud_test[160:240, 280:360] = 0.0  # speedo missing!
    rh = score_hud_pair(hud_ref, hud_test, None, "hud")
    assert rh["hud_iou"] < 0.55 and rh["parity_loss"] > 0.35, rh
    assert rh["quadrants"]["bottom_right_speedo"]["iou"] == 0.0

    # 9. Integrity gate rejects identical Xenos|Xenos fallback frames
    ig = audit_run_integrity(None, [r0], is_hud_mode=False, is_lockstep=True)
    assert not ig["integrity_ok"], ig

    print("[self-test] ALL 9 compare-native-renderer v2 tests PASSED!")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="Score Native ForzaTech vs Xenos visual/HUD/temporal parity (v2).")
    ap.add_argument("--self-test", action="store_true", help="Run built-in unit self-test and exit")
    ap.add_argument("--scenario", type=Path, help=".fh1test scenario to run")
    ap.add_argument("--state-root", type=Path, help="Pinned render seed for --scenario")
    ap.add_argument("--build-directory", type=Path, default=Path("out/build/win-amd64-release"))
    ap.add_argument("--lockstep", action="store_true",
                    help="Single-run exact-frame 3D lockstep capture (compare_mode=3, 2xW HUD-less Xenos|Native)")
    ap.add_argument("--hud-lockstep", action="store_true",
                    help="Single-run exact-frame Stage 4 HUD lockstep capture (compare_mode=5, 2xW XenosHUD|NativeHUD)")
    ap.add_argument("--lockstep-dir", type=Path, help="Existing lockstep (2xW) capture dir to score offline")
    ap.add_argument("--xenos-dir", type=Path, help="Existing Xenos capture directory")
    ap.add_argument("--native-dir", type=Path, help="Existing Native capture directory")
    ap.add_argument("--out-dir", type=Path, help="Output directory for report, splits, heatmaps & hotspots")
    ap.add_argument("--baseline", type=Path, help="Optional previous parity_report.json to diff against")
    ap.add_argument("--extra-arg", action="append", default=[], help="Extra game argument for all runs")
    ap.add_argument("--native-arg", action="append", default=[], help="Extra game argument for native run only")
    ap.add_argument("--timeout", type=int, default=240)
    ap.add_argument("--strict-integrity", action="store_true", help="Exit non-zero if runtime integrity gates fail")
    args = ap.parse_args()

    if args.self_test:
        return run_self_test()
    if not args.out_dir:
        ap.error("--out-dir is required unless --self-test is set")

    repo_root = Path(__file__).resolve().parent.parent
    args.out_dir.mkdir(parents=True, exist_ok=True)

    is_hud = bool(args.hud_lockstep)
    is_lockstep = bool(args.lockstep or args.hud_lockstep or args.lockstep_dir)
    per_frame: list[dict[str, Any]] = []
    raw_pairs: dict[str, tuple[np.ndarray, np.ndarray]] = {}
    xenos_dir: Path | None = None
    native_dir: Path | None = None
    lockstep_dir: Path | None = None

    if is_lockstep:
        if args.scenario:
            if not args.state_root:
                ap.error("--state-root is required when --scenario is set")
            lockstep_dir = args.out_dir / ("hud_lockstep_run" if is_hud else "lockstep_run")
            cmp_mode = "5" if is_hud else "3"
            run_capture(
                repo_root,
                args.scenario,
                args.state_root,
                args.build_directory,
                lockstep_dir,
                "native",
                args.extra_arg + args.native_arg + [f"--pinyon_shift_native_renderer_compare={cmp_mode}"],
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
            ref_img, test_img = full[:, :half, :], full[:, half:, :]
            raw_pairs[stem] = (ref_img, test_img)
            if is_hud:
                m = score_hud_pair(ref_img, test_img, args.out_dir, stem)
            else:
                m = score_pair(ref_img, test_img, args.out_dir, stem)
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
            ref_img = load_rgb_f32(x_imgs[stem])
            test_img = load_rgb_f32(n_imgs[stem])
            raw_pairs[stem] = (ref_img, test_img)
            m = score_hud_pair(ref_img, test_img, args.out_dir, stem) if is_hud else score_pair(ref_img, test_img, args.out_dir, stem)
            per_frame.append(m)

    # Separate burst frames from primary scene frames for aggregate scoring so a 5-frame burst doesn't over-weight one road.
    primary_frames = [f for f in per_frame if not _BURST_RE.match(f["frame"])] or per_frame
    losses = [f["parity_loss"] for f in primary_frames]
    mean_loss = float(statistics.mean(losses))
    p90_loss = float(np.percentile(losses, 90))
    worst_loss = float(max(losses))
    # Anti-gaming suite aggregate: 75% mean + 25% p90 so no single bad scene can hide behind easy scenes!
    suite_loss = 0.75 * mean_loss + 0.25 * p90_loss

    temporal = score_temporal_bursts(raw_pairs) if not is_hud else {"burst_count": 0, "temporal_loss": None, "bursts": []}
    integrity = audit_run_integrity(lockstep_dir or native_dir, per_frame, is_hud, is_lockstep)

    if is_hud:
        agg: dict[str, Any] = {
            "frame_count": len(primary_frames),
            "parity_loss": round(suite_loss, 5),
            "parity_loss_mean": round(mean_loss, 5),
            "parity_loss_p90": round(p90_loss, 5),
            "parity_loss_max": round(worst_loss, 5),
            "hud_iou": round(statistics.mean(f["hud_iou"] for f in primary_frames), 4),
            "hud_recall": round(statistics.mean(f["hud_recall"] for f in primary_frames), 4),
            "hud_precision": round(statistics.mean(f["hud_precision"] for f in primary_frames), 4),
            "ssim_masked": round(statistics.mean(f["ssim_masked"] for f in primary_frames), 5),
            "de00_masked": round(statistics.mean(f["de00_masked"] for f in primary_frames), 3),
        }
    else:
        agg = {
            "frame_count": len(primary_frames),
            "total_captured_frames": len(per_frame),
            "parity_loss": round(suite_loss, 5),
            "parity_loss_mean": round(mean_loss, 5),
            "parity_loss_p90": round(p90_loss, 5),
            "parity_loss_max": round(worst_loss, 5),
            "legacy_loss_v1": round(statistics.mean(f["legacy_loss_v1"] for f in primary_frames), 5),
            "ms_ssim": round(statistics.mean(f["ms_ssim"] for f in primary_frames), 5),
            "ssim": round(statistics.mean(f["ssim"] for f in primary_frames), 5),
            "p05_tile_ssim": round(statistics.mean(f["p05_tile_ssim"] for f in primary_frames), 5),
            "de00_mean": round(statistics.mean(f["de00_mean"] for f in primary_frames), 3),
            "de00_p95": round(statistics.mean(f["de00_p95"] for f in primary_frames), 3),
            "edge_corr": round(statistics.mean(f["edge_corr"] for f in primary_frames), 5),
            "mae_rgb": round(statistics.mean(f["mae_rgb"] for f in primary_frames), 3),
            "psnr_db": round(statistics.mean(f["psnr_db"] for f in primary_frames), 3),
            "luma_bias": round(statistics.mean(f["luma_bias"] for f in primary_frames), 3),
            "band_abs_luma_mean": round(statistics.mean(f["band_abs_luma_mean"] for f in primary_frames), 3),
            "contrast_ratio": round(statistics.mean(f["contrast_ratio"] for f in primary_frames), 4),
            "max_clip_white_excess": round(max(f["clip_white_excess"] for f in primary_frames), 5),
        }

    report: dict[str, Any] = {
        "schema": "pinyon-shift.native-parity-report.v2",
        "mode": "hud_lockstep" if is_hud else ("lockstep" if lockstep_dir else "dual_run"),
        "integrity": integrity,
        "aggregate": agg,
        "temporal": temporal,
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

    if is_hud:
        print("\n=== Native ForzaTech vs Xenos Stage 4 HUD Parity Report (v2) ===")
        print(f"{'Frame':20s} | {'Loss':>7s} | {'IoU':>6s} | {'Rec':>6s} | {'Prec':>6s} | {'mSSIM':>6s} | {'mdE00':>6s} | {'X_px':>7s} | {'N_px':>7s}")
        print("-" * 92)
        for f in per_frame:
            print(
                f"{f['frame']:20s} | {f['parity_loss']:7.4f} | {f['hud_iou']:6.4f} | {f['hud_recall']:6.4f} | "
                f"{f['hud_precision']:6.4f} | {f['ssim_masked']:6.4f} | {f['de00_masked']:6.2f} | "
                f"{f['active_px_xenos']:7d} | {f['active_px_native']:7d}"
            )
        print("-" * 92)
        print(
            f"{'SUITE (75m+25p90)':20s} | {agg['parity_loss']:7.4f} | {agg['hud_iou']:6.4f} | {agg['hud_recall']:6.4f} | "
            f"{agg['hud_precision']:6.4f} | {agg['ssim_masked']:6.4f} | {agg['de00_masked']:6.2f}"
        )
    else:
        print("\n=== Native ForzaTech vs Xenos Visual Parity Report (v2) ===")
        print(
            f"{'Frame':22s} | {'Loss':>6s} | {'MS-SSIM':>7s} | {'p05T':>6s} | {'dE00':>5s} | {'p95E':>5s} | "
            f"{'Edge':>6s} | {'Shift':>9s} | {'WhEx':>5s} | {'Top Hotspot'}"
        )
        print("-" * 126)
        for f in per_frame:
            hs0 = f["hotspots"][0] if f["hotspots"] else None
            hs_str = f"{hs0['defect_class']}@({hs0['x']},{hs0['y']}) dE={hs0['de00_mean']:.1f}" if hs0 else "-"
            sh = f"{f['shift_dx_px']:+.1f},{f['shift_dy_px']:+.1f}"
            print(
                f"{f['frame']:22s} | {f['parity_loss']:6.4f} | {f['ms_ssim']:7.4f} | {f['p05_tile_ssim']:6.4f} | "
                f"{f['de00_mean']:5.2f} | {f['de00_p95']:5.1f} | {f['edge_corr']:6.4f} | {sh:>9s} | "
                f"{f['clip_white_excess']*100:4.1f}% | {hs_str}"
            )
        print("-" * 126)
        print(
            f"{'SUITE (75m+25p90)':22s} | {agg['parity_loss']:6.4f} | {agg['ms_ssim']:7.4f} | {agg['p05_tile_ssim']:6.4f} | "
            f"{agg['de00_mean']:5.2f} | {agg['de00_p95']:5.1f} | {agg['edge_corr']:6.4f} | "
            f"v1={agg['legacy_loss_v1']:.4f}  max={agg['parity_loss_max']:.4f}"
        )

    if temporal["burst_count"] > 0:
        print(
            f"\nTemporal bursts ({temporal['burst_count']}): temporal_loss={temporal['temporal_loss']:.5f} "
            f"max_excess_flicker={temporal['max_excess_flicker_mad']:.2f} max_firefly={temporal['max_firefly_spike_pct']:.3f}%"
        )
    if not integrity["integrity_ok"]:
        print(f"\n[INTEGRITY FAIL] {integrity['failures']}")
    elif integrity["warnings"]:
        print(f"\n[INTEGRITY WARN] {integrity['warnings']}")
    if "delta_vs_baseline" in report:
        d = report["delta_vs_baseline"]
        sign = "+" if d["delta_loss"] >= 0 else ""
        print(f"\nDelta vs baseline: {d['baseline_loss']:.5f} -> {d['current_loss']:.5f} ({sign}{d['delta_loss']:.5f})")
    print(f"Wrote: {report_path}")
    if args.strict_integrity and not integrity["integrity_ok"]:
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
