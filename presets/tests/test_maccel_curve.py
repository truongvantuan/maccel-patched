#!/usr/bin/env python3
"""Tests for presets/maccel_curve.py and the bundled official presets."""

from __future__ import annotations

import hashlib
import json
import math
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
PRESETS_DIR = HERE.parent
REPO_ROOT = PRESETS_DIR.parent
sys.path.insert(0, str(PRESETS_DIR))
import maccel_curve as mc  # noqa: E402


REFERENCE = json.loads((HERE / "reference.json").read_text(encoding="utf-8"))
MANIFEST = json.loads((mc.MANIFEST_PATH).read_text(encoding="utf-8"))
SUPPORTED_IDS = {0, 1, 2, 3, 4, 5, 6, 7, 8, 10, 11, 12, 13, 14, 15, 16, 17}
UNSUPPORTED_IDS = set(range(18)) - SUPPORTED_IDS

# Generous bounds that still catch any major regression; exact measured values
# are printed by `generate --format json` and in docs/11-custom-curve-presets.md.
MAX_ERROR_BOUNDS = {
    0: 1e-8,
    1: 5e-5,
    2: 1e-6,
    3: 5e-5,
    4: 1e-6,
    5: 5e-5,
    6: 1e-5,
    7: 5e-5,
    8: 5e-4,
    10: 5e-4,
    11: 5e-5,
    12: 5e-5,
    13: 5e-5,
    14: 5e-5,
    15: 3e-4,
    16: 5e-5,
    17: 1e-6,
}


class ManifestTests(unittest.TestCase):
    def test_manifest_has_18_official_cc4_files_with_hashes(self) -> None:
        self.assertEqual(len(MANIFEST), 18)
        self.assertEqual([e["id"] for e in MANIFEST], list(range(18)))
        for entry in MANIFEST:
            path = mc.OFFICIAL_DIR / entry["file"]
            self.assertTrue(path.is_file(), path)
            data = path.read_bytes()
            self.assertEqual(len(data), entry["bytes"])
            self.assertEqual(hashlib.sha256(data).hexdigest(), entry["sha256"])
            self.assertEqual(entry["asset_path"], "/Assets/Presets/" + entry["file"])


class ExactEvaluatorTests(unittest.TestCase):
    def test_official_cc4_x_and_y_curves_match_app_reference(self) -> None:
        for entry in MANIFEST:
            path = mc.OFFICIAL_DIR / entry["file"]
            profile = mc.parse_cc4_text(path.read_text(encoding="utf-8-sig"), str(path))
            refs = REFERENCE["presets"][entry["slug"]]
            x_model = mc.CurveModel(profile.x_curve)
            for x, expected in refs["XCurve"]:
                got = x_model.get_y_raw(x)
                self.assertAlmostEqual(
                    got, expected, places=12, msg=f"{entry['slug']} XCurve at {x}"
                )
            if profile.y_curve is not None:
                y_model = mc.CurveModel(profile.y_curve)
                for x, expected in refs["YCurve"]:
                    got = y_model.get_y_raw(x)
                    self.assertAlmostEqual(
                        got, expected, places=12, msg=f"{entry['slug']} YCurve at {x}"
                    )

    def test_legacy_fixtures_match_app_reference(self) -> None:
        for fn, refs in REFERENCE["legacy"].items():
            path = HERE / "fixtures" / fn
            profile = mc.parse_ccurve_text(path.read_text(encoding="utf-8-sig"), str(path))
            x_model = mc.CurveModel(profile.x_curve)
            for x, expected in refs["XCurve"]:
                got = x_model.get_y_raw(x)
                self.assertAlmostEqual(got, expected, places=12, msg=f"{fn} XCurve at {x}")
            if profile.y_curve is not None:
                y_model = mc.CurveModel(profile.y_curve)
                for x, expected in refs["YCurve"]:
                    got = y_model.get_y_raw(x)
                    self.assertAlmostEqual(got, expected, places=12, msg=f"{fn} YCurve at {x}")

    def test_preset15_and_16_match_known_app_landmarks(self) -> None:
        p15, _ = mc.load_profile("15")
        p16, _ = mc.load_profile("16")
        self.assertAlmostEqual(mc.CurveModel(p15.x_curve).get_y_raw(500.0), 2.64204898, places=12)
        self.assertAlmostEqual(mc.CurveModel(p15.x_curve).get_y_raw(700.0), 2.65154298, places=12)
        self.assertAlmostEqual(mc.CurveModel(p16.x_curve).get_y_raw(0.0), 0.0, places=12)
        self.assertAlmostEqual(mc.CurveModel(p16.x_curve).get_y_raw(1.0), 0.9999893209100318, places=12)
        self.assertAlmostEqual(mc.CurveModel(p16.x_curve).get_y_raw(700.0), 1.3848073300000001, places=12)


