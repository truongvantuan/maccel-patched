# Custom Curve presets → maccel LUT (mode 5)

Source: [Custom Curve User Guide — Preset Guide](https://mouseacceleration.com/user_guide.html#presets)
(fetched 2026-12-25). The guide describes 18 presets (0–17); the page embeds
an SVG preview of each curve. No official numeric preset exports are
published there, so the velocity-only presets below were reconstructed from
the preview charts.

## How the curves were extracted

The preview SVGs use a fixed plot area with axes at `x=12.3`, `y=110.8`
(viewBox 160×120), 201 samples per curve. Calibration:

- **X = velocity 0–35 inches/sec** (linear). Confirmed by Preset 4
  *Offset Linear*, whose kink lands at exactly 5 in/s (14.3% across), and
  by Preset 6 *Uncapped Linear* being exactly linear in X.
- **Y = sensitivity 0–2.4** (linear, 46.2 px/unit). Confirmed by Preset 0
  *Bypass* and Preset 17 sitting at y=64.6 → 1.0, Preset 7 *Precision*
  starting at y=110.8 → 0.0 ("starts at zero"), and most presets capping at
  y=18.5 → 2.0.
- Each curve was downsampled with RDP tolerance 0.002 sensitivity → 2–28
  points per preset; X rounded to 0.001, Y to 0.0001. The preview SVG itself
  rounds coordinates to 0.1 px (~0.002 sensitivity), so these tables are
  approximate representations of the published preview, not official
  Custom Curve `.ccurve` exports.

## Presets available as LUT files (`presets/*.lut`)

Apply with the patched CLI:

```bash
presets/apply.sh --list
presets/apply.sh 01-natural            # exact Custom Curve scaling
SENS_MULT=0.8 presets/apply.sh natural # or scale global sensitivity yourself
maccel set mode linear                 # back to daily Linear
```

`apply.sh` loads `LUT_X/LUT_Y`, sets mode 5, and (unless `SENS_MULT` is given)
sets `sens-mult = input-dpi/1000` so the effective output is `raw * preset Y`
— the same convention Custom Curve uses (normalized X = inches/sec =
counts/ms at 1000 DPI). Restoring daily Linear needs
`maccel set mode linear` and `maccel set param sens-mult 0.62` (this
machine; `apply.sh` prints the previous value it replaced).

| Preset | File | Points | Range (in/s → sensitivity) | Notes |
| ---: | --- | ---: | --- | --- |
| 1 | `01-natural.lut` | 20 | 0→1.000, 35→1.998 | Smooth asymptote toward 2.0 |
| 2 | `02-capped-linear.lut` | 4 | 0→1.000, cap 2.0 at ~29 in/s | Straight ramp + hard cap |
| 3 | `03-quadratic.lut` | 16 | 0→1.000, 35→1.998 | Concave-up ramp |
| 4 | `04-offset-linear.lut` | 6 | flat 1.0 to 5 in/s, cap 2.0 ~29 in/s | Offset Linear (kink at 5 in/s) |
| 5 | `05-s-shaped.lut` | 24 | 0→1.000, 35→1.998 | Sigmoid S-curve |
| 6 | `06-uncapped-linear.lut` | 2 | 0→1.333, 35→2.132 | Linear, no cap |
| 7 | `07-precision.lut` | 25 | 0→0.010 (source 0), 35→1.998 | Steep low-speed rise; Y clamped to LUT min 0.01 |
| 8 | `08-jump.lut` | 17 | flat 1.5, jumps near 25–30 in/s to 2.0 | Most speeds static |
| 15 | `15-windows-epp.lut` | 28 | 0→0.431, 35→2.004 | Windows EPP preview; guide says use 1000 Hz polling |
| 16 | `16-power-curve.lut` | 17 | 0→1.465, 35→2.017 | Guide: scale X by in-game FPS/1000; preview at 1000 |

These are `LUT_X`/`LUT_Y` tables in normalized inches/sec and sensitivity
multiplier units; load them with the patched CLI (`maccel set lut-x/lut-y`,
`maccel set mode lut`) or `presets/apply.sh`.

## Presets not provided as LUT (not equivalent on this driver)

| Preset | Why not a static LUT |
| ---: | --- |
| 0 Bypass | Built-in **mode 3 `no_accel`** already is bypass (or empty LUT identity). |
| 9 Modulated Precision | Static curve is identical to Preset 7, **plus Hand Accel Modulation** (sensitivity driven by physical hand acceleration). Our driver is velocity-only; shipping the static curve would omit the defining feature. |
| 10 Modulated Jump | Static curve identical to Preset 8, plus Hand Accel Modulation; same limitation. |
| 11–14 Developer's Curves 1–4 | Each has **two separate H/V curves** (`#FC953A` + `#39DBFD`) and uses Independent Metric / Directional Bias / Dimension. maccel has one shared velocity curve plus only a constant `yx-ratio`; a single LUT cannot reproduce both directional shapes. |
| 17 Hand Accel Sensitivity Modulation | Static sensitivity 1.0; effect exists only via physical acceleration modulation (3D/vector meter), which our driver does not implement. Flat LUT would just be bypass. |

## Relation to built-in maccel modes

- **Preset 0 Bypass** ↔ mode 3 `no_accel`.
- **Preset 1 Natural** ↔ similar to mode 1 `natural`.
- **Preset 2 Capped Linear / 6 Uncapped Linear** ↔ mode 0 `linear`: capped
  linear corresponds to `offset=0` + `output_cap`; uncapped to `offset=0`,
  `output_cap=0` (with `sens-mult` scaled for the 1.333 base).
- **Preset 4 Offset Linear** ↔ mode 0 supports offset, but its non-zero-offset
  formula is `accel·(v−offset)²/v`, not a pure linear ramp; LUT is exact to the
  preview.
- **Preset 5 S-Shaped** ↔ mode 2 `synchronous` / mode 4 `synchronous-gain`.
- **Preset 15 Windows EPP** ↔ mode 0 Linear Windows fit or mode 4 gain fit
  documented in [03](03-modes-and-configuration.md); the LUT file matches
  this preview curve directly.
- Everything velocity-only (1–8, 15, 16) is reproducible by mode 5 LUT; the
  excluded presets need new driver features (hand-accel modulation or
  per-axis H/V curves with bias).

## Verification

- `presets/apply.sh 01-natural` tested live on the current module:
  `maccel get mode` → Look-up Table, `LUT_X/LUT_Y` readback match the file,
  effective `sens-mult` set to 1.6 at 1600 DPI, sysfs MODE=5, then restored to
  daily Linear (`MODE=0`, `sens-mult 0.62`, empty LUT, reset scripts restored,
  profile diff identical).
