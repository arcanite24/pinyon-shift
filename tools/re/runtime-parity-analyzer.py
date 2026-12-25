#!/usr/bin/env python3
"""FH1 TU4 Deterministic 5-Layer Runtime Parity Analyzer.

Analyzes synchronized Paired Parity Bundles (xenos.fh1frame + guest_state.json +
native_manifest.json + native_depth.f32 + optional compare PNGs) and Layer 5
temporal_trace.jsonl logs across 5 deterministic verification layers:

  Layer 1: Scene & Entity Graph Diff (camera, cars, crowds, anims, particles, OIDs, strict retail)
  Layer 2: Whole-Frame Xenos .fxobj Technique Census, Active CTAB Samplers & Zero-Fallback Gate
  Layer 3: Live Shader Constant Bank Diff (Xenos c196..c251 <-> Guest PPC <-> Native UBO)
  Layer 4: Depth Buffer Diff (F32D meters) & Perceptual LDR-FLIP Error Map + Hotspots
  Layer 5: Temporal Lifecycle Leak, Zero-Untextured Residency & ToD/Exposure Cliff Detector

Includes mandatory built-in --negative-control defect injection across all 5 layers.
"""
from __future__ import annotations

import argparse
import copy
import importlib.util
import json
import math
import struct
import sys
from collections import Counter, defaultdict
from pathlib import Path
from typing import Any

import numpy as np
from PIL import Image

TOOLS_RE = Path(__file__).resolve().parent

# Retail FrameFlags bitmask (shift/forzatech_render_hud_types.h)
FLAG_AUTH_ANIM_PGEO = 1 << 0
FLAG_AUTH_CROWDS = 1 << 1
FLAG_AUTH_SKIDMARKS = 1 << 2
FLAG_AUTH_PARTICLES = 1 << 3
FLAG_AUTH_WORLD_OIDS = 1 << 4
FLAG_AUTH_LIGHTING = 1 << 5
FLAG_AUTH_HUD = 1 << 6

# Retail TU4 lighting/fog constant bank registers (VS/PS)
RETAIL_LIGHTING_REGS: dict[str, int] = {
    "sky_color": 196,
    "ground_color": 197,
    "emissive_switch": 213,
    "fog_consts2": 214,
    "fog_scatter": 215,
    "amb_color": 221,
    "road_spec_params2": 224,
    "fog_params": 241,
    "fog_color": 242,
    "v2_lightmap_col2": 248,
    "sun_dir": 250,
    "sun_color": 251,
}


def _load_re_module(name: str, filename: str):
    if name in sys.modules:
        return sys.modules[name]
    path = TOOLS_RE / filename
    spec = importlib.util.spec_from_file_location(name, path)
    assert spec and spec.loader, f"Failed to load {path}"
    mod = importlib.util.module_from_spec(spec)
    sys.modules[name] = mod
    spec.loader.exec_module(mod)
    return mod


def _vec_l2(a: list[float], b: list[float], n: int | None = None) -> float:
    k = min(len(a), len(b)) if n is None else min(n, len(a), len(b))
    if k <= 0:
        return 0.0
    return math.sqrt(sum((float(a[i]) - float(b[i])) ** 2 for i in range(k)))


def _vec_max_abs(a: list[float], b: list[float], n: int | None = None) -> float:
    k = min(len(a), len(b)) if n is None else min(n, len(a), len(b))
    if k <= 0:
        return 0.0
    return max(abs(float(a[i]) - float(b[i])) for i in range(k))


def _angle_deg(a: list[float], b: list[float]) -> float:
    la = math.sqrt(sum(float(a[i]) ** 2 for i in range(3)))
    lb = math.sqrt(sum(float(b[i]) ** 2 for i in range(3)))
    if la < 1e-6 or lb < 1e-6:
        return 0.0
    dot = sum((float(a[i]) / la) * (float(b[i]) / lb) for i in range(3))
    dot = max(-1.0, min(1.0, dot))
    return math.degrees(math.acos(dot))


# ---------------------------------------------------------------------------
# Layer 1: Scene & Entity Graph Diff
# ---------------------------------------------------------------------------
def analyze_layer1_scene(
    guest: dict[str, Any],
    native: dict[str, Any],
    enforce_strict_retail: bool = True,
) -> dict[str, Any]:
    issues: list[dict[str, Any]] = []

    # 1. Strict retail lock audit
    strict = native.get("strict_retail_audit") or native.get("strict_retail") or {}
    strict_clean = bool(strict.get("strict_clean", strict.get("clean", True)))
    strict_violations = list(strict.get("violations") or [])
    if enforce_strict_retail and (not strict_clean or strict_violations):
        issues.append({
            "layer": 1,
            "severity": "error",
            "category": "strict_retail",
            "message": f"Strict-retail violations active: {', '.join(strict_violations) or 'non-clean'}",
            "violations": strict_violations,
        })

    # 2. Camera parity
    g_cam = guest.get("camera") or {}
    n_cam = native.get("camera") or {}
    g_eye = g_cam.get("eye_d") or g_cam.get("eye_world") or [0, 0, 0]
    n_eye = n_cam.get("eye_world") or n_cam.get("eye_d") or [0, 0, 0]
    g_vp = g_cam.get("view_proj_d") or g_cam.get("view_proj") or []
    n_vp = n_cam.get("view_proj") or n_cam.get("view_proj_d") or []
    eye_delta_m = _vec_l2(g_eye, n_eye, 3)
    vp_max_delta = _vec_max_abs(g_vp, n_vp, 16)
    if eye_delta_m > 0.05:
        issues.append({
            "layer": 1,
            "severity": "error",
            "category": "camera",
            "message": f"Camera eye_d mismatch: delta={eye_delta_m:.4f} m (> 0.05 m)",
        })
    if vp_max_delta > 1e-3:
        issues.append({
            "layer": 1,
            "severity": "error",
            "category": "camera",
            "message": f"Camera view_proj_d max element delta={vp_max_delta:.6f} (> 1e-3)",
        })

    # 3. Cars roster diff by stable_id
    g_ent = guest.get("entities") or {}
    n_ent = native.get("entities") or {}
    g_cars = {int(c["stable_id"]): c for c in (g_ent.get("cars") or []) if "stable_id" in c}
    n_cars = {int(c["stable_id"]): c for c in (n_ent.get("cars") or []) if "stable_id" in c}
    missing_cars = sorted(set(g_cars) - set(n_cars))
    extra_cars = sorted(set(n_cars) - set(g_cars))
    unloaded_cars: list[int] = []
    car_pos_mismatches: list[dict[str, Any]] = []

    for sid in missing_cars:
        gc = g_cars[sid]
        issues.append({
            "layer": 1,
            "severity": "error",
            "category": "cars",
            "message": f"Missing car stable_id={sid} (car_id={gc.get('car_id')}, media='{gc.get('media_name', '')}') in native",
            "stable_id": sid,
        })
    for sid in extra_cars:
        issues.append({
            "layer": 1,
            "severity": "warn",
            "category": "cars",
            "message": f"Extra car stable_id={sid} present in native but absent in guest",
            "stable_id": sid,
        })
    for sid in sorted(set(g_cars) & set(n_cars)):
        gc, nc = g_cars[sid], n_cars[sid]
        if not bool(nc.get("asset_loaded", True)):
            unloaded_cars.append(sid)
            issues.append({
                "layer": 1,
                "severity": "error",
                "category": "cars",
                "message": f"Car stable_id={sid} (media='{gc.get('media_name', '')}') has asset_loaded=false",
                "stable_id": sid,
            })
        dpos = _vec_l2(gc.get("pos", [0, 0, 0]), nc.get("pos", [0, 0, 0]), 3)
        if dpos > 0.15:
            car_pos_mismatches.append({"stable_id": sid, "delta_m": round(dpos, 4)})
            issues.append({
                "layer": 1,
                "severity": "error",
                "category": "cars",
                "message": f"Car stable_id={sid} position mismatch: delta={dpos:.4f} m (> 0.15 m)",
                "stable_id": sid,
            })

    # 4. Authority-flagged subsystem entity diffs
    flags = int(guest.get("frame_flags", 0))
    n_fb = native.get("fallbacks") or {}
    g_crowds = int(g_ent.get("crowd_spectator_count", 0))
    n_crowds_reconciled = int(n_ent.get("reconciled_crowd_spectators", n_ent.get("crowd_spectators", 0)))
    n_crowds_visible = int(n_ent.get("visible_crowd_spectators", n_crowds_reconciled))
    if (flags & FLAG_AUTH_CROWDS) and g_crowds > 0 and n_crowds_reconciled == 0:
        issues.append({
            "layer": 1,
            "severity": "error",
            "category": "crowds",
            "message": f"AUTH_CROWDS active with {g_crowds} guest spectators but native reconciled 0",
        })

    g_parts = int(g_ent.get("particle_count", 0))
    n_parts = int(n_ent.get("live_particles", 0))
    p_unresolved = int(n_fb.get("particle_unresolved_effects", 0))
    p_rejected = int(n_fb.get("particle_rejected_count", 0))
    if (flags & FLAG_AUTH_PARTICLES) and g_parts > 0 and n_parts == 0:
        issues.append({
            "layer": 1,
            "severity": "error",
            "category": "particles",
            "message": f"AUTH_PARTICLES active with {g_parts} guest particles but native reports 0 live_particles",
        })
    if (flags & FLAG_AUTH_PARTICLES) and p_unresolved > 0:
        issues.append({
            "layer": 1,
            "severity": "error",
            "category": "particles",
            "message": f"AUTH_PARTICLES has {p_unresolved} unresolved guest particle effects (rejected={p_rejected})",
        })

    g_oids = int(g_ent.get("hidden_world_oid_count", 0))
    n_oids = int(n_ent.get("hidden_world_oid_count", 0))
    g_oid_hash = int(g_ent.get("hidden_world_oids_hash", 0))
    n_oid_hash = int(n_ent.get("hidden_world_oids_hash", 0))
    if (flags & FLAG_AUTH_WORLD_OIDS) and (g_oids != n_oids or (g_oids > 0 and g_oid_hash != n_oid_hash)):
        issues.append({
            "layer": 1,
            "severity": "error",
            "category": "world_oids",
            "message": f"Hidden world OID mismatch: guest=({g_oids}, hash={g_oid_hash}) vs native=({n_oids}, hash={n_oid_hash})",
        })

    g_anim = int(g_ent.get("animated_object_count", 0))
    n_anim = int(n_ent.get("anim_object_count", 0))
    if (flags & FLAG_AUTH_ANIM_PGEO) and g_anim != n_anim:
        issues.append({
            "layer": 1,
            "severity": "error",
            "category": "anim_pgeo",
            "message": f"Animated object count mismatch: guest={g_anim} vs native={n_anim}",
        })

    passed = not any(i["severity"] == "error" for i in issues)
    return {
        "passed": passed,
        "strict_retail_clean": strict_clean,
        "strict_retail_violations": strict_violations,
        "camera_eye_delta_m": round(eye_delta_m, 6),
        "camera_vp_max_delta": round(vp_max_delta, 6),
        "guest_cars": len(g_cars),
        "native_cars": len(n_cars),
        "missing_cars": missing_cars,
        "extra_cars": extra_cars,
        "unloaded_cars": unloaded_cars,
        "car_pos_mismatches": car_pos_mismatches,
        "crowd_counts": {
            "guest": g_crowds,
            "native": n_crowds_reconciled,
            "visible": n_crowds_visible,
            "auth": bool(flags & FLAG_AUTH_CROWDS),
        },
        "particle_counts": {
            "guest": g_parts,
            "native": n_parts,
            "unresolved_effects": p_unresolved,
            "rejected": p_rejected,
            "auth": bool(flags & FLAG_AUTH_PARTICLES),
        },
        "hidden_world_oids": {"guest": g_oids, "native": n_oids, "hash_match": g_oid_hash == n_oid_hash},
        "anim_objects": {"guest": g_anim, "native": n_anim, "auth": bool(flags & FLAG_AUTH_ANIM_PGEO)},
        "issues": issues,
    }


