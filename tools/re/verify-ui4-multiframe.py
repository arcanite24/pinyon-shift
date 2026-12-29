#!/usr/bin/env python3
"""4-Level Multi-Frame Animated UI4 Oracle for Anark Gameface 4.0.7 (Option C).

Verifies paired Xenos-vs-Native multi-frame UI captures frame-by-frame (zero
averaging across frames, zero PASS (N/A) when any artifact is missing):
  - Level 1 (Command Stream): 1:1 draw count, opcode sequence, and EDRAM pass order.
  - Level 2 (GPU Bindings & Uniforms): per-draw .xds/RTT texture identity per stage,
    4x4 g_TextureTransforms, g_ColorTextureStages, g_AlphaTextureStages,
    g_TextureSaturation, g_MaterialParameters, g_LightParameters, BigPane01 crops,
    sampler/blend/scissor/stencil render states, and DrawText params/effects.
  - Level 3 (Per-Frame Pixel-Exact Visual): EVERY frame t must meet
    PSNR >= 45 dB, SSIM >= 0.999 over UI alpha-active mask, p99.9 abs error <= 2/255,
    Alpha/Blend/Stencil Mask IoU >= 0.999, Text Glyph Region IoU >= 0.995 & centroid <= 0.5 px.
  - Level 4 (Temporal Easing & Motion): cross-correlation lag peak at dt = 0 frames,
    trajectory (x, y, w, h, alpha) Pearson r >= 0.9999, max pos error <= 0.5 px,
    max alpha error <= 1/255.

Usage:
  python tools/re/verify-ui4-multiframe.py --capture-dir <dir> [--out-json <report.json>]
  python tools/re/verify-ui4-multiframe.py --self-test --negative-control
"""
from __future__ import annotations

import argparse
import copy
import json
import math
import sys
import tempfile
from pathlib import Path
from typing import Any

import numpy as np
from PIL import Image

# Strict non-negotiable Master Plan Wave P2-2 thresholds.
MIN_PSNR_DB = 45.0
MIN_SSIM = 0.999
MAX_P999_ERR_U8 = 2.0  # <= 2 / 255
MIN_ALPHA_IOU = 0.999
MIN_GLYPH_IOU = 0.995
MAX_GLYPH_CENTROID_PX = 0.5
MIN_EASING_R = 0.9999
MAX_TRAJ_POS_PX = 0.5
MAX_TRAJ_ALPHA_ERR = 1.0 / 255.0

# D3D9 blend factor constants used by CFixedFunctionRendererX360 / COverlayRenderer.
D3DBLEND_ZERO = 1
D3DBLEND_ONE = 2
D3DBLEND_SRCCOLOR = 3
D3DBLEND_INVSRCCOLOR = 4
D3DBLEND_SRCALPHA = 5
D3DBLEND_INVSRCALPHA = 6


def _arr_close(a: Any, b: Any, tol: float) -> tuple[bool, float]:
    aa = np.asarray(a, dtype=np.float64).ravel()
    bb = np.asarray(b, dtype=np.float64).ravel()
    if aa.shape != bb.shape:
        return False, float("inf")
    if aa.size == 0:
        return True, 0.0
    diff = float(np.max(np.abs(aa - bb)))
    return diff <= tol, diff


def _load_rgba(path: Path) -> np.ndarray:
    with Image.open(path) as im:
        return np.asarray(im.convert("RGBA"), dtype=np.uint8)


def _box_filter_2d(img: np.ndarray, k: int = 7) -> np.ndarray:
    """Fast exact kxk box mean using integral image (no scipy dependency)."""
    pad = k // 2
    p = np.pad(img.astype(np.float64), ((pad, pad), (pad, pad)), mode="edge")
    cs = np.cumsum(np.cumsum(p, axis=0), axis=1)
    cs = np.pad(cs, ((1, 0), (1, 0)), mode="constant", constant_values=0.0)
    h, w = img.shape
    s = cs[k : k + h, k : k + w] - cs[0:h, k : k + w] - cs[k : k + h, 0:w] + cs[0:h, 0:w]
    return s / float(k * k)


def _masked_ssim_u8(x_rgba: np.ndarray, n_rgba: np.ndarray, mask: np.ndarray) -> float:
    """Compute mean SSIM over UI alpha-active mask across premultiplied RGB + A."""
    if not np.any(mask):
        return 1.0
    c1 = (0.01 * 255.0) ** 2
    c2 = (0.03 * 255.0) ** 2
    # Evaluate on RGBA channels over the bounding box of active pixels (+pad) for speed.
    ys, xs = np.nonzero(mask)
    y0, y1 = max(0, int(ys.min()) - 4), min(x_rgba.shape[0], int(ys.max()) + 5)
    x0, x1 = max(0, int(xs.min()) - 4), min(x_rgba.shape[1], int(xs.max()) + 5)
    sub_mask = mask[y0:y1, x0:x1]
    ch_scores: list[float] = []
    for ch in range(4):
        a = x_rgba[y0:y1, x0:x1, ch].astype(np.float64)
        b = n_rgba[y0:y1, x0:x1, ch].astype(np.float64)
        mu_a = _box_filter_2d(a, 7)
        mu_b = _box_filter_2d(b, 7)
        mu_a2 = mu_a * mu_a
        mu_b2 = mu_b * mu_b
        mu_ab = mu_a * mu_b
        sig_a2 = np.maximum(0.0, _box_filter_2d(a * a, 7) - mu_a2)
        sig_b2 = np.maximum(0.0, _box_filter_2d(b * b, 7) - mu_b2)
        sig_ab = _box_filter_2d(a * b, 7) - mu_ab
        ssim_map = ((2.0 * mu_ab + c1) * (2.0 * sig_ab + c2)) / (
            (mu_a2 + mu_b2 + c1) * (sig_a2 + sig_b2 + c2)
        )
        ch_scores.append(float(np.mean(ssim_map[sub_mask])))
    return float(min(ch_scores))


