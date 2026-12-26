#!/usr/bin/env python3
"""Standalone core helper for Custom Curve presets and maccel LUT modes 5/6.

This module implements the core pieces needed to run Custom Curve profiles
on Linux with maccel's look-up tables (mode 5 single table, mode 6 separate
horizontal/vertical tables), without porting non-core desktop-application
features:

* exact parsing of official Custom Curve 4 ``.cc4`` JSON profiles;
* parsing/conversion of legacy Custom Curve 3 ``.ccurve`` files matching the
  Custom Curve 4 importer;
* the exact weighted cubic B-spline evaluator and endpoint slopes used by
  Custom Curve 4;
* generation of driver-compatible LUTs (<=128 points, X spacing >= 0.0001,
  Y clamped to [0.01, 64], 9-decimal output that always contains a dot),
  including separate H/V tables and the Independent/Euclidean input metric;
* an exact simulation of the driver's fixed-point LUT preparation/evaluation;
* optional SVG plotting;
* sysfs apply/persist helpers that also update the maccel reset scripts in
  the same format as the patched maccel CLI.

The file is intentionally self-contained (Python 3 standard library only).
"""

from __future__ import annotations

import argparse
import bisect
import functools
import hashlib
import heapq
import json
import math
import os
import re
import sys
from dataclasses import dataclass, field
from pathlib import Path
from typing import Iterable, Optional

# ---------------------------------------------------------------------------
# Driver constants (mirror driver/accel/lut.h and driver/params.h)
# ---------------------------------------------------------------------------

FIXEDPT_BITS = 64
FIXEDPT_FBITS = 32
FIXEDPT_ONE = 1 << FIXEDPT_FBITS

MACCEL_LUT_MAX_POINTS = 128
MACCEL_LUT_MAX_X = 16384.0
MACCEL_LUT_MIN_Y = 0.01
MACCEL_LUT_MAX_Y = 64.0
MACCEL_LUT_MIN_X_STEP = 0.0001

MACCEL_LUT_MAX_X_RAW = 16384 << FIXEDPT_FBITS
MACCEL_LUT_MIN_Y_RAW = int(0.01 * FIXEDPT_ONE + 0.5)
MACCEL_LUT_MAX_Y_RAW = 64 << FIXEDPT_FBITS
MACCEL_LUT_MIN_X_STEP_RAW = int(MACCEL_LUT_MIN_X_STEP * FIXEDPT_ONE + 0.5)

# Keep a small quantization margin so rounded 9-decimal X values never get
# merged by the driver's strict ``x[i] - x[i-1] < min_step`` rule.
SAFE_LUT_X_STEP = MACCEL_LUT_MIN_X_STEP + 1e-8

DEFAULT_DPI = 1600.0
DEFAULT_SYSFS_DIR = Path("/sys/module/maccel/parameters")
DEFAULT_RESET_DIR = Path("/var/opt/maccel/resets")
HERE = Path(__file__).resolve().parent
OFFICIAL_DIR = HERE / "official"
MANIFEST_PATH = OFFICIAL_DIR / "manifest.json"

# RDP stops chasing floating-point noise below this absolute Y error.
LUT_ERROR_TOLERANCE = 1e-9

BIAS_TABLE_MAX_POINTS = 128
DIMENSION_TABLE_MAX_POINTS = 360
HV_SMOOTH_HAND_NORMAL = -0.09495166856985553
# Exact Preset 12 Dimension configuration and DriverProfile DimensionTable
# recovered from CustomCurve 4.8.299 (see .research evidence; no formula guess).
_DIM_PRESET12_POINTS = (1.0, 0.0, 0.6363961030678928, 0.6363961030678928, 6.123233995736766e-17, 1.0, -0.6363961030678927, 0.6363961030678928, -1.0, 1.2246467991473532e-16, -0.636396103067893, -0.6363961030678927, -1.8369701987210297e-16, -1.0, 0.6363961030678926, -0.636396103067893)
_DIM_PRESET12_TABLE = tuple(float(x) for x in "1.0,0.9970709,0.99423635,0.9914876,0.9888167,0.9862163,0.9836798,0.98120093,0.97877413,0.9763942,0.97405636,0.9717563,0.9694899,0.96725345,0.9650436,0.9628572,0.96069133,0.95854336,0.9564109,0.9542917,0.9521837,0.9500851,0.9479941,0.9459093,0.94382924,0.9417527,0.9396785,0.9376057,0.9355334,0.93346083,0.9313873,0.92931235,0.92723536,0.9251561,0.9230742,0.92098945,0.91890186,0.9168112,0.9147177,0.9126213,0.9105224,0.90842104,0.9063177,0.9042128,0.9021067,0.9,0.9021067,0.9042128,0.9063177,0.90842104,0.9105224,0.9126213,0.9147177,0.9168112,0.91890186,0.92098945,0.9230742,0.9251561,0.92723536,0.92931235,0.9313873,0.93346083,0.9355334,0.9376057,0.9396785,0.9417527,0.94382924,0.9459093,0.9479941,0.9500851,0.9521837,0.9542917,0.9564109,0.95854336,0.96069133,0.9628572,0.9650436,0.96725345,0.9694899,0.9717563,0.97405636,0.9763942,0.97877413,0.98120093,0.9836798,0.9862163,0.9888167,0.9914876,0.99423635,0.9970709,1.0,0.9970709,0.99423635,0.9914876,0.9888167,0.9862163,0.9836798,0.98120093,0.97877413,0.9763942,0.97405636,0.9717563,0.9694899,0.96725345,0.9650436,0.9628572,0.96069133,0.95854336,0.9564109,0.9542917,0.9521837,0.9500851,0.9479941,0.9459093,0.94382924,0.9417527,0.9396785,0.9376057,0.9355334,0.93346083,0.9313873,0.92931235,0.92723536,0.9251561,0.9230742,0.92098945,0.91890186,0.9168112,0.9147177,0.9126213,0.9105224,0.90842104,0.9063177,0.9042128,0.9021067,0.9,0.9021067,0.9042128,0.9063177,0.90842104,0.9105224,0.9126213,0.9147177,0.9168112,0.91890186,0.92098945,0.9230742,0.9251561,0.92723536,0.92931235,0.9313873,0.93346083,0.9355334,0.9376057,0.9396785,0.9417527,0.94382924,0.9459093,0.9479941,0.9500851,0.9521837,0.9542917,0.9564109,0.95854336,0.96069133,0.9628572,0.9650436,0.96725345,0.9694899,0.9717563,0.97405636,0.9763942,0.97877413,0.98120093,0.9836798,0.9862163,0.9888167,0.9914876,0.99423635,0.9970709,1.0,0.9970709,0.99423635,0.9914876,0.9888167,0.9862163,0.9836798,0.98120093,0.97877413,0.9763942,0.97405636,0.9717563,0.9694899,0.96725345,0.9650436,0.9628572,0.96069133,0.95854336,0.9564109,0.9542917,0.9521837,0.9500851,0.9479941,0.9459093,0.94382924,0.9417527,0.9396785,0.9376057,0.9355334,0.93346083,0.9313873,0.92931235,0.92723536,0.9251561,0.9230742,0.92098945,0.91890186,0.9168112,0.9147177,0.9126213,0.9105224,0.90842104,0.9063177,0.9042128,0.9021067,0.9,0.9021067,0.9042128,0.9063177,0.90842104,0.9105224,0.9126213,0.9147177,0.9168112,0.91890186,0.92098945,0.9230742,0.9251561,0.92723536,0.92931235,0.9313873,0.93346083,0.9355334,0.9376057,0.9396785,0.9417527,0.94382924,0.9459093,0.9479941,0.9500851,0.9521837,0.9542917,0.9564109,0.95854336,0.96069133,0.9628572,0.9650436,0.96725345,0.9694899,0.9717563,0.97405636,0.9763942,0.97877413,0.98120093,0.9836798,0.9862163,0.9888167,0.9914876,0.99423635,0.9970709,1.0,0.9970709,0.99423635,0.9914876,0.9888167,0.9862163,0.9836798,0.98120093,0.97877413,0.9763942,0.97405636,0.9717563,0.9694899,0.96725345,0.9650436,0.9628572,0.96069133,0.95854336,0.9564109,0.9542917,0.9521837,0.9500851,0.9479941,0.9459093,0.94382924,0.9417527,0.9396785,0.9376057,0.9355334,0.93346083,0.9313873,0.92931235,0.92723536,0.9251561,0.9230742,0.92098945,0.91890186,0.9168112,0.9147177,0.9126213,0.9105224,0.90842104,0.9063177,0.9042128,0.9021067,0.9,0.9021067,0.9042128,0.9063177,0.90842104,0.9105224,0.9126213,0.9147177,0.9168112,0.91890186,0.92098945,0.9230742,0.9251561,0.92723536,0.92931235,0.9313873,0.93346083,0.9355334,0.9376057,0.9396785,0.9417527,0.94382924,0.9459093,0.9479941,0.9500851,0.9521837,0.9542917,0.9564109,0.95854336,0.96069133,0.9628572,0.9650436,0.96725345,0.9694899,0.9717563,0.97405636,0.9763942,0.97877413,0.98120093,0.9836798,0.9862163,0.9888167,0.9914876,0.99423635,0.9970709".split(","))


# ---------------------------------------------------------------------------
# Fixed-point helpers (exact driver behaviour, Python integers)
# ---------------------------------------------------------------------------

def fpt_div(a: int, b: int) -> int:
    """Mirror fixedptc fpt_div() for 64-bit fixed point (idivq truncation)."""
    if b == 0:
        return 0
    num = a << FIXEDPT_FBITS
    q = abs(num) // abs(b)
    return -q if (num < 0) != (b < 0) else q


def fpt_mul(a: int, b: int) -> int:
    """Mirror fixedptc fpt_mul() (arithmetic right shift of signed 128-bit)."""
    return (a * b) >> FIXEDPT_FBITS


def format_decimal9(value: float) -> str:
    """Format a decimal for sysfs/LUT files, always keeping a decimal point.

    ``params.h`` parses a token *without* a dot as a raw fixed-point integer.
    Keeping at least one fractional digit makes "0.0", "30.0", etc. safe.
    """
    if not math.isfinite(value):
        raise ValueError(f"cannot format non-finite value: {value!r}")
    if value == 0.0:
        return "0.0"
    text = f"{value:.9f}".rstrip("0")
    if text.endswith("."):
        text += "0"
    if text == "-0.0":
        return "0.0"
    return text