# ---------------------------------------------------------------------------
# Layer 2: Whole-Frame .fxobj Technique Census & Zero-Fallback Gate
# ---------------------------------------------------------------------------
def analyze_layer2_draws(
    native: dict[str, Any],
    xenos_dump_path: Path | None,
    fx_multi: dict[bytes, list[tuple[Path, dict]]] | None = None,
) -> tuple[dict[str, Any], dict[str, list[float]]]:
    """Returns (layer2_report, xenos_world_lighting_regs)."""
    issues: list[dict[str, Any]] = []
    draws_sum = native.get("draws_summary") or {}
    fallbacks = native.get("fallbacks") or {}
    n_ent = native.get("entities") or {}

    # Hard Zero-Fallback Gate (read fallbacks block first, fallback to draws_summary for synthetic tests)
    white_draws = int(fallbacks.get("placeholder_white_draws", draws_sum.get("placeholder_white_draws", 0)))
    layer_fb = int(fallbacks.get("layer_fallback_draws", draws_sum.get("layer_fallback_draws", 0)))
    upload_pending = int(fallbacks.get("upload_queue_pending", draws_sum.get("upload_queue_pending", 0)))
    draws_drawn = int(draws_sum.get("draws_drawn", 0))
    resident_draws = int(draws_sum.get("resident_draws", 0))

    if white_draws > 0:
        issues.append({
            "layer": 2,
            "severity": "error",
            "category": "zero_fallback",
            "message": f"placeholder_white_draws={white_draws} (> 0): untextured fallback geometry rendered",
        })
    if layer_fb > 0:
        issues.append({
            "layer": 2,
            "severity": "error",
            "category": "zero_fallback",
            "message": f"layer_fallback_draws={layer_fb} (> 0): material texture layer fallback triggered",
        })
    if upload_pending > 0:
        issues.append({
            "layer": 2,
            "severity": "warn",
            "category": "streaming_drain",
            "message": f"upload_queue_pending={upload_pending} (> 0): async texture streaming still draining",
        })
    if draws_drawn == 0 and not bool(n_ent.get("showroom_mode", native.get("showroom_mode", False))):
        issues.append({
            "layer": 2,
            "severity": "error",
            "category": "empty_frame",
            "message": "draws_drawn=0 on non-showroom frame",
        })

    xenos_census: dict[str, Any] = {"available": False}
    xenos_world_regs: dict[str, list[float]] = {}

    if xenos_dump_path and xenos_dump_path.exists():
        pixel_inspect = _load_re_module("inspect_fh1_pixel", "inspect-fh1-pixel.py")
        verify_draws = _load_re_module("verify_fh1_frame_draws", "verify-fh1-frame-draws.py")
        _, regs, init_sh, pkts, mem = pixel_inspect.read_frame_dump(xenos_dump_path)
        draws = pixel_inspect.walk_draws(regs, init_sh, pkts, mem, predicate=True)

        family_counts: Counter[str] = Counter()
        family_indices: Counter[str] = Counter()
        family_samplers: dict[str, set[str]] = defaultdict(set)
        blend_counts: Counter[str] = Counter()
        matched_draws = 0
        unmatched_draws = 0

        # Collect median/representative lighting register bank from world draws (3D scene draws with sunDir c250)
        reg_samples: dict[str, list[list[float]]] = defaultdict(list)

        for d in draws:
            blend = verify_draws.decode_blend_mode(int(d["blend_control"]), int(d["color_control"]))
            blend_counts[blend] += 1
            ps_code = d.get("ps_code")
            matches = fx_multi.get(ps_code, []) if (fx_multi is not None and ps_code) else []
            if matches:
                matched_draws += 1
                eff_names = sorted({p.stem for p, _ in matches})
                fam = eff_names[0] if len(eff_names) == 1 else f"{eff_names[0]}(+{len(eff_names)-1})"
                family_counts[fam] += 1
                family_indices[fam] += int(d.get("count", 0))
                ctab = matches[0][1].get("ctab", {})
                for s in verify_draws.extract_ps_active_samplers(matches[0][1], ctab):
                    if 0 <= s["slot"] <= 7:
                        family_samplers[fam].add(f"s{s['slot']}:{s['name']}")
            else:
                unmatched_draws += 1
                family_counts["<unmatched_ps>"] += 1
                family_indices["<unmatched_ps>"] += int(d.get("count", 0))

            # Sample world PS/VS constant bank c196..c251 when sunDir c250 looks like a valid unit vector
            ps_c = d.get("ps_c", ())
            vs_c = d.get("vs_c", ())
            if len(ps_c) >= 252 * 4:
                sdir = [float(ps_c[250 * 4 + k]) for k in range(3)]
                slen = math.sqrt(sum(v * v for v in sdir))
                if 0.90 <= slen <= 1.10 and int(d.get("count", 0)) >= 30:
                    for name, reg_idx in RETAIL_LIGHTING_REGS.items():
                        src = vs_c if (name in ("fog_params", "fog_consts2") and len(vs_c) >= (reg_idx + 1) * 4) else ps_c
                        if len(src) >= (reg_idx + 1) * 4:
                            val = [float(src[reg_idx * 4 + k]) for k in range(4)]
                            if all(math.isfinite(x) for x in val):
                                reg_samples[name].append(val)

        for name, samples in reg_samples.items():
            if samples:
                arr = np.array(samples, dtype=np.float64)
                xenos_world_regs[name] = [round(float(x), 5) for x in np.median(arr, axis=0)]

        top_families = []
        for fam, cnt in family_counts.most_common(25):
            top_families.append({
                "effect": fam,
                "draws": cnt,
                "triangles_est": family_indices[fam] // 3,
                "active_material_samplers": sorted(family_samplers.get(fam, set())),
            })

        xenos_census = {
            "available": True,
            "total_xenos_draws": len(draws),
            "matched_fxobj_draws": matched_draws,
            "unmatched_fxobj_draws": unmatched_draws,
            "unique_fxobj_families": len([k for k in family_counts if k != "<unmatched_ps>"]),
            "blend_modes": dict(blend_counts),
            "top_families": top_families,
            "lighting_sample_draws": len(reg_samples.get("sun_dir", [])),
        }

    passed = not any(i["severity"] == "error" for i in issues)
    return (
        {
            "passed": passed,
            "zero_fallback_clean": (white_draws == 0 and layer_fb == 0),
            "placeholder_white_draws": white_draws,
            "layer_fallback_draws": layer_fb,
            "upload_queue_pending": upload_pending,
            "native_draws_drawn": draws_drawn,
            "native_resident_draws": resident_draws,
            "xenos_census": xenos_census,
            "issues": issues,
        },
        xenos_world_regs,
    )