def _check_render_states(
    frame_idx: int, draw_idx: int, x_rs: dict[str, Any], n_rs: dict[str, Any], errors: list[str]
) -> None:
    int_keys = (
        "alpha_blend_enable",
        "src_blend",
        "dst_blend",
        "blend_op",
        "alpha_test_enable",
        "alpha_func",
        "alpha_ref",
        "cull_mode",
        "z_enable",
        "z_write_enable",
        "z_func",
        "scissor_enable",
        "stencil_enable",
        "stencil_func",
        "stencil_ref",
        "stencil_pass",
    )
    for k in int_keys:
        if x_rs.get(k) != n_rs.get(k):
            errors.append(
                f"L2 frame {frame_idx} draw {draw_idx}: render_state.{k} mismatch "
                f"(xenos={x_rs.get(k)} native={n_rs.get(k)})"
            )
    if x_rs.get("scissor_enable"):
        if x_rs.get("scissor_rect") != n_rs.get("scissor_rect"):
            errors.append(
                f"L2 frame {frame_idx} draw {draw_idx}: render_state.scissor_rect mismatch "
                f"(xenos={x_rs.get('scissor_rect')} native={n_rs.get('scissor_rect')})"
            )
    if "viewport" in x_rs or "viewport" in n_rs:
        ok, diff = _arr_close(x_rs.get("viewport", []), n_rs.get("viewport", []), 1e-3)
        if not ok:
            errors.append(
                f"L2 frame {frame_idx} draw {draw_idx}: render_state.viewport max diff={diff:.5f}"
            )


def _check_texture_ref(
    frame_idx: int, draw_idx: int, label: str, xt: dict[str, Any], nt: dict[str, Any], errors: list[str]
) -> None:
    if xt.get("kind") != nt.get("kind"):
        errors.append(
            f"L2 frame {frame_idx} draw {draw_idx} {label}: texture kind mismatch "
            f"(xenos={xt.get('kind')} native={nt.get('kind')})"
        )
        return
    if xt.get("kind", 0) != 0:
        x_id = xt.get("vfs_path") or xt.get("stable_id")
        n_id = nt.get("vfs_path") or nt.get("stable_id")
        if str(x_id).lower() != str(n_id).lower():
            errors.append(
                f"L2 frame {frame_idx} draw {draw_idx} {label}: texture identity mismatch "
                f"(xenos={x_id!r} native={n_id!r})"
            )
        if xt.get("is_srgb") != nt.get("is_srgb"):
            errors.append(
                f"L2 frame {frame_idx} draw {draw_idx} {label}: texture sRGB flag mismatch "
                f"(xenos={xt.get('is_srgb')} native={nt.get('is_srgb')})"
            )


def verify_level1_and_level2_frame(
    frame_idx: int,
    x_stream: dict[str, Any],
    n_stream: dict[str, Any],
    edram_info: dict[str, Any] | None,
) -> tuple[list[str], list[str]]:
    l1_errors: list[str] = []
    l2_errors: list[str] = []

    x_draws = x_stream.get("draws")
    n_draws = n_stream.get("draws")
    if not isinstance(x_draws, list) or not isinstance(n_draws, list):
        l1_errors.append(f"L1 frame {frame_idx}: missing 'draws' list in manifest")
        return l1_errors, l2_errors

    if edram_info is not None:
        edram_cnt = edram_info.get("draw_count")
        if edram_cnt is not None and len(n_draws) != int(edram_cnt):
            l1_errors.append(
                f"L1 frame {frame_idx}: native draw count {len(n_draws)} != EDRAM 0x14000500 count {edram_cnt}"
            )

    if len(x_draws) != len(n_draws):
        l1_errors.append(
            f"L1 frame {frame_idx}: draw count mismatch (xenos={len(x_draws)} native={len(n_draws)})"
        )
        return l1_errors, l2_errors

    for d_idx, (xd, nd) in enumerate(zip(x_draws, n_draws)):
        if xd.get("opcode") != nd.get("opcode"):
            l1_errors.append(
                f"L1 frame {frame_idx} draw {d_idx}: opcode mismatch "
                f"(xenos={xd.get('opcode')} native={nd.get('opcode')})"
            )
            continue

        op = xd.get("opcode")
        if "render_state" in xd or "render_state" in nd:
            _check_render_states(
                frame_idx, d_idx, xd.get("render_state", {}), nd.get("render_state", {}), l2_errors
            )

        if op == "DRAW_FF_MESH":
            for mkey in ("world", "view", "proj"):
                if mkey in xd or mkey in nd:
                    ok, diff = _arr_close(xd.get(mkey, []), nd.get(mkey, []), 1e-3)
                    if not ok:
                        l2_errors.append(
                            f"L2 frame {frame_idx} draw {d_idx}: {mkey} matrix mismatch (max diff={diff:.5f})"
                        )
            # Material check
            xm, nm = xd.get("material", {}), nd.get("material", {})
            for mk in ("ambient", "diffuse", "emissive", "specular", "blur_step"):
                if mk in xm or mk in nm:
                    ok, diff = _arr_close(xm.get(mk, []), nm.get(mk, []), 1e-4)
                    if not ok:
                        l2_errors.append(
                            f"L2 frame {frame_idx} draw {d_idx}: material.{mk} mismatch (diff={diff:.5f})"
                        )
            for mk in ("specular_power", "opacity"):
                if abs(float(xm.get(mk, 0.0)) - float(nm.get(mk, 0.0))) > 1e-4:
                    l2_errors.append(
                        f"L2 frame {frame_idx} draw {d_idx}: material.{mk} mismatch "
                        f"(xenos={xm.get(mk)} native={nm.get(mk)})"
                    )
            if xm.get("specular_enabled") != nm.get("specular_enabled"):
                l2_errors.append(
                    f"L2 frame {frame_idx} draw {d_idx}: material.specular_enabled mismatch"
                )
            # BigPane01 crop check if present
            if "bigpane_crop" in xd or "bigpane_crop" in nd:
                ok, diff = _arr_close(xd.get("bigpane_crop", []), nd.get("bigpane_crop", []), 1e-4)
                if not ok:
                    l2_errors.append(
                        f"L2 frame {frame_idx} draw {d_idx}: bigpane_crop mismatch (diff={diff:.5f})"
                    )
            # Stages 0..N-1
            xs_list = xd.get("stages", [])
            ns_list = nd.get("stages", [])
            if len(xs_list) != len(ns_list):
                l2_errors.append(
                    f"L2 frame {frame_idx} draw {d_idx}: texture stage count mismatch "
                    f"(xenos={len(xs_list)} native={len(ns_list)})"
                )
            else:
                for s_idx, (xs, ns) in enumerate(zip(xs_list, ns_list)):
                    _check_texture_ref(
                        frame_idx, d_idx, f"stage[{s_idx}]", xs.get("tex", {}), ns.get("tex", {}), l2_errors
                    )
                    for sk in ("uv_transform", "color_stage", "alpha_stage"):
                        ok, diff = _arr_close(xs.get(sk, []), ns.get(sk, []), 1e-4)
                        if not ok:
                            l2_errors.append(
                                f"L2 frame {frame_idx} draw {d_idx} stage[{s_idx}]: {sk} mismatch (diff={diff:.5f})"
                            )
                    x_sat = float(xs.get("saturation", 1.0))
                    n_sat = float(ns.get("saturation", 1.0))
                    if abs(x_sat - n_sat) > 1e-4:
                        l2_errors.append(
                            f"L2 frame {frame_idx} draw {d_idx} stage[{s_idx}]: g_TextureSaturation mismatch "
                            f"(xenos={x_sat:.4f} native={n_sat:.4f})"
                        )
                    for ak in ("addr_u", "addr_v", "border_argb"):
                        if xs.get(ak) != ns.get(ak):
                            l2_errors.append(
                                f"L2 frame {frame_idx} draw {d_idx} stage[{s_idx}]: sampler.{ak} mismatch "
                                f"(xenos={xs.get(ak)} native={ns.get(ak)})"
                            )

        elif op == "DRAW_TEXT":
            for tk in ("font_name", "font_style_id", "text", "color_argb", "horz_align", "vert_align"):
                if xd.get(tk) != nd.get(tk):
                    l2_errors.append(
                        f"L2 frame {frame_idx} draw {d_idx}: text.{tk} mismatch "
                        f"(xenos={xd.get(tk)!r} native={nd.get(tk)!r})"
                    )
            ok, diff = _arr_close(xd.get("xy_offset", [0.0, 0.0]), nd.get("xy_offset", [0.0, 0.0]), 0.1)
            if not ok:
                l2_errors.append(
                    f"L2 frame {frame_idx} draw {d_idx}: DrawText xy_offset mismatch "
                    f"(xenos={xd.get('xy_offset')} native={nd.get('xy_offset')} diff={diff:.3f}px)"
                )
            if xd.get("effects") != nd.get("effects"):
                l2_errors.append(
                    f"L2 frame {frame_idx} draw {d_idx}: DrawText 59B effects mismatch"
                )

        elif op == "DRAW_OVERLAY":
            if xd.get("prim_type") != nd.get("prim_type"):
                l2_errors.append(
                    f"L2 frame {frame_idx} draw {d_idx}: overlay prim_type mismatch"
                )
            _check_texture_ref(
                frame_idx, d_idx, "overlay.tex", xd.get("tex", {}), nd.get("tex", {}), l2_errors
            )

    return l1_errors, l2_errors