class LegacyParsingTests(unittest.TestCase):
    def load_fixture(self, name: str) -> mc.Profile:
        path = HERE / "fixtures" / name
        return mc.parse_ccurve_text(path.read_text(encoding="utf-8-sig"), str(path))

    def test_target_sample_point_conversion(self) -> None:
        profile = self.load_fixture("target_sample.ccurve")
        self.assertEqual(profile.source_kind, "ccurve")
        self.assertFalse(profile.use_mouse_dpi)
        self.assertTrue(profile.use_fixed_timing)  # settings line 3 starts with 1
        self.assertIsNone(profile.y_curve)
        self.assertEqual(profile.legacy_original_points, 6)
        self.assertEqual(profile.legacy_kept_points, 5)
        pts = profile.x_curve.points
        self.assertEqual(len(pts), 5)
        self.assertEqual([p.x for p in pts], [50.131716793596226, 102.38799436733696,
                                             102.38799436733696, 119.5551251568174,
                                             285.82198110514855])
        self.assertTrue(all(p.weight == 0.5 and not p.edge for p in pts))
        self.assertEqual(profile.x_curve.right_slope_mode, "Custom")
        self.assertEqual(profile.x_curve.custom_right_slope, 0.0)
        self.assertEqual(mc.profile_unsupported_reasons(profile), [])

    def test_corner_flag_becomes_edge_and_last_point_is_slope_anchor(self) -> None:
        profile = self.load_fixture("legacy_corner.ccurve")
        pts = profile.x_curve.points
        self.assertEqual(len(pts), 3)
        self.assertEqual([(p.x, p.y, p.edge) for p in pts],
                         [(0.0, 1.0, False), (10.0, 1.0, True), (20.0, 2.0, False)])
        self.assertAlmostEqual(profile.x_curve.custom_right_slope, 0.1)
        self.assertFalse(profile.use_fixed_timing)
        self.assertEqual(mc.profile_unsupported_reasons(profile), [])

    def test_two_point_curve_keeps_both_points(self) -> None:
        profile = self.load_fixture("legacy_two.ccurve")
        pts = profile.x_curve.points
        self.assertEqual(len(pts), 2)
        self.assertFalse(pts[0].edge)
        self.assertTrue(pts[1].edge)
        self.assertAlmostEqual(profile.x_curve.custom_right_slope, 0.1)

    def test_ratio_scaled_identical_vertical_curve_uses_yx_ratio(self) -> None:
        profile = self.load_fixture("legacy_ratio_flat.ccurve")
        self.assertIsNotNone(profile.y_curve)
        ratio, err = mc.profile_yx_ratio(profile)
        self.assertIsNone(err)
        self.assertAlmostEqual(ratio, 1.2)
        self.assertEqual(mc.profile_unsupported_reasons(profile), [])

    def test_vertical_shape_difference_uses_mode6(self) -> None:
        profile = self.load_fixture("legacy_vertical_diff.ccurve")
        ratio, err = mc.profile_yx_ratio(profile)
        self.assertIsNone(ratio)
        mode, reasons, _ratio, metric = mc.profile_lut_mode(profile)
        self.assertEqual(mode, 6)
        self.assertEqual(reasons, [])
        self.assertEqual(metric, "euclidean")

    def test_proportional_vertical_curve_uses_yx_ratio(self) -> None:
        profile = self.load_fixture("legacy_vertical_ratio2.ccurve")
        ratio, err = mc.profile_yx_ratio(profile)
        self.assertIsNone(err)
        self.assertAlmostEqual(ratio, 2.0)
        self.assertEqual(mc.profile_unsupported_reasons(profile), [])

    def test_independent_metric_and_fixed_timing_settings(self) -> None:
        independent = self.load_fixture("legacy_independent.ccurve")
        self.assertEqual(independent.input_speed_metric, "Independent")
        mode, reasons, _ratio, metric = mc.profile_lut_mode(independent)
        self.assertEqual(mode, 6)
        self.assertEqual(reasons, [])
        self.assertEqual(metric, "independent")
        fixed = self.load_fixture("legacy_fixed_timing.ccurve")
        self.assertTrue(fixed.use_fixed_timing)
        self.assertEqual(mc.profile_unsupported_reasons(fixed), [])
        self.assertTrue(any("UseFixedTiming" in n for n in mc.profile_notes(fixed)))

    def test_legacy_trailing_blank_lines_and_malformed(self) -> None:
        good = "0 10\n1 2\n0 0\n0 10\n1 2\n0 0\n\n\n"
        p = mc.parse_ccurve_text(good)
        self.assertEqual(len(p.x_curve.points), 2)
        with self.assertRaises(ValueError):
            mc.parse_ccurve_text("0 10\n1 2 3\n0 0\n0 10\n1 2\n0 0\n")
        with self.assertRaises(ValueError):
            mc.parse_ccurve_text("0\n1\n0\n0\n1\n0\n")
        with self.assertRaises(ValueError):
            mc.parse_ccurve_text("0 10\n1 2\n")

    def test_vertical_trailing_segment_slope_fallback(self) -> None:
        txt = "0 1 2 2\n1 2 3 4\n0 0 0 0\n0 1 2 2\n1 2 3 4\n0 0 0 0"
        p = mc.parse_ccurve_text(txt)
        self.assertEqual(p.x_curve.custom_right_slope, 1.0)
        txt_neg = "0 1 2 2\n1 2 3 0\n0 0 0 0\n0 1 2 2\n1 2 3 0\n0 0 0 0"
        p_neg = mc.parse_ccurve_text(txt_neg)
        self.assertEqual(p_neg.x_curve.custom_right_slope, -1.0)
        txt_zero = "0 1 2 2\n1 2 3 3\n0 0 0 0\n0 1 2 2\n1 2 3 3\n0 0 0 0"
        p_zero = mc.parse_ccurve_text(txt_zero)
        self.assertTrue(math.isnan(p_zero.x_curve.custom_right_slope))
        with self.assertRaises(ValueError):
            mc.generate_lut(p_zero)