# ---------------------------------------------------------------------------
# Layer 3: Live Shader Constant Bank Diff
# ---------------------------------------------------------------------------
def analyze_layer3_constants(
    guest: dict[str, Any],
    native: dict[str, Any],
    xenos_regs: dict[str, list[float]] | None = None,
) -> dict[str, Any]:
    issues: list[dict[str, Any]] = []
    comparisons: dict[str, Any] = {}

    g_auth = guest.get("auth_lighting") or {}
    n_lp = native.get("lighting_and_post") or {}
    auth_valid = bool(g_auth.get("valid", False))
    n_emissive = n_lp.get("emissive_switch", [0, 0, 0, 0])
    native_auth_active = len(n_emissive) >= 2 and float(n_emissive[1]) > 0.5

    if auth_valid and not native_auth_active:
        issues.append({
            "layer": 3,
            "severity": "error",
            "category": "auth_lighting",
            "message": "Guest auth_lighting is valid but native did not activate AUTH_LIGHTING path",
        })

    # Sun direction angular diff (guest c250 vs native sun_dir)
    if auth_valid:
        g_sdir = g_auth.get("sun_dir_c250", [0, 1, 0, 0])
        n_sdir = n_lp.get("sun_dir", [0, 1, 0])
        ang = _angle_deg(g_sdir, n_sdir)
        comparisons["sun_dir_deg"] = round(ang, 4)
        if ang > 1.5:
            issues.append({
                "layer": 3,
                "severity": "error",
                "category": "lighting_constant",
                "message": f"sun_dir angular error={ang:.2f} deg (> 1.5 deg)",
            })

        # RGB / vec3 constant comparisons (guest c-register vs native UBO)
        rgb_pairs = [
            ("sun_color", "sun_color_c251", "sun_color", 0.15),
            ("amb_color", "amb_color_c221", "amb_color", 0.08),
            ("sky_color", "sky_color_c196", "sky_color", 0.08),
            ("ground_color", "ground_color_c197", "ground_color", 0.08),
            ("fog_color", "fog_color_c242", "fog_color", 0.08),
            ("fog_scatter", "fog_color2_c215", "fog_scatter", 0.12),
        ]
        for label, g_key, n_key, tol in rgb_pairs:
            gv = g_auth.get(g_key)
            nv = n_lp.get(n_key)
            if gv and nv:
                diff = _vec_l2(gv, nv, 3)
                scale = max(1.0, _vec_l2(gv, [0.0, 0.0, 0.0], 3))
                rel = diff / scale
                comparisons[label] = {
                    "guest": [round(float(x), 4) for x in gv[:3]],
                    "native": [round(float(x), 4) for x in nv[:3]],
                    "l2": round(diff, 5),
                    "rel": round(rel, 5),
                }
                if rel > tol and diff > tol:
                    issues.append({
                        "layer": 3,
                        "severity": "error",
                        "category": "lighting_constant",
                        "message": f"{label} mismatch: L2={diff:.4f} (rel={rel:.3f} > {tol}) guest={comparisons[label]['guest']} native={comparisons[label]['native']}",
                    })

        # Emissive threshold (c213.x)
        g_em = g_auth.get("emissive_switch_c213", [0, 0, 0, 0])
        if len(g_em) >= 1 and len(n_emissive) >= 1:
            ediff = abs(float(g_em[0]) - float(n_emissive[0]))
            comparisons["emissive_threshold_diff"] = round(ediff, 5)
            if ediff > 0.05:
                issues.append({
                    "layer": 3,
                    "severity": "error",
                    "category": "lighting_constant",
                    "message": f"emissive_switch.x mismatch: guest={g_em[0]:.4f} vs native={n_emissive[0]:.4f}",
                })

    # 3-way triangulation against live Xenos GPU registers from xenos.fh1frame
    xenos_triangulation: dict[str, Any] = {}
    if xenos_regs:
        for reg_name in ("sun_dir", "sun_color", "amb_color", "sky_color", "ground_color", "fog_color"):
            xv = xenos_regs.get(reg_name)
            nv = n_lp.get(reg_name)
            if xv and nv:
                if reg_name == "sun_dir":
                    ang = _angle_deg(xv, nv)
                    xenos_triangulation["sun_dir_xenos_vs_native_deg"] = round(ang, 4)
                    if ang > 2.5:
                        issues.append({
                            "layer": 3,
                            "severity": "warn",
                            "category": "xenos_reg_drift",
                            "message": f"Xenos GPU c250 sun_dir vs native differs by {ang:.2f} deg",
                        })
                else:
                    diff = _vec_l2(xv, nv, 3)
                    xenos_triangulation[f"{reg_name}_xenos_vs_native_l2"] = round(diff, 5)

    passed = not any(i["severity"] == "error" for i in issues)
    return {
        "passed": passed,
        "guest_auth_valid": auth_valid,
        "native_auth_active": native_auth_active,
        "comparisons": comparisons,
        "xenos_gpu_triangulation": xenos_triangulation,
        "issues": issues,
    }


# ---------------------------------------------------------------------------
# Layer 4: Depth Buffer Diff (F32D) & Perceptual LDR-FLIP
# ---------------------------------------------------------------------------
def read_f32d(path: Path) -> np.ndarray:
    raw = path.read_bytes()
    if len(raw) < 16:
        raise ValueError(f"F32D file too small: {path}")
    magic, w, h, _flags = struct.unpack("<4I", raw[:16])
    if magic != 0x44323346:
        raise ValueError(f"Invalid F32D magic 0x{magic:08X} in {path}")
    arr = np.frombuffer(raw, dtype="<f4", offset=16)
    if arr.size != w * h:
        raise ValueError(f"F32D size mismatch: expected {w*h}, got {arr.size}")
    return arr.reshape((h, w))


def _srgb_to_linear(c: np.ndarray) -> np.ndarray:
    return np.where(c <= 0.04045, c / 12.92, np.power(np.clip((c + 0.055) / 1.055, 0.0, None), 2.4))