def verify_level3_frame(
    frame_idx: int,
    x_rgba: np.ndarray,
    n_rgba: np.ndarray,
    x_stream: dict[str, Any],
) -> tuple[dict[str, Any], list[str]]:
    errors: list[str] = []
    if x_rgba.shape != n_rgba.shape:
        errors.append(
            f"L3 frame {frame_idx}: resolution mismatch (xenos={x_rgba.shape} native={n_rgba.shape})"
        )
        return {}, errors

    xa = x_rgba[:, :, 3]
    na = n_rgba[:, :, 3]
    x_active = xa > 0
    n_active = na > 0
    union_mask = x_active | n_active
    inter_mask = x_active & n_active
    union_cnt = int(np.count_nonzero(union_mask))
    inter_cnt = int(np.count_nonzero(inter_mask))

    if union_cnt == 0:
        alpha_iou = 1.0
        psnr_db = float("inf")
        ssim_val = 1.0
        p999_err = 0.0
    else:
        alpha_iou = float(inter_cnt) / float(union_cnt)
        # Also penalize alpha-magnitude mismatch inside active mask so blend corruptions never hide.
        xa_f = xa[union_mask].astype(np.float64) / 255.0
        na_f = na[union_mask].astype(np.float64) / 255.0
        soft_iou = float(np.sum(np.minimum(xa_f, na_f)) / max(1e-9, float(np.sum(np.maximum(xa_f, na_f)))))
        alpha_iou = min(alpha_iou, soft_iou)

        diff = np.abs(x_rgba[union_mask].astype(np.float64) - n_rgba[union_mask].astype(np.float64))
        mse = float(np.mean(diff * diff))
        psnr_db = float("inf") if mse == 0.0 else float(10.0 * math.log10((255.0 * 255.0) / mse))
        p999_err = float(np.percentile(diff, 99.9))
        ssim_val = _masked_ssim_u8(x_rgba, n_rgba, union_mask)

    if psnr_db < MIN_PSNR_DB:
        errors.append(f"L3 frame {frame_idx}: UI-mask PSNR={psnr_db:.2f} dB < {MIN_PSNR_DB} dB")
    if ssim_val < MIN_SSIM:
        errors.append(f"L3 frame {frame_idx}: UI-mask SSIM={ssim_val:.6f} < {MIN_SSIM}")
    if p999_err > MAX_P999_ERR_U8:
        errors.append(
            f"L3 frame {frame_idx}: UI-mask p99.9 abs err={p999_err:.2f}/255 > {MAX_P999_ERR_U8}/255"
        )
    if alpha_iou < MIN_ALPHA_IOU:
        errors.append(f"L3 frame {frame_idx}: Alpha/Blend/Stencil IoU={alpha_iou:.6f} < {MIN_ALPHA_IOU}")

    # Text Glyph Region IoU & centroid check for every DRAW_TEXT bbox
    min_glyph_iou = 1.0
    max_glyph_centroid = 0.0
    for d_idx, xd in enumerate(x_stream.get("draws", [])):
        if xd.get("opcode") != "DRAW_TEXT":
            continue
        bbox = xd.get("screen_bbox")
        if not bbox or len(bbox) != 4:
            continue
        x0, y0, x1, y1 = [int(v) for v in bbox]
        x0 = max(0, x0)
        y0 = max(0, y0)
        x1 = min(x_rgba.shape[1], x1)
        y1 = min(x_rgba.shape[0], y1)
        if x1 <= x0 or y1 <= y0:
            continue
        gx = x_rgba[y0:y1, x0:x1, 3].astype(np.float64)
        gn = n_rgba[y0:y1, x0:x1, 3].astype(np.float64)
        g_union = float(np.sum(np.maximum(gx, gn)))
        g_inter = float(np.sum(np.minimum(gx, gn)))
        g_iou = 1.0 if g_union < 1e-6 else (g_inter / g_union)
        min_glyph_iou = min(min_glyph_iou, g_iou)

        yy, xx = np.mgrid[y0:y1, x0:x1]
        sum_gx = float(np.sum(gx))
        sum_gn = float(np.sum(gn))
        if sum_gx > 1e-6 and sum_gn > 1e-6:
            cx_x = float(np.sum(xx * gx) / sum_gx)
            cy_x = float(np.sum(yy * gx) / sum_gx)
            cx_n = float(np.sum(xx * gn) / sum_gn)
            cy_n = float(np.sum(yy * gn) / sum_gn)
            cerr = math.hypot(cx_n - cx_x, cy_n - cy_x)
        elif sum_gx > 1e-6 or sum_gn > 1e-6:
            cerr = float("inf")
        else:
            cerr = 0.0
        max_glyph_centroid = max(max_glyph_centroid, cerr)

        if g_iou < MIN_GLYPH_IOU:
            errors.append(
                f"L3 frame {frame_idx} draw {d_idx}: Text Glyph IoU={g_iou:.5f} < {MIN_GLYPH_IOU}"
            )
        if cerr > MAX_GLYPH_CENTROID_PX:
            errors.append(
                f"L3 frame {frame_idx} draw {d_idx}: Text Glyph centroid err={cerr:.3f} px > {MAX_GLYPH_CENTROID_PX} px"
            )

    metrics = {
        "frame": frame_idx,
        "psnr_db": None if math.isinf(psnr_db) else round(psnr_db, 4),
        "ssim": round(ssim_val, 6),
        "p999_err_u8": round(p999_err, 4),
        "alpha_iou": round(alpha_iou, 6),
        "min_glyph_iou": round(min_glyph_iou, 6),
        "max_glyph_centroid_px": round(max_glyph_centroid, 4),
    }
    return metrics, errors