def parse_fpt_token(token: str) -> int:
    """Parse a positive decimal or raw fixed-point token like params.h."""
    token = token.strip()
    if not token:
        raise ValueError("empty fixed-point token")
    if token.startswith("+"):
        token = token[1:]
    negative = token.startswith("-")
    if negative:
        token = token[1:]
    if not token:
        raise ValueError("missing digits in fixed-point token")
    if token.count(".") > 1:
        raise ValueError(f"malformed fixed-point token: {token!r}")
    if "." in token:
        whole_s, frac_s = token.split(".", 1)
        if not whole_s or not frac_s or not (whole_s.isdigit() and frac_s.isdigit()):
            raise ValueError(f"malformed decimal token: {token!r}")
        whole = int(whole_s)
        frac_s = frac_s[:9]  # params.h ignores digits past 9 fractional places
        scale = 10 ** len(frac_s)
        raw = (whole << FIXEDPT_FBITS) + ((int(frac_s) << FIXEDPT_FBITS) // scale)
    else:
        if not token.isdigit():
            raise ValueError(f"malformed raw fixed-point token: {token!r}")
        raw = int(token)
    return -raw if negative else raw


def parse_fpt_list(text: str) -> list[int]:
    tokens = [tok for tok in text.replace("\n", ",").split(",") if tok.strip()]
    return [parse_fpt_token(tok) for tok in tokens]


def raw_to_float(raw: int) -> float:
    return raw / float(FIXEDPT_ONE)


def clamp_driver_lut(points: Iterable[tuple[float, float]]) -> list[tuple[float, float]]:
    out = []
    for x, y in points:
        x = min(max(float(x), 0.0), MACCEL_LUT_MAX_X)
        y = min(max(float(y), MACCEL_LUT_MIN_Y), MACCEL_LUT_MAX_Y)
        out.append((x, y))
    return out


def quantize_lut_points(points: Iterable[tuple[float, float]]) -> list[dict]:
    """Clamp, format as 9-decimal text, and parse with the driver's rules."""
    result = []
    for x, y in points:
        x = min(max(float(x), 0.0), MACCEL_LUT_MAX_X)
        y = min(max(float(y), MACCEL_LUT_MIN_Y), MACCEL_LUT_MAX_Y)
        xs = format_decimal9(x)
        ys = format_decimal9(y)
        rx = min(max(parse_fpt_token(xs), 0), MACCEL_LUT_MAX_X_RAW)
        ry = min(max(parse_fpt_token(ys), MACCEL_LUT_MIN_Y_RAW), MACCEL_LUT_MAX_Y_RAW)
        result.append(
            {
                "x": x,
                "y": y,
                "x_text": xs,
                "y_text": ys,
                "x_raw": rx,
                "y_raw": ry,
            }
        )
    result.sort(key=lambda p: p["x_raw"])
    for i in range(1, len(result)):
        if result[i]["x_raw"] - result[i - 1]["x_raw"] < MACCEL_LUT_MIN_X_STEP_RAW:
            raise ValueError(
                "generated LUT points are closer than the driver minimum X step "
                f"({MACCEL_LUT_MIN_X_STEP}): {result[i - 1]['x_text']} and "
                f"{result[i]['x_text']}"
            )
    return result


def driver_prepare(raw_points: list[tuple[int, int]]) -> tuple[list[tuple[int, int]], list[int]]:
    """Exact Python model of prepare_lut_curve_args_into()."""
    rows = [
        (
            min(max(int(x), 0), MACCEL_LUT_MAX_X_RAW),
            min(max(int(y), MACCEL_LUT_MIN_Y_RAW), MACCEL_LUT_MAX_Y_RAW),
        )
        for x, y in raw_points
    ]
    rows.sort(key=lambda p: p[0])
    merged: list[tuple[int, int]] = []
    for x, y in rows:
        if merged and x - merged[-1][0] < MACCEL_LUT_MIN_X_STEP_RAW:
            merged[-1] = (merged[-1][0], y)  # later Y wins; X stays at first row
        else:
            merged.append((x, y))
    slopes = [
        fpt_div(merged[i + 1][1] - merged[i][1], merged[i + 1][0] - merged[i][0])
        for i in range(len(merged) - 1)
    ]
    return merged, slopes


def driver_eval_raw(
    prepared: list[tuple[int, int]], slopes: list[int], input_speed_raw: int
) -> int:
    """Exact Python model of __prepared_lut_sens_fun()."""
    n = len(prepared)
    if n == 0:
        return FIXEDPT_ONE
    if input_speed_raw <= prepared[0][0]:
        return prepared[0][1]
    if input_speed_raw >= prepared[-1][0]:
        return prepared[-1][1]
    lo = 0
    hi = n - 1
    while hi - lo > 1:
        mid = lo + (hi - lo) // 2
        if prepared[mid][0] <= input_speed_raw:
            lo = mid
        else:
            hi = mid
    return prepared[lo][1] + fpt_mul(slopes[lo], input_speed_raw - prepared[lo][0])


def driver_eval_float(
    prepared: list[tuple[int, int]], slopes: list[int], x: float
) -> float:
    """Evaluate the prepared driver LUT at a continuous LUT-X coordinate."""
    x_raw = int(round(x * FIXEDPT_ONE))
    return raw_to_float(driver_eval_raw(prepared, slopes, x_raw))


def driver_eval_ideal_float(
    prepared: list[tuple[int, int]], slopes: list[int], x: float
) -> float:
    """Piecewise-linear evaluation using quantized points and driver slopes.

    fp rounding inside fpt_mul is below 1e-9 and is measured separately by
    driver_eval_float(); this form is used for exact max-error checks over the
    union of breakpoints of both piecewise-linear functions.
    """
    n = len(prepared)
    if n == 0:
        return 1.0
    xs = [p[0] / float(FIXEDPT_ONE) for p in prepared]
    if x <= xs[0]:
        return prepared[0][1] / float(FIXEDPT_ONE)
    if x >= xs[-1]:
        return prepared[-1][1] / float(FIXEDPT_ONE)
    lo = bisect.bisect_right(xs, x) - 1
    if lo >= n - 1:
        lo = n - 2
    x0 = xs[lo]
    y0 = prepared[lo][1] / float(FIXEDPT_ONE)
    return y0 + (slopes[lo] / float(FIXEDPT_ONE)) * (x - x0)


# ---------------------------------------------------------------------------
# Exact Custom Curve 4 curve model
# ---------------------------------------------------------------------------

@dataclass
class ControlPoint:
    x: float
    y: float
    weight: float = 0.5
    edge: bool = False


@dataclass
class CurveSpec:
    points: list[ControlPoint]
    left_slope_mode: str = "Flat"
    custom_left_slope: float = 0.0
    right_slope_mode: str = "Flat"
    custom_right_slope: float = 0.0


def normalize_slope_mode(mode: object) -> str:
    text = "Flat" if mode is None else str(mode)
    low = text.lower()
    if low == "flat":
        return "Flat"
    if low == "linear":
        return "Linear"
    if low == "custom":
        return "Custom"
    raise ValueError(f"unknown curve slope mode: {mode!r}")


def knots_for(m: int) -> list[float]:
    return [0.0 if i < 4 else 1.0 if i >= m else (i - 3) / (m - 3) for i in range(m + 4)]


class CurveModel:
    """Exact Custom Curve 4 weighted B-spline evaluator (512 samples)."""

    def __init__(self, spec: CurveSpec):
        if not spec.points:
            raise ValueError("curve has no control points")
        self.spec = spec
        expanded: list[tuple[float, float, float]] = []
        for point in spec.points:
            if point.edge:
                expanded.extend([(point.x, point.y, 0.5)] * 3)
            else:
                w = min(max(float(point.weight), 1e-8), 1.0)
                expanded.append((point.x, point.y, w))
        self.control = expanded
        m = len(expanded)
        if m == 1:
            self.samples = [(expanded[0][0], expanded[0][1])] * 512
        else:
            knots = knots_for(m)

            @functools.lru_cache(maxsize=None)
            def basis(i: int, k: int, t: float) -> float:
                if k == 0:
                    return 1.0 if 0 <= i and i + 1 < len(knots) and knots[i] <= t < knots[i + 1] else 0.0
                result = 0.0
                d1 = knots[i + k] - knots[i]
                if abs(d1) > 1e-6:
                    result += (t - knots[i]) / d1 * basis(i, k - 1, t)
                d2 = knots[i + k + 1] - knots[i + 1]
                if abs(d2) > 1e-6:
                    result += (knots[i + k + 1] - t) / d2 * basis(i + 1, k - 1, t)
                return result

            lo_x = min(p[0] for p in expanded)
            hi_x = max(p[0] for p in expanded)
            samples = []
            for si in range(512):
                t = si / 511.0
                sw = sx = sy = 0.0
                for i, (x, y, w) in enumerate(expanded):
                    f = basis(i, 3, t) * w
                    sw += f
                    sx += x * f
                    sy += y * f
                if sw == 0.0:
                    x = expanded[-1][0]
                    y = expanded[-1][1]
                else:
                    x = sx / sw
                    y = sy / sw
                    x = min(max(x, lo_x), hi_x)
                samples.append((x, y))
            self.samples = samples

        self.sample_x = [p[0] for p in self.samples]
        self.sample_y = [p[1] for p in self.samples]
        self.left_slope = self._edge_slope(
            spec.left_slope_mode, spec.custom_left_slope, start=True
        )
        self.right_slope = self._edge_slope(
            spec.right_slope_mode, spec.custom_right_slope, start=False
        )

    def _edge_slope(self, mode: str, custom: float, *, start: bool) -> float:
        mode = normalize_slope_mode(mode)
        if mode == "Flat":
            return 0.0
        if mode == "Custom":
            return float(custom)
        if start:
            p0, p1 = self.samples[0], self.samples[1]
        else:
            p0, p1 = self.samples[-2], self.samples[-1]
        if p1[0] == p0[0]:
            return 0.0
        return (p1[1] - p0[1]) / (p1[0] - p0[0])

    def get_y_raw(self, x: float) -> float:
        """Custom Curve 4 CurveViewModel.GetY(double), including negative clamp."""
        xs = self.sample_x
        ys = self.sample_y
        if x <= xs[0]:
            y = ys[0] + self.left_slope * (x - xs[0])
        elif x >= xs[-1]:
            y = ys[-1] + self.right_slope * (x - xs[-1])
        else:
            lo = 0
            hi = len(xs) - 1
            while hi - lo > 1:
                mid = (lo + hi) // 2
                if xs[mid] <= x:
                    lo = mid
                else:
                    hi = mid
            x0, y0 = self.samples[lo]
            x1, y1 = self.samples[hi]
            if x1 == x0:
                y = y1
            else:
                y = y0 + (y1 - y0) * (x - x0) / (x1 - x0)
        if math.isnan(y):
            return y
        return y if y >= 0.0 else 0.0


# ---------------------------------------------------------------------------
# Profile model, parsing and feature classification
# ---------------------------------------------------------------------------

@dataclass
class Profile:
    name: str
    source_path: Optional[str]
    source_kind: str  # "cc4" or "ccurve"
    x_curve: CurveSpec
    y_curve: Optional[CurveSpec] = None
    description: Optional[str] = None
    use_mouse_dpi: bool = True
    use_fixed_timing: bool = False
    input_speed_metric: str = "Euclidean"
    bias_mode: float = 0.0
    bias_enabled: bool = False
    bias_curve: Optional[CurveSpec] = None
    hand_accel_scale: float = 0.0
    hand_accel_limit: float = 2.0
    hand_accel_scale_on: str = "Acceleration"
    hand_accel_target: str = "Velocity"
    hand_accel_detection_smoothing: str = "Normal"
    smooth_hand: float = HV_SMOOTH_HAND_NORMAL
    input_smoothing_ms: float = 0.0
    output_smoothing_ms: float = 0.0
    rotation_h: float = 0.0
    rotation_v: float = 0.0
    angle_snap_h: float = 0.0
    angle_snap_v: float = 0.0
    normalize_output: bool = False
    invert_h: bool = False
    invert_v: bool = False
    dimension_points: list[float] = field(default_factory=list)
    dimension_mode: str = "Norm"
    dimension_shape: float = 0.0
    dimension_weights: list[float] = field(default_factory=list)
    dimension_target: str = ""
    dimension_unsupported: bool = False
    legacy_ratio: float = 1.0
    legacy_settings_lines: list[str] = field(default_factory=list)
    legacy_original_points: Optional[int] = None
    legacy_kept_points: Optional[int] = None
    notes: list[str] = field(default_factory=list)
    preset_id: Optional[int] = None
    preset_slug: Optional[str] = None

    def xscale(self, dpi: float) -> float:
        if self.use_mouse_dpi:
            return 1.0
        if not math.isfinite(dpi) or dpi <= 0.0:
            raise ValueError(f"DPI must be a positive finite number, got {dpi!r}")
        return 1000.0 / dpi

    def target_lut_y(self, x_lut: float, dpi: float) -> float:
        model = CurveModel(self.x_curve)
        x_curve = x_lut / self.xscale(dpi)
        y = model.get_y_raw(x_curve)
        if math.isnan(y):
            raise ValueError("curve evaluation produced NaN")
        return min(max(y, MACCEL_LUT_MIN_Y), MACCEL_LUT_MAX_Y)


def parse_cc4_curve(obj: dict) -> CurveSpec:
    raw_points = obj.get("Points")
    if not isinstance(raw_points, list) or not raw_points:
        raise ValueError(".cc4 curve has no Points")
    points = []
    for item in raw_points:
        if not isinstance(item, str):
            raise ValueError(f"invalid .cc4 point entry: {item!r}")
        parts = item.split("|")
        if len(parts) < 3:
            raise ValueError(f"invalid .cc4 point (expected x|y|weight): {item!r}")
        x = float(parts[0])
        y = float(parts[1])
        w = float(parts[2])
        edge = len(parts) >= 4 and "e" in parts[3].strip().lower()
        if not all(math.isfinite(v) for v in (x, y, w)):
            raise ValueError(f"non-finite .cc4 point: {item!r}")
        points.append(ControlPoint(x=x, y=y, weight=w, edge=edge))
    return CurveSpec(
        points=points,
        left_slope_mode=normalize_slope_mode(obj.get("LeftSlopeMode", "Flat")),
        custom_left_slope=float(obj.get("CustomLeftSlope", 0.0) or 0.0),
        right_slope_mode=normalize_slope_mode(obj.get("RightSlopeMode", "Flat")),
        custom_right_slope=float(obj.get("CustomRightSlope", 0.0) or 0.0),
    )


def parse_cc4_text(text: str, source_path: Optional[str] = None) -> Profile:
    data = json.loads(text.lstrip("\ufeff"))
    if not isinstance(data, dict):
        raise ValueError("invalid .cc4 profile: root is not an object")
    name = str(data.get("Name") or (Path(source_path).stem if source_path else "Custom Curve profile"))
    x_curve = parse_cc4_curve(data.get("XCurve") or {})
    y_curve = parse_cc4_curve(data["YCurve"]) if data.get("YCurve") else None

    dimension_points: list[float] = []
    dimension_mode = "Norm"
    dimension_shape = 0.0
    dimension_weights: list[float] = []
    dim = data.get("Dimension")
    if isinstance(dim, dict):
        dimension_points = [float(x) for x in (dim.get("Points") or [])]
        dimension_mode = str(dim.get("Mode", "Norm") or "Norm")
        dimension_shape = float(dim.get("Shape", 0.0) or 0.0)
        dimension_weights = [
            float(w) for w in (dim.get("Weights") or []) if w is not None
        ]

    bias_curve = None
    bias_curve_data = data.get("BiasCurve")
    if isinstance(bias_curve_data, dict) and bias_curve_data.get("Points"):
        bias_curve = parse_cc4_curve(bias_curve_data)

    dimension_target = (
        "" if data.get("DimensionTarget") is None else str(data.get("DimensionTarget"))
    )
    bias_mode = float(data.get("BiasMode", 0.0) or 0.0)
    return Profile(
        name=name,
        description=data.get("Description"),
        source_path=source_path,
        source_kind="cc4",
        x_curve=x_curve,
        y_curve=y_curve,
        use_mouse_dpi=bool(data.get("UseMouseDpi", False)),
        use_fixed_timing=bool(data.get("UseFixedTiming", False)),
        input_speed_metric=str(data.get("InputSpeedMetric", "Euclidean") or "Euclidean"),
        bias_mode=bias_mode,
        bias_enabled=abs(bias_mode) > 0.0,
        bias_curve=bias_curve,
        hand_accel_scale=float(data.get("HandAccelScale", 0.0) or 0.0),
        hand_accel_limit=float(data.get("HandAccelLimit", 2.0) or 0.0),
        hand_accel_scale_on=str(data.get("HandAccelScaleOn", "Acceleration") or "Acceleration"),
        hand_accel_target=str(data.get("HandAccelTarget", "Velocity") or "Velocity"),
        hand_accel_detection_smoothing=str(
            data.get("HandAccelDetectionSmoothing", "Normal") or "Normal"
        ),
        smooth_hand=HV_SMOOTH_HAND_NORMAL,
        input_smoothing_ms=float(data.get("InputSmoothingTimeMs", 0.0) or 0.0),
        output_smoothing_ms=float(data.get("OutputSmoothingTimeMs", 0.0) or 0.0),
        rotation_h=float(data.get("RotationHorizontal", 0.0) or 0.0),
        rotation_v=float(data.get("RotationVertical", 0.0) or 0.0),
        angle_snap_h=float(data.get("AngleSnappingHorizontal", 0.0) or 0.0),
        angle_snap_v=float(data.get("AngleSnappingVertical", 0.0) or 0.0),
        normalize_output=bool(data.get("NormalizeOutput", False)),
        invert_h=bool(data.get("InvertHorizontal", False)),
        invert_v=bool(data.get("InvertVertical", False)),
        dimension_points=dimension_points,
        dimension_mode=dimension_mode,
        dimension_shape=dimension_shape,
        dimension_weights=dimension_weights,
        dimension_target=dimension_target,
    )


def _legacy_curve_from_rows(
    x_row: str,
    y_row: str,
    flag_row: Optional[str],
    *,
    axis_name: str,
    y_multiplier: float,
    right_slope: float,
) -> tuple[CurveSpec, int, int]:
    try:
        xs = [float(tok) for tok in x_row.split()]
        ys = [float(tok) for tok in y_row.split()]
    except ValueError as exc:
        raise ValueError(f"non-numeric value in {axis_name} .ccurve row") from exc
    if len(xs) != len(ys):
        raise ValueError(f"X/Y value counts don't match ({axis_name})")
    n = len(xs)
    if n < 2:
        raise ValueError(f"At least 2 points required ({axis_name})")
    flag_tokens = flag_row.split() if flag_row else []
    flags: list[bool] = []
    for i in range(n):
        if i < len(flag_tokens):
            try:
                flags.append(float(flag_tokens[i]) == 1.0)
            except ValueError:
                flags.append(flag_tokens[i].strip().lower() in ("true", "e"))
        else:
            flags.append(False)

    # Observed Custom Curve 4 importer behaviour: a trailing point in a curve
    # with >=3 points defines the right endpoint slope only and is not kept as
    # a B-spline control point. A 2-point curve keeps both points.
    kept_indices = list(range(2 if n == 2 else n - 1))
    points = [
        ControlPoint(x=xs[i], y=ys[i] * y_multiplier, weight=0.5, edge=flags[i])
        for i in kept_indices
    ]
    return (
        CurveSpec(
            points=points,
            left_slope_mode="Flat",
            custom_left_slope=0.0,
            right_slope_mode="Custom",
            custom_right_slope=right_slope,
        ),
        n,
        len(points),
    )


def _legacy_right_slope(xs: list[float], ys: list[float]) -> float:
    dx = xs[-1] - xs[-2]
    dy = ys[-1] - ys[-2]
    if dx == 0.0:
        if dy == 0.0:
            return float("nan")
        return 1.0 if dy > 0.0 else -1.0
    # Observed Custom Curve 4 legacy importer clamps the trailing right slope
    # to [-1, 1] (e.g. a slope of 2 becomes 1.0).
    slope = dy / dx
    if slope > 1.0:
        return 1.0
    if slope < -1.0:
        return -1.0
    return slope


def parse_ccurve_text(text: str, source_path: Optional[str] = None) -> Profile:
    cleaned = text.lstrip("\ufeff").replace("\r\n", "\n").replace("\r", "\n")
    lines = cleaned.split("\n")
    while lines and not lines[-1].strip():
        lines.pop()
    if len(lines) < 6:
        raise ValueError(f"invalid .ccurve format: expected at least 6 rows, got {len(lines)}")
    rows = [lines[i] for i in range(6)]
    settings_lines = lines[6:]

    h_tokens = rows[0].split()
    v_tokens = rows[3].split()
    if len(h_tokens) < 2:
        raise ValueError("At least 2 points required (Horizontal)")
    if len(v_tokens) < 2:
        raise ValueError("At least 2 points required (Vertical)")
    try:
        h_x = [float(t) for t in h_tokens]
        h_y = [float(t) for t in rows[1].split()]
        v_x = [float(t) for t in v_tokens]
        v_y = [float(t) for t in rows[4].split()]
    except ValueError as exc:
        raise ValueError("non-numeric value in .ccurve curve rows") from exc
    if len(h_x) != len(h_y):
        raise ValueError("X/Y value counts don't match (Horizontal)")
    if len(v_x) != len(v_y):
        raise ValueError("X/Y value counts don't match (Vertical)")

    ratio = 1.0
    rotation = 0.0
    legacy_bias = 0.0
    metric = "Euclidean"
    use_fixed_timing = False
    if settings_lines:
        first = settings_lines[0].split()
        if len(first) >= 1:
            try:
                ratio = float(first[0])
            except ValueError:
                ratio = 1.0
        if len(first) >= 2:
            try:
                rotation = float(first[1])
            except ValueError:
                rotation = 0.0
        if len(first) >= 3:
            try:
                if float(first[2]) == 1.0:
                    legacy_bias = 100.0
            except ValueError:
                pass
    if len(settings_lines) >= 2:
        second = settings_lines[1].split()
        if second:
            try:
                metric = "Independent" if float(second[0]) == 0.0 else "Euclidean"
            except ValueError:
                metric = "Euclidean"
        if len(second) >= 2 and metric == "Independent":
            try:
                legacy_bias = max(legacy_bias, float(second[1]) * 100.0)
            except ValueError:
                pass
    if len(settings_lines) >= 3:
        third = settings_lines[2].split()
        if third:
            try:
                use_fixed_timing = float(third[0]) == 1.0
            except ValueError:
                pass

    # The importer computes each axis's trailing right slope from that axis's
    # own last two input points (clamped to [-1, 1]).
    h_right_slope = _legacy_right_slope(h_x, h_y)
    v_right_slope = _legacy_right_slope(v_x, v_y)
    h_curve, h_orig, h_kept = _legacy_curve_from_rows(
        rows[0],
        rows[1],
        rows[2],
        axis_name="Horizontal",
        y_multiplier=1.0,
        right_slope=h_right_slope,
    )
    v_curve, _, v_kept = _legacy_curve_from_rows(
        rows[3],
        rows[4],
        rows[5],
        axis_name="Vertical",
        y_multiplier=ratio,
        right_slope=v_right_slope,
    )
    if curve_scale_factor(h_curve, v_curve) == 1.0:
        y_curve = None
    else:
        y_curve = v_curve

    name = Path(source_path).stem if source_path else "Legacy Custom Curve profile"
    description = f"Imported from {Path(source_path).name}" if source_path else None
    notes = [
        "legacy .ccurve converted using the Custom Curve 4 importer mapping: "
        "Weight=0.5, corner flag -> Edge, LeftSlope=Flat, RightSlope=Custom"
    ]
    if h_orig >= 3:
        notes.append(
            f"legacy importer keeps {h_kept} of {h_orig} points per axis and uses "
            "the trailing segment slope for right-side extrapolation"
        )
    return Profile(
        name=name,
        description=description,
        source_path=source_path,
        source_kind="ccurve",
        x_curve=h_curve,
        y_curve=y_curve,
        use_mouse_dpi=False,
        use_fixed_timing=use_fixed_timing,
        input_speed_metric=metric,
        bias_mode=legacy_bias,
        bias_enabled=legacy_bias != 0.0,
        rotation_h=rotation,
        rotation_v=rotation,
        legacy_ratio=ratio,
        legacy_settings_lines=settings_lines,
        legacy_original_points=h_orig,
        legacy_kept_points=h_kept,
        notes=notes,
    )


def curve_scale_factor(x_curve: CurveSpec, y_curve: CurveSpec) -> Optional[float]:
    """Return k if y_curve is exactly x_curve with all Y values scaled by k."""
    if x_curve.left_slope_mode != y_curve.left_slope_mode:
        return None
    if x_curve.right_slope_mode != y_curve.right_slope_mode:
        return None
    if len(x_curve.points) != len(y_curve.points):
        return None
    factor: Optional[float] = None
    for a, b in zip(x_curve.points, y_curve.points):
        if a.x != b.x or a.weight != b.weight or a.edge != b.edge:
            return None
        if abs(a.y) > 1e-15:
            k = b.y / a.y
            if factor is None:
                factor = k
            elif not math.isclose(k, factor, rel_tol=1e-12, abs_tol=1e-15):
                return None
        elif abs(b.y) > 1e-15:
            return None
    if factor is None:
        factor = 1.0
    if x_curve.left_slope_mode == "Custom":
        if not math.isclose(
            y_curve.custom_left_slope,
            factor * x_curve.custom_left_slope,
            rel_tol=1e-12,
            abs_tol=1e-15,
        ):
            return None
    if x_curve.right_slope_mode == "Custom":
        if not math.isclose(
            y_curve.custom_right_slope,
            factor * x_curve.custom_right_slope,
            rel_tol=1e-12,
            abs_tol=1e-15,
        ):
            return None
    return factor


def profile_yx_ratio(profile: Profile) -> tuple[Optional[float], Optional[str]]:
    """Return (yx_ratio, error) for representing Y relative to X."""
    if profile.y_curve is None:
        return 1.0, None
    factor = curve_scale_factor(profile.x_curve, profile.y_curve)
    if factor is None:
        return None, "separate horizontal/vertical curve shapes (needs two curves)"
    if not math.isfinite(factor):
        return None, "non-finite vertical/horizontal curve scale"
    if not (0.01 <= factor <= 16.0):
        return None, f"vertical/horizontal curve scale {factor:g} outside driver yx-ratio range [0.01, 16]"
    return factor, None


def _smoothing_coefficient(ms: float) -> float:
    if ms is None or ms == 0.0:
        return 0.0
    if ms < 0.0 or not math.isfinite(ms):
        raise ValueError(f"invalid smoothing time: {ms!r}")
    return -math.log(2.0) / ms


def _hand_mode_target(profile: Profile) -> tuple[int, int]:
    scale = profile.hand_accel_scale
    mode = (
        0
        if profile.hand_accel_scale_on.strip().lower().startswith("decel")
        else 1
    )
    if scale == 0.0:
        return mode, 0
    target_text = profile.hand_accel_target.strip().lower()
    if target_text == "velocity":
        target = 1
    elif target_text == "sensitivity":
        target = 2
    else:
        target = 0
    return mode, target


def _dimension_target_code(profile: Profile) -> int:
    text = profile.dimension_target.strip().lower()
    if text == "velocity":
        return 1
    if text == "sensitivity":
        return 2
    return 0


def _dimension_matches_preset12(profile: Profile) -> bool:
    if profile.dimension_mode.strip().lower() not in ("norm", "0"):
        return False
    if abs(profile.dimension_shape - 0.5) > 1e-12:
        return False
    if any(abs(w) > 1e-12 for w in profile.dimension_weights):
        return False
    if len(profile.dimension_points) != len(_DIM_PRESET12_POINTS):
        return False
    return all(
        math.isclose(a, b, rel_tol=0.0, abs_tol=1e-9)
        for a, b in zip(profile.dimension_points, _DIM_PRESET12_POINTS)
    )


def bias_table_for_profile(profile: Profile) -> list[float]:
    if not profile.bias_enabled:
        return []
    if profile.bias_curve is not None:
        model = CurveModel(profile.bias_curve)
        raw = [model.get_y_raw(i / 127.0 * 90.0) for i in range(128)]
    else:
        raw = [i / 127.0 for i in range(128)]
    values: list[float] = []
    for value in raw:
        if not math.isfinite(value):
            raise ValueError("BiasCurve evaluated to a non-finite value")
        values.append(min(max(value, 0.0), 1.0))
    return values


def dimension_table_for_profile(profile: Profile) -> list[float]:
    code = _dimension_target_code(profile)
    if code == 0:
        return []
    if not _dimension_matches_preset12(profile):
        raise ValueError(
            "Dimension shape/target modifies output and this Dimension "
            "configuration is not the recovered Preset 12 table"
        )
    return list(_DIM_PRESET12_TABLE)


def profile_feature_config(profile: Profile) -> dict:
    bias_mode = 0.0
    if profile.bias_enabled and profile.bias_mode != 0.0:
        bias_mode = min(max(profile.bias_mode / 100.0, 0.0), 1.0)
    hand_mode, hand_target = _hand_mode_target(profile)
    if hand_target == 0:
        hand_scale = 0.0
    else:
        hand_scale = float(profile.hand_accel_scale)
    dim_target = _dimension_target_code(profile)
    return {
        "bias_mode": bias_mode,
        "bias_table": bias_table_for_profile(profile) if bias_mode != 0.0 else [],
        "in_smooth": _smoothing_coefficient(profile.input_smoothing_ms),
        "out_smooth": _smoothing_coefficient(profile.output_smoothing_ms),
        "smooth_hand": float(profile.smooth_hand),
        "hand_axl_scale": hand_scale,
        "hand_axl_cap": float(profile.hand_accel_limit),
        "hand_axl_mode": int(hand_mode),
        "hand_axl_target": int(hand_target),
        "dimension_target": int(dim_target),
        "dimension_table": dimension_table_for_profile(profile) if dim_target else [],
    }


def profile_needs_hv_features(profile: Profile) -> bool:
    if profile.bias_enabled and abs(profile.bias_mode) > 0.0:
        return True
    if abs(profile.hand_accel_scale) > 0.0:
        return True
    if abs(profile.input_smoothing_ms) > 0.0:
        return True
    if abs(profile.output_smoothing_ms) > 0.0:
        return True
    if _dimension_target_code(profile) != 0:
        return True
    return False


def profile_unsupported_reasons(profile: Profile) -> list[str]:
    reasons: list[str] = []
    if profile.input_speed_metric not in ("Euclidean", "Independent"):
        reasons.append(f"InputSpeedMetric={profile.input_speed_metric} is not supported")
    if profile.bias_enabled and abs(profile.bias_mode) > 0.0:
        if profile.bias_curve is not None:
            try:
                bias_table_for_profile(profile)
            except ValueError as exc:
                reasons.append(str(exc))
    hand_mode, hand_target = _hand_mode_target(profile)
    if abs(profile.hand_accel_scale) > 0.0:
        if hand_target == 0:
            reasons.append(
                f"HandAccelTarget={profile.hand_accel_target} is not recognized"
            )
        if profile.hand_accel_scale_on.strip().lower() not in (
            "acceleration",
            "deceleration",
        ):
            reasons.append(
                f"HandAccelScaleOn={profile.hand_accel_scale_on} is not recognized"
            )
        if profile.hand_accel_detection_smoothing.strip().lower() != "normal":
            reasons.append(
                "HandAccelDetectionSmoothing="
                f"{profile.hand_accel_detection_smoothing} is not supported"
            )
        if profile.hand_accel_scale < -1.0:
            reasons.append(
                f"HandAccelScale={profile.hand_accel_scale:g} uses a different "
                "hand-detector smoothing than the recovered default"
            )
    for label, ms in (
        ("InputSmoothingTimeMs", profile.input_smoothing_ms),
        ("OutputSmoothingTimeMs", profile.output_smoothing_ms),
    ):
        if ms < 0.0 or not math.isfinite(ms):
            reasons.append(f"{label}={ms:g} is invalid")
    if abs(profile.rotation_h) > 0.0 or abs(profile.rotation_v) > 0.0:
        reasons.append("profile rotation is nonzero")
    if abs(profile.angle_snap_h) > 0.0 or abs(profile.angle_snap_v) > 0.0:
        reasons.append("angle snapping is nonzero")
    if profile.normalize_output:
        reasons.append("NormalizeOutput=true")
    if profile.invert_h or profile.invert_v:
        reasons.append("axis inversion enabled")
    dim_target_text = profile.dimension_target.strip().lower()
    dim_code = _dimension_target_code(profile)
    if dim_target_text not in ("", "none", "velocity", "sensitivity"):
        reasons.append(f"DimensionTarget={profile.dimension_target} is not supported")
    elif dim_code != 0 and not _dimension_matches_preset12(profile):
        reasons.append(
            "Dimension shape/target modifies output and this Dimension "
            "configuration is not the recovered Preset 12 table"
        )
    if math.isnan(profile.x_curve.custom_left_slope) or math.isnan(profile.x_curve.custom_right_slope):
        reasons.append("curve slope is undefined (NaN)")
    if profile.y_curve is not None and (
        math.isnan(profile.y_curve.custom_left_slope)
        or math.isnan(profile.y_curve.custom_right_slope)
    ):
        reasons.append("vertical curve slope is undefined (NaN)")
    return reasons

def profile_lut_mode(profile: Profile) -> tuple[Optional[int], list[str], float, str]:
    """Choose mode 5 (single LUT) or mode 6 (H/V LUTs).

    Returns (mode, unsupported_reasons, yx_ratio_for_mode5, metric_name).
    """
    reasons = profile_unsupported_reasons(profile)
    metric = "independent" if profile.input_speed_metric == "Independent" else "euclidean"
    if reasons:
        return None, reasons, 1.0, metric
    if profile_needs_hv_features(profile):
        return 6, [], 1.0, metric
    if profile.y_curve is not None:
        factor = curve_scale_factor(profile.x_curve, profile.y_curve)
        if metric == "euclidean" and factor is not None and 0.01 <= factor <= 16.0:
            return 5, [], factor, metric
        return 6, [], 1.0, metric
    if metric == "euclidean":
        return 5, [], 1.0, metric
    return 6, [], 1.0, metric


def profile_notes(profile: Profile) -> list[str]:
    notes = list(profile.notes)
    if profile.use_fixed_timing:
        notes.append(
            "UseFixedTiming=true: Custom Curve treats time as a fixed polling interval; "
            "maccel uses measured report timing (keep the device at 1000 Hz for official "
            "Windows EPP / Power Curve matching)"
        )
    if profile.use_mouse_dpi:
        notes.append("UseMouseDpi=true: curve X is inches/s == maccel normalized speed (counts/ms @ 1000 DPI)")
    else:
        notes.append(
            "UseMouseDpi=false: curve X is counts/ms; LUT X = curve X * 1000 / input-dpi"
        )
    mode, reasons, ratio, metric = profile_lut_mode(profile)
    if mode == 6:
        notes.append(
            f"Mode 6 H/V LUT: SPEED_METRIC={metric}; horizontal curve from XCurve, "
            "vertical curve from YCurve (or same as X when YCurve is absent)"
        )
        if profile_needs_hv_features(profile):
            notes.append(
                "Mode 6 Custom Curve stages: "
                f"bias={profile.bias_mode:g}, input_smooth={profile.input_smoothing_ms:g}ms, "
                f"output_smooth={profile.output_smoothing_ms:g}ms, "
                f"hand_accel={profile.hand_accel_scale:g}, "
                f"dimension_target={profile.dimension_target or 'off'}"
            )
    elif mode == 5 and abs(ratio - 1.0) > 1e-15:
        notes.append(f"Y curve is X curve scaled by {ratio:g}; apply driver yx-ratio={ratio:g}")
    return notes


# ---------------------------------------------------------------------------
# Official preset manifest lookup
# ---------------------------------------------------------------------------

def load_manifest() -> list[dict]:
    with open(MANIFEST_PATH, "r", encoding="utf-8") as fh:
        return json.load(fh)


def resolve_preset(arg: str) -> tuple[Path, Optional[dict]]:
    candidate = Path(arg)
    if candidate.exists():
        return candidate, None
    manifest = load_manifest()
    low = arg.strip().lower()
    matches = []
    for entry in manifest:
        slug = entry["slug"]
        suffix = slug.split("-", 1)[1]
        if low in (str(entry["id"]), f"{entry['id']:02d}", slug, suffix):
            matches.append(entry)
    if len(matches) == 1:
        return OFFICIAL_DIR / matches[0]["file"], matches[0]
    if not matches:
        for entry in manifest:
            if low in entry["name"].lower():
                matches.append(entry)
    if len(matches) == 1:
        return OFFICIAL_DIR / matches[0]["file"], matches[0]
    if not matches:
        raise ValueError(
            f"unknown preset or file: {arg!r} (use `list` or pass a .cc4/.ccurve path)"
        )
    raise ValueError(
        f"ambiguous preset {arg!r}: matches {', '.join(m['slug'] for m in matches)}"
    )


def load_profile(arg: str) -> tuple[Profile, Optional[dict]]:
    path, entry = resolve_preset(arg)
    text = path.read_text(encoding="utf-8-sig")
    suffix = path.suffix.lower()
    if suffix == ".cc4" or (suffix != ".ccurve" and text.lstrip().startswith("{")):
        profile = parse_cc4_text(text, str(path))
    elif suffix == ".ccurve" or not text.lstrip().startswith("{"):
        profile = parse_ccurve_text(text, str(path))
    else:
        raise ValueError(f"unsupported profile file: {path}")
    if entry:
        profile.preset_id = entry.get("id")
        profile.preset_slug = entry.get("slug")
        if entry.get("asset_path"):
            profile.source_path = str(path)
    return profile, entry


# ---------------------------------------------------------------------------
# Mode 5 target construction and LUT generation
# ---------------------------------------------------------------------------

def build_target_breakpoints_for_curve(
    curve_spec: CurveSpec, use_mouse_dpi: bool, dpi: float
) -> tuple[list[tuple[float, float]], CurveModel]:
    """Build the exact clamped target as breakpoints in LUT-X space."""
    model = CurveModel(curve_spec)
    if math.isnan(model.left_slope) or math.isnan(model.right_slope):
        raise ValueError("curve endpoint slope is NaN (undefined trailing segment)")
    sx = model.sample_x
    for i in range(1, len(sx)):
        if sx[i] < sx[i - 1] - 1e-12:
            raise ValueError("curve sample X is non-monotonic; cannot generate a LUT")
        if abs(sx[i] - sx[i - 1]) < 1e-15:
            raise ValueError(
                "curve has a vertical jump in its 512-sample representation; "
                "LUT cannot represent it with X spacing >= 0.0001"
            )
    if use_mouse_dpi:
        xs = 1.0
    else:
        if not math.isfinite(dpi) or dpi <= 0.0:
            raise ValueError(f"DPI must be a positive finite number, got {dpi!r}")
        xs = 1000.0 / dpi

    def raw_y_at_lut_x(xl: float) -> float:
        return model.get_y_raw(xl / xs)

    raw: list[tuple[float, float]] = [(0.0, raw_y_at_lut_x(0.0))]
    for sample_x, _ in model.samples:
        xl = sample_x * xs
        if 0.0 < xl < MACCEL_LUT_MAX_X:
            raw.append((xl, raw_y_at_lut_x(xl)))
    raw.append((MACCEL_LUT_MAX_X, raw_y_at_lut_x(MACCEL_LUT_MAX_X)))
    raw.sort(key=lambda p: p[0])
    if any(not math.isfinite(y) for _, y in raw):
        raise ValueError("curve evaluation produced a non-finite Y value")

    dedup: list[tuple[float, float]] = []
    for x, y in raw:
        if dedup and abs(x - dedup[-1][0]) < 1e-15:
            dedup[-1] = (x, raw_y_at_lut_x(x))
        elif not dedup or x > dedup[-1][0]:
            dedup.append((x, y))

    out: list[tuple[float, float]] = []
    for i, (x, y) in enumerate(dedup):
        out.append((x, min(max(y, MACCEL_LUT_MIN_Y), MACCEL_LUT_MAX_Y)))
        if i + 1 < len(dedup):
            x2, y2 = dedup[i + 1]
            if x2 > x and y2 != y:
                for bound in (MACCEL_LUT_MIN_Y, MACCEL_LUT_MAX_Y):
                    if (y < bound < y2) or (y2 < bound < y):
                        xc = x + (bound - y) * (x2 - x) / (y2 - y)
                        if x < xc < x2:
                            out.append((xc, bound))
    out.sort(key=lambda p: p[0])
    merged: list[tuple[float, float]] = []
    for x, y in out:
        if merged and abs(x - merged[-1][0]) < 1e-12:
            merged[-1] = (x, y)
        else:
            merged.append((x, y))
    return merged, model


def build_target_breakpoints(profile: Profile, dpi: float) -> tuple[list[tuple[float, float]], CurveModel]:
    return build_target_breakpoints_for_curve(profile.x_curve, profile.use_mouse_dpi, dpi)


def eval_bp(bp: list[tuple[float, float]], x: float) -> float:
    if x <= bp[0][0]:
        return bp[0][1]
    if x >= bp[-1][0]:
        return bp[-1][1]
    lo = 0
    hi = len(bp) - 1
    while hi - lo > 1:
        mid = (lo + hi) // 2
        if bp[mid][0] <= x:
            lo = mid
        else:
            hi = mid
    x0, y0 = bp[lo]
    x1, y1 = bp[hi]
    if x1 == x0:
        return y1
    return y0 + (y1 - y0) * (x - x0) / (x1 - x0)


def trim_constant_tails(bp: list[tuple[float, float]]) -> tuple[int, int]:
    n = len(bp)
    start = 0
    while start + 1 < n and abs(bp[start + 1][1] - bp[0][1]) < 1e-15:
        start += 1
    if start == n - 1:
        return 0, 0
    end = n - 1
    while end - 1 >= 0 and abs(bp[end - 1][1] - bp[-1][1]) < 1e-15:
        end -= 1
    return start, end


def _rdp_select_points(
    bp: list[tuple[float, float]], max_points: int
) -> list[tuple[float, float]]:
    si, ei = trim_constant_tails(bp)
    if si == ei:
        return [(bp[si][0], bp[si][1])]
    if max_points < 2:
        raise ValueError("at least 2 LUT points are required for a non-constant curve")
    x0, y0 = bp[si]
    x1, y1 = bp[ei]
    chosen: list[tuple[float, float]] = [(x0, y0), (x1, y1)]
    bxs = [p[0] for p in bp]
    heap: list[tuple[float, float, float, float, float, float]] = []

    def seg_error(xa: float, ya: float, xb: float, yb: float) -> tuple[float, Optional[float]]:
        if xb <= xa:
            return 0.0, None
        lo = bisect.bisect_right(bxs, xa)
        hi = bisect.bisect_left(bxs, xb)
        slope = (yb - ya) / (xb - xa)
        best_err = -1.0
        best_x: Optional[float] = None
        for i in range(lo, hi):
            x, y = bp[i]
            err = abs(y - (ya + slope * (x - xa)))
            if err > best_err:
                best_err = err
                best_x = x
        return best_err, best_x

    def push(xa: float, ya: float, xb: float, yb: float) -> None:
        if xb - xa < 2.0 * SAFE_LUT_X_STEP:
            return
        err, xm = seg_error(xa, ya, xb, yb)
        if xm is not None and err > LUT_ERROR_TOLERANCE:
            heapq.heappush(heap, (-err, xa, ya, xb, yb, xm))

    push(x0, y0, x1, y1)
    while len(chosen) < max_points and heap:
        _, xa, ya, xb, yb, xm = heapq.heappop(heap)
        legal_lo = xa + SAFE_LUT_X_STEP
        legal_hi = xb - SAFE_LUT_X_STEP
        if legal_lo > legal_hi:
            continue
        xv = min(max(xm, legal_lo), legal_hi)
        if any(abs(xv - cx) < 1e-15 for cx, _ in chosen):
            continue
        yv = eval_bp(bp, xv)
        idx = bisect.bisect_left(chosen, (xv, yv))
        chosen.insert(idx, (xv, yv))
        push(xa, ya, xv, yv)
        push(xv, yv, xb, yb)
    return chosen


def _segment_constraints(
    xs: list[float], bp: list[tuple[float, float]]
) -> list[list[tuple[float, float]]]:
    bxs = [p[0] for p in bp]
    segs = []
    for i in range(len(xs) - 1):
        xa, xb = xs[i], xs[i + 1]
        cons = [(0.0, eval_bp(bp, xa)), (1.0, eval_bp(bp, xb))]
        lo = bisect.bisect_right(bxs, xa)
        hi = bisect.bisect_left(bxs, xb)
        for k in range(lo, hi):
            x, y = bp[k]
            cons.append(((x - xa) / (xb - xa), y))
        segs.append(cons)
    return segs


def _seg_err_constraints(cons: list[tuple[float, float]], yl: float, yr: float) -> float:
    best = 0.0
    for t, target in cons:
        err = abs(yl + (yr - yl) * t - target)
        if err > best:
            best = err
    return best


def _optimize_y_values(
    points: list[tuple[float, float]], bp: list[tuple[float, float]]
) -> list[tuple[float, float]]:
    n = len(points)
    if n <= 1:
        return points
    xs = [p[0] for p in points]
    ys = [p[1] for p in points]
    segs = _segment_constraints(xs, bp)
    golden = (math.sqrt(5.0) - 1.0) / 2.0

    def seg_error(i: int, yl: float, yr: float) -> float:
        return _seg_err_constraints(segs[i], yl, yr)

    def objective(i: int, y: float) -> float:
        if i == 0:
            return seg_error(0, y, ys[1])
        if i == n - 1:
            return seg_error(n - 2, ys[n - 2], y)
        return max(seg_error(i - 1, ys[i - 1], y), seg_error(i, y, ys[i + 1]))

    for _ in range(20):
        old_max = max(seg_error(i, ys[i], ys[i + 1]) for i in range(n - 1))
        for i in range(n):
            lo, hi = MACCEL_LUT_MIN_Y, MACCEL_LUT_MAX_Y
            c = hi - golden * (hi - lo)
            d = lo + golden * (hi - lo)
            fc = objective(i, c)
            fd = objective(i, d)
            for _ in range(48):
                if fc < fd:
                    hi = d
                    d = c
                    fd = fc
                    c = hi - golden * (hi - lo)
                    fc = objective(i, c)
                else:
                    lo = c
                    c = d
                    fc = fd
                    d = lo + golden * (hi - lo)
                    fd = objective(i, d)
            yopt = (lo + hi) / 2.0
            if objective(i, yopt) < objective(i, ys[i]) - 1e-15:
                ys[i] = yopt
        new_max = max(seg_error(i, ys[i], ys[i + 1]) for i in range(n - 1))
        if abs(old_max - new_max) < 1e-13:
            break
    return list(zip(xs, ys))


def _optimize_pairs(
    points: list[tuple[float, float]], bp: list[tuple[float, float]], rounds: int = 5
) -> list[tuple[float, float]]:
    n = len(points)
    if n <= 2:
        return points
    xs = [p[0] for p in points]
    ys = [p[1] for p in points]
    segs = _segment_constraints(xs, bp)
    golden = (math.sqrt(5.0) - 1.0) / 2.0

    def seg_error(i: int, yl: float, yr: float) -> float:
        return _seg_err_constraints(segs[i], yl, yr)

    def pair_obj(i: int, a: float, b: float) -> float:
        best = 0.0
        if i > 0:
            best = max(best, seg_error(i - 1, ys[i - 1], a))
        best = max(best, seg_error(i, a, b))
        if i + 1 < n - 1:
            best = max(best, seg_error(i + 1, b, ys[i + 2]))
        return best

    def best_b(i: int, a: float) -> tuple[float, float]:
        lo, hi = MACCEL_LUT_MIN_Y, MACCEL_LUT_MAX_Y
        c = hi - golden * (hi - lo)
        d = lo + golden * (hi - lo)
        fc = pair_obj(i, a, c)
        fd = pair_obj(i, a, d)
        for _ in range(36):
            if fc < fd:
                hi = d
                d = c
                fd = fc
                c = hi - golden * (hi - lo)
                fc = pair_obj(i, a, c)
            else:
                lo = c
                c = d
                fc = fd
                d = lo + golden * (hi - lo)
                fd = pair_obj(i, a, d)
        b = (lo + hi) / 2.0
        return b, pair_obj(i, a, b)

    for _ in range(rounds):
        errs = [seg_error(i, ys[i], ys[i + 1]) for i in range(n - 1)]
        i_worst = max(range(n - 1), key=lambda i: errs[i])
        improved = False
        for i in sorted({max(0, i_worst - 1), i_worst, min(n - 2, i_worst + 1)}):
            if i < 0 or i >= n - 1:
                continue
            cur = pair_obj(i, ys[i], ys[i + 1])
            lo, hi = MACCEL_LUT_MIN_Y, MACCEL_LUT_MAX_Y
            c = hi - golden * (hi - lo)
            d = lo + golden * (hi - lo)
            fc = best_b(i, c)[1]
            fd = best_b(i, d)[1]
            for _ in range(36):
                if fc < fd:
                    hi = d
                    d = c
                    fd = fc
                    c = hi - golden * (hi - lo)
                    fc = best_b(i, c)[1]
                else:
                    lo = c
                    c = d
                    fc = fd
                    d = lo + golden * (hi - lo)
                    fd = best_b(i, d)[1]
            a = (lo + hi) / 2.0
            b, val = best_b(i, a)
            if val < cur - 1e-15:
                ys[i] = a
                ys[i + 1] = b
                improved = True
        if not improved:
            break
    return list(zip(xs, ys))


@dataclass
class LutResult:
    profile_name: str
    dpi: float
    use_mouse_dpi: bool
    xscale: float
    yx_ratio: float
    points: list[dict]
    prepared: list[tuple[int, int]]
    slopes: list[int]
    max_error: float
    max_error_x: float
    target_bp: list[tuple[float, float]]
    notes: list[str]
    unsupported_reasons: list[str]
    partial: bool = False


def _driver_max_error_for_curve(
    curve_spec: CurveSpec,
    use_mouse_dpi: bool,
    dpi: float,
    target_bp: list[tuple[float, float]],
    prepared: list[tuple[int, int]],
    slopes: list[int],
) -> tuple[float, float]:
    xs = set()
    for x, _ in target_bp:
        if 0.0 <= x <= MACCEL_LUT_MAX_X:
            xs.add(x)
    for rx, _ in prepared:
        x = rx / float(FIXEDPT_ONE)
        if 0.0 <= x <= MACCEL_LUT_MAX_X:
            xs.add(x)
    # Include a few samples inside every LUT segment to catch any fixed-point
    # interpolation rounding beyond the ideal piecewise-linear error.
    for i in range(len(prepared) - 1):
        x0 = prepared[i][0] / float(FIXEDPT_ONE)
        x1 = prepared[i + 1][0] / float(FIXEDPT_ONE)
        for frac in (0.25, 0.5, 0.75):
            xs.add(x0 + (x1 - x0) * frac)
    model = CurveModel(curve_spec)
    xscale = 1.0 if use_mouse_dpi else 1000.0 / dpi

    def target(x: float) -> float:
        y = model.get_y_raw(x / xscale)
        return min(max(y, MACCEL_LUT_MIN_Y), MACCEL_LUT_MAX_Y)

    best = (0.0, 0.0)
    for x in xs:
        if not math.isfinite(x) or not (0.0 <= x <= MACCEL_LUT_MAX_X):
            continue
        yt = target(x)
        ideal = driver_eval_ideal_float(prepared, slopes, x)
        fixed = driver_eval_float(prepared, slopes, x)
        err = max(abs(yt - ideal), abs(yt - fixed))
        if err > best[0]:
            best = (err, x)
    return best


def _driver_max_error(
    profile: Profile,
    dpi: float,
    target_bp: list[tuple[float, float]],
    prepared: list[tuple[int, int]],
    slopes: list[int],
) -> tuple[float, float]:
    return _driver_max_error_for_curve(
        profile.x_curve, profile.use_mouse_dpi, dpi, target_bp, prepared, slopes
    )


def generate_curve_lut(
    curve_spec: CurveSpec,
    *,
    use_mouse_dpi: bool,
    dpi: float,
    max_points: int,
    profile_name: str,
    yx_ratio: float = 1.0,
    notes: Optional[list[str]] = None,
    unsupported_reasons: Optional[list[str]] = None,
) -> LutResult:
    if max_points < 1 or max_points > MACCEL_LUT_MAX_POINTS:
        raise ValueError(f"max_points must be in 1..{MACCEL_LUT_MAX_POINTS}")
    bp, _ = build_target_breakpoints_for_curve(curve_spec, use_mouse_dpi, dpi)
    selected = _rdp_select_points(bp, max_points)
    if len(selected) > 1:
        selected = _optimize_y_values(selected, bp)
        selected = _optimize_pairs(selected, bp)
    quantized = quantize_lut_points(selected)
    prepared, slopes = driver_prepare([(p["x_raw"], p["y_raw"]) for p in quantized])
    max_error, max_error_x = _driver_max_error_for_curve(
        curve_spec, use_mouse_dpi, dpi, bp, prepared, slopes
    )
    return LutResult(
        profile_name=profile_name,
        dpi=float(dpi),
        use_mouse_dpi=use_mouse_dpi,
        xscale=1.0 if use_mouse_dpi else 1000.0 / float(dpi),
        yx_ratio=yx_ratio,
        points=quantized,
        prepared=prepared,
        slopes=slopes,
        max_error=max_error,
        max_error_x=max_error_x,
        target_bp=bp,
        notes=list(notes or []),
        unsupported_reasons=list(unsupported_reasons or []),
        partial=bool(unsupported_reasons),
    )


def generate_lut(
    profile: Profile,
    *,
    dpi: float = DEFAULT_DPI,
    max_points: int = MACCEL_LUT_MAX_POINTS,
    allow_unsupported: bool = False,
) -> LutResult:
    reasons = profile_unsupported_reasons(profile)
    if reasons and not allow_unsupported:
        raise ValueError(
            "profile is not a velocity-only curve usable as a mode-5 LUT: "
            + "; ".join(reasons)
            + " (use --allow-unsupported to generate the static X curve anyway)"
        )
    ratio, _ = profile_yx_ratio(profile)
    yx_ratio = ratio if ratio is not None else 1.0
    return generate_curve_lut(
        profile.x_curve,
        use_mouse_dpi=profile.use_mouse_dpi,
        dpi=dpi,
        max_points=max_points,
        profile_name=profile.name,
        yx_ratio=yx_ratio,
        notes=profile_notes(profile),
        unsupported_reasons=reasons,
    )


@dataclass
class HvLutResult:
    profile_name: str
    dpi: float
    use_mouse_dpi: bool
    xscale: float
    metric: str
    horizontal: LutResult
    vertical: LutResult
    yx_ratio: float
    max_error: float
    max_error_x: float
    notes: list[str]
    unsupported_reasons: list[str]
    partial: bool = False
    bias_mode: float = 0.0
    bias_table: list[float] = field(default_factory=list)
    in_smooth: float = 0.0
    out_smooth: float = 0.0
    smooth_hand: float = HV_SMOOTH_HAND_NORMAL
    hand_axl_scale: float = 0.0
    hand_axl_cap: float = 2.0
    hand_axl_mode: int = 0
    hand_axl_target: int = 0
    dimension_target: int = 0
    dimension_table: list[float] = field(default_factory=list)


def generate_hv_lut(
    profile: Profile,
    *,
    dpi: float = DEFAULT_DPI,
    max_points: int = MACCEL_LUT_MAX_POINTS,
    allow_unsupported: bool = False,
) -> HvLutResult:
    reasons = profile_unsupported_reasons(profile)
    if reasons and not allow_unsupported:
        raise ValueError(
            "profile is not usable as a mode-6 H/V LUT: "
            + "; ".join(reasons)
            + " (use --allow-unsupported to generate the static curves anyway)"
        )
    metric = "independent" if profile.input_speed_metric == "Independent" else "euclidean"
    notes = profile_notes(profile)
    horizontal = generate_curve_lut(
        profile.x_curve,
        use_mouse_dpi=profile.use_mouse_dpi,
        dpi=dpi,
        max_points=max_points,
        profile_name=profile.name,
        yx_ratio=1.0,
        notes=notes,
        unsupported_reasons=reasons,
    )
    if profile.y_curve is None:
        vertical = horizontal
    else:
        vertical = generate_curve_lut(
            profile.y_curve,
            use_mouse_dpi=profile.use_mouse_dpi,
            dpi=dpi,
            max_points=max_points,
            profile_name=profile.name,
            yx_ratio=1.0,
            notes=notes,
            unsupported_reasons=reasons,
        )
    if horizontal.max_error >= vertical.max_error:
        max_error, max_error_x = horizontal.max_error, horizontal.max_error_x
    else:
        max_error, max_error_x = vertical.max_error, vertical.max_error_x
    features = profile_feature_config(profile)
    return HvLutResult(
        profile_name=profile.name,
        dpi=float(dpi),
        use_mouse_dpi=profile.use_mouse_dpi,
        xscale=1.0 if profile.use_mouse_dpi else 1000.0 / float(dpi),
        metric=metric,
        horizontal=horizontal,
        vertical=vertical,
        yx_ratio=1.0,
        max_error=max_error,
        max_error_x=max_error_x,
        notes=notes,
        unsupported_reasons=reasons,
        partial=bool(reasons),
        bias_mode=features["bias_mode"],
        bias_table=features["bias_table"],
        in_smooth=features["in_smooth"],
        out_smooth=features["out_smooth"],
        smooth_hand=features["smooth_hand"],
        hand_axl_scale=features["hand_axl_scale"],
        hand_axl_cap=features["hand_axl_cap"],
        hand_axl_mode=features["hand_axl_mode"],
        hand_axl_target=features["hand_axl_target"],
        dimension_target=features["dimension_target"],
        dimension_table=features["dimension_table"],
    )


def generate_profile_lut(
    profile: Profile,
    *,
    dpi: float = DEFAULT_DPI,
    max_points: int = MACCEL_LUT_MAX_POINTS,
    allow_unsupported: bool = False,
):
    mode, reasons, _ratio, _metric = profile_lut_mode(profile)
    if mode == 6:
        return generate_hv_lut(
            profile, dpi=dpi, max_points=max_points, allow_unsupported=allow_unsupported
        )
    if reasons and not allow_unsupported:
        raise ValueError(
            "profile is not usable as a mode-5/6 LUT: "
            + "; ".join(reasons)
            + " (use --allow-unsupported to generate the static curves anyway)"
        )
    return generate_lut(
        profile, dpi=dpi, max_points=max_points, allow_unsupported=allow_unsupported
    )


# ---------------------------------------------------------------------------
# LUT output, parsing and SVG plot
# ---------------------------------------------------------------------------

def lut_text(
    profile: Profile,
    result: LutResult,
    *,
    source_label: Optional[str] = None,
    sha256: Optional[str] = None,
) -> str:
    x_text = ",".join(p["x_text"] for p in result.points)
    y_text = ",".join(p["y_text"] for p in result.points)
    lines = [
        f"# Custom Curve profile: {profile.name}",
    ]
    if source_label:
        lines.append(f"# Source: {source_label}" + (f" (sha256 {sha256})" if sha256 else ""))
    lines.append("# Generated by presets/maccel_curve.py (exact CC4/legacy curve evaluator)")
    if result.use_mouse_dpi:
        lines.append(
            "# UseMouseDpi=true: X is inches/s == maccel normalized speed (counts/ms @1000 DPI); DPI-independent"
        )
        lines.append(f"# DPI={result.dpi:g} (informational; not applied to X for this profile)")
    else:
        lines.append(
            f"# UseMouseDpi=false: X is counts/ms; LUT X = curve X * 1000/DPI; static table assumes DPI={result.dpi:g}"
        )
        lines.append(
            "# apply.sh/helper apply regenerates this table for the live input-dpi; regenerate manually if using another DPI"
        )
    lines.append(
        "# Effective raw sensitivity = LUT_Y when sens-mult = input-dpi/1000; "
        f"yx-ratio={result.yx_ratio:g}; points={len(result.points)}"
    )
    lines.append(
        f"# Max driver-LUT error on [0,{MACCEL_LUT_MAX_X:g}] at DPI={result.dpi:g}: "
        f"{result.max_error:.9g} at X={result.max_error_x:.9g}"
    )
    if result.partial:
        lines.append("# WARNING: generated with --allow-unsupported; ignored features: " + "; ".join(result.unsupported_reasons))
    if result.notes:
        for note in result.notes:
            lines.append(f"# Note: {note}")
    lines.append(f"X={x_text}")
    lines.append(f"Y={y_text}")
    return "\n".join(lines) + "\n"


def parse_lut_text(text: str) -> tuple[list[int], list[int]]:
    x_raw = None
    y_raw = None
    for line in text.splitlines():
        line = line.strip()
        if line.startswith("X="):
            x_raw = [min(max(v, 0), MACCEL_LUT_MAX_X_RAW) for v in parse_fpt_list(line[2:])]
        elif line.startswith("Y="):
            y_raw = [
                min(max(v, MACCEL_LUT_MIN_Y_RAW), MACCEL_LUT_MAX_Y_RAW)
                for v in parse_fpt_list(line[2:])
            ]
    if x_raw is None or y_raw is None:
        raise ValueError("LUT text missing X= or Y= line")
    if len(x_raw) != len(y_raw):
        raise ValueError("LUT X/Y line lengths differ")
    return x_raw, y_raw


def hv_lut_text(
    profile: Profile,
    result: HvLutResult,
    *,
    source_label: Optional[str] = None,
    sha256: Optional[str] = None,
) -> str:
    h = result.horizontal
    v = result.vertical
    lines = [
        f"# Custom Curve profile: {profile.name}",
        "# Mode: 6 (hv_lut) — separate horizontal/vertical LUTs",
        f"# SPEED_METRIC={result.metric}",
    ]
    if source_label:
        lines.append(f"# Source: {source_label}" + (f" (sha256 {sha256})" if sha256 else ""))
    lines.append("# Generated by presets/maccel_curve.py (exact CC4/legacy curve evaluator)")
    if result.use_mouse_dpi:
        lines.append(
            "# UseMouseDpi=true: X is inches/s == maccel normalized speed (counts/ms @1000 DPI); DPI-independent"
        )
        lines.append(f"# DPI={result.dpi:g} (informational; not applied to X for this profile)")
    else:
        lines.append(
            f"# UseMouseDpi=false: X is counts/ms; LUT X = curve X * 1000/DPI; static table assumes DPI={result.dpi:g}"
        )
    lines.append(
        f"# Horizontal curve: points={len(h.points)} max error={h.max_error:.9g} at X={h.max_error_x:.9g}"
    )
    lines.append(
        f"# Vertical curve:   points={len(v.points)} max error={v.max_error:.9g} at X={v.max_error_x:.9g}"
    )
    if result.partial:
        lines.append("# WARNING: generated with --allow-unsupported; ignored features: " + "; ".join(result.unsupported_reasons))
    for note in result.notes:
        lines.append(f"# Note: {note}")
    lines.append("X=" + ",".join(p["x_text"] for p in h.points))
    lines.append("Y=" + ",".join(p["y_text"] for p in h.points))
    lines.append("VX=" + ",".join(p["x_text"] for p in v.points))
    lines.append("VY=" + ",".join(p["y_text"] for p in v.points))
    lines.append(f"METRIC={result.metric}")
    lines.append(f"BIAS_MODE={format_decimal9(result.bias_mode)}")
    if result.bias_mode != 0.0 and result.bias_table:
        lines.append("BIAS_TABLE=" + ",".join(format_decimal9(x) for x in result.bias_table))
    lines.append(f"IN_SMOOTH={format_decimal9(result.in_smooth)}")
    lines.append(f"OUT_SMOOTH={format_decimal9(result.out_smooth)}")
    lines.append(f"SMOOTH_HAND={format_decimal9(result.smooth_hand)}")
    lines.append(f"HAND_AXL_SCALE={format_decimal9(result.hand_axl_scale)}")
    lines.append(f"HAND_AXL_CAP={format_decimal9(result.hand_axl_cap)}")
    lines.append(f"HAND_AXL_MODE={result.hand_axl_mode}")
    lines.append(f"HAND_AXL_TARGET={result.hand_axl_target}")
    lines.append(f"DIMENSION_TARGET={result.dimension_target}")
    if result.dimension_target != 0 and result.dimension_table:
        lines.append(
            "DIMENSION_TABLE="
            + ",".join(format_decimal9(x) for x in result.dimension_table)
        )
    return "\n".join(lines) + "\n"


def parse_hv_lut_text(text: str) -> dict:
    values = {}
    scalar_float_keys = {
        "BIAS_MODE": "bias_mode",
        "IN_SMOOTH": "in_smooth",
        "OUT_SMOOTH": "out_smooth",
        "SMOOTH_HAND": "smooth_hand",
        "HAND_AXL_SCALE": "hand_axl_scale",
        "HAND_AXL_CAP": "hand_axl_cap",
    }
    scalar_int_keys = {
        "HAND_AXL_MODE": "hand_axl_mode",
        "HAND_AXL_TARGET": "hand_axl_target",
        "DIMENSION_TARGET": "dimension_target",
    }
    for line in text.splitlines():
        line = line.strip()
        for key in ("X", "Y", "VX", "VY"):
            if line.startswith(key + "="):
                raw = parse_fpt_list(line[len(key) + 1 :])
                if key in ("X", "VX"):
                    raw = [min(max(v, 0), MACCEL_LUT_MAX_X_RAW) for v in raw]
                else:
                    raw = [
                        min(max(v, MACCEL_LUT_MIN_Y_RAW), MACCEL_LUT_MAX_Y_RAW)
                        for v in raw
                    ]
                values[key] = raw
        if line.startswith("METRIC="):
            values["metric"] = line.split("=", 1)[1].strip().lower()
        for file_key, out_key in scalar_float_keys.items():
            if line.startswith(file_key + "="):
                values[out_key] = parse_fpt_token(line.split("=", 1)[1])
        for file_key, out_key in scalar_int_keys.items():
            if line.startswith(file_key + "="):
                values[out_key] = int(line.split("=", 1)[1].strip())
        if line.startswith("BIAS_TABLE="):
            values["bias_table"] = parse_fpt_list(line.split("=", 1)[1])
        if line.startswith("DIMENSION_TABLE="):
            values["dimension_table"] = parse_fpt_list(line.split("=", 1)[1])
    for key in ("X", "Y", "VX", "VY", "metric"):
        if key not in values:
            raise ValueError(f"H/V LUT text missing {key}")
    if len(values["X"]) != len(values["Y"]) or len(values["VX"]) != len(values["VY"]):
        raise ValueError("H/V LUT X/Y line lengths differ")
    values.setdefault("bias_mode", 0)
    values.setdefault("bias_table", [])
    values.setdefault("in_smooth", 0)
    values.setdefault("out_smooth", 0)
    values.setdefault(
        "smooth_hand", parse_fpt_token(format_decimal9(HV_SMOOTH_HAND_NORMAL))
    )
    values.setdefault("hand_axl_scale", 0)
    values.setdefault("hand_axl_cap", parse_fpt_token("2.0"))
    values.setdefault("hand_axl_mode", 0)
    values.setdefault("hand_axl_target", 0)
    values.setdefault("dimension_target", 0)
    values.setdefault("dimension_table", [])
    return values


def profile_short_info(profile: Profile) -> dict:
    mode, reasons, ratio, metric = profile_lut_mode(profile)
    return {
        "name": profile.name,
        "source_kind": profile.source_kind,
        "source_path": profile.source_path,
        "use_mouse_dpi": profile.use_mouse_dpi,
        "use_fixed_timing": profile.use_fixed_timing,
        "input_speed_metric": profile.input_speed_metric,
        "bias_mode": profile.bias_mode,
        "bias_enabled": profile.bias_enabled,
        "hand_accel_scale": profile.hand_accel_scale,
        "hand_accel_limit": profile.hand_accel_limit,
        "hand_accel_scale_on": profile.hand_accel_scale_on,
        "hand_accel_target": profile.hand_accel_target,
        "hand_accel_detection_smoothing": profile.hand_accel_detection_smoothing,
        "smooth_hand": profile.smooth_hand,
        "input_smoothing_ms": profile.input_smoothing_ms,
        "output_smoothing_ms": profile.output_smoothing_ms,
        "dimension_target": profile.dimension_target,
        "rotation_h": profile.rotation_h,
        "rotation_v": profile.rotation_v,
        "angle_snap_h": profile.angle_snap_h,
        "angle_snap_v": profile.angle_snap_v,
        "normalize_output": profile.normalize_output,
        "invert_h": profile.invert_h,
        "invert_v": profile.invert_v,
        "dimension_unsupported": profile.dimension_unsupported,
        "legacy_ratio": profile.legacy_ratio,
        "legacy_settings_lines": profile.legacy_settings_lines,
        "has_y_curve": profile.y_curve is not None,
        "lut_mode": mode,
        "speed_metric": metric,
        "yx_ratio": ratio if mode == 5 else 1.0,
        "lut_supported": mode is not None,
        "unsupported_reasons": reasons,
        "notes": profile_notes(profile),
        "x_points": [
            {
                "x": p.x,
                "y": p.y,
                "weight": p.weight,
                "edge": p.edge,
            }
            for p in profile.x_curve.points
        ],
        "y_points": [
            {
                "x": p.x,
                "y": p.y,
                "weight": p.weight,
                "edge": p.edge,
            }
            for p in (profile.y_curve.points if profile.y_curve is not None else [])
        ],
        "x_left_slope_mode": profile.x_curve.left_slope_mode,
        "x_custom_left_slope": profile.x_curve.custom_left_slope,
        "x_right_slope_mode": profile.x_curve.right_slope_mode,
        "x_custom_right_slope": profile.x_curve.custom_right_slope,
        "y_left_slope_mode": profile.y_curve.left_slope_mode if profile.y_curve else None,
        "y_custom_left_slope": profile.y_curve.custom_left_slope if profile.y_curve else None,
        "y_right_slope_mode": profile.y_curve.right_slope_mode if profile.y_curve else None,
        "y_custom_right_slope": profile.y_curve.custom_right_slope if profile.y_curve else None,
    }


def make_svg_plot(
    profile: Profile,
    result: LutResult,
    out_path: Path,
    *,
    xmax: Optional[float] = None,
) -> None:
    width, height = 960, 540
    left, right, top, bottom = 80, 30, 50, 60
    plot_w = width - left - right
    plot_h = height - top - bottom
    if xmax is None:
        model = CurveModel(profile.x_curve)
        last_x = model.samples[-1][0] * result.xscale
        xmax = min(MACCEL_LUT_MAX_X, max(last_x * 1.05, 1e-6))
    xmax = min(max(float(xmax), 1e-9), MACCEL_LUT_MAX_X)
    model = CurveModel(profile.x_curve)

    def target(x: float) -> float:
        y = model.get_y_raw(x / result.xscale)
        return min(max(y, MACCEL_LUT_MIN_Y), MACCEL_LUT_MAX_Y)

    ymax = max(target(xmax * i / 400.0) for i in range(401))
    ymin = min(target(xmax * i / 400.0) for i in range(401))
    if ymax - ymin < 1e-6:
        ymax = ymin + 1.0
    pad = (ymax - ymin) * 0.06
    ymin = max(0.0, ymin - pad)
    ymax += pad

    def sx(x: float) -> float:
        return left + (x / xmax) * plot_w

    def sy(y: float) -> float:
        return top + (ymax - y) / (ymax - ymin) * plot_h

    exact_pts = []
    n = 512
    for i in range(n + 1):
        x = xmax * i / n
        exact_pts.append(f"{sx(x):.2f},{sy(target(x)):.2f}")
    lut_pts = []
    for p in result.points:
        if p["x"] <= xmax:
            lut_pts.append(f"{sx(p['x']):.2f},{sy(p['y']):.2f}")
    # extend LUT line horizontally at ends to plot edges
    if result.points:
        if result.points[0]["x"] > 0:
            lut_pts.insert(0, f"{sx(0):.2f},{sy(result.points[0]['y']):.2f}")
        if result.points[-1]["x"] < xmax:
            lut_pts.append(f"{sx(xmax):.2f},{sy(result.points[-1]['y']):.2f}")

    parts = [
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" viewBox="0 0 {width} {height}">',
        '<rect width="100%" height="100%" fill="#111827"/>',
        f'<text x="{width/2:.1f}" y="28" fill="#f9fafb" font-family="sans-serif" font-size="18" text-anchor="middle">{profile.name} — maccel LUT</text>',
    ]
    for i in range(6):
        x = left + plot_w * i / 5
        parts.append(f'<line x1="{x:.1f}" y1="{top}" x2="{x:.1f}" y2="{top+plot_h}" stroke="#374151" stroke-width="1"/>')
        parts.append(f'<text x="{x:.1f}" y="{top+plot_h+22}" fill="#d1d5db" font-family="sans-serif" font-size="12" text-anchor="middle">{xmax*i/5:.4g}</text>')
    for i in range(6):
        y = top + plot_h * i / 5
        val = ymax - (ymax - ymin) * i / 5
        parts.append(f'<line x1="{left}" y1="{y:.1f}" x2="{left+plot_w}" y2="{y:.1f}" stroke="#374151" stroke-width="1"/>')
        parts.append(f'<text x="{left-8}" y="{y+4:.1f}" fill="#d1d5db" font-family="sans-serif" font-size="12" text-anchor="end">{val:.4g}</text>')
    parts.append(f'<polyline fill="none" stroke="#60a5fa" stroke-width="2.5" points="{" ".join(exact_pts)}"/>')
    if lut_pts:
        parts.append(f'<polyline fill="none" stroke="#f59e0b" stroke-width="1.5" points="{" ".join(lut_pts)}"/>')
    parts.append(f'<text x="{left}" y="{height-18}" fill="#d1d5db" font-family="sans-serif" font-size="12">LUT X (normalized counts/ms @1000 DPI; DPI={result.dpi:g})</text>')
    parts.append(f'<text x="18" y="{top+plot_h/2:.1f}" fill="#d1d5db" font-family="sans-serif" font-size="12" transform="rotate(-90 18 {top+plot_h/2:.1f})" text-anchor="middle">sensitivity multiplier</text>')
    parts.append(f'<text x="{left}" y="{top-12}" fill="#93c5fd" font-family="sans-serif" font-size="12">— exact curve</text>')
    parts.append(f'<text x="{left+140}" y="{top-12}" fill="#fbbf24" font-family="sans-serif" font-size="12">— {len(result.points)}-point LUT</text>')
    parts.append("</svg>")
    out_path.write_text("\n".join(parts) + "\n", encoding="utf-8")


# ---------------------------------------------------------------------------
# Sysfs apply / reset-script persistence
# ---------------------------------------------------------------------------

def read_raw_param(sysfs_dir: Path, name: str) -> Optional[int]:
    path = sysfs_dir / name
    if not path.exists():
        return None
    text = path.read_text(encoding="utf-8", errors="replace").strip()
    if not text:
        return None
    return int(text, 10)


def read_lut_param_raw(sysfs_dir: Path, name: str) -> Optional[list[int]]:
    path = sysfs_dir / name
    if not path.exists():
        return None
    text = path.read_text(encoding="utf-8", errors="replace").strip()
    if not text:
        return []
    return [int(tok, 10) for tok in text.split(",") if tok.strip()]


def reset_script_text(name: str, value_text: str, *, quote: bool = False) -> str:
    value = f'"{value_text}"' if quote else value_text
    return f"echo {value} > /sys/module/maccel/parameters/{name};"


def write_reset_script(reset_dir: Path, name: str, value_text: str, *, quote: bool = False) -> None:
    reset_dir.mkdir(parents=True, exist_ok=True)
    path = reset_dir / f"set_last_{name}_value.sh"
    path.write_text(reset_script_text(name, value_text, quote=quote), encoding="utf-8")


def profile_preset_label(profile: Profile) -> str:
    """Stable preset id/name label stored in the driver PRESET parameter."""
    if profile.preset_slug:
        return profile.preset_slug
    if profile.preset_id is not None:
        return f"{profile.preset_id:02d}"
    return profile.name or ""


def decimal_string_from_fixed_raw(raw: int) -> str:
    # Match maccel's display style (up to 9 decimals, trimmed) but always keep
    # a dot so sysfs/CLI parse it as decimal rather than raw fixed-point.
    return format_decimal9(raw_to_float(raw))


def apply_lut_result(
    profile: Profile,
    result: LutResult,
    *,
    sysfs_dir: Path = DEFAULT_SYSFS_DIR,
    reset_dir: Path = DEFAULT_RESET_DIR,
    input_dpi_raw: Optional[int] = None,
    sens_mult_arg: Optional[str] = None,
    yx_ratio_arg: Optional[str] = None,
    write_reset_scripts: bool = True,
    dry_run: bool = False,
) -> dict:
    # Compute the effective SENS_MULT raw fixed value.
    if sens_mult_arg is not None:
        sens_raw = parse_fpt_token(sens_mult_arg)
        sens_desc = "SENS_MULT override"
    else:
        if input_dpi_raw is not None:
            # rounded (input-dpi / 1000) in fixed point
            sens_raw = (input_dpi_raw + 500) // 1000
        else:
            sens_raw = int(round((result.dpi / 1000.0) * FIXEDPT_ONE))
        sens_desc = "exact Custom Curve scaling (input-dpi/1000)"
    if yx_ratio_arg is not None:
        yx_raw = parse_fpt_token(yx_ratio_arg)
    else:
        yx_raw = parse_fpt_token(format_decimal9(result.yx_ratio))

    x_param = ",".join(str(p["x_raw"]) for p in result.points)
    y_param = ",".join(str(p["y_raw"]) for p in result.points)

    prev = {
        "MODE": read_raw_param(sysfs_dir, "MODE"),
        "SENS_MULT": read_raw_param(sysfs_dir, "SENS_MULT"),
        "YX_RATIO": read_raw_param(sysfs_dir, "YX_RATIO"),
        "INPUT_DPI": read_raw_param(sysfs_dir, "INPUT_DPI"),
        "LUT_X": read_lut_param_raw(sysfs_dir, "LUT_X"),
        "LUT_Y": read_lut_param_raw(sysfs_dir, "LUT_Y"),
    }

    writes = [
        ("LUT_X", x_param, True),
        ("LUT_Y", y_param, True),
        ("MODE", "5", False),
        ("SENS_MULT", str(sens_raw), False),
        ("YX_RATIO", str(yx_raw), False),
        ("PRESET", profile_preset_label(profile), True),
    ]
    if not dry_run:
        for name, value, _quote in writes:
            (sysfs_dir / name).write_text(value, encoding="utf-8")
        if write_reset_scripts:
            for name, value, quote in writes:
                write_reset_script(reset_dir, name, value, quote=quote)

    return {
        "profile": profile,
        "result": result,
        "writes": writes,
        "previous": prev,
        "sens_raw": sens_raw,
        "sens_desc": sens_desc,
        "yx_raw": yx_raw,
        "input_dpi_raw": input_dpi_raw,
        "sens_text": decimal_string_from_fixed_raw(sens_raw),
        "yx_text": decimal_string_from_fixed_raw(yx_raw),
    }


def apply_hv_lut_result(
    profile: Profile,
    result: HvLutResult,
    *,
    sysfs_dir: Path = DEFAULT_SYSFS_DIR,
    reset_dir: Path = DEFAULT_RESET_DIR,
    input_dpi_raw: Optional[int] = None,
    sens_mult_arg: Optional[str] = None,
    yx_ratio_arg: Optional[str] = None,
    write_reset_scripts: bool = True,
    dry_run: bool = False,
) -> dict:
    if sens_mult_arg is not None:
        sens_raw = parse_fpt_token(sens_mult_arg)
        sens_desc = "SENS_MULT override"
    else:
        if input_dpi_raw is not None:
            sens_raw = (input_dpi_raw + 500) // 1000
        else:
            sens_raw = int(round((result.dpi / 1000.0) * FIXEDPT_ONE))
        sens_desc = "exact Custom Curve scaling (input-dpi/1000)"
    if yx_ratio_arg is not None:
        yx_raw = parse_fpt_token(yx_ratio_arg)
    else:
        yx_raw = parse_fpt_token(format_decimal9(result.yx_ratio))

    hx = ",".join(str(p["x_raw"]) for p in result.horizontal.points)
    hy = ",".join(str(p["y_raw"]) for p in result.horizontal.points)
    vx = ",".join(str(p["x_raw"]) for p in result.vertical.points)
    vy = ",".join(str(p["y_raw"]) for p in result.vertical.points)
    metric_raw = "0" if result.metric == "independent" else "1"

    def raw_fixed(value: float) -> str:
        return str(parse_fpt_token(format_decimal9(value)))

    bias_table_text = (
        ",".join(format_decimal9(x) for x in result.bias_table)
        if result.bias_mode != 0.0 and result.bias_table
        else ""
    )
    dimension_table_text = (
        ",".join(format_decimal9(x) for x in result.dimension_table)
        if result.dimension_target != 0 and result.dimension_table
        else ""
    )

    prev = {
        "MODE": read_raw_param(sysfs_dir, "MODE"),
        "SENS_MULT": read_raw_param(sysfs_dir, "SENS_MULT"),
        "YX_RATIO": read_raw_param(sysfs_dir, "YX_RATIO"),
        "INPUT_DPI": read_raw_param(sysfs_dir, "INPUT_DPI"),
        "SPEED_METRIC": read_raw_param(sysfs_dir, "SPEED_METRIC"),
        "LUT_X": read_lut_param_raw(sysfs_dir, "LUT_X"),
        "LUT_Y": read_lut_param_raw(sysfs_dir, "LUT_Y"),
        "LUT_VX": read_lut_param_raw(sysfs_dir, "LUT_VX"),
        "LUT_VY": read_lut_param_raw(sysfs_dir, "LUT_VY"),
    }

    writes = [
        ("LUT_X", hx, True),
        ("LUT_Y", hy, True),
        ("LUT_VX", vx, True),
        ("LUT_VY", vy, True),
        ("SPEED_METRIC", metric_raw, False),
        ("BIAS_MODE", raw_fixed(result.bias_mode), False),
        ("BIAS_TABLE", bias_table_text, True),
        ("IN_SMOOTH", raw_fixed(result.in_smooth), False),
        ("OUT_SMOOTH", raw_fixed(result.out_smooth), False),
        ("SMOOTH_HAND", raw_fixed(result.smooth_hand), False),
        ("HAND_AXL_SCALE", raw_fixed(result.hand_axl_scale), False),
        ("HAND_AXL_CAP", raw_fixed(result.hand_axl_cap), False),
        ("HAND_AXL_MODE", str(result.hand_axl_mode), False),
        ("HAND_AXL_TARGET", str(result.hand_axl_target), False),
        ("DIMENSION_TARGET", str(result.dimension_target), False),
        ("DIMENSION_TABLE", dimension_table_text, True),
        ("MODE", "6", False),
        ("SENS_MULT", str(sens_raw), False),
        ("YX_RATIO", str(yx_raw), False),
        ("PRESET", profile_preset_label(profile), True),
    ]
    if not dry_run:
        for name, value, _quote in writes:
            # A zero-length write does not trigger a sysfs store callback;
            # send a newline to clear tables/scalars represented by "".
            payload = value if value != "" else "\n"
            (sysfs_dir / name).write_text(payload, encoding="utf-8")
        if write_reset_scripts:
            for name, value, quote in writes:
                write_reset_script(reset_dir, name, value, quote=quote)

    return {
        "profile": profile,
        "result": result,
        "writes": writes,
        "previous": prev,
        "sens_raw": sens_raw,
        "sens_desc": sens_desc,
        "yx_raw": yx_raw,
        "input_dpi_raw": input_dpi_raw,
        "sens_text": decimal_string_from_fixed_raw(sens_raw),
        "yx_text": decimal_string_from_fixed_raw(yx_raw),
    }


# ---------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------

def _print_profile_show(profile: Profile, dpi: float, json_mode: bool = False) -> None:
    info = profile_short_info(profile)
    info["eval_dpi"] = dpi
    if json_mode:
        print(json.dumps(info, indent=2))
        return
    print(f"Name: {profile.name}")
    if profile.description:
        print(f"Description: {profile.description}")
    print(f"Source: {profile.source_path or '(inline)'} [{profile.source_kind}]")
    if profile.preset_id is not None:
        print(f"Official preset: {profile.preset_id} ({profile.preset_slug})")
    print(f"UseMouseDpi: {profile.use_mouse_dpi}  UseFixedTiming: {profile.use_fixed_timing}")
    print(f"InputSpeedMetric: {profile.input_speed_metric}")
    print(f"BiasMode: {profile.bias_mode:g} (enabled={profile.bias_enabled})")
    print(
        f"HandAccelScale: {profile.hand_accel_scale:g} "
        f"(limit={profile.hand_accel_limit:g}, on={profile.hand_accel_scale_on}, "
        f"target={profile.hand_accel_target}, "
        f"detection_smoothing={profile.hand_accel_detection_smoothing})"
    )
    print(
        "Smoothing ms: input="
        f"{profile.input_smoothing_ms:g} output={profile.output_smoothing_ms:g}"
    )
    print(f"DimensionTarget: {profile.dimension_target or 'none'}")
    print(f"Rotation: {profile.rotation_h:g},{profile.rotation_v:g}; AngleSnap: {profile.angle_snap_h:g},{profile.angle_snap_v:g}")
    print(f"NormalizeOutput: {profile.normalize_output}; Invert: {profile.invert_h},{profile.invert_v}")
    if profile.source_kind == "ccurve":
        print(
            f"Legacy points per axis: original={profile.legacy_original_points} "
            f"kept={profile.legacy_kept_points} ratio={profile.legacy_ratio:g}"
        )
        if profile.legacy_settings_lines:
            print("Legacy settings lines:")
            for line in profile.legacy_settings_lines:
                print(f"  {line}")
    print("X curve control points (stored):")
    for p in profile.x_curve.points:
        edge = " edge" if p.edge else ""
        print(f"  x={p.x:g} y={p.y:g} weight={p.weight:g}{edge}")
    print(
        "X slopes: "
        f"left={profile.x_curve.left_slope_mode}({profile.x_curve.custom_left_slope:g}) "
        f"right={profile.x_curve.right_slope_mode}({profile.x_curve.custom_right_slope:g})"
    )
    if profile.y_curve is not None:
        print("Y curve control points (stored):")
        for p in profile.y_curve.points:
            edge = " edge" if p.edge else ""
            print(f"  x={p.x:g} y={p.y:g} weight={p.weight:g}{edge}")
        print(
            "Y slopes: "
            f"left={profile.y_curve.left_slope_mode}({profile.y_curve.custom_left_slope:g}) "
            f"right={profile.y_curve.right_slope_mode}({profile.y_curve.custom_right_slope:g})"
        )
    mode, reasons, ratio, metric = profile_lut_mode(profile)
    print(f"LUT mode: {mode if mode is not None else 'unsupported'}"
          + (f" ({'hv_lut' if mode == 6 else 'lut'})" if mode is not None else ""))
    if mode == 5:
        print(f"Driver yx-ratio needed: {ratio:g}")
    elif mode == 6:
        print(f"Mode 6 SPEED_METRIC: {metric}")
    print(f"LUT supported: {'yes' if mode is not None else 'no'}")
    for reason in reasons:
        print(f"  unsupported: {reason}")
    for note in info["notes"]:
        print(f"  note: {note}")
    if mode is not None:
        try:
            result = generate_profile_lut(profile, dpi=dpi)
            if isinstance(result, HvLutResult):
                print(
                    f"H/V LUT at DPI={dpi:g}: metric={result.metric}, "
                    f"H={len(result.horizontal.points)} points (max error {result.horizontal.max_error:.9g}), "
                    f"V={len(result.vertical.points)} points (max error {result.vertical.max_error:.9g})"
                )
            else:
                print(
                    f"LUT at DPI={dpi:g}: {len(result.points)} points, "
                    f"max error={result.max_error:.9g} at X={result.max_error_x:.9g}"
                )
        except Exception as exc:  # keep show useful even for malformed targets
            print(f"LUT generation failed: {exc}")


def cmd_list(args: argparse.Namespace) -> int:
    manifest = load_manifest()
    rows = []
    for entry in manifest:
        profile = parse_cc4_text(
            (OFFICIAL_DIR / entry["file"]).read_text(encoding="utf-8-sig"),
            str(OFFICIAL_DIR / entry["file"]),
        )
        mode, reasons, _ratio, metric = profile_lut_mode(profile)
        rows.append((entry, profile, mode, reasons, metric))
    if args.json:
        print(
            json.dumps(
                [
                    {
                        "id": e["id"],
                        "slug": e["slug"],
                        "name": e["name"],
                        "file": str(OFFICIAL_DIR / e["file"]),
                        "lut_supported": mode is not None,
                        "lut_mode": mode,
                        "speed_metric": metric,
                        "unsupported_reasons": r,
                        "use_mouse_dpi": p.use_mouse_dpi,
                        "use_fixed_timing": p.use_fixed_timing,
                        "xscale_dpi_dependent": not p.use_mouse_dpi,
                        "static_lut": str(HERE / f"{e['slug']}.lut")
                        if (HERE / f"{e['slug']}.lut").exists()
                        else (
                            str(HERE / f"{e['slug']}.hv")
                            if (HERE / f"{e['slug']}.hv").exists()
                            else None
                        ),
                    }
                    for e, p, mode, r, metric in rows
                ],
                indent=2,
            )
        )
        return 0
    print(f"{'ID':>2}  {'Slug':39}  {'DPI-dep':7}  {'Mode':4}  {'LUT':3}  Name")
    for e, p, mode, r, metric in rows:
        status = "yes" if mode is not None else "no"
        dpi_col = "no" if p.use_mouse_dpi else "yes"
        mode_col = str(mode) if mode is not None else "-"
        print(f"{e['id']:>2}  {e['slug']:39}  {dpi_col:7}  {mode_col:4}  {status:3}  {e['name']}")
        if r:
            print(f"    unsupported: {'; '.join(r)}")
    return 0


def cmd_show(args: argparse.Namespace) -> int:
    profile, _ = load_profile(args.preset)
    dpi = args.dpi
    if dpi is None:
        dpi = _dpi_from_sysfs_or_default(Path(args.sysfs_dir))
    _print_profile_show(profile, dpi, json_mode=args.json)
    return 0


def _dpi_from_sysfs_or_default(sysfs_dir: Path) -> float:
    raw = read_raw_param(sysfs_dir, "INPUT_DPI")
    if raw is not None and raw > 0:
        return raw_to_float(raw)
    return DEFAULT_DPI


def cmd_eval(args: argparse.Namespace) -> int:
    profile, _ = load_profile(args.preset)
    dpi = args.dpi if args.dpi is not None else DEFAULT_DPI
    model = CurveModel(profile.x_curve)
    vals = []
    for x in args.values:
        xf = float(x)
        if args.lut_x:
            curve_x = xf / profile.xscale(dpi)
        else:
            curve_x = xf
        y = model.get_y_raw(curve_x)
        vals.append({"x": xf, "y": y, "curve_x": curve_x})
    if args.json:
        print(json.dumps(vals, indent=2))
    else:
        for item in vals:
            print(f"x={item['x']:g} y={item['y']:.15g}")
    return 0


def _result_json(profile: Profile, result: LutResult) -> dict:
    return {
        "profile": profile_short_info(profile),
        "dpi": result.dpi,
        "use_mouse_dpi": result.use_mouse_dpi,
        "xscale": result.xscale,
        "yx_ratio": result.yx_ratio,
        "max_points": MACCEL_LUT_MAX_POINTS,
        "points": [
            {
                "x": p["x"],
                "y": p["y"],
                "x_text": p["x_text"],
                "y_text": p["y_text"],
                "x_raw": p["x_raw"],
                "y_raw": p["y_raw"],
            }
            for p in result.points
        ],
        "prepared_points": [{"x_raw": x, "y_raw": y} for x, y in result.prepared],
        "slopes_raw": result.slopes,
        "max_error": result.max_error,
        "max_error_x": result.max_error_x,
        "notes": result.notes,
        "unsupported_reasons": result.unsupported_reasons,
        "partial": result.partial,
    }


def _hv_result_json(profile: Profile, result: HvLutResult) -> dict:
    return {
        "profile": profile_short_info(profile),
        "mode": 6,
        "metric": result.metric,
        "dpi": result.dpi,
        "use_mouse_dpi": result.use_mouse_dpi,
        "xscale": result.xscale,
        "yx_ratio": result.yx_ratio,
        "max_points": MACCEL_LUT_MAX_POINTS,
        "horizontal": _result_json(profile, result.horizontal),
        "vertical": _result_json(profile, result.vertical),
        "max_error": result.max_error,
        "max_error_x": result.max_error_x,
        "notes": result.notes,
        "unsupported_reasons": result.unsupported_reasons,
        "partial": result.partial,
        "bias_mode": result.bias_mode,
        "bias_table": result.bias_table,
        "in_smooth": result.in_smooth,
        "out_smooth": result.out_smooth,
        "smooth_hand": result.smooth_hand,
        "hand_axl_scale": result.hand_axl_scale,
        "hand_axl_cap": result.hand_axl_cap,
        "hand_axl_mode": result.hand_axl_mode,
        "hand_axl_target": result.hand_axl_target,
        "dimension_target": result.dimension_target,
        "dimension_table": result.dimension_table,
    }


def cmd_generate(args: argparse.Namespace) -> int:
    profile, entry = load_profile(args.preset)
    result = generate_profile_lut(
        profile,
        dpi=args.dpi,
        max_points=args.max_points,
        allow_unsupported=args.allow_unsupported,
    )
    if args.format == "json":
        if isinstance(result, HvLutResult):
            text = json.dumps(_hv_result_json(profile, result), indent=2) + "\n"
        else:
            text = json.dumps(_result_json(profile, result), indent=2) + "\n"
    elif args.format == "raw":
        if isinstance(result, HvLutResult):
            hx = ",".join(str(p["x_raw"]) for p in result.horizontal.points)
            hy = ",".join(str(p["y_raw"]) for p in result.horizontal.points)
            vx = ",".join(str(p["x_raw"]) for p in result.vertical.points)
            vy = ",".join(str(p["y_raw"]) for p in result.vertical.points)
            metric = "0" if result.metric == "independent" else "1"
            text = (
                f"X={hx}\nY={hy}\nVX={vx}\nVY={vy}\nMETRIC={metric}\n"
                f"BIAS_MODE={format_decimal9(result.bias_mode)}\n"
                f"IN_SMOOTH={format_decimal9(result.in_smooth)}\n"
                f"OUT_SMOOTH={format_decimal9(result.out_smooth)}\n"
                f"SMOOTH_HAND={format_decimal9(result.smooth_hand)}\n"
                f"HAND_AXL_SCALE={format_decimal9(result.hand_axl_scale)}\n"
                f"HAND_AXL_CAP={format_decimal9(result.hand_axl_cap)}\n"
                f"HAND_AXL_MODE={result.hand_axl_mode}\n"
                f"HAND_AXL_TARGET={result.hand_axl_target}\n"
                f"DIMENSION_TARGET={result.dimension_target}\n"
            )
            if result.bias_mode != 0.0 and result.bias_table:
                text += "BIAS_TABLE=" + ",".join(
                    format_decimal9(x) for x in result.bias_table
                ) + "\n"
            if result.dimension_target != 0 and result.dimension_table:
                text += "DIMENSION_TABLE=" + ",".join(
                    format_decimal9(x) for x in result.dimension_table
                ) + "\n"
        else:
            x = ",".join(str(p["x_raw"]) for p in result.points)
            y = ",".join(str(p["y_raw"]) for p in result.points)
            text = f"X={x}\nY={y}\n"
    else:
        source_label = None
        sha = None
        if args.preset and Path(args.preset).exists():
            source_label = args.preset
            try:
                sha = hashlib.sha256(Path(args.preset).read_bytes()).hexdigest()
            except OSError:
                sha = None
        elif entry:
            source_label = str(Path("presets/official") / entry["file"])
            sha = entry.get("sha256")
        if isinstance(result, HvLutResult):
            text = hv_lut_text(profile, result, source_label=source_label, sha256=sha)
        else:
            text = lut_text(profile, result, source_label=source_label, sha256=sha)
    if args.out:
        Path(args.out).write_text(text, encoding="utf-8")
    else:
        sys.stdout.write(text)
    return 0


def _resolve_dpi_for_apply(args: argparse.Namespace, sysfs_dir: Path) -> tuple[float, Optional[int]]:
    if args.dpi is None or str(args.dpi).lower() == "auto":
        raw = read_raw_param(sysfs_dir, "INPUT_DPI")
        if raw is None or raw <= 0:
            raise ValueError("cannot read INPUT_DPI from sysfs; pass --dpi explicitly")
        return raw_to_float(raw), raw
    dpi = float(args.dpi)
    if not math.isfinite(dpi) or dpi <= 0:
        raise ValueError(f"invalid DPI: {args.dpi!r}")
    raw = int(round(dpi * FIXEDPT_ONE))
    return dpi, raw


def cmd_apply(args: argparse.Namespace) -> int:
    profile, _entry = load_profile(args.preset)
    sysfs_dir = Path(args.sysfs_dir)
    reset_dir = Path(args.reset_dir)
    dpi, dpi_raw = _resolve_dpi_for_apply(args, sysfs_dir)
    result = generate_profile_lut(
        profile,
        dpi=dpi,
        max_points=args.max_points,
        allow_unsupported=args.allow_unsupported,
    )
    if isinstance(result, HvLutResult):
        info = apply_hv_lut_result(
            profile,
            result,
            sysfs_dir=sysfs_dir,
            reset_dir=reset_dir,
            input_dpi_raw=dpi_raw,
            sens_mult_arg=args.sens_mult,
            yx_ratio_arg=args.yx_ratio,
            write_reset_scripts=not args.no_reset_scripts,
            dry_run=args.dry_run,
        )
        prev = info["previous"]
        mode_raw = 6 if args.dry_run else read_raw_param(sysfs_dir, "MODE")
        print(f"{'Would apply' if args.dry_run else 'Applied'} preset: {profile.name}"
              + (f" ({profile.preset_slug})" if profile.preset_slug else ""))
        print(f"  input-dpi={dpi:g}  sens-mult={info['sens_text']} ({info['sens_desc']})")
        print(f"  yx-ratio={info['yx_text']}")
        print(f"  SPEED_METRIC={result.metric}")
        print(
            f"  stages: bias={result.bias_mode:g} "
            f"in_smooth={result.in_smooth:g} out_smooth={result.out_smooth:g} "
            f"hand_scale={result.hand_axl_scale:g} cap={result.hand_axl_cap:g} "
            f"mode={result.hand_axl_mode} target={result.hand_axl_target} "
            f"dimension_target={result.dimension_target}"
        )
        print(
            f"  H LUT points={len(result.horizontal.points)} max error={result.horizontal.max_error:.9g}; "
            f"V LUT points={len(result.vertical.points)} max error={result.vertical.max_error:.9g}"
        )
        print(f"  MODE={mode_raw if mode_raw is not None else 6} (hv_lut)")
        if result.unsupported_reasons:
            print("  WARNING: ignored unsupported features: " + "; ".join(result.unsupported_reasons))
        for note in result.notes:
            print(f"  note: {note}")
        if args.dry_run:
            return 0
        print("Stop testing / back to daily profile:")
        restore = []
        if prev.get("LUT_X") is not None or prev.get("LUT_Y") is not None:
            restore.append('maccel set lut-x ""')
            restore.append('maccel set lut-y ""')
        if prev.get("LUT_VX") is not None or prev.get("LUT_VY") is not None:
            restore.append('maccel set lut-vx ""')
            restore.append('maccel set lut-vy ""')
        if prev.get("SPEED_METRIC") is not None:
            restore.append("maccel set speed-metric 1")
        restore.append("maccel set mode linear")
        if prev.get("SENS_MULT") is not None:
            restore.append(
                f"maccel set param sens-mult {decimal_string_from_fixed_raw(prev['SENS_MULT'])}"
            )
        else:
            restore.append("maccel set param sens-mult <daily-value>")
        if prev.get("YX_RATIO") is not None:
            restore.append(
                f"maccel set param yx-ratio {decimal_string_from_fixed_raw(prev['YX_RATIO'])}"
            )
        print("  " + "; ".join(restore))
        return 0
    info = apply_lut_result(
        profile,
        result,
        sysfs_dir=sysfs_dir,
        reset_dir=reset_dir,
        input_dpi_raw=dpi_raw,
        sens_mult_arg=args.sens_mult,
        yx_ratio_arg=args.yx_ratio,
        write_reset_scripts=not args.no_reset_scripts,
        dry_run=args.dry_run,
    )
    prev = info["previous"]
    mode_raw = 5 if args.dry_run else read_raw_param(sysfs_dir, "MODE")
    print(f"{'Would apply' if args.dry_run else 'Applied'} preset: {profile.name}"
          + (f" ({profile.preset_slug})" if profile.preset_slug else ""))
    print(f"  input-dpi={dpi:g}  sens-mult={info['sens_text']} ({info['sens_desc']})")
    print(f"  yx-ratio={info['yx_text']}")
    print(f"  LUT points={len(result.points)}  max driver error={result.max_error:.9g} at X={result.max_error_x:.9g}")
    print(f"  MODE={mode_raw if mode_raw is not None else 5} (lut)")
    if result.unsupported_reasons:
        print("  WARNING: ignored unsupported features: " + "; ".join(result.unsupported_reasons))
    for note in result.notes:
        print(f"  note: {note}")
    if args.dry_run:
        return 0
    print("Stop testing / back to daily profile:")
    restore = []
    if prev.get("LUT_X") is not None or prev.get("LUT_Y") is not None:
        restore.append('maccel set lut-x ""')
        restore.append('maccel set lut-y ""')
    restore.append("maccel set mode linear")
    if prev.get("SENS_MULT") is not None:
        restore.append(
            f"maccel set param sens-mult {decimal_string_from_fixed_raw(prev['SENS_MULT'])}"
        )
    else:
        restore.append("maccel set param sens-mult <daily-value>")
    if prev.get("YX_RATIO") is not None:
        restore.append(
            f"maccel set param yx-ratio {decimal_string_from_fixed_raw(prev['YX_RATIO'])}"
        )
    print("  " + "; ".join(restore))
    return 0


def cmd_plot(args: argparse.Namespace) -> int:
    profile, _ = load_profile(args.preset)
    result = generate_profile_lut(
        profile,
        dpi=args.dpi,
        max_points=args.max_points,
        allow_unsupported=args.allow_unsupported,
    )
    if isinstance(result, HvLutResult):
        plot_result = result.horizontal
        print(
            f"Wrote {args.out} (mode 6 H/V: H {len(result.horizontal.points)} points, "
            f"V {len(result.vertical.points)} points, max error {result.max_error:.6g})"
        )
    else:
        plot_result = result
        print(f"Wrote {args.out} ({len(result.points)} LUT points, max error {result.max_error:.6g})")
    make_svg_plot(profile, plot_result, Path(args.out), xmax=args.xmax)
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Custom Curve .cc4/.ccurve evaluator and maccel mode-5/6 LUT helper",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=(
            "Examples:\n"
            "  maccel_curve.py list\n"
            "  maccel_curve.py show 1\n"
            "  maccel_curve.py generate 01-natural --out presets/01-natural.lut\n"
            "  maccel_curve.py generate /path/to/curve.ccurve --dpi 1600 --format json\n"
            "  maccel_curve.py apply 15-windows-epp\n"
            "  maccel_curve.py plot 05-s-shaped /tmp/s-shaped.svg\n"
        ),
    )
    sub = parser.add_subparsers(dest="command", required=True)

    p = sub.add_parser("list", help="list bundled official presets and LUT support")
    p.add_argument("--json", action="store_true")
    p.set_defaults(func=cmd_list)

    p = sub.add_parser("show", help="show parsed profile details")
    p.add_argument("preset", help="preset id/slug/name or .cc4/.ccurve file")
    p.add_argument("--dpi", type=float, default=None, help="DPI for DPI-dependent profiles (default: live INPUT_DPI or 1600)")
    p.add_argument("--sysfs-dir", default=str(DEFAULT_SYSFS_DIR))
    p.add_argument("--json", action="store_true")
    p.set_defaults(func=cmd_show)

    p = sub.add_parser("eval", help="evaluate the exact Custom Curve GetY()")
    p.add_argument("preset", help="preset id/slug/name or .cc4/.ccurve file")
    p.add_argument("values", nargs="+", help="X values (curve X by default; LUT X with --lut-x)")
    p.add_argument("--dpi", type=float, default=None, help="DPI used with --lut-x (default 1600)")
    p.add_argument("--lut-x", action="store_true", help="interpret values as maccel normalized LUT X")
    p.add_argument("--json", action="store_true")
    p.set_defaults(func=cmd_eval)

    p = sub.add_parser("generate", help="generate a mode-5 or mode-6 LUT for a profile")
    p.add_argument("preset", help="preset id/slug/name or .cc4/.ccurve file")
    p.add_argument("--dpi", type=float, default=DEFAULT_DPI, help="DPI for UseMouseDpi=false profiles (default 1600)")
    p.add_argument("--max-points", type=int, default=MACCEL_LUT_MAX_POINTS)
    p.add_argument("--format", choices=["lut", "json", "raw"], default="lut")
    p.add_argument("--out", default=None, help="write output to file")
    p.add_argument("--allow-unsupported", action="store_true", help="generate static X curve even if profile has unsupported features")
    p.set_defaults(func=cmd_generate)

    p = sub.add_parser("apply", help="generate and apply a LUT to maccel sysfs + reset scripts")
    p.add_argument("preset", help="preset id/slug/name or .cc4/.ccurve file")
    p.add_argument("--dpi", default="auto", help="DPI or 'auto' (read INPUT_DPI from sysfs)")
    p.add_argument("--sens-mult", default=None, help="override SENS_MULT (decimal string; default input-dpi/1000)")
    p.add_argument("--yx-ratio", default=None, help="override YX_RATIO (default profile requirement, normally 1.0)")
    p.add_argument("--max-points", type=int, default=MACCEL_LUT_MAX_POINTS)
    p.add_argument("--sysfs-dir", default=str(DEFAULT_SYSFS_DIR))
    p.add_argument("--reset-dir", default=str(DEFAULT_RESET_DIR))
    p.add_argument("--no-reset-scripts", action="store_true")
    p.add_argument("--allow-unsupported", action="store_true")
    p.add_argument("--dry-run", action="store_true")
    p.set_defaults(func=cmd_apply)

    p = sub.add_parser("plot", help="write an SVG plot of the exact curve and generated LUT")
    p.add_argument("preset", help="preset id/slug/name or .cc4/.ccurve file")
    p.add_argument("out", help="output SVG path")
    p.add_argument("--dpi", type=float, default=DEFAULT_DPI)
    p.add_argument("--max-points", type=int, default=MACCEL_LUT_MAX_POINTS)
    p.add_argument("--xmax", type=float, default=None)
    p.add_argument("--allow-unsupported", action="store_true")
    p.set_defaults(func=cmd_plot)

    return parser


def main(argv: Optional[list[str]] = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    try:
        return int(args.func(args))
    except (ValueError, OSError) as exc:
        parser.exit(2, f"error: {exc}\n")


if __name__ == "__main__":
    raise SystemExit(main())