def _linear_rgb_to_lab(rgb: np.ndarray) -> np.ndarray:
    # sRGB D65 -> XYZ -> CIELab
    r, g, b = rgb[..., 0], rgb[..., 1], rgb[..., 2]
    x = (0.4124564 * r + 0.3575761 * g + 0.1804375 * b) / 0.95047
    y = (0.2126729 * r + 0.7151522 * g + 0.0721750 * b) / 1.00000
    z = (0.0193339 * r + 0.1191920 * g + 0.9503041 * b) / 1.08883
    eps = 216.0 / 24389.0
    kap = 24389.0 / 27.0

    def f(t: np.ndarray) -> np.ndarray:
        return np.where(t > eps, np.cbrt(np.clip(t, 0.0, None)), (kap * t + 16.0) / 116.0)

    fx, fy, fz = f(x), f(y), f(z)
    L = 116.0 * fy - 16.0
    a = 500.0 * (fx - fy)
    bb = 200.0 * (fy - fz)
    return np.stack([L, a, bb], axis=-1)


def _box_blur3(img: np.ndarray) -> np.ndarray:
    p = np.pad(img, ((1, 1), (1, 1), (0, 0)), mode="edge")
    return (
        p[:-2, :-2] + p[:-2, 1:-1] + p[:-2, 2:]
        + p[1:-1, :-2] + p[1:-1, 1:-1] + p[1:-1, 2:]
        + p[2:, :-2] + p[2:, 1:-1] + p[2:, 2:]
    ) / 9.0


def compute_ldr_flip_map(ref_rgb_u8: np.ndarray, test_rgb_u8: np.ndarray) -> tuple[np.ndarray, str]:
    """Compute per-pixel LDR-FLIP error map in [0, 1]. Uses flip_evaluator if available, else numpy."""
    try:
        import flip_evaluator  # type: ignore

        ref_f = ref_rgb_u8.astype(np.float32) / 255.0
        tst_f = test_rgb_u8.astype(np.float32) / 255.0
        err_map, _, _ = flip_evaluator.evaluate(ref_f, tst_f, "LDR")
        return np.clip(err_map.astype(np.float32), 0.0, 1.0), "flip_evaluator"
    except Exception:
        pass

    # Clean numpy perceptual FLIP-inspired color + edge/feature error (Andersson et al. 2020)
    ref_lin = _srgb_to_linear(ref_rgb_u8.astype(np.float32) / 255.0)
    tst_lin = _srgb_to_linear(test_rgb_u8.astype(np.float32) / 255.0)

    # Spatial CSF low-pass prefilter (3x3 box approx)
    ref_csf = _box_blur3(ref_lin)
    tst_csf = _box_blur3(tst_lin)

    ref_lab = _linear_rgb_to_lab(ref_csf)
    tst_lab = _linear_rgb_to_lab(tst_csf)
    dlab = ref_lab - tst_lab
    # HyAB-style hybrid L1/L2 perceptual color distance normalized to [0, 1]
    de = np.abs(dlab[..., 0]) + np.sqrt(dlab[..., 1] ** 2 + dlab[..., 2] ** 2 + 1e-8)
    ec = np.clip(de / 100.0, 0.0, 1.0) ** 0.7

    # Edge / feature difference on luminance
    ref_y = 0.2126 * ref_lin[..., 0] + 0.7152 * ref_lin[..., 1] + 0.0722 * ref_lin[..., 2]
    tst_y = 0.2126 * tst_lin[..., 0] + 0.7152 * tst_lin[..., 1] + 0.0722 * tst_lin[..., 2]
    ry_gx = np.diff(ref_y, axis=1, prepend=ref_y[:, :1])
    ry_gy = np.diff(ref_y, axis=0, prepend=ref_y[:1, :])
    ty_gx = np.diff(tst_y, axis=1, prepend=tst_y[:, :1])
    ty_gy = np.diff(tst_y, axis=0, prepend=tst_y[:1, :])
    ef = np.clip(np.sqrt((ry_gx - ty_gx) ** 2 + (ry_gy - ty_gy) ** 2) * 1.5, 0.0, 1.0) ** 0.5

    # Combine color & feature errors (FLIP equation: ec^(1 - ef))
    flip_map = np.power(np.clip(ec, 1e-6, 1.0), 1.0 - ef) * (ec > 1e-5)
    return np.clip(flip_map.astype(np.float32), 0.0, 1.0), "numpy_ldr_flip"


def save_heatmap_png(err_map: np.ndarray, out_path: Path) -> None:
    out_path.parent.mkdir(parents=True, exist_ok=True)
    v = np.clip(err_map, 0.0, 1.0)
    # Simple perceptual magma-like ramp (black -> purple -> orange -> yellow)
    r = np.clip(v * 2.2, 0.0, 1.0)
    g = np.clip((v - 0.35) * 1.8, 0.0, 1.0)
    b = np.clip(np.sin(v * math.pi) * 0.85, 0.0, 1.0)
    rgb = (np.stack([r, g, b], axis=-1) * 255.0).astype(np.uint8)
    Image.fromarray(rgb, mode="RGB").save(out_path)


def analyze_layer4_depth_and_visual(
    bundle_dir: Path,
    compare_png: Path | None = None,
    heatmap_out: Path | None = None,
) -> dict[str, Any]:
    issues: list[dict[str, Any]] = []
    depth_report: dict[str, Any] = {"available": False}

    native_depth_path = bundle_dir / "native_depth.f32"
    xenos_depth_path = bundle_dir / "xenos_depth.f32"
    if native_depth_path.exists():
        nd = read_f32d(native_depth_path)
        finite = np.isfinite(nd)
        finite_ratio = float(np.mean(finite))
        valid = nd[finite]
        sky_ratio = float(np.mean(valid >= 19000.0)) if valid.size else 1.0
        near_ratio = float(np.mean((valid > 0.0) & (valid < 25.0))) if valid.size else 0.0
        mid_ratio = float(np.mean((valid >= 25.0) & (valid < 250.0))) if valid.size else 0.0
        far_ratio = float(np.mean((valid >= 250.0) & (valid < 19000.0))) if valid.size else 0.0
        depth_report = {
            "available": True,
            "width": int(nd.shape[1]),
            "height": int(nd.shape[0]),
            "finite_ratio": round(finite_ratio, 6),
            "min_m": round(float(np.min(valid)), 4) if valid.size else 0.0,
            "median_m": round(float(np.median(valid)), 4) if valid.size else 0.0,
            "sky_ratio": round(sky_ratio, 4),
            "bands": {
                "near_0_25m": round(near_ratio, 4),
                "mid_25_250m": round(mid_ratio, 4),
                "far_250_19000m": round(far_ratio, 4),
                "sky_ge_19000m": round(sky_ratio, 4),
            },
        }
        if finite_ratio < 0.999:
            issues.append({
                "layer": 4,
                "severity": "error",
                "category": "depth_nan",
                "message": f"Native depth contains non-finite values (finite_ratio={finite_ratio:.5f})",
            })
        if sky_ratio > 0.98:
            issues.append({
                "layer": 4,
                "severity": "error",
                "category": "depth_empty",
                "message": f"Native depth buffer is nearly all sky/far ({sky_ratio*100:.1f}%)",
            })
        if xenos_depth_path.exists():
            xd = read_f32d(xenos_depth_path)
            if xd.shape == nd.shape:
                mask = np.isfinite(xd) & np.isfinite(nd) & ((xd < 19000.0) | (nd < 19000.0))
                if np.any(mask):
                    rel = np.abs(xd[mask] - nd[mask]) / np.maximum(1.0, np.minimum(xd[mask], nd[mask]))
                    outlier_pct = float(np.mean(rel > 0.15) * 100.0)
                    depth_report["xenos_vs_native"] = {
                        "mae_m": round(float(np.mean(np.abs(xd[mask] - nd[mask]))), 4),
                        "rel_outlier_gt15pct": round(outlier_pct, 3),
                    }
                    if outlier_pct > 10.0:
                        issues.append({
                            "layer": 4,
                            "severity": "error",
                            "category": "depth_mismatch",
                            "message": f"Xenos vs Native depth mismatch: {outlier_pct:.2f}% geometry pixels differ > 15%",
                        })

    # Perceptual LDR-FLIP on paired PNGs or 2xW side-by-side compare PNG
    visual_report: dict[str, Any] = {"available": False}
    xenos_img: np.ndarray | None = None
    native_img: np.ndarray | None = None
    src_desc = ""

    xp = bundle_dir / "xenos_final.png"
    np_path = bundle_dir / "native_final.png"
    if xp.exists() and np_path.exists():
        xenos_img = np.asarray(Image.open(xp).convert("RGB"))
        native_img = np.asarray(Image.open(np_path).convert("RGB"))
        src_desc = "paired_pngs"
    else:
        cand = compare_png if (compare_png and compare_png.exists()) else (bundle_dir / "compare.png")
        if cand.exists():
            full = np.asarray(Image.open(cand).convert("RGB"))
            h, w, _ = full.shape
            if w >= 2 * h:  # 2xW lockstep compare=3 (Left=Xenos, Right=Native)
                half = w // 2
                xenos_img = full[:, :half, :]
                native_img = full[:, half : half * 2, :]
                src_desc = f"split_2xW:{cand.name}"

    if xenos_img is not None and native_img is not None and xenos_img.shape == native_img.shape:
        fmap, backend = compute_ldr_flip_map(xenos_img, native_img)
        mean_flip = float(np.mean(fmap))
        p95_flip = float(np.percentile(fmap, 95))
        p99_flip = float(np.percentile(fmap, 99))
        # 4x4 grid hotspot ranking
        h, w = fmap.shape
        hotspots = []
        for gy in range(4):
            for gx in range(4):
                y0, y1 = (gy * h) // 4, ((gy + 1) * h) // 4
                x0, x1 = (gx * w) // 4, ((gx + 1) * w) // 4
                cell_mean = float(np.mean(fmap[y0:y1, x0:x1]))
                hotspots.append({
                    "grid": f"r{gy}c{gx}",
                    "bbox": [x0, y0, x1, y1],
                    "mean_flip": round(cell_mean, 4),
                })
        hotspots.sort(key=lambda item: item["mean_flip"], reverse=True)
        visual_report = {
            "available": True,
            "source": src_desc,
            "backend": backend,
            "width": int(w),
            "height": int(h),
            "ldr_flip_mean": round(mean_flip, 5),
            "ldr_flip_p95": round(p95_flip, 5),
            "ldr_flip_p99": round(p99_flip, 5),
            "top_hotspots": hotspots[:5],
        }
        if heatmap_out is not None:
            save_heatmap_png(fmap, heatmap_out)
            visual_report["heatmap_path"] = str(heatmap_out)
        if mean_flip > 0.35:
            issues.append({
                "layer": 4,
                "severity": "warn",
                "category": "visual_flip",
                "message": f"High perceptual LDR-FLIP error: mean={mean_flip:.4f}, p95={p95_flip:.4f} (worst tile {hotspots[0]['grid']}={hotspots[0]['mean_flip']:.4f})",
            })

    passed = not any(i["severity"] == "error" for i in issues)
    return {
        "passed": passed,
        "depth": depth_report,
        "visual": visual_report,
        "issues": issues,
    }