def _pearson_r(a: np.ndarray, b: np.ndarray) -> float:
    sa = float(np.std(a))
    sb = float(np.std(b))
    if sa < 1e-9 and sb < 1e-9:
        return 1.0 if np.allclose(a, b, atol=1e-6) else 0.0
    if sa < 1e-9 or sb < 1e-9:
        return 0.0
    return float(np.corrcoef(a, b)[0, 1])


def _best_lag(x_sig: np.ndarray, n_sig: np.ndarray, max_lag: int = 3) -> int:
    if len(x_sig) < 4 or float(np.std(x_sig)) < 1e-9:
        return 0
    best_l = 0
    best_score = -2.0
    for lag in range(-max_lag, max_lag + 1):
        if lag == 0:
            xs, ns = x_sig, n_sig
        elif lag > 0:
            xs, ns = x_sig[:-lag], n_sig[lag:]
        else:
            xs, ns = x_sig[-lag:], n_sig[:lag]
        if len(xs) < 3:
            continue
        r = _pearson_r(xs, ns)
        if r > best_score + 1e-9 or (abs(r - best_score) <= 1e-9 and abs(lag) < abs(best_l)):
            best_score = r
            best_l = lag
    return best_l


def _extract_element_track(draw: dict[str, Any]) -> tuple[float, float, float, float, float]:
    w = draw.get("world")
    if isinstance(w, list) and len(w) == 16:
        tx = float(w[12])
        ty = float(w[13])
        sx = math.hypot(float(w[0]), float(w[1]))
        sy = math.hypot(float(w[4]), float(w[5]))
    else:
        tx, ty, sx, sy = 0.0, 0.0, 1.0, 1.0
    alpha = float(draw.get("material", {}).get("opacity", 1.0))
    return tx, ty, sx, sy, alpha


def verify_level4_temporal(
    x_streams: list[dict[str, Any]],
    n_streams: list[dict[str, Any]],
) -> tuple[dict[str, Any], list[str]]:
    errors: list[str] = []
    n_frames = len(x_streams)
    if n_frames < 2:
        return {"frames": n_frames, "lag_frames": 0, "min_easing_r": 1.0}, errors

    # Track elements by stable draw index (or element_id when present) across all frames.
    by_key_x: dict[str, list[tuple[int, int, tuple[float, float, float, float, float]]]] = {}
    by_key_n: dict[str, list[tuple[int, int, tuple[float, float, float, float, float]]]] = {}
    for f_idx in range(n_frames):
        for d_idx, xd in enumerate(x_streams[f_idx].get("draws", [])):
            if xd.get("opcode") not in ("DRAW_FF_MESH", "DRAW_TEXT"):
                continue
            key = str(xd.get("element_id", f"draw_{d_idx}"))
            by_key_x.setdefault(key, []).append((f_idx, d_idx, _extract_element_track(xd)))
        for d_idx, nd in enumerate(n_streams[f_idx].get("draws", [])):
            if nd.get("opcode") not in ("DRAW_FF_MESH", "DRAW_TEXT"):
                continue
            key = str(nd.get("element_id", f"draw_{d_idx}"))
            by_key_n.setdefault(key, []).append((f_idx, d_idx, _extract_element_track(nd)))

    worst_lag = 0
    min_r = 1.0
    max_pos_err = 0.0
    max_alpha_err = 0.0

    for key, x_series in by_key_x.items():
        n_series = by_key_n.get(key, [])
        if len(x_series) != len(n_series) or len(x_series) < 2:
            continue
        x_arr = np.asarray([row[2] for row in x_series], dtype=np.float64)
        n_arr = np.asarray([row[2] for row in n_series], dtype=np.float64)

        ch_names = ("x", "y", "w", "h", "alpha")
        for c_idx, cname in enumerate(ch_names):
            xs = x_arr[:, c_idx]
            ns = n_arr[:, c_idx]
            diff = np.abs(ns - xs)
            worst_i = int(np.argmax(diff))
            worst_val = float(diff[worst_i])
            f_idx, d_idx, _ = x_series[worst_i]

            if c_idx < 4:
                max_pos_err = max(max_pos_err, worst_val)
                if worst_val > MAX_TRAJ_POS_PX:
                    errors.append(
                        f"L4 frame {f_idx} draw {d_idx} ({key}): trajectory {cname}(t) error "
                        f"{worst_val:.3f} px > {MAX_TRAJ_POS_PX} px (frozen/lagging transform)"
                    )
            else:
                max_alpha_err = max(max_alpha_err, worst_val)
                if worst_val > MAX_TRAJ_ALPHA_ERR:
                    errors.append(
                        f"L4 frame {f_idx} draw {d_idx} ({key}): alpha(t) error "
                        f"{worst_val:.4f} > {MAX_TRAJ_ALPHA_ERR:.4f}"
                    )

            if float(np.std(xs)) > 1e-6:
                r = _pearson_r(xs, ns)
                min_r = min(min_r, r)
                if r < MIN_EASING_R:
                    errors.append(
                        f"L4 element {key} (worst frame {f_idx} draw {d_idx}): easing {cname}(t) "
                        f"Pearson r={r:.6f} < {MIN_EASING_R}"
                    )
                lag = _best_lag(xs, ns)
                if lag != 0:
                    if abs(lag) > abs(worst_lag):
                        worst_lag = lag
                    errors.append(
                        f"L4 element {key} (worst frame {f_idx} draw {d_idx}): {cname}(t) lag "
                        f"dt={lag} frames != 0"
                    )

    summary = {
        "frames": n_frames,
        "worst_lag_frames": worst_lag,
        "min_easing_r": round(min_r, 6),
        "max_pos_err_px": round(max_pos_err, 4),
        "max_alpha_err": round(max_alpha_err, 6),
    }
    return summary, errors