class ClassificationTests(unittest.TestCase):
    def test_supported_and_unsupported_official_presets(self) -> None:
        for entry in MANIFEST:
            profile, _ = mc.load_profile(str(entry["id"]))
            reasons = mc.profile_unsupported_reasons(profile)
            if entry["id"] in SUPPORTED_IDS:
                self.assertEqual(reasons, [], entry["slug"])
            else:
                self.assertTrue(reasons, entry["slug"])

    def test_unsupported_presets_need_explicit_force_to_generate(self) -> None:
        profile, _ = mc.load_profile("8")
        self.assertEqual(mc.profile_unsupported_reasons(profile), [])
        for pid in (9,):
            profile, _ = mc.load_profile(str(pid))
            with self.assertRaises(ValueError):
                mc.generate_profile_lut(profile, dpi=1600.0)
            result = mc.generate_profile_lut(profile, dpi=1600.0, allow_unsupported=True)
            self.assertTrue(result.partial)
            if isinstance(result, mc.HvLutResult):
                self.assertIn("WARNING", mc.hv_lut_text(profile, result))
            else:
                self.assertIn("WARNING", mc.lut_text(profile, result))

    def test_constant_and_linear_profiles_produce_minimal_tables(self) -> None:
        expected_max = {0: 1, 2: 2, 4: 2, 6: 3}
        for pid, max_points in expected_max.items():
            profile, _ = mc.load_profile(str(pid))
            result = mc.generate_lut(profile, dpi=1600.0)
            self.assertLessEqual(len(result.points), max_points, f"preset {pid}")