# ---------------------------------------------------------------------------
# Layer 5: Temporal Lifecycle, Streaming & ToD Cliff Invariants
# ---------------------------------------------------------------------------
def analyze_layer5_temporal(rows: list[dict[str, Any]]) -> dict[str, Any]:
    issues: list[dict[str, Any]] = []
    if not rows:
        return {"available": False, "passed": True, "frame_count": 0, "issues": []}

    white_frames = 0
    layer_fb_frames = 0
    max_upload_queue = 0
    lum_cliffs: list[dict[str, Any]] = []
    amb_cliffs: list[dict[str, Any]] = []
    sun_cliffs: list[dict[str, Any]] = []
    jitter_spikes: list[dict[str, Any]] = []
    mode_transitions: list[dict[str, Any]] = []
    lifecycle_leaks: list[dict[str, Any]] = []

    pre_race_freeroam_baseline: dict[str, Any] | None = None
    in_race = False

    for idx, r in enumerate(rows):
        wf = int(r.get("placeholder_white_draws", 0))
        lf = int(r.get("layer_fallback_draws", 0))
        uq = int(r.get("upload_queue_pending", 0))
        if wf > 0:
            white_frames += 1
        if lf > 0:
            layer_fb_frames += 1
        max_upload_queue = max(max_upload_queue, uq)

        gm = int(r.get("game_mode", 0))
        is_race_mode = gm in (3, 18)
        if idx > 0:
            prev = rows[idx - 1]
            prev_gm = int(prev.get("game_mode", 0))
            eye_jump = _vec_l2(r.get("eye", [0, 0, 0]), prev.get("eye", [0, 0, 0]), 3)
            tod_jump = abs(float(r.get("tod_sec", 0.0)) - float(prev.get("tod_sec", 0.0))) > 300.0
            if not tod_jump and idx >= 2:
                tod_jump = abs(float(prev.get("tod_sec", 0.0)) - float(rows[idx - 2].get("tod_sec", 0.0))) > 300.0
            is_cut = (eye_jump > 15.0) or tod_jump or (gm != prev_gm) or (r.get("camera_mode") != prev.get("camera_mode")) or bool(r.get("showroom")) != bool(prev.get("showroom"))

            if gm != prev_gm:
                mode_transitions.append({
                    "frame_seq": r.get("frame_seq"),
                    "from_mode": prev_gm,
                    "to_mode": gm,
                })
                if is_race_mode and not in_race:
                    in_race = True
                    pre_race_freeroam_baseline = prev
                elif not is_race_mode and in_race and pre_race_freeroam_baseline is not None:
                    in_race = False
                    # Check post-race return to free roam for leaked crowds or mismatched OIDs
                    base_crowds = int(pre_race_freeroam_baseline.get("crowd_native", 0))
                    now_crowds = int(r.get("crowd_native", 0))
                    now_guest_crowds = int(r.get("crowd_guest", 0))
                    if now_guest_crowds == 0 and now_crowds > max(50, base_crowds + 100):
                        leak = {
                            "frame_seq": r.get("frame_seq"),
                            "kind": "race_crowd_leak",
                            "pre_race_crowds": base_crowds,
                            "post_race_native_crowds": now_crowds,
                            "post_race_guest_crowds": now_guest_crowds,
                        }
                        lifecycle_leaks.append(leak)
                        issues.append({
                            "layer": 5,
                            "severity": "error",
                            "category": "lifecycle_leak",
                            "message": f"Post-race crowd leak at frame {r.get('frame_seq')}: guest=0, native={now_crowds} (pre-race={base_crowds})",
                        })

            if not is_cut and not r.get("paused", False):
                # Exposure / luminance cliff check
                p_lum = float(prev.get("adapted_luminance", 0.5))
                c_lum = float(r.get("adapted_luminance", 0.5))
                if p_lum > 1e-4 and abs(c_lum - p_lum) / p_lum > 0.25:
                    lum_cliffs.append({"frame_seq": r.get("frame_seq"), "prev": round(p_lum, 4), "curr": round(c_lum, 4)})
                # Ambient color cliff check
                d_amb = _vec_l2(r.get("amb_color", [0, 0, 0]), prev.get("amb_color", [0, 0, 0]), 3)
                if d_amb > 0.15:
                    amb_cliffs.append({"frame_seq": r.get("frame_seq"), "delta_l2": round(d_amb, 4)})
                # Sun color cliff check
                d_sun = _vec_l2(r.get("sun_color", [0, 0, 0]), prev.get("sun_color", [0, 0, 0]), 3)
                if d_sun > 0.25:
                    sun_cliffs.append({"frame_seq": r.get("frame_seq"), "delta_l2": round(d_sun, 4)})

            # 3-frame sign-flipping car position jitter check
            if idx >= 2 and not is_cut:
                p2 = rows[idx - 2]
                v0 = np.array(prev.get("player_pos", [0, 0, 0])) - np.array(p2.get("player_pos", [0, 0, 0]))
                v1 = np.array(r.get("player_pos", [0, 0, 0])) - np.array(prev.get("player_pos", [0, 0, 0]))
                if float(np.dot(v0, v1)) < -0.0025 and float(np.linalg.norm(v1 - v0)) > 0.10:
                    jitter_spikes.append({"frame_seq": r.get("frame_seq"), "reversal_m": round(float(np.linalg.norm(v1 - v0)), 4)})

    if white_frames > 0:
        issues.append({
            "layer": 5,
            "severity": "error",
            "category": "untextured_residency",
            "message": f"Untextured placeholder_white_draws observed on {white_frames}/{len(rows)} trace frames",
        })
    if layer_fb_frames > 0:
        issues.append({
            "layer": 5,
            "severity": "error",
            "category": "layer_fallback_residency",
            "message": f"Material layer_fallback_draws observed on {layer_fb_frames}/{len(rows)} trace frames",
        })
    if amb_cliffs:
        issues.append({
            "layer": 5,
            "severity": "error",
            "category": "ambient_cliff",
            "message": f"{len(amb_cliffs)} single-frame ambient lighting cliff(s) detected (max L2={max(c['delta_l2'] for c in amb_cliffs):.4f})",
        })
    if lum_cliffs:
        issues.append({
            "layer": 5,
            "severity": "warn",
            "category": "exposure_cliff",
            "message": f"{len(lum_cliffs)} single-frame adapted_luminance jump(s) > 25% detected",
        })
    if jitter_spikes:
        issues.append({
            "layer": 5,
            "severity": "warn",
            "category": "car_jitter",
            "message": f"{len(jitter_spikes)} 1-frame car position reversal spike(s) detected",
        })

    passed = not any(i["severity"] == "error" for i in issues)
    return {
        "available": True,
        "passed": passed,
        "frame_count": len(rows),
        "white_draw_frames": white_frames,
        "layer_fallback_frames": layer_fb_frames,
        "max_upload_queue_pending": max_upload_queue,
        "mode_transitions": mode_transitions,
        "lifecycle_leaks": lifecycle_leaks,
        "lum_cliffs": lum_cliffs[:10],
        "amb_cliffs": amb_cliffs[:10],
        "sun_cliffs": sun_cliffs[:10],
        "jitter_spikes": jitter_spikes[:10],
        "issues": issues,
    }