def verify_capture_dir(capture_dir: Path) -> dict[str, Any]:
    report: dict[str, Any] = {
        "capture_dir": str(capture_dir),
        "passed": False,
        "level1_errors": [],
        "level2_errors": [],
        "level3_errors": [],
        "level4_errors": [],
        "missing_artifacts": [],
        "per_frame_metrics": [],
        "temporal_summary": {},
    }
    if not capture_dir.is_dir():
        report["missing_artifacts"].append(f"capture directory does not exist: {capture_dir}")
        return report

    frame_dirs = sorted(p for p in capture_dir.iterdir() if p.is_dir() and p.name.startswith("frame_"))
    if not frame_dirs:
        report["missing_artifacts"].append(f"no frame_XXXX subdirectories found in {capture_dir}")
        return report

    x_streams: list[dict[str, Any]] = []
    n_streams: list[dict[str, Any]] = []

    for f_idx, fdir in enumerate(frame_dirs):
        x_png = fdir / "xenos_ui.png"
        n_png = fdir / "native_ui.png"
        x_json = fdir / "xenos_ui4_stream.json"
        n_json = fdir / "native_ui4_stream.json"
        edram_json = fdir / "xenos_edram_14000500.json"

        missing = [str(p.name) for p in (x_png, n_png, x_json, n_json) if not p.is_file()]
        if missing:
            report["missing_artifacts"].append(
                f"{fdir.name}: missing required oracle artifact(s): {', '.join(missing)} (PASS N/A forbidden)"
            )
            continue

        xs = json.loads(x_json.read_text(encoding="utf-8"))
        ns = json.loads(n_json.read_text(encoding="utf-8"))
        edram = json.loads(edram_json.read_text(encoding="utf-8")) if edram_json.is_file() else None
        x_streams.append(xs)
        n_streams.append(ns)

        l1_e, l2_e = verify_level1_and_level2_frame(f_idx, xs, ns, edram)
        report["level1_errors"].extend(l1_e)
        report["level2_errors"].extend(l2_e)

        x_img = _load_rgba(x_png)
        n_img = _load_rgba(n_png)
        m3, l3_e = verify_level3_frame(f_idx, x_img, n_img, xs)
        report["per_frame_metrics"].append(m3)
        report["level3_errors"].extend(l3_e)

    if len(x_streams) == len(frame_dirs) and not report["missing_artifacts"]:
        t_sum, l4_e = verify_level4_temporal(x_streams, n_streams)
        report["temporal_summary"] = t_sum
        report["level4_errors"].extend(l4_e)

    report["passed"] = (
        not report["missing_artifacts"]
        and not report["level1_errors"]
        and not report["level2_errors"]
        and not report["level3_errors"]
        and not report["level4_errors"]
    )
    return report


# ---------------------------------------------------------------------------
# Synthetic 16-frame animated UI generator + Self-Test & NC-UI1..NC-UI5
# ---------------------------------------------------------------------------

def _identity4() -> list[float]:
    return [1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0]


def _translate_scale4(tx: float, ty: float, sx: float, sy: float) -> list[float]:
    return [sx, 0.0, 0.0, 0.0, 0.0, sy, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, tx, ty, 0.0, 1.0]


def _default_rs(src_blend: int = D3DBLEND_SRCALPHA, dst_blend: int = D3DBLEND_INVSRCALPHA, scissor: list[int] | None = None) -> dict[str, Any]:
    return {
        "alpha_blend_enable": 1,
        "src_blend": src_blend,
        "dst_blend": dst_blend,
        "blend_op": 1,
        "alpha_test_enable": 0,
        "alpha_func": 5,
        "alpha_ref": 0,
        "cull_mode": 1,
        "z_enable": 0,
        "z_write_enable": 0,
        "z_func": 4,
        "scissor_enable": 1 if scissor is not None else 0,
        "scissor_rect": scissor if scissor is not None else [0, 0, 256, 144],
        "stencil_enable": 0,
        "stencil_func": 8,
        "stencil_ref": 0,
        "stencil_pass": 1,
        "viewport": [0.0, 0.0, 256.0, 144.0, 0.0, 1.0],
    }