class FixedPointAndDriverTests(unittest.TestCase):
    def test_decimal_formatting_keeps_a_dot_and_parses_like_driver(self) -> None:
        self.assertEqual(mc.format_decimal9(0.0), "0.0")
        self.assertEqual(mc.format_decimal9(30.0), "30.0")
        self.assertEqual(mc.format_decimal9(0.5), "0.5")
        self.assertEqual(mc.format_decimal9(64.0), "64.0")
        self.assertEqual(mc.parse_fpt_token("0.5"), 1 << 31)
        self.assertEqual(mc.parse_fpt_token("30.0"), 30 << 32)
        # A bare integer is a raw fixed-point value in params.h.
        self.assertEqual(mc.parse_fpt_token("30"), 30)
        self.assertEqual(mc.parse_fpt_token("0.000000001"), 4)  # floor(2^32 / 1e9)
        self.assertEqual(mc.parse_fpt_token("64.0"), 64 << 32)
        self.assertEqual(mc.parse_fpt_list("0.0,1.5,30.0"), [0, 3 << 31, 30 << 32])

    def test_driver_prepare_sort_clamp_merge_and_slope(self) -> None:
        one = mc.FIXEDPT_ONE
        rows = [
            (10 * one, 3 * one),
            (0, 2 * one),
            (int(0.00005 * one), 4 * one),  # merged into preceding X; later Y wins
        ]
        prepared, slopes = mc.driver_prepare(rows)
        self.assertEqual(len(prepared), 2)
        self.assertEqual(prepared[0], (0, 4 * one))
        self.assertEqual(prepared[1], (10 * one, 3 * one))
        self.assertEqual(slopes[0], mc.fpt_div(3 * one - 4 * one, 10 * one))
        # Y clamps to the driver [0.01, 64.0] bounds.
        clamped, _ = mc.driver_prepare([(0, 0), (one, 100 * one)])
        self.assertEqual(clamped, [(0, mc.MACCEL_LUT_MIN_Y_RAW), (one, mc.MACCEL_LUT_MAX_Y_RAW)])

    def test_driver_eval_flat_ends_and_interpolation(self) -> None:
        one = mc.FIXEDPT_ONE
        prepared = [(0, one), (10 * one, 3 * one)]
        slopes = [mc.fpt_div(2 * one, 10 * one)]
        self.assertEqual(mc.driver_eval_raw(prepared, slopes, 0), one)
        self.assertEqual(mc.driver_eval_raw(prepared, slopes, -one), one)
        self.assertEqual(mc.driver_eval_raw(prepared, slopes, 10 * one), 3 * one)
        self.assertEqual(mc.driver_eval_raw(prepared, slopes, 20 * one), 3 * one)
        mid = mc.driver_eval_raw(prepared, slopes, 5 * one)
        self.assertAlmostEqual(mid / one, 2.0, places=6)
        self.assertEqual(mc.driver_eval_raw([], [], 123 * one), one)

    def test_driver_fixed_helpers_match_positive_and_negative_truncation(self) -> None:
        one = mc.FIXEDPT_ONE
        self.assertEqual(mc.fpt_div(one, 2 * one), one // 2)
        self.assertEqual(mc.fpt_div(-one, 2 * one), -(one // 2))
        self.assertEqual(mc.fpt_div(one, -2 * one), -(one // 2))
        self.assertEqual(mc.fpt_div(one, 0), 0)
        self.assertEqual(mc.fpt_mul(one // 2, 3 * one), (3 * one) // 2)


class LutGenerationTests(unittest.TestCase):
    def _check_lut_part(self, slug: str, bound: float, result: mc.LutResult) -> None:
        self.assertGreaterEqual(len(result.points), 1)
        self.assertLessEqual(len(result.points), 128)
        self.assertEqual(len(result.prepared), len(result.points), slug)
        self.assertLessEqual(result.max_error, bound, slug)
        for i in range(1, len(result.prepared)):
            self.assertGreaterEqual(
                result.prepared[i][0] - result.prepared[i - 1][0],
                mc.MACCEL_LUT_MIN_X_STEP_RAW,
                slug,
            )
        for p in result.points:
            self.assertIn(".", p["x_text"])
            self.assertIn(".", p["y_text"])

    def test_supported_static_luts_match_generation_and_bounds(self) -> None:
        for entry in MANIFEST:
            if entry["id"] not in SUPPORTED_IDS:
                continue
            profile, _ = mc.load_profile(str(entry["id"]))
            mode, _reasons, _ratio, metric = mc.profile_lut_mode(profile)
            bound = MAX_ERROR_BOUNDS[entry["id"]]
            if mode == 6:
                result = mc.generate_hv_lut(profile, dpi=1600.0)
                self._check_lut_part(entry["slug"], bound, result.horizontal)
                self._check_lut_part(entry["slug"], bound, result.vertical)
                self.assertEqual(result.metric, metric, entry["slug"])
                static_path = PRESETS_DIR / f"{entry['slug']}.hv"
                self.assertTrue(static_path.is_file(), static_path)
                parsed = mc.parse_hv_lut_text(static_path.read_text(encoding="utf-8"))
                self.assertEqual(parsed["metric"], result.metric, entry["slug"])
                self.assertEqual(parsed["X"], [p["x_raw"] for p in result.horizontal.points])
                self.assertEqual(parsed["Y"], [p["y_raw"] for p in result.horizontal.points])
                self.assertEqual(parsed["VX"], [p["x_raw"] for p in result.vertical.points])
                self.assertEqual(parsed["VY"], [p["y_raw"] for p in result.vertical.points])
                for key, value in (
                    ("bias_mode", result.bias_mode),
                    ("in_smooth", result.in_smooth),
                    ("out_smooth", result.out_smooth),
                    ("smooth_hand", result.smooth_hand),
                    ("hand_axl_scale", result.hand_axl_scale),
                    ("hand_axl_cap", result.hand_axl_cap),
                ):
                    self.assertEqual(
                        parsed[key],
                        mc.parse_fpt_token(mc.format_decimal9(value)),
                        f"{entry['slug']} {key}",
                    )
                self.assertEqual(parsed["hand_axl_mode"], result.hand_axl_mode)
                self.assertEqual(parsed["hand_axl_target"], result.hand_axl_target)
                self.assertEqual(parsed["dimension_target"], result.dimension_target)
                if result.bias_table:
                    self.assertEqual(
                        parsed["bias_table"],
                        [mc.parse_fpt_token(mc.format_decimal9(v)) for v in result.bias_table],
                    )
                if result.dimension_table:
                    self.assertEqual(
                        parsed["dimension_table"],
                        [mc.parse_fpt_token(mc.format_decimal9(v)) for v in result.dimension_table],
                    )
            else:
                result = mc.generate_lut(profile, dpi=1600.0)
                self._check_lut_part(entry["slug"], bound, result)
                static_path = PRESETS_DIR / f"{entry['slug']}.lut"
                self.assertTrue(static_path.is_file(), static_path)
                x_raw, y_raw = mc.parse_lut_text(static_path.read_text(encoding="utf-8"))
                self.assertEqual(x_raw, [p["x_raw"] for p in result.points], entry["slug"])
                self.assertEqual(y_raw, [p["y_raw"] for p in result.points], entry["slug"])

    def test_developers_curve_stage_parameters(self) -> None:
        p12, _ = mc.load_profile("12")
        r12 = mc.generate_hv_lut(p12, dpi=1600.0)
        self.assertEqual(r12.metric, "euclidean")
        self.assertAlmostEqual(r12.bias_mode, 1.0)
        self.assertEqual(len(r12.bias_table), 128)
        self.assertAlmostEqual(r12.bias_table[16], 0.032622755, places=7)
        self.assertAlmostEqual(r12.in_smooth, -0.03465735902799726, places=14)
        self.assertAlmostEqual(r12.out_smooth, -0.34657359027997264, places=14)
        self.assertAlmostEqual(r12.smooth_hand, -0.09495166856985553, places=14)
        self.assertAlmostEqual(r12.hand_axl_scale, -1.0)
        self.assertAlmostEqual(r12.hand_axl_cap, 3.5)
        self.assertEqual(r12.hand_axl_mode, 0)
        self.assertEqual(r12.hand_axl_target, 1)
        self.assertEqual(r12.dimension_target, 2)
        self.assertEqual(len(r12.dimension_table), 360)
        self.assertAlmostEqual(r12.dimension_table[0], 1.0, places=12)
        self.assertAlmostEqual(r12.dimension_table[45], 0.9, places=12)
        self.assertAlmostEqual(r12.dimension_table[32], 0.92723536, places=8)

        p13, _ = mc.load_profile("13")
        r13 = mc.generate_hv_lut(p13, dpi=1600.0)
        self.assertAlmostEqual(r13.in_smooth, -0.046209812037329684, places=14)
        self.assertEqual(r13.out_smooth, 0.0)
        self.assertEqual(r13.hand_axl_target, 0)
        self.assertEqual(r13.dimension_target, 0)
        self.assertEqual(len(r13.bias_table), 128)

        p14, _ = mc.load_profile("14")
        r14 = mc.generate_hv_lut(p14, dpi=1600.0)
        self.assertAlmostEqual(r14.in_smooth, -0.03465735902799726, places=14)
        self.assertEqual(r14.out_smooth, 0.0)
        self.assertEqual(r14.dimension_target, 0)

    def test_dpi_scaling_true_scale_and_false_scale(self) -> None:
        p1, _ = mc.load_profile("1")
        r800 = mc.generate_lut(p1, dpi=800.0)
        r1600 = mc.generate_lut(p1, dpi=1600.0)
        self.assertEqual([p["x_raw"] for p in r800.points], [p["x_raw"] for p in r1600.points])
        self.assertEqual([p["y_raw"] for p in r800.points], [p["y_raw"] for p in r1600.points])

        for pid, bound in ((15, 3e-4), (16, 1e-4)):
            profile, _ = mc.load_profile(str(pid))
            firsts = []
            for dpi in (800.0, 1600.0, 3200.0):
                result = mc.generate_lut(profile, dpi=dpi)
                self.assertLessEqual(len(result.points), 128)
                self.assertEqual(len(result.prepared), len(result.points))
                self.assertLessEqual(result.max_error, bound, f"preset {pid} dpi {dpi}")
                firsts.append(result.points[0]["x"])
            # UseMouseDpi=false: LUT X scales with 1000/DPI, so higher DPI
            # compresses the same curve-X domain toward lower normalized speed.
            self.assertAlmostEqual(firsts[0] / firsts[1], 2.0, places=5)
            self.assertAlmostEqual(firsts[1] / firsts[2], 2.0, places=5)

    def test_legacy_ratio_profile_lut_max_error(self) -> None:
        path = HERE / "fixtures" / "legacy_ratio_flat.ccurve"
        profile = mc.parse_ccurve_text(path.read_text(encoding="utf-8-sig"), str(path))
        result = mc.generate_lut(profile, dpi=1600.0)
        self.assertAlmostEqual(result.yx_ratio, 1.2)
        self.assertLessEqual(len(result.points), 128)
        self.assertLessEqual(result.max_error, 5e-5)

    def test_vertical_difference_generates_mode6_lut(self) -> None:
        path = HERE / "fixtures" / "legacy_vertical_diff.ccurve"
        profile = mc.parse_ccurve_text(path.read_text(encoding="utf-8-sig"), str(path))
        result = mc.generate_hv_lut(profile, dpi=1600.0)
        self.assertEqual(result.metric, "euclidean")
        self.assertLessEqual(len(result.horizontal.points), 128)
        self.assertLessEqual(len(result.vertical.points), 128)
        self.assertNotEqual(
            [p["y_raw"] for p in result.horizontal.points],
            [p["y_raw"] for p in result.vertical.points],
        )

    def test_preset11_mode6_independent_curves(self) -> None:
        profile, _ = mc.load_profile("11")
        mode, reasons, _ratio, metric = mc.profile_lut_mode(profile)
        self.assertEqual((mode, reasons, metric), (6, [], "independent"))
        result = mc.generate_hv_lut(profile, dpi=1600.0)
        self.assertEqual(result.metric, "independent")
        self.assertAlmostEqual(result.horizontal.points[0]["y"], 0.333, delta=5e-5)
        self.assertAlmostEqual(result.vertical.points[0]["y"], 0.4995, delta=5e-5)
        self.assertLessEqual(result.max_error, 5e-5)
        # Evaluate both generated tables near the low and high end of the curve.
        for x in (0.0, 0.5, 2.0, 9.0, 10.0, 30.0, 100.0):
            yh = mc.driver_eval_float(result.horizontal.prepared, result.horizontal.slopes, x)
            yv = mc.driver_eval_float(result.vertical.prepared, result.vertical.slopes, x)
            self.assertLessEqual(abs(yh - mc.CurveModel(profile.x_curve).get_y_raw(x)), 5e-5)
            self.assertLessEqual(abs(yv - mc.CurveModel(profile.y_curve).get_y_raw(x)), 5e-5)
        for x in (0.0, 0.5, 2.0, 9.0):
            yh = mc.driver_eval_float(result.horizontal.prepared, result.horizontal.slopes, x)
            yv = mc.driver_eval_float(result.vertical.prepared, result.vertical.slopes, x)
            self.assertLess(yh, yv)


class ApplyAndCliTests(unittest.TestCase):
    def make_fake_sysfs(self, directory: Path) -> None:
        (directory / "MODE").write_text("0\n")
        (directory / "SENS_MULT").write_text("2662879724\n")
        (directory / "YX_RATIO").write_text("4294967296\n")
        (directory / "INPUT_DPI").write_text("6871947673600\n")
        (directory / "LUT_X").write_text("\n")
        (directory / "LUT_Y").write_text("\n")
        (directory / "LUT_VX").write_text("\n")
        (directory / "LUT_VY").write_text("\n")
        (directory / "SPEED_METRIC").write_text("1\n")

    def test_apply_writes_sysfs_and_reset_scripts(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            td_path = Path(td)
            sysfs = td_path / "sysfs"
            resets = td_path / "resets"
            sysfs.mkdir()
            self.make_fake_sysfs(sysfs)
            profile, _ = mc.load_profile("1")
            result = mc.generate_lut(profile, dpi=1600.0)
            info = mc.apply_lut_result(
                profile,
                result,
                sysfs_dir=sysfs,
                reset_dir=resets,
                input_dpi_raw=6871947673600,
            )
            x_text = ",".join(str(p["x_raw"]) for p in result.points)
            y_text = ",".join(str(p["y_raw"]) for p in result.points)
            self.assertEqual((sysfs / "LUT_X").read_text(), x_text)
            self.assertEqual((sysfs / "LUT_Y").read_text(), y_text)
            self.assertEqual((sysfs / "MODE").read_text(), "5")
            self.assertEqual((sysfs / "SENS_MULT").read_text(), str((6871947673600 + 500) // 1000))
            self.assertEqual((sysfs / "YX_RATIO").read_text(), "4294967296")
            self.assertEqual(info["previous"]["MODE"], 0)
            self.assertEqual(info["previous"]["SENS_MULT"], 2662879724)

            scripts = {
                "LUT_X": f'echo "{x_text}" > /sys/module/maccel/parameters/LUT_X;',
                "LUT_Y": f'echo "{y_text}" > /sys/module/maccel/parameters/LUT_Y;',
                "MODE": "echo 5 > /sys/module/maccel/parameters/MODE;",
                "SENS_MULT": "echo 6871947674 > /sys/module/maccel/parameters/SENS_MULT;",
                "YX_RATIO": "echo 4294967296 > /sys/module/maccel/parameters/YX_RATIO;",
                "PRESET": 'echo "01-natural" > /sys/module/maccel/parameters/PRESET;',
            }
            self.assertEqual((sysfs / "PRESET").read_text(), "01-natural")
            for name, content in scripts.items():
                path = resets / f"set_last_{name}_value.sh"
                self.assertTrue(path.is_file(), path)
                self.assertEqual(path.read_text(), content)

    def test_apply_mode6_writes_hv_tables_and_reset_scripts(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            td_path = Path(td)
            sysfs = td_path / "sysfs"
            resets = td_path / "resets"
            sysfs.mkdir()
            self.make_fake_sysfs(sysfs)
            profile, _ = mc.load_profile("11")
            result = mc.generate_hv_lut(profile, dpi=1600.0)
            info = mc.apply_hv_lut_result(
                profile,
                result,
                sysfs_dir=sysfs,
                reset_dir=resets,
                input_dpi_raw=6871947673600,
            )
            hx = ",".join(str(p["x_raw"]) for p in result.horizontal.points)
            hy = ",".join(str(p["y_raw"]) for p in result.horizontal.points)
            vx = ",".join(str(p["x_raw"]) for p in result.vertical.points)
            vy = ",".join(str(p["y_raw"]) for p in result.vertical.points)
            self.assertEqual((sysfs / "LUT_X").read_text(), hx)
            self.assertEqual((sysfs / "LUT_Y").read_text(), hy)
            self.assertEqual((sysfs / "LUT_VX").read_text(), vx)
            self.assertEqual((sysfs / "LUT_VY").read_text(), vy)
            self.assertEqual((sysfs / "SPEED_METRIC").read_text(), "0")
            self.assertEqual((sysfs / "MODE").read_text(), "6")
            self.assertEqual((sysfs / "SENS_MULT").read_text(), str((6871947673600 + 500) // 1000))
            self.assertEqual((sysfs / "YX_RATIO").read_text(), "4294967296")
            self.assertEqual(info["previous"]["SPEED_METRIC"], 1)
            scripts = {
                "LUT_X": f'echo "{hx}" > /sys/module/maccel/parameters/LUT_X;',
                "LUT_Y": f'echo "{hy}" > /sys/module/maccel/parameters/LUT_Y;',
                "LUT_VX": f'echo "{vx}" > /sys/module/maccel/parameters/LUT_VX;',
                "LUT_VY": f'echo "{vy}" > /sys/module/maccel/parameters/LUT_VY;',
                "SPEED_METRIC": "echo 0 > /sys/module/maccel/parameters/SPEED_METRIC;",
                "MODE": "echo 6 > /sys/module/maccel/parameters/MODE;",
                "SENS_MULT": "echo 6871947674 > /sys/module/maccel/parameters/SENS_MULT;",
                "YX_RATIO": "echo 4294967296 > /sys/module/maccel/parameters/YX_RATIO;",
                "PRESET": 'echo "11-developers-curve-1" > /sys/module/maccel/parameters/PRESET;',
            }
            self.assertEqual((sysfs / "PRESET").read_text(), "11-developers-curve-1")
            for name, content in scripts.items():
                path = resets / f"set_last_{name}_value.sh"
                self.assertTrue(path.is_file(), path)
                self.assertEqual(path.read_text(), content)

    def test_apply_preset12_writes_feature_params_and_resets(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            td_path = Path(td)
            sysfs = td_path / "sysfs"
            resets = td_path / "resets"
            sysfs.mkdir()
            self.make_fake_sysfs(sysfs)
            profile, _ = mc.load_profile("12")
            result = mc.generate_hv_lut(profile, dpi=1600.0)
            mc.apply_hv_lut_result(
                profile,
                result,
                sysfs_dir=sysfs,
                reset_dir=resets,
                input_dpi_raw=6871947673600,
            )
            def raw(v: float) -> str:
                return str(mc.parse_fpt_token(mc.format_decimal9(v)))
            self.assertEqual((sysfs / "BIAS_MODE").read_text().strip(), raw(1.0))
            self.assertEqual((sysfs / "IN_SMOOTH").read_text().strip(), raw(result.in_smooth))
            self.assertEqual((sysfs / "OUT_SMOOTH").read_text().strip(), raw(result.out_smooth))
            self.assertEqual((sysfs / "SMOOTH_HAND").read_text().strip(), raw(result.smooth_hand))
            self.assertEqual((sysfs / "HAND_AXL_SCALE").read_text().strip(), raw(-1.0))
            self.assertEqual((sysfs / "HAND_AXL_CAP").read_text().strip(), raw(3.5))
            self.assertEqual((sysfs / "HAND_AXL_MODE").read_text().strip(), "0")
            self.assertEqual((sysfs / "HAND_AXL_TARGET").read_text().strip(), "1")
            self.assertEqual((sysfs / "DIMENSION_TARGET").read_text().strip(), "2")
            bias_text = (sysfs / "BIAS_TABLE").read_text()
            self.assertLess(len(bias_text), 4096)
            self.assertEqual(
                mc.parse_fpt_list(bias_text),
                [mc.parse_fpt_token(mc.format_decimal9(v)) for v in result.bias_table],
            )
            dim_text = (sysfs / "DIMENSION_TABLE").read_text()
            self.assertLess(len(dim_text), 4096)
            self.assertEqual(
                mc.parse_fpt_list(dim_text),
                [mc.parse_fpt_token(mc.format_decimal9(v)) for v in result.dimension_table],
            )
            for name in (
                "BIAS_MODE", "BIAS_TABLE", "IN_SMOOTH", "OUT_SMOOTH", "SMOOTH_HAND",
                "HAND_AXL_SCALE", "HAND_AXL_CAP", "HAND_AXL_MODE", "HAND_AXL_TARGET",
                "DIMENSION_TARGET", "DIMENSION_TABLE", "MODE", "PRESET",
            ):
                self.assertTrue((resets / f"set_last_{name}_value.sh").is_file(), name)

    def test_apply_dry_run_and_ratio_setting(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            td_path = Path(td)
            sysfs = td_path / "sysfs"
            resets = td_path / "resets"
            sysfs.mkdir()
            self.make_fake_sysfs(sysfs)
            path = HERE / "fixtures" / "legacy_ratio_flat.ccurve"
            profile = mc.parse_ccurve_text(path.read_text(encoding="utf-8-sig"), str(path))
            result = mc.generate_lut(profile, dpi=1600.0)
            mc.apply_lut_result(
                profile,
                result,
                sysfs_dir=sysfs,
                reset_dir=resets,
                input_dpi_raw=6871947673600,
                dry_run=True,
            )
            self.assertEqual((sysfs / "MODE").read_text(), "0\n")
            self.assertFalse(resets.exists())
            mc.apply_lut_result(
                profile,
                result,
                sysfs_dir=sysfs,
                reset_dir=resets,
                input_dpi_raw=6871947673600,
                sens_mult_arg="0.8",
            )
            self.assertEqual((sysfs / "YX_RATIO").read_text(), str(mc.parse_fpt_token("1.2")))
            self.assertEqual((sysfs / "SENS_MULT").read_text(), str(mc.parse_fpt_token("0.8")))
            self.assertTrue((resets / "set_last_YX_RATIO_value.sh").is_file())

    def test_cli_list_show_generate_eval_plot_and_apply_dry_run(self) -> None:
        helper = PRESETS_DIR / "maccel_curve.py"
        with tempfile.TemporaryDirectory() as td:
            td_path = Path(td)
            sysfs = td_path / "sysfs"
            resets = td_path / "resets"
            sysfs.mkdir()
            self.make_fake_sysfs(sysfs)

            def run(*args: str) -> subprocess.CompletedProcess:
                return subprocess.run(
                    [sys.executable, str(helper), *args],
                    check=True,
                    capture_output=True,
                    text=True,
                )

            listed = json.loads(run("list", "--json").stdout)
            self.assertEqual(len(listed), 18)
            self.assertEqual(sum(1 for x in listed if x["lut_supported"]), len(SUPPORTED_IDS))

            shown = json.loads(run("show", "1", "--json").stdout)
            self.assertIn("Preset 1", shown["name"])
            self.assertTrue(shown["lut_supported"])

            generated = json.loads(run("generate", "2", "--format", "json").stdout)
            self.assertEqual(len(generated["points"]), 2)
            self.assertLessEqual(generated["max_error"], 1e-6)

            generated_hv = json.loads(run("generate", "11", "--format", "json").stdout)
            self.assertEqual(generated_hv["mode"], 6)
            self.assertEqual(generated_hv["metric"], "independent")
            self.assertLessEqual(generated_hv["max_error"], 5e-5)
            self.assertNotEqual(
                [p["y_raw"] for p in generated_hv["horizontal"]["points"]],
                [p["y_raw"] for p in generated_hv["vertical"]["points"]],
            )

            evaluated = json.loads(run("eval", "1", "0", "30", "--json").stdout)
            self.assertAlmostEqual(evaluated[0]["y"], 0.5, places=12)
            self.assertAlmostEqual(evaluated[1]["y"], 1.0, places=12)

            svg = td_path / "out.svg"
            run("plot", "5", str(svg), "--dpi", "1600")
            text = svg.read_text()
            self.assertIn("<svg", text)
            self.assertIn("polyline", text)

            applied = run(
                "apply", "1",
                "--dpi", "auto",
                "--sysfs-dir", str(sysfs),
                "--reset-dir", str(resets),
            )
            self.assertIn("Applied preset", applied.stdout)
            self.assertEqual((sysfs / "MODE").read_text(), "5")

            dry = run(
                "apply", "1",
                "--sysfs-dir", str(sysfs),
                "--reset-dir", str(resets),
                "--dry-run",
            )
            self.assertIn("Would apply", dry.stdout)

            applied_hv = run(
                "apply", "11",
                "--dpi", "auto",
                "--sysfs-dir", str(sysfs),
                "--reset-dir", str(resets),
            )
            self.assertIn("Applied preset", applied_hv.stdout)
            self.assertEqual((sysfs / "MODE").read_text(), "6")
            self.assertEqual((sysfs / "SPEED_METRIC").read_text(), "0")
            self.assertNotEqual((sysfs / "LUT_Y").read_text(), (sysfs / "LUT_VY").read_text())

    def test_unknown_preset_and_malformed_cc4_raise(self) -> None:
        with self.assertRaises(ValueError):
            mc.resolve_preset("does-not-exist")
        with self.assertRaises(ValueError):
            mc.parse_cc4_text('{"XCurve":{"Points":[]}}')
        with self.assertRaises(ValueError):
            mc.parse_cc4_curve({"Points": ["0|1"]})


if __name__ == "__main__":
    unittest.main()