# ---------------------------------------------------------------------------
# Coverage Matrix Builder & Markdown Renderer
# ---------------------------------------------------------------------------
def build_coverage_matrix(bundle_reports: list[dict[str, Any]], layer5: dict[str, Any]) -> list[dict[str, Any]]:
    def _max_level(checks: list[bool]) -> int:
        lvl = 0
        for ok in checks:
            if ok:
                lvl += 1
            else:
                break
        return lvl

    def _cat_ok(layer_key: str, cats: set[str]) -> bool:
        if not bundle_reports:
            return False
        for b in bundle_reports:
            for iss in b[layer_key]["issues"]:
                if iss["severity"] == "error" and iss["category"] in cats:
                    return False
        return True

    any_xenos = any(b["layer2"]["xenos_census"].get("available") for b in bundle_reports)
    any_depth = any(b["layer4"]["depth"].get("available") for b in bundle_reports)
    any_visual = any(b["layer4"]["visual"].get("available") for b in bundle_reports)
    cam_l1_ok = _cat_ok("layer1", {"camera", "cars", "strict_retail"})
    world_l1_ok = _cat_ok("layer1", {"world_oids", "strict_retail"})
    actors_l1_ok = _cat_ok("layer1", {"crowds", "particles", "anim_pgeo", "world_oids"})
    l2_ok = all(b["layer2"]["passed"] for b in bundle_reports) if bundle_reports else False
    l3_ok = all(b["layer3"]["passed"] for b in bundle_reports) if bundle_reports else False
    l4_ok = all(b["layer4"]["passed"] for b in bundle_reports) if bundle_reports else False
    l5_ok = bool(layer5.get("available") and layer5.get("passed"))

    return [
        {
            "subsystem": "Camera & Vehicle Roster",
            "level": _max_level([bool(bundle_reports), cam_l1_ok, any_depth and l4_ok, any_visual and l4_ok, l5_ok]),
            "layer1": "PASS" if cam_l1_ok else "FAIL",
            "layer2": "N/A",
            "layer3": "N/A",
            "layer4": "PASS" if (any_depth and l4_ok) else ("PENDING" if not any_depth else "FAIL"),
            "layer5": "PASS" if l5_ok else ("N/A" if not layer5.get("available") else "FAIL"),
        },
        {
            "subsystem": "World Materials & .fxobj Draws",
            "level": _max_level([bool(bundle_reports), world_l1_ok and l2_ok, any_xenos and l2_ok, any_visual and l4_ok, l5_ok]),
            "layer1": "PASS" if world_l1_ok else "FAIL",
            "layer2": "PASS" if (any_xenos and l2_ok) else ("PARTIAL" if l2_ok else "FAIL"),
            "layer3": "PASS" if l3_ok else "FAIL",
            "layer4": "PASS" if (any_visual and l4_ok) else "PENDING",
            "layer5": "PASS" if l5_ok else ("N/A" if not layer5.get("available") else "FAIL"),
        },
        {
            "subsystem": "Lighting, Fog & Post-FX (c196..c251)",
            "level": _max_level([bool(bundle_reports), cam_l1_ok, l3_ok, any_visual and l4_ok, l5_ok]),
            "layer1": "PASS" if cam_l1_ok else "FAIL",
            "layer2": "PASS" if any_xenos else "N/A",
            "layer3": "PASS" if l3_ok else "FAIL",
            "layer4": "PASS" if (any_visual and l4_ok) else "PENDING",
            "layer5": "PASS" if l5_ok else ("N/A" if not layer5.get("available") else "FAIL"),
        },
        {
            "subsystem": "Crowds, Anim PGEO, Particles & OIDs",
            "level": _max_level([bool(bundle_reports), actors_l1_ok, any_xenos, l4_ok, l5_ok]),
            "layer1": "PASS" if actors_l1_ok else "FAIL",
            "layer2": "PASS" if any_xenos else "N/A",
            "layer3": "N/A",
            "layer4": "PASS" if (any_depth and l4_ok) else "PENDING",
            "layer5": "PASS" if l5_ok else ("N/A" if not layer5.get("available") else "FAIL"),
        },
    ]


def render_markdown_ledger(ledger: dict[str, Any]) -> str:
    lines = [
        "# FH1 TU4 Deterministic Runtime Parity Ledger",
        "",
        f"- **Bundles analyzed:** {len(ledger['bundles'])}",
        f"- **Overall deterministic status:** `{'PASS' if ledger['overall_passed'] else 'FAIL'}`",
        f"- **Total errors:** {ledger['error_count']} | **Warnings:** {ledger['warning_count']}",
        "",
        "## Parity Coverage Matrix (Levels 0–5)",
        "",
        "| Subsystem | Coverage Level | L1 Scene | L2 Draws/.fxobj | L3 Constants | L4 Depth/FLIP | L5 Temporal |",
        "| --- | :---: | :---: | :---: | :---: | :---: | :---: |",
    ]
    for row in ledger["coverage_matrix"]:
        lines.append(
            f"| {row['subsystem']} | L{row['level']} | {row['layer1']} | {row['layer2']} | "
            f"{row['layer3']} | {row['layer4']} | {row['layer5']} |"
        )

    lines.extend(["", "## Per-Bundle Summary", ""])
    lines.append(
        "| Bundle | Strict Retail | Xenos Draws (.fxobj) | White/Fallback Draws | L1 | L2 | L3 | L4 (FLIP mean) |"
    )
    lines.append("| --- | :---: | :---: | :---: | :---: | :---: | :---: | :---: |")
    for b in ledger["bundles"]:
        xc = b["layer2"]["xenos_census"]
        xstr = f"{xc['total_xenos_draws']} ({xc['unique_fxobj_families']} fams)" if xc.get("available") else "N/A"
        wf = f"{b['layer2']['placeholder_white_draws']}/{b['layer2']['layer_fallback_draws']}"
        vis = b["layer4"]["visual"]
        fl = f"{vis['ldr_flip_mean']:.4f}" if vis.get("available") else "N/A"
        lines.append(
            f"| `{b['label']}` | {'CLEAN' if b['layer1']['strict_retail_clean'] else 'DIRTY'} | "
            f"{xstr} | {wf} | {'PASS' if b['layer1']['passed'] else 'FAIL'} | "
            f"{'PASS' if b['layer2']['passed'] else 'FAIL'} | {'PASS' if b['layer3']['passed'] else 'FAIL'} | "
            f"{'PASS' if b['layer4']['passed'] else 'FAIL'} ({fl}) |"
        )

    if ledger["layer5"].get("available"):
        l5 = ledger["layer5"]
        lines.extend([
            "",
            "## Layer 5: Temporal & Lifecycle Audit",
            "",
            f"- **Frames traced:** {l5['frame_count']}",
            f"- **Untextured (white) frames:** {l5['white_draw_frames']} | **Layer fallback frames:** {l5['layer_fallback_frames']} | **Max upload queue:** {l5['max_upload_queue_pending']}",
            f"- **Mode transitions:** {len(l5['mode_transitions'])} | **Lifecycle leaks:** {len(l5['lifecycle_leaks'])}",
            f"- **Ambient cliffs:** {len(l5['amb_cliffs'])} | **Exposure cliffs:** {len(l5['lum_cliffs'])} | **Car jitter spikes:** {len(l5['jitter_spikes'])}",
        ])

    if ledger["defects"]:
        lines.extend(["", "## Ranked Deterministic Defects", ""])
        for i, d in enumerate(ledger["defects"], 1):
            lines.append(
                f"{i}. **[L{d['layer']} {d['severity'].upper()} — {d['category']}]** (`{d.get('bundle', 'temporal')}`): {d['message']}"
            )
    else:
        lines.extend(["", "## Ranked Deterministic Defects", "", "None — all active deterministic gates passed."])

    if ledger.get("negative_controls"):
        lines.extend(["", "## Mandatory Negative Control Suite", ""])
        for note in ledger["negative_controls"]["notes"]:
            lines.append(f"- {note}")

    return "\n".join(lines) + "\n"