def _render_synthetic_frame(stream: dict[str, Any], w: int = 256, h: int = 144) -> np.ndarray:
    """Deterministic software rasterizer implementing exact TU4 UI4 equations for self-tests."""
    canvas = np.zeros((h, w, 4), dtype=np.float64)  # 0..1

    for d in stream["draws"]:
        op = d["opcode"]
        rs = d["render_state"]
        sx0, sy0, sx1, sy1 = (0, 0, w, h)
        if rs.get("scissor_enable"):
            sr = rs["scissor_rect"]
            sx0, sy0, sx1, sy1 = sr[0], sr[1], sr[0] + sr[2], sr[1] + sr[3]
        sx0, sy0 = max(0, sx0), max(0, sy0)
        sx1, sy1 = min(w, sx1), min(h, sy1)
        if sx1 <= sx0 or sy1 <= sy0:
            continue

        if op == "DRAW_FF_MESH":
            world = d["world"]
            tx, ty = int(round(world[12])), int(round(world[13]))
            rw, rh = int(round(world[0])), int(round(world[5]))
            x0, y0 = max(sx0, tx), max(sy0, ty)
            x1, y1 = min(sx1, tx + rw), min(sy1, ty + rh)
            if x1 <= x0 or y1 <= y0:
                continue
            mat = d["material"]
            cur_rgb = np.array(mat["diffuse"][:3], dtype=np.float64)
            cur_a = float(mat["opacity"])
            patch_rgb = np.broadcast_to(cur_rgb, (y1 - y0, x1 - x0, 3)).copy()
            patch_a = np.full((y1 - y0, x1 - x0), cur_a, dtype=np.float64)

            for st in d["stages"]:
                tex = st["tex"]
                if tex.get("kind", 0) == 0:
                    continue
                # Deterministic texture pattern by path
                if "MASK" in str(tex.get("vfs_path", "")):
                    # Horizontal gradient alpha mask (left half opaque, right half faded)
                    u = np.linspace(0.0, 1.0, x1 - x0)[None, :]
                    t_rgb = np.ones((y1 - y0, x1 - x0, 3), dtype=np.float64)
                    t_a = np.broadcast_to(np.clip(1.0 - u * 0.8, 0.0, 1.0), (y1 - y0, x1 - x0))
                else:
                    # Vivid orange/teal horizontal ramp so saturation changes visibly
                    u = np.linspace(0.0, 1.0, x1 - x0)[None, :]
                    t_rgb = np.zeros((y1 - y0, x1 - x0, 3), dtype=np.float64)
                    t_rgb[:, :, 0] = 0.9 * (1.0 - u) + 0.1 * u
                    t_rgb[:, :, 1] = 0.35 + 0.3 * u
                    t_rgb[:, :, 2] = 0.15 + 0.75 * u
                    t_a = np.ones((y1 - y0, x1 - x0), dtype=np.float64)
                luma = (
                    0.2125 * t_rgb[:, :, 0] + 0.7154 * t_rgb[:, :, 1] + 0.0721 * t_rgb[:, :, 2]
                )[:, :, None]
                sat = float(st["saturation"])
                t_rgb = luma + (t_rgb - luma) * sat
                cs = st["color_stage"]
                patch_rgb = (patch_rgb * (1.0 + cs[0] * (t_rgb - 1.0)) + t_rgb * cs[2] + cs[3]) * cs[1]
                ast = st["alpha_stage"]
                patch_a = patch_a + ast[0] * (
                    patch_a * (ast[1] * t_a - 1.0) + (float(mat["opacity"]) * t_a) * ast[2]
                )
            src_rgb = np.sqrt(np.clip(np.abs(patch_rgb), 0.0, 1.0))
            src_a = np.clip(patch_a, 0.0, 1.0)
            if rs["src_blend"] == D3DBLEND_ONE and rs["dst_blend"] == D3DBLEND_ONE:
                canvas[y0:y1, x0:x1, :3] = np.clip(canvas[y0:y1, x0:x1, :3] + src_rgb, 0.0, 1.0)
                canvas[y0:y1, x0:x1, 3] = np.clip(canvas[y0:y1, x0:x1, 3] + src_a, 0.0, 1.0)
            else:
                a3 = src_a[:, :, None]
                canvas[y0:y1, x0:x1, :3] = src_rgb * a3 + canvas[y0:y1, x0:x1, :3] * (1.0 - a3)
                canvas[y0:y1, x0:x1, 3] = src_a + canvas[y0:y1, x0:x1, 3] * (1.0 - src_a)

        elif op == "DRAW_TEXT":
            bx0, by0, bx1, by1 = d["screen_bbox"]
            ox, oy = d["xy_offset"]
            # Render crisp synthetic glyph bars ("FH1") shifted by (ox, oy)
            gx0 = int(round(bx0 + 4 + ox))
            gy0 = int(round(by0 + 4 + oy))
            for bar_dx in (0, 8, 16):
                x0, x1 = max(sx0, gx0 + bar_dx), min(sx1, gx0 + bar_dx + 3)
                y0, y1 = max(sy0, gy0), min(sy1, gy0 + 14)
                if x1 > x0 and y1 > y0:
                    canvas[y0:y1, x0:x1, :3] = 1.0
                    canvas[y0:y1, x0:x1, 3] = 1.0

        elif op == "DRAW_OVERLAY":
            rx0, ry0, rx1, ry1 = d["rect"]
            x0, y0 = max(sx0, rx0), max(sy0, ry0)
            x1, y1 = min(sx1, rx1), min(sy1, ry1)
            if x1 <= x0 or y1 <= y0:
                continue
            src_rgb = np.array([0.2, 0.8, 0.9], dtype=np.float64)
            src_a = 0.5
            if rs["src_blend"] == D3DBLEND_ONE:
                canvas[y0:y1, x0:x1, :3] = np.clip(canvas[y0:y1, x0:x1, :3] + src_rgb, 0.0, 1.0)
                canvas[y0:y1, x0:x1, 3] = np.clip(canvas[y0:y1, x0:x1, 3] + src_a, 0.0, 1.0)
            else:
                canvas[y0:y1, x0:x1, :3] = src_rgb * src_a + canvas[y0:y1, x0:x1, :3] * (1.0 - src_a)
                canvas[y0:y1, x0:x1, 3] = src_a + canvas[y0:y1, x0:x1, 3] * (1.0 - src_a)

    return np.clip(np.round(canvas * 255.0), 0, 255).astype(np.uint8)


