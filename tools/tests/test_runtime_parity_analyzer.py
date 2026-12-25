#!/usr/bin/env python3
"""Unit tests & negative controls for tools/re/runtime-parity-analyzer.py."""
from __future__ import annotations

import importlib.util
import json
import struct
import sys
import tempfile
import unittest
from pathlib import Path

import numpy as np
from PIL import Image

REPO_ROOT = Path(__file__).resolve().parents[2]
ANALYZER_PATH = REPO_ROOT / "tools" / "re" / "runtime-parity-analyzer.py"


def _load_analyzer():
    spec = importlib.util.spec_from_file_location("runtime_parity_analyzer", ANALYZER_PATH)
    assert spec and spec.loader
    mod = importlib.util.module_from_spec(spec)
    sys.modules["runtime_parity_analyzer"] = mod
    spec.loader.exec_module(mod)
    return mod


def _write_f32d(path: Path, arr: np.ndarray) -> None:
    h, w = arr.shape
    hdr = struct.pack("<4I", 0x44323346, w, h, 1)
    path.write_bytes(hdr + arr.astype("<f4").tobytes())


class TestRuntimeParityAnalyzer(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.mod = _load_analyzer()

    def test_builtin_negative_controls_all_pass(self) -> None:
        ok, notes = self.mod.run_negative_controls()
        self.assertTrue(ok, f"Negative controls failed: {notes}")
        self.assertGreaterEqual(len(notes), 6)

    def test_depth_f32d_and_split_compare_png(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            bdir = Path(td) / "parked"
            bdir.mkdir()
            g, n = self.mod._make_clean_synthetic_pair()
            (bdir / "guest_state.json").write_text(json.dumps(g), encoding="utf-8")
            (bdir / "native_manifest.json").write_text(json.dumps(n), encoding="utf-8")
            (bdir / "bundle_meta.json").write_text(json.dumps({"bundle_label": "parked"}), encoding="utf-8")

            # Clean depth (half ground at 15m, half sky at 20000m)
            depth = np.full((32, 64), 20000.0, dtype=np.float32)
            depth[16:, :] = 15.0
            _write_f32d(bdir / "native_depth.f32", depth)

            # Identical 2xW side-by-side compare.png -> LDR-FLIP must be ~0
            half = np.full((32, 64, 3), 120, dtype=np.uint8)
            half[16:, :, 0] = 200
            full = np.concatenate([half, half], axis=1)
            Image.fromarray(full, mode="RGB").save(bdir / "compare.png")

            rep = self.mod.analyze_bundle_dir(
                bdir, compare_dir=None, out_dir=Path(td) / "out", fx_multi=None, enforce_strict_retail=True
            )
            self.assertTrue(rep["passed"], f"Clean bundle should pass: {rep}")
            self.assertTrue(rep["layer4"]["depth"]["available"])
            self.assertAlmostEqual(rep["layer4"]["depth"]["sky_ratio"], 0.5, places=3)
            self.assertTrue(rep["layer4"]["visual"]["available"])
            self.assertLess(rep["layer4"]["visual"]["ldr_flip_mean"], 1e-4)

            # Negative control on F32D depth mismatch: inject huge geometry hole in xenos_depth.f32
            xdepth = depth.copy()
            xdepth[16:, :] = 80.0
            _write_f32d(bdir / "xenos_depth.f32", xdepth)
            rep_bad = self.mod.analyze_bundle_dir(
                bdir, compare_dir=None, out_dir=None, fx_multi=None, enforce_strict_retail=True
            )
            self.assertFalse(rep_bad["layer4"]["passed"])
            self.assertTrue(any(i["category"] == "depth_mismatch" for i in rep_bad["layer4"]["issues"]))

    def test_layer5_clean_trace_passes(self) -> None:
        rows = [
            {
                "frame_seq": 200 + i,
                "game_mode": 1,
                "camera_mode": 0,
                "eye": [0.0, 5.0, float(i)],
                "player_pos": [0.0, 0.0, float(i)],
                "crowd_guest": 0,
                "crowd_native": 0,
                "adapted_luminance": 0.45 + 0.002 * i,
                "amb_color": [0.25, 0.28, 0.32],
                "sun_color": [1.5, 1.4, 1.2],
                "placeholder_white_draws": 0,
                "layer_fallback_draws": 0,
                "upload_queue_pending": 0,
            }
            for i in range(10)
        ]
        res = self.mod.analyze_layer5_temporal(rows)
        self.assertTrue(res["passed"])
        self.assertEqual(res["white_draw_frames"], 0)
        self.assertEqual(res["lifecycle_leaks"], [])

    def test_slice1_crowd_reconciled_vs_visible_and_particle_diag(self) -> None:
        g, n = self.mod._make_clean_synthetic_pair()
        g["frame_flags"] |= self.mod.FLAG_AUTH_PARTICLES
        g["entities"]["crowd_spectator_count"] = 54
        # Off-frustum crowds: reconciled=54, visible=0 -> Layer 1 MUST PASS.
        n["entities"]["crowd_spectators"] = 54
        n["entities"]["reconciled_crowd_spectators"] = 54
        n["entities"]["visible_crowd_spectators"] = 0
        n["fallbacks"] = {
            "placeholder_white_draws": 0,
            "layer_fallback_draws": 0,
            "upload_queue_pending": 0,
            "particle_unresolved_effects": 0,
            "particle_rejected_count": 0,
        }
        ok_rep = self.mod.analyze_layer1_scene(g, n)
        self.assertTrue(ok_rep["passed"], f"Reconciled off-frustum crowds should pass: {ok_rep}")

        # Negative Control A: reconciled_crowd_spectators=0 while guest=54 -> MUST FAIL.
        n_no_crowd = json.loads(json.dumps(n))
        n_no_crowd["entities"]["crowd_spectators"] = 0
        n_no_crowd["entities"]["reconciled_crowd_spectators"] = 0
        bad_crowd = self.mod.analyze_layer1_scene(g, n_no_crowd)
        self.assertFalse(bad_crowd["passed"])
        self.assertTrue(any(i["category"] == "crowds" for i in bad_crowd["issues"]))

        # Negative Control B: unresolved particle effects > 0 -> MUST FAIL loudly.
        n_unres = json.loads(json.dumps(n))
        n_unres["fallbacks"]["particle_unresolved_effects"] = 2
        bad_part = self.mod.analyze_layer1_scene(g, n_unres)
        self.assertFalse(bad_part["passed"])
        self.assertTrue(
            any(i["category"] == "particles" and "unresolved" in i["message"] for i in bad_part["issues"]),
            f"Expected unresolved particle error, got: {bad_part['issues']}",
        )


if __name__ == "__main__":
    unittest.main()