# ---------------------------------------------------------------------------
# Mandatory Built-In Negative Control Suite (All 5 Layers)
# ---------------------------------------------------------------------------
def _make_clean_synthetic_pair() -> tuple[dict[str, Any], dict[str, Any]]:
    guest = {
        "schema_version": 1,
        "frame_seq": 500,
        "frame_flags": FLAG_AUTH_ANIM_PGEO | FLAG_AUTH_CROWDS | FLAG_AUTH_WORLD_OIDS | FLAG_AUTH_LIGHTING,
        "camera": {
            "eye_d": [100.0, 20.0, -50.0],
            "view_proj_d": [1.0, 0, 0, 0, 0, 1.0, 0, 0, 0, 0, 1.0, 0, 0, 0, 0, 1.0],
        },
        "auth_lighting": {
            "valid": True,
            "sun_dir_c250": [0.0, 0.8, 0.6, 0.0],
            "sun_color_c251": [2.0, 1.8, 1.5, 20.0],
            "amb_color_c221": [0.30, 0.35, 0.42, 1.0],
            "sky_color_c196": [0.35, 0.45, 0.60, 1.0],
            "ground_color_c197": [0.18, 0.16, 0.14, 1.0],
            "fog_color_c242": [0.50, 0.55, 0.62, 50.0],
            "fog_color2_c215": [0.80, 0.70, 0.55, 200.0],
            "emissive_switch_c213": [-0.8, 1.0, 1.0, 0.0],
        },
        "entities": {
            "car_count": 2,
            "animated_object_count": 42,
            "crowd_spectator_count": 120,
            "particle_count": 30,
            "hidden_world_oid_count": 5,
            "hidden_world_oids_hash": 998877,
            "cars": [
                {"stable_id": 1001, "car_id": 238, "media_name": "for_mustang_13", "pos": [100.0, 18.0, -45.0]},
                {"stable_id": 1002, "car_id": 412, "media_name": "nis_gtr_12", "pos": [108.0, 18.0, -30.0]},
            ],
        },
    }
    native = {
        "schema_version": 1,
        "strict_retail": {"clean": True, "violations": []},
        "camera": copy.deepcopy(guest["camera"]),
        "lighting_and_post": {
            "sun_dir": [0.0, 0.8, 0.6],
            "sun_color": [2.0, 1.8, 1.5, 20.0],
            "amb_color": [0.30, 0.35, 0.42, 1.0],
            "sky_color": [0.35, 0.45, 0.60, 1.0],
            "ground_color": [0.18, 0.16, 0.14, 1.0],
            "fog_color": [0.50, 0.55, 0.62, 50.0],
            "fog_scatter": [0.80, 0.70, 0.55, 200.0],
            "emissive_switch": [-0.8, 1.0, 1.0, 0.0],
        },
        "draws_summary": {
            "draws_drawn": 950,
            "resident_draws": 2200,
            "placeholder_white_draws": 0,
            "layer_fallback_draws": 0,
            "upload_queue_pending": 0,
        },
        "entities": {
            "crowd_spectators": 120,
            "live_particles": 30,
            "anim_object_count": 42,
            "hidden_world_oid_count": 5,
            "hidden_world_oids_hash": 998877,
            "cars": [
                {"stable_id": 1001, "car_id": 238, "pos": [100.0, 18.0, -45.0], "asset_loaded": True},
                {"stable_id": 1002, "car_id": 412, "pos": [108.0, 18.0, -30.0], "asset_loaded": True},
            ],
        },
    }
    return guest, native


def run_negative_controls() -> tuple[bool, list[str]]:
    notes: list[str] = []
    all_ok = True
    base_g, base_n = _make_clean_synthetic_pair()

    # Sanity: clean baseline must pass L1/L2/L3
    assert analyze_layer1_scene(base_g, base_n)["passed"]
    assert analyze_layer2_draws(base_n, None)[0]["passed"]
    assert analyze_layer3_constants(base_g, base_n)["passed"]

    # NC1 (Layer 1): Drop car stable_id=1002
    n1 = copy.deepcopy(base_n)
    n1["entities"]["cars"] = [c for c in n1["entities"]["cars"] if c["stable_id"] != 1002]
    r1 = analyze_layer1_scene(base_g, n1)
    if (not r1["passed"]) and any("1002" in i["message"] for i in r1["issues"]):
        notes.append("NC1 [PASS] Layer 1: dropped car stable_id=1002 caught and named")
    else:
        all_ok = False
        notes.append(f"NC1 [FAIL] Layer 1: dropped car not caught ({r1})")

    # NC2 (Layer 2): Inject placeholder_white_draws=3
    n2 = copy.deepcopy(base_n)
    n2["draws_summary"]["placeholder_white_draws"] = 3
    r2, _ = analyze_layer2_draws(n2, None)
    if (not r2["passed"]) and any("placeholder_white_draws" in i["message"] for i in r2["issues"]):
        notes.append("NC2 [PASS] Layer 2: placeholder_white_draws=3 caught by zero-fallback gate")
    else:
        all_ok = False
        notes.append(f"NC2 [FAIL] Layer 2: placeholder_white_draws not caught ({r2})")

    # NC3 (Layer 1): Inject strict-retail violation (vrs_active)
    n3 = copy.deepcopy(base_n)
    n3["strict_retail"] = {"clean": False, "violations": ["vrs_active"]}
    r3 = analyze_layer1_scene(base_g, n3, enforce_strict_retail=True)
    if (not r3["passed"]) and any("vrs_active" in i["message"] for i in r3["issues"]):
        notes.append("NC3 [PASS] Layer 1: strict-retail violation (vrs_active) caught")
    else:
        all_ok = False
        notes.append(f"NC3 [FAIL] Layer 1: vrs_active violation not caught ({r3})")

    # NC4 (Layer 3): Perturb amb_color by +0.35
    n4 = copy.deepcopy(base_n)
    n4["lighting_and_post"]["amb_color"] = [0.65, 0.70, 0.77, 1.0]
    r4 = analyze_layer3_constants(base_g, n4)
    if (not r4["passed"]) and any("amb_color" in i["message"] for i in r4["issues"]):
        notes.append("NC4 [PASS] Layer 3: ambient lighting constant drift caught and named")
    else:
        all_ok = False
        notes.append(f"NC4 [FAIL] Layer 3: ambient drift not caught ({r4})")

    # NC5 (Layer 4): Inject high-contrast visual patch into synthetic pair -> LDR-FLIP must spike
    ref = np.full((64, 64, 3), 80, dtype=np.uint8)
    tst = ref.copy()
    tst[16:48, 16:48, :] = 240
    fmap, _ = compute_ldr_flip_map(ref, tst)
    if float(np.mean(fmap)) > 0.10 and float(np.max(fmap[16:48, 16:48])) > 0.50:
        notes.append(f"NC5 [PASS] Layer 4: synthetic visual defect caught (LDR-FLIP mean={float(np.mean(fmap)):.3f})")
    else:
        all_ok = False
        notes.append(f"NC5 [FAIL] Layer 4: synthetic visual defect not caught (mean={float(np.mean(fmap)):.3f})")

    # NC6 (Layer 5): Inject post-race crowd leak + ambient cliff
    trace = [
        {"frame_seq": 100, "game_mode": 1, "camera_mode": 0, "eye": [0, 5, 0], "player_pos": [0, 0, 0],
         "crowd_guest": 0, "crowd_native": 10, "adapted_luminance": 0.4, "amb_color": [0.2, 0.2, 0.2],
         "sun_color": [1.0, 1.0, 1.0], "placeholder_white_draws": 0, "layer_fallback_draws": 0, "upload_queue_pending": 0},
        {"frame_seq": 101, "game_mode": 3, "camera_mode": 0, "eye": [0, 5, 0], "player_pos": [0, 0, 0],
         "crowd_guest": 400, "crowd_native": 400, "adapted_luminance": 0.4, "amb_color": [0.2, 0.2, 0.2],
         "sun_color": [1.0, 1.0, 1.0], "placeholder_white_draws": 0, "layer_fallback_draws": 0, "upload_queue_pending": 0},
        {"frame_seq": 102, "game_mode": 1, "camera_mode": 0, "eye": [0, 5, 0], "player_pos": [0, 0, 0],
         "crowd_guest": 0, "crowd_native": 380, "adapted_luminance": 0.4, "amb_color": [0.2, 0.2, 0.2],
         "sun_color": [1.0, 1.0, 1.0], "placeholder_white_draws": 0, "layer_fallback_draws": 0, "upload_queue_pending": 0},
        {"frame_seq": 103, "game_mode": 1, "camera_mode": 0, "eye": [0, 5, 1], "player_pos": [0, 0, 1],
         "crowd_guest": 0, "crowd_native": 380, "adapted_luminance": 0.4, "amb_color": [0.7, 0.7, 0.7],
         "sun_color": [1.0, 1.0, 1.0], "placeholder_white_draws": 0, "layer_fallback_draws": 0, "upload_queue_pending": 0},
    ]
    r6 = analyze_layer5_temporal(trace)
    cats = {i["category"] for i in r6["issues"]}
    if (not r6["passed"]) and "lifecycle_leak" in cats and "ambient_cliff" in cats:
        notes.append("NC6 [PASS] Layer 5: post-race crowd lifecycle_leak and ambient_cliff caught")
    else:
        all_ok = False
        notes.append(f"NC6 [FAIL] Layer 5: expected lifecycle_leak + ambient_cliff, got {cats}")

    return all_ok, notes