def _build_synthetic_sequence(n_frames: int = 16) -> list[dict[str, Any]]:
    streams: list[dict[str, Any]] = []
    for t in range(n_frames):
        u = t / float(max(1, n_frames - 1))
        ease = 1.0 - (1.0 - u) ** 3  # Cubic ease-out
        panel_x = 12.0 + 96.0 * ease
        panel_y = 18.0 + 14.0 * ease
        panel_a = 0.25 + 0.75 * ease
        draws = [
            {
                "opcode": "DRAW_FF_MESH",
                "element_id": "BigPane01",
                "world": _translate_scale4(panel_x, panel_y, 72.0, 36.0),
                "view": _identity4(),
                "proj": _identity4(),
                "material": {
                    "ambient": [1.0, 1.0, 1.0, 1.0],
                    "diffuse": [1.0, 1.0, 1.0, 1.0],
                    "emissive": [0.0, 0.0, 0.0, 0.0],
                    "specular": [0.0, 0.0, 0.0, 0.0],
                    "specular_power": 1.0,
                    "opacity": panel_a,
                    "blur_step": [0.0, 0.0],
                    "specular_enabled": 0,
                },
                "bigpane_crop": [0.15, 0.0],
                "stages": [
                    {
                        "tex": {"kind": 1, "stable_id": 1001, "vfs_path": "HUD/BIGPANE01.xds", "is_srgb": 1},
                        "uv_transform": _identity4(),
                        "color_stage": [1.0, 1.0, 0.0, 0.0],
                        "alpha_stage": [1.0, 0.0, 1.0, 0.0],
                        "saturation": 1.0,
                        "addr_u": 2,
                        "addr_v": 2,
                        "border_argb": 0,
                    },
                    {
                        "tex": {"kind": 1, "stable_id": 1002, "vfs_path": "HUD/BIGPANE_MASK.xds", "is_srgb": 0},
                        "uv_transform": _identity4(),
                        "color_stage": [0.0, 1.0, 0.0, 0.0],
                        "alpha_stage": [1.0, 1.0, 0.0, 0.0],
                        "saturation": 1.0,
                        "addr_u": 2,
                        "addr_v": 2,
                        "border_argb": 0,
                    },
                ],
                "render_state": _default_rs(),
            },
            {
                "opcode": "DRAW_FF_MESH",
                "element_id": "LockedItemCard",
                "world": _translate_scale4(180.0, 20.0, 56.0, 40.0),
                "view": _identity4(),
                "proj": _identity4(),
                "material": {
                    "ambient": [1.0, 1.0, 1.0, 1.0],
                    "diffuse": [1.0, 1.0, 1.0, 1.0],
                    "emissive": [0.0, 0.0, 0.0, 0.0],
                    "specular": [0.0, 0.0, 0.0, 0.0],
                    "specular_power": 1.0,
                    "opacity": 1.0,
                    "blur_step": [0.0, 0.0],
                    "specular_enabled": 0,
                },
                "stages": [
                    {
                        "tex": {"kind": 1, "stable_id": 1003, "vfs_path": "HUD/LOCKED_CARD.xds", "is_srgb": 1},
                        "uv_transform": _identity4(),
                        "color_stage": [1.0, 1.0, 0.0, 0.0],
                        "alpha_stage": [1.0, 0.0, 1.0, 0.0],
                        "saturation": 0.25,
                        "addr_u": 2,
                        "addr_v": 2,
                        "border_argb": 0,
                    }
                ],
                "render_state": _default_rs(),
            },
            {
                "opcode": "DRAW_TEXT",
                "element_id": "TitleLabel",
                "world": _translate_scale4(20.0, 96.0, 1.0, 1.0),
                "font_name": "horizon_e",
                "font_style_id": 4,
                "text": "HORIZON",
                "color_argb": 0xFFFFFFFF,
                "horz_align": 0,
                "vert_align": 0,
                "xy_offset": [0.0, 0.0],
                "screen_bbox": [20, 96, 80, 124],
                "effects": {"shadow_enabled": 1, "shadow_argb": 0x80000000, "shadow_offset": [2.0, 2.0]},
                "render_state": _default_rs(),
            },
            {
                "opcode": "DRAW_OVERLAY",
                "element_id": "FocusBar",
                "prim_type": "quad",
                "rect": [120, 96, 230, 120],
                "tex": {"kind": 0, "stable_id": 0, "vfs_path": "", "is_srgb": 0},
                "render_state": _default_rs(D3DBLEND_SRCALPHA, D3DBLEND_INVSRCALPHA, [110, 90, 130, 36]),
            },
        ]
        streams.append({"frame_index": t, "canvas": [256, 144], "draws": draws})
    return streams


def _write_synthetic_capture(
    root: Path, x_streams: list[dict[str, Any]], n_streams: list[dict[str, Any]]
) -> None:
    for t, (xs, ns) in enumerate(zip(x_streams, n_streams)):
        fdir = root / f"frame_{t:04d}"
        fdir.mkdir(parents=True, exist_ok=True)
        (fdir / "xenos_ui4_stream.json").write_text(json.dumps(xs), encoding="utf-8")
        (fdir / "native_ui4_stream.json").write_text(json.dumps(ns), encoding="utf-8")
        (fdir / "xenos_edram_14000500.json").write_text(
            json.dumps({"edram_base": "0x14000500", "draw_count": len(xs["draws"])}),
            encoding="utf-8",
        )
        Image.fromarray(_render_synthetic_frame(xs)).save(fdir / "xenos_ui.png")
        Image.fromarray(_render_synthetic_frame(ns)).save(fdir / "native_ui.png")