# ---------------------------------------------------------------------------
# Bundle Discovery & CLI
# ---------------------------------------------------------------------------
def discover_bundles(root: Path) -> list[Path]:
    if (root / "native_manifest.json").exists() or (root / "guest_state.json").exists():
        return [root]
    out = []
    if root.is_dir():
        for child in sorted(root.iterdir()):
            if child.is_dir() and ((child / "native_manifest.json").exists() or (child / "guest_state.json").exists()):
                out.append(child)
    return out


def analyze_bundle_dir(
    bundle_dir: Path,
    compare_dir: Path | None,
    out_dir: Path | None,
    fx_multi: dict[bytes, list[tuple[Path, dict]]] | None,
    enforce_strict_retail: bool,
) -> dict[str, Any]:
    meta_path = bundle_dir / "bundle_meta.json"
    guest_path = bundle_dir / "guest_state.json"
    native_path = bundle_dir / "native_manifest.json"
    xenos_path = bundle_dir / "xenos.fh1frame"

    meta = json.loads(meta_path.read_text(encoding="utf-8")) if meta_path.exists() else {}
    guest = json.loads(guest_path.read_text(encoding="utf-8")) if guest_path.exists() else {}
    native = json.loads(native_path.read_text(encoding="utf-8")) if native_path.exists() else {}
    label = str(meta.get("bundle_label") or bundle_dir.name)

    cmp_png: Path | None = None
    if compare_dir:
        for ext in (".png", ".ppm"):
            cand = compare_dir / f"{label}{ext}"
            if cand.exists():
                cmp_png = cand
                break

    heatmap_out = (out_dir / f"{label}_flip_heatmap.png") if out_dir else None

    l1 = analyze_layer1_scene(guest, native, enforce_strict_retail=enforce_strict_retail)
    l2, xenos_regs = analyze_layer2_draws(native, xenos_path if xenos_path.exists() else None, fx_multi=fx_multi)
    l3 = analyze_layer3_constants(guest, native, xenos_regs=xenos_regs)
    l4 = analyze_layer4_depth_and_visual(bundle_dir, compare_png=cmp_png, heatmap_out=heatmap_out)

    return {
        "label": label,
        "bundle_dir": str(bundle_dir),
        "meta": meta,
        "layer1": l1,
        "layer2": l2,
        "layer3": l3,
        "layer4": l4,
        "passed": bool(l1["passed"] and l2["passed"] and l3["passed"] and l4["passed"]),
    }


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--bundle-dir", type=Path, default=None, help="Single bundle dir or parent of multiple bundles")
    ap.add_argument("--compare-dir", type=Path, default=None, help="Optional dir with 2xW compare=3 PNGs (<label>.png)")
    ap.add_argument("--trace", type=Path, default=None, help="Optional Layer 5 temporal_trace.jsonl")
    ap.add_argument("--out-dir", type=Path, default=None, help="Output directory for parity_ledger.json & .md")
    ap.add_argument("--negative-control", action="store_true", help="Run mandatory 5-layer negative control suite")
    ap.add_argument("--allow-non-strict", action="store_true", help="Do not fail Layer 1 on non-strict-retail flags")
    ap.add_argument("--no-fxobj", action="store_true", help="Skip indexing retail .fxobj directory")
    args = ap.parse_args()

    nc_report: dict[str, Any] | None = None
    if args.negative_control:
        nc_ok, nc_notes = run_negative_controls()
        nc_report = {"passed": nc_ok, "notes": nc_notes}
        for line in nc_notes:
            print(line)
        if not nc_ok:
            print("ERROR: Mandatory negative control suite FAILED", file=sys.stderr)
            return 2

    bundle_dirs = discover_bundles(args.bundle_dir) if args.bundle_dir else []
    fx_multi = None
    if bundle_dirs and not args.no_fxobj:
        if any((b / "xenos.fh1frame").exists() for b in bundle_dirs):
            verify_draws = _load_re_module("verify_fh1_frame_draws", "verify-fh1-frame-draws.py")
            fx_multi = verify_draws.build_multi_fxobj_index()

    bundle_reports = [
        analyze_bundle_dir(
            b,
            compare_dir=args.compare_dir,
            out_dir=args.out_dir,
            fx_multi=fx_multi,
            enforce_strict_retail=not args.allow_non_strict,
        )
        for b in bundle_dirs
    ]

    trace_rows: list[dict[str, Any]] = []
    if args.trace and args.trace.exists():
        for line in args.trace.read_text(encoding="utf-8").splitlines():
            line = line.strip()
            if line:
                trace_rows.append(json.loads(line))
    l5 = analyze_layer5_temporal(trace_rows)

    defects: list[dict[str, Any]] = []
    for b in bundle_reports:
        for lk in ("layer1", "layer2", "layer3", "layer4"):
            for iss in b[lk]["issues"]:
                d = dict(iss)
                d["bundle"] = b["label"]
                defects.append(d)
    for iss in l5.get("issues", []):
        d = dict(iss)
        d["bundle"] = "temporal_trace"
        defects.append(d)

    sev_rank = {"error": 0, "warn": 1, "info": 2}
    defects.sort(key=lambda d: (sev_rank.get(d["severity"], 9), d["layer"], d.get("bundle", "")))

    err_count = sum(1 for d in defects if d["severity"] == "error")
    warn_count = sum(1 for d in defects if d["severity"] == "warn")
    overall_passed = (err_count == 0) and (nc_report is None or nc_report["passed"])

    ledger = {
        "schema_version": 1,
        "overall_passed": overall_passed,
        "error_count": err_count,
        "warning_count": warn_count,
        "coverage_matrix": build_coverage_matrix(bundle_reports, l5),
        "bundles": bundle_reports,
        "layer5": l5,
        "defects": defects,
        "negative_controls": nc_report,
    }

    md = render_markdown_ledger(ledger)
    if args.out_dir:
        args.out_dir.mkdir(parents=True, exist_ok=True)
        (args.out_dir / "parity_ledger.json").write_text(json.dumps(ledger, indent=2), encoding="utf-8")
        (args.out_dir / "parity_coverage_matrix.md").write_text(md, encoding="utf-8")
        print(f"Wrote {args.out_dir / 'parity_ledger.json'} and {args.out_dir / 'parity_coverage_matrix.md'}")
    else:
        print(md)

    return 0 if overall_passed else 1


if __name__ == "__main__":
    raise SystemExit(main())