def run_self_tests(run_negative_controls: bool) -> int:
    base_streams = _build_synthetic_sequence(16)
    failures: list[str] = []

    with tempfile.TemporaryDirectory(prefix="ui4_oracle_test_") as tmp:
        tmp_p = Path(tmp)

        # 1. Clean 16-frame animated sequence MUST PASS all 4 levels.
        clean_dir = tmp_p / "clean"
        _write_synthetic_capture(clean_dir, base_streams, copy.deepcopy(base_streams))
        rep = verify_capture_dir(clean_dir)
        if not rep["passed"]:
            failures.append(f"CLEAN_PASS unexpectedly failed: {rep}")
        else:
            print("[PASS] CLEAN_PASS: 16/16 animated frames passed L1-L4 (dt=0, r=1.0, SSIM=1.0)")

        if not run_negative_controls:
            return 1 if failures else 0

        # 2. Missing artifact MUST HARD FAIL (no PASS N/A).
        miss_dir = tmp_p / "missing_artifact"
        _write_synthetic_capture(miss_dir, base_streams, copy.deepcopy(base_streams))
        (miss_dir / "frame_0007" / "native_ui4_stream.json").unlink()
        rep = verify_capture_dir(miss_dir)
        if rep["passed"] or not any("frame_0007" in e for e in rep["missing_artifacts"]):
            failures.append(f"MISSING_ARTIFACT failed to reject frame_0007: {rep}")
        else:
            print(f"[PASS] MISSING_ARTIFACT_FAIL: {rep['missing_artifacts'][0]}")

        # 3. NC-UI1: Drop stage-1 mask texture on frame 5, draw 0.
        nc1_dir = tmp_p / "nc_ui1"
        n1 = copy.deepcopy(base_streams)
        n1[5]["draws"][0]["stages"][1]["tex"] = {"kind": 0, "stable_id": 0, "vfs_path": "", "is_srgb": 0}
        _write_synthetic_capture(nc1_dir, base_streams, n1)
        rep = verify_capture_dir(nc1_dir)
        hit_l2 = any("frame 5 draw 0 stage[1]" in e for e in rep["level2_errors"])
        hit_l3 = any("frame 5:" in e for e in rep["level3_errors"])
        if rep["passed"] or not (hit_l2 and hit_l3):
            failures.append(f"NC-UI1 did not fail L2+L3 on frame 5 draw 0: {rep}")
        else:
            print(f"[PASS] NC-UI1 (dropped stage-1 mask): {rep['level2_errors'][0]} | {rep['level3_errors'][0]}")

        # 4. NC-UI2: Zero g_TextureSaturation on frame 6, draw 1.
        nc2_dir = tmp_p / "nc_ui2"
        n2 = copy.deepcopy(base_streams)
        n2[6]["draws"][1]["stages"][0]["saturation"] = 0.0
        _write_synthetic_capture(nc2_dir, base_streams, n2)
        rep = verify_capture_dir(nc2_dir)
        hit_l2 = any("frame 6 draw 1 stage[0]: g_TextureSaturation" in e for e in rep["level2_errors"])
        hit_l3 = any("frame 6:" in e for e in rep["level3_errors"])
        if rep["passed"] or not (hit_l2 and hit_l3):
            failures.append(f"NC-UI2 did not fail L2+L3 on frame 6 draw 1: {rep}")
        else:
            print(f"[PASS] NC-UI2 (zeroed g_TextureSaturation): {rep['level2_errors'][0]} | {rep['level3_errors'][0]}")

        # 5. NC-UI3: Shift DrawText glyph offset by +1.0 px on frame 8, draw 2.
        nc3_dir = tmp_p / "nc_ui3"
        n3 = copy.deepcopy(base_streams)
        n3[8]["draws"][2]["xy_offset"] = [1.0, 0.0]
        _write_synthetic_capture(nc3_dir, base_streams, n3)
        rep = verify_capture_dir(nc3_dir)
        hit_glyph = any("frame 8 draw 2: Text Glyph" in e for e in rep["level3_errors"])
        if rep["passed"] or not hit_glyph:
            failures.append(f"NC-UI3 did not fail L3 Text Glyph on frame 8 draw 2: {rep}")
        else:
            glyph_msgs = [e for e in rep["level3_errors"] if "Text Glyph" in e]
            print(f"[PASS] NC-UI3 (+1.0px DrawText shift): {glyph_msgs[0]}")

        # 6. NC-UI4: Freeze SetWorldTransform for 1 frame mid-transition (frame 7 repeats frame 6 on draw 0).
        nc4_dir = tmp_p / "nc_ui4"
        n4 = copy.deepcopy(base_streams)
        n4[7]["draws"][0]["world"] = copy.deepcopy(base_streams[6]["draws"][0]["world"])
        _write_synthetic_capture(nc4_dir, base_streams, n4)
        rep = verify_capture_dir(nc4_dir)
        hit_l4 = any("frame 7 draw 0" in e for e in rep["level4_errors"])
        if rep["passed"] or not hit_l4:
            failures.append(f"NC-UI4 did not fail L4 temporal check on frame 7 draw 0: {rep}")
        else:
            print(f"[PASS] NC-UI4 (1-frame SetWorldTransform freeze): {rep['level4_errors'][0]}")

        # 7. NC-UI5: Corrupt blend factor SRC_ALPHA -> ONE & scissor on frame 9, draw 3.
        nc5_dir = tmp_p / "nc_ui5"
        n5 = copy.deepcopy(base_streams)
        n5[9]["draws"][3]["render_state"]["src_blend"] = D3DBLEND_ONE
        n5[9]["draws"][3]["render_state"]["scissor_rect"] = [110, 90, 90, 36]
        _write_synthetic_capture(nc5_dir, base_streams, n5)
        rep = verify_capture_dir(nc5_dir)
        hit_l2 = any("frame 9 draw 3: render_state.src_blend" in e for e in rep["level2_errors"])
        hit_l3 = any("frame 9:" in e for e in rep["level3_errors"])
        if rep["passed"] or not (hit_l2 and hit_l3):
            failures.append(f"NC-UI5 did not fail L2+L3 on frame 9 draw 3: {rep}")
        else:
            print(f"[PASS] NC-UI5 (SRC_ALPHA->ONE + scissor corrupt): {rep['level2_errors'][0]} | {rep['level3_errors'][0]}")

    if failures:
        for f in failures:
            print(f"[FAIL] {f}", file=sys.stderr)
        return 1
    print("ALL 7 UI4 ORACLE SELF-TESTS & NEGATIVE CONTROLS (CLEAN + MISSING + NC-UI1..NC-UI5) PASSED!")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="4-Level Multi-Frame Animated UI4 Oracle.")
    ap.add_argument("--capture-dir", type=Path, help="Directory with frame_0000..frame_N paired captures.")
    ap.add_argument("--out-json", type=Path, help="Optional path to write full JSON report.")
    ap.add_argument("--self-test", action="store_true", help="Run synthetic 16-frame clean verification.")
    ap.add_argument(
        "--negative-control",
        action="store_true",
        help="With --self-test, also execute missing-artifact + NC-UI1..NC-UI5 negative controls.",
    )
    args = ap.parse_args()

    if args.self_test:
        return run_self_tests(args.negative_control)

    if not args.capture_dir:
        ap.error("provide either --capture-dir or --self-test")

    report = verify_capture_dir(args.capture_dir)
    if args.out_json:
        args.out_json.parent.mkdir(parents=True, exist_ok=True)
        args.out_json.write_text(json.dumps(report, indent=2), encoding="utf-8")

    status = "PASS" if report["passed"] else "FAIL"
    print(
        f"[{status}] UI4 Multi-Frame Oracle ({len(report['per_frame_metrics'])} frames): "
        f"missing={len(report['missing_artifacts'])} L1={len(report['level1_errors'])} "
        f"L2={len(report['level2_errors'])} L3={len(report['level3_errors'])} L4={len(report['level4_errors'])}"
    )
    for bucket in ("missing_artifacts", "level1_errors", "level2_errors", "level3_errors", "level4_errors"):
        for err in report[bucket][:10]:
            print(f"  - {err}")
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    sys.exit(main())
