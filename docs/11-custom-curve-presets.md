# Custom Curve presets → maccel LUT (modes 5/6)

This tree includes the exact **official Custom Curve 4** preset definitions
and a standalone core helper, `presets/maccel_curve.py`, that parses `.cc4`
and legacy `.ccurve` profiles, evaluates their curves exactly as Custom
Curve does, and generates mode-5 single-table LUTs or mode-6 separate
horizontal/vertical LUTs for maccel.

The helper ports the curve, separate H/V tables, the input speed metric
(`Independent` / `Euclidean`, plus `Max` in the driver), and the recovered
Custom Curve profile stages used by the Developer's Curve presets:
directional bias (`BiasCurve`), input/output smoothing, hand-acceleration
velocity/sensitivity modulation, and the Preset 12 Dimension sensitivity
table. Rotation/angle-snap/inversion and rules remain unported; profiles
that need those features are parsed and shown, but refused for LUT
generation by default.

## Official preset provenance

The 18 definitions were recovered from the installed Custom Curve
application's Avalonia resource bundle at `/Assets/Presets/Preset *.cc4`
(application build 4.8.299) and copied byte-for-byte to
`presets/official/`. `presets/official/manifest.json` records, for every
preset:

- preset id and slug (`00-bypass` … `17-hand-accel-sensitivity-modulation`)
- original application asset path
- local filename
- SHA-256 and byte length.

The helper verifies/uses the original names in `presets/official/`; the
tests also verify every SHA-256. These are official numeric definitions, not
approximations reconstructed from the guide's SVG previews.

## Exact `.cc4` curve model

A `.cc4` curve has control points stored as `x|y|weight` or `x|y|weight|e`
(Edge) and `LeftSlopeMode`/`RightSlopeMode` values `Flat`, `Linear`, or
`Custom` with custom slopes.

The evaluator matches Custom Curve's `CurveViewModel.GetY(double)`:

1. Expand each Edge control point into **three** identical control points
   with effective weight `0.5`; non-Edge weights are clamped to
   `[1e-8, 1.0]`.
2. Build `m + 4` clamped uniform cubic B-spline knots: four zeros, four
   ones, and internal knots `(i - 3) / (m - 3)` for `m` expanded points.
3. Evaluate the degree-3 recursive basis (zero-denominator guard `1e-6`),
   form the weighted X/Y averages, and clamp X between the first and last
   control X.
4. Sample at **512** parameter values `t = i / 511` (`i=0..511`).
5. Endpoint slopes:
   - `Flat` → `0`
   - `Custom` → `CustomLeftSlope` / `CustomRightSlope`
   - `Linear` → slope of the first two / last two samples.
6. `GetY(x)` linearly interpolates between the 512 samples using the app's
   binary search, extrapolates linearly outside the first/last sample with
   the endpoint slope, and clamps negative output to `0`.

The helper additionally clamps Y to the driver LUT range `[0.01, 64]`.
The evaluator was tested against runtime `GetY()` values from the official
application at full double precision for all 18 preset curves (max difference
≤ `4.4e-16`).

### Custom Curve X units and maccel normalization

maccel normalizes input speed to normalized counts/ms at 1000 DPI:

```text
v_norm = raw_counts_per_ms * 1000 / input_dpi
raw_output_sensitivity = sens_mult * (1000 / input_dpi) * LUT_Y(v_norm)
```

- Official presets 1–14 have `UseMouseDpi: true`: the curve X axis is
  **inches/s**, which is exactly `v_norm` when `input-dpi` matches the
  mouse. LUT X is the curve X unchanged and is DPI-independent.
- Presets 0, 15, 16 have `UseMouseDpi: false`: the curve X axis is raw
  **counts/ms**, so `LUT_X = curve_x * 1000 / input_dpi`. Their LUT tables
  depend on the device DPI. Preset 0 is constant, so it is unaffected in
  practice.
- With `sens-mult = input_dpi / 1000`, the effective raw-input sensitivity
  equals `LUT_Y` exactly. The helper/`apply.sh` sets this by default; an
  explicit `SENS_MULT=<value>` override still works.
- `yx-ratio` is set to the profile's required Y/X ratio: `1.0` for official
  presets, or the legacy `.ccurve`/scaled-vertical factor when representable.
- Presets 15 and 16 have `UseFixedTiming: true`; the user guide notes they
  assume a **1000 Hz** polling interval (and Preset 16's Source-engine curve
  is defined at 1000 FPS; scale its velocity points by `FPS / 1000` when
  matching another frame rate). maccel uses actual report timestamps rather
  than a fixed divisor, so keep the device at 1000 Hz for closest matching.

## Mode 6 — separate horizontal/vertical LUTs

Mode 6 reproduces the Custom Curve driver's per-axis curve profile. It has
two independent lookup tables and a `SPEED_METRIC` selector:

- `LUT_X` / `LUT_Y`: horizontal curve (same format as mode 5).
- `LUT_VX` / `LUT_VY`: vertical curve (same format as mode 5).
- `SPEED_METRIC`: `0` = Independent (each axis uses its own normalized
  speed `|dx|/dt` or `|dy|/dt`), `1` = Euclidean (both curves use
  `sqrt(dx^2 + dy^2)/dt`), `2` = Max component.
- Curves are evaluated with the native driver's minimum lookup speed
  `0.01` counts/ms; empty tables are identity (1.0). Rows are prepared with
  the same clamping, sorting, merging, and segment slopes as mode 5.

This behavior was recovered from the native `ccmouaxl.sys` driver and the
application's `DriverProfile` wire struct (research evidence is kept locally
under `.research/customcurve_4.8.299/`, git-excluded). In `FUN_140001000`,
the driver clamps report `dt` to `[0.1, 100]` ms, normalizes movement by
`1000/DPI`, computes axis/magnitude speed according to `DistCalcMode`,
evaluates the 512-sample `TableX`/`TableY` curves (linear interpolation,
slope extrapolation past index 511, result clamped to `[1e-9, 100]`), and
multiplies the signed normalized movement by each curve and the output
sensitivity factor. Mode 6 preserves the exact curve/motion semantics for Developer's Curve
1–4. In addition to H/V tables and `SPEED_METRIC`, mode 6 carries the
recovered driver stages:

- `BIAS_MODE` (0–1) + `BIAS_TABLE` (128 samples across 0–90°): geometric
  blend of the H/V sensitivities by movement angle (from `BiasCurve`).
- `IN_SMOOTH` / `OUT_SMOOTH` (coefficients `-ln(2)/time_ms`), with
  per-device two-state filters matching the native driver recurrence.
- `SMOOTH_HAND`, `HAND_AXL_SCALE`, `HAND_AXL_CAP`, `HAND_AXL_MODE`
  (0 deceleration / 1 acceleration), `HAND_AXL_TARGET` (0 off / 1 velocity
  / 2 sensitivity).
- `DIMENSION_TARGET` (0 off / 1 velocity / 2 sensitivity) +
  `DIMENSION_TABLE` (360 degrees). The Preset 12 Dimension table is
  reproduced from the recovered `DriverProfile` data.

With all stage parameters at their defaults these reduce exactly to the
original mode-6 H/V path (Preset 11). The helper refuses only Preset 9
(`HandAccelScale=-2` uses a different hand-detector smoothing value that
was not recovered as a formula), while Developer's Curve 1–4 (11–14) and
Presets 10/17 are supported.

Mode 5 and mode 6 both allow at most 128 rows per table; the driver clamps
X to `[0, 16384]`, Y to `[0.01, 64]`, sorts rows, and merges rows whose X
difference is less than `0.0001` (later Y wins). The helper generates each
table as follows:

1. Build the exact clamped target polyline in LUT-X space from all 512
   curve samples, extrapolation endpoints, domain endpoints, and clamp
   crossings.
2. Trim constant leading/trailing tails (the driver holds the first/last
   point flat, so this is exact).
3. Run priority-queue Ramer–Douglas–Peucker splitting at maximum deviation,
   with continuous split positions when target vertices are closer than the
   driver minimum X spacing. Segments narrower than `0.0001` are respected;
   a small margin (`1e-8`) guarantees rounded values survive the driver
   merge rule.
4. Refine Y coordinates with minimax coordinate descent and adjacent-pair
   refinement to reduce worst-case error.
5. Format X/Y with up to 9 decimal places, **always keeping a decimal
   point** (a bare integer is raw fixed-point in `params.h`), and verify via
   an exact Python model of the driver's fixed-point preparation and
   evaluation.

Static `.lut` files in `presets/` are generated at `DPI=1600` with these
settings. For `UseMouseDpi: false` profiles (15/16), `apply.sh` and
`maccel_curve.py apply` regenerate the table for the live `INPUT_DPI`
instead of relying on the 1600-DPI reference file.

### Generated table errors

Worst-case driver-LUT error against the exact Custom Curve target on
`[0, 16384]` at 1600 DPI (from `generate --format json`):

| Preset | File | LUT points | Max error |
| ---: | --- | ---: | ---: |
| 0 Bypass | `00-bypass.lut` | 1 | 0 |
| 1 Natural | `01-natural.lut` | 128 | `1.304e-05` |
| 2 Capped Linear | `02-capped-linear.lut` | 2 | `2.068e-09` |
| 3 Quadratic | `03-quadratic.lut` | 128 | `1.208e-05` |
| 4 Offset Linear | `04-offset-linear.lut` | 2 | `5.561e-09` |
| 5 S-Shaped | `05-s-shaped.lut` | 128 | `1.525e-05` |
| 6 Uncapped Linear | `06-uncapped-linear.lut` | 2 | `1.774e-07` |
| 7 Precision | `07-precision.lut` | 128 | `3.553e-05` |
| 8 Jump | `08-jump.lut` | 128 | `4.275e-04` |
| 10 Modulated Jump H/V | `10-modulated-jump.hv` | 128 | `3.916e-04` |
| 11 Developer's Curve 1 (H) | `11-developers-curve-1.hv` | 128 | `1.745e-05` |
| 11 Developer's Curve 1 (V) | `11-developers-curve-1.hv` | 128 | `1.620e-05` |
| 12 Developer's Curve 2 (H) | `12-developers-curve-2.hv` | 128 | `3.062e-05` |
| 12 Developer's Curve 2 (V) | `12-developers-curve-2.hv` | 128 | `1.417e-05` |
| 13 Developer's Curve 3 (H) | `13-developers-curve-3.hv` | 128 | `1.338e-05` |
| 13 Developer's Curve 3 (V) | `13-developers-curve-3.hv` | 1 | `0` |
| 14 Developer's Curve 4 (H) | `14-developers-curve-4.hv` | 128 | `3.062e-05` |
| 14 Developer's Curve 4 (V) | `14-developers-curve-4.hv` | 128 | `1.620e-05` |
| 15 Windows EPP | `15-windows-epp.lut` | 128 | `2.205e-04` |
| 16 Power Curve | `16-power-curve.lut` | 128 | `2.774e-05` |
| 17 Hand Accel Sensitivity | `17-hand-accel-sensitivity-modulation.hv` | 1 | `4.7e-11` |

Presets 8 and 15 are the largest errors because of the very steep Jump
transition (min-width driver segment constraint) and the many Edge corners
in the Windows EPP curve, respectively. Presets 2, 4 and 6 are essentially
exact linear/segment tables. Preset 0 (single point 1.0) is also equivalent
to mode 3 `no_accel` or an empty LUT; its `.lut` is provided for completeness.

## Supported official presets

Apply with the helper wrapper:

```bash
presets/apply.sh --list
presets/apply.sh 01-natural                 # exact scaling, live DPI
SENS_MULT=0.8 presets/apply.sh 05-s-shaped  # override global sensitivity
maccel set mode linear; maccel set param sens-mult 0.62   # back to daily
```

`presets/apply.sh` delegates to `presets/maccel_curve.py apply`, which
reads live `INPUT_DPI`, regenerates the LUT for the selected mode, writes
the sysfs parameters, and writes the matching reset scripts in
`/var/opt/maccel/resets/`.

Mode 5 writes `LUT_X`, `LUT_Y`, `MODE=5`, `SENS_MULT`, and `YX_RATIO`.
Mode 6 additionally writes `LUT_VX`, `LUT_VY`, `SPEED_METRIC`, the stage
parameters (`BIAS_*`, `*_SMOOTH`, `HAND_AXL_*`, `DIMENSION_*`), and sets
`MODE=6`. The reset scripts are:

- `set_last_LUT_X_value.sh` / `set_last_LUT_Y_value.sh` (raw comma-separated
  fixed-point horizontal table in quotes; mode 5 uses the same two files)
- `set_last_LUT_VX_value.sh` / `set_last_LUT_VY_value.sh` (vertical table,
  mode 6 only)
- `set_last_SPEED_METRIC_value.sh` (`0` Independent or `1` Euclidean,
  mode 6 only)
- `set_last_BIAS_MODE_value.sh`, `set_last_BIAS_TABLE_value.sh`,
  `set_last_IN_SMOOTH_value.sh`, `set_last_OUT_SMOOTH_value.sh`,
  `set_last_SMOOTH_HAND_value.sh`, `set_last_HAND_AXL_*_value.sh`,
  `set_last_DIMENSION_*_value.sh` (mode 6 stage parameters; tables cleared
  to newline when disabled)
- `set_last_MODE_value.sh` (`5` or `6`)
- `set_last_SENS_MULT_value.sh` (raw fixed-point `input-dpi/1000` or override)
- `set_last_YX_RATIO_value.sh` (profile ratio; `1.0` for mode 6).

| Preset | Slug / static file | Curve summary | LUT notes |
| ---: | --- | --- | --- |
| 0 | `00-bypass` / `00-bypass.lut` | flat 1.0 | mode 3 `no_accel` is equivalent |
| 1 | `01-natural` / `01-natural.lut` | 0→30 in/s, 0.5→1.0 | smooth asymptote |
| 2 | `02-capped-linear` / `02-capped-linear.lut` | 0→30 in/s, 0.5→1.0 | linear + cap |
| 3 | `03-quadratic` / `03-quadratic.lut` | 0→30 in/s, 0.5→1.0 | mid point at 15,0.5 |
| 4 | `04-offset-linear` / `04-offset-linear.lut` | 5→30 in/s, 0.5→1.0 | flat below 5 in/s |
| 5 | `05-s-shaped` / `05-s-shaped.lut` | 0→30 in/s, 0.5→1.0 | S-curve |
| 6 | `06-uncapped-linear` / `06-uncapped-linear.lut` | 0→30 in/s, 0.5→0.75 | RightSlope Linear continues; LUT clamps at Y=64 |
| 7 | `07-precision` / `07-precision.lut` | 0→60 in/s, 0→1.0 | duplicate X=0 points; low Y clamps to LUT min 0.01 |
| 8 | `08-jump` / `08-jump.lut` | 0→40 in/s, 1.0→1.333 | steep jump near X=40 |
| 10 | `10-modulated-jump` / `10-modulated-jump.hv` | H/V same, hand acceleration (scale 1, cap 4, acceleration trigger) | mode 6 H/V stages |
| 11 | `11-developers-curve-1` / `11-developers-curve-1.hv` | H 0→30 in/s, 0.333→1.0; V 0.4995→1.0; Independent metric | mode 6 dual H/V LUT (`SPEED_METRIC=0`); `.hv` stores X/Y/VX/VY/METRIC |
| 12 | `12-developers-curve-2` / `12-developers-curve-2.hv` | H/V separate; bias curve, input 20 ms/output 2 ms smoothing, hand accel -1/3.5, Dimension sensitivity 0.9–1.0 | full mode-6 Developer's Curve pipeline; `SPEED_METRIC=1` |
| 13 | `13-developers-curve-3` / `13-developers-curve-3.hv` | H separate/V constant; bias 100% linear, input 15 ms smoothing | full mode-6 Developer's Curve pipeline |
| 14 | `14-developers-curve-4` / `14-developers-curve-4.hv` | H/V separate; bias 100% linear, input 20 ms smoothing | full mode-6 Developer's Curve pipeline |
| 15 | `15-windows-epp` / `15-windows-epp.lut` | curve X 1.505→500 counts/ms, Y 0.568→2.642; custom right slope `4.747e-5` | `UseMouseDpi:false`, `UseFixedTiming:true`; static file assumes DPI=1600 |
| 16 | `16-power-curve` / `16-power-curve.lut` | curve X 0→500 counts/ms, Y 0→1.364; custom right slope `1.0193e-4` | `UseMouseDpi:false`, `UseFixedTiming:true`; static file assumes DPI=1600; guide FPS scaling |
| 17 | `17-hand-accel-sensitivity-modulation` / `17-hand-accel-sensitivity-modulation.hv` | constant H/V curve; hand acceleration sensitivity target | mode 6 H/V stages |

These `.lut` files are in the same `X=…` / `Y=…` line format used by the
patched CLI (`maccel set lut-x/lut-y`). Mode-6 `.hv` files add `VX=…`,
`VY=…`, and `METRIC=independent|euclidean` lines. Comments at the top
record source, SHA-256, DPI scope, point count, and max error.

## Official presets not representable by the current modes

The helper refuses these without `--allow-unsupported`, listing the exact
features from the `.cc4`:

| Preset | Why not supported exactly |
| ---: | --- |
| 9 Modulated Precision | `HandAccelScale=-2` uses a different hand-detector smoothing value (`-0.06714096873072241` vs the recovered default `-0.09495166856985553`) that is not reproduced by the helper. |

Presets 10 and 17 are supported through the same hand-acceleration stage,
and Developer's Curve 1–4 (11–14) are all supported. Other non-core features
(rotation, angle snapping, axis inversion, rules/hotkeys) remain refused.
`--allow-unsupported` can still generate a static table from the X curve
for inspection/experiments; the output is marked as partial/warning and is
**not** equivalent to the official preset.

## Legacy `.ccurve` (Custom Curve 3) support

`maccel_curve.py` also accepts legacy `.ccurve` files (for `show`, `eval`,
`generate`, `apply`, and `plot`). The format has six curve rows plus
optional settings rows:

```text
row 1: horizontal X values (whitespace separated)
row 2: horizontal Y values
row 3: horizontal corner flags (0/1)
row 4: vertical X values
row 5: vertical Y values
row 6: vertical corner flags (0/1)
rows 7+: legacy settings (ratio, rotation, metric, fixed timing, ...)
```

The conversion matches the observed Custom Curve 4 importer behavior:

- each retained point gets `Weight=0.5`; a corner flag `1` becomes `Edge`
  (which expands to three control points in the CC4 evaluator);
- for an axis with 3 or more points, the **last input point is not kept as
  a control point** — it is used only to compute the trailing right slope;
  for exactly 2 points both are kept;
- `LeftSlopeMode=Flat`; `RightSlopeMode=Custom`; the right slope is computed
  from that axis's last two original input points and clamped to `[-1, 1]`;
  if `dx == 0`, `dy != 0` gives `±1` and `dx == dy == 0` gives `NaN` (the
  helper rejects NaN slope during LUT generation);
- `UseMouseDpi=false`, so LUT X is scaled from raw counts/ms by
  `1000 / input_dpi` and regenerated for the live DPI by `apply`;
- first legacy settings line token 0 is the vertical/horizontal scaling
  ratio. When the vertical curve is a scalar multiple of the horizontal
  curve and the metric is Euclidean, the helper uses mode 5 with maccel's
  `yx-ratio`; otherwise (separate shapes, or Independent metric) it uses
  mode 6 with both generated tables;
- second legacy settings line token 0 selects the metric (`0` = Independent,
  otherwise Euclidean). Independent uses mode 6 with `SPEED_METRIC=0`;
  Euclidean uses mode 5 when proportional and mode 6 when the vertical shape
  differs;
- other recognized legacy settings set rotation, bias, or fixed timing.
  Nonzero rotation is reported as unsupported; bias uses the default linear table; fixed timing is noted
  because maccel uses measured report timing (keep 1000 Hz assumptions);
- legacy settings are informational and stored/shown by the helper; their
  raw lines are printed by `show`.

The earlier `maccel_curve` clone in this project treated `.ccurve` points as
a Bézier control polygon; that was approximate. The helper now reproduces
the official importer's B-spline conversion and was tested against runtime
Custom Curve 4 `GetY()` values for the legacy sample embedded in the
upstream test (including duplicate X values) and additional corner/slope/
ratio fixtures.

## Standalone helper usage

```bash
python3 presets/maccel_curve.py list                 # all 18 presets + LUT status
python3 presets/maccel_curve.py list --json
python3 presets/maccel_curve.py show 1               # points, slopes, features, notes
python3 presets/maccel_curve.py show path/to/file.ccurve --dpi 1600
python3 presets/maccel_curve.py eval 1 0 10 30        # exact app GetY(x) samples
python3 presets/maccel_curve.py eval 1 0.0 10.0 --lut-x --dpi 1600
python3 presets/maccel_curve.py generate 01-natural --out presets/01-natural.lut
python3 presets/maccel_curve.py generate /path/file.ccurve --dpi 1600 --format json
python3 presets/maccel_curve.py generate 15-windows-epp --dpi 3200 --format raw
python3 presets/maccel_curve.py generate 11 --out presets/11-developers-curve-1.hv
python3 presets/maccel_curve.py apply 11        # mode 6 H/V + SPEED_METRIC + reset scripts
presets/apply.sh 11-developers-curve-1        # same apply wrapper for mode 6
python3 presets/maccel_curve.py apply 15-windows-epp  # live sysfs + reset scripts
python3 presets/maccel_curve.py apply 05-s-shaped --dry-run --sysfs-dir /tmp/fake
python3 presets/maccel_curve.py plot 05-s-shaped /tmp/s-shaped.svg
```

Preset lookup accepts id (`1`), two-digit id (`01`), full slug
(`01-natural`), slug suffix (`natural`, `windows-epp`), or a filesystem path
to `.cc4`/`.ccurve`. `--format lut` emits decimal `X=`/`Y=` lines (with a dot
in every value); `--format raw` emits comma-separated raw fixed-point
integers for direct sysfs use; `--format json` includes metadata, points,
raw values, prepared rows, slopes, and worst-case error.

`apply` writes sysfs directly (default `/sys/module/maccel/parameters`) and
reset scripts (default `/var/opt/maccel/resets`) using the same raw
fixed-point format as the patched CLI. It prints the previous values and a
restore command. `--sysfs-dir` and `--reset-dir` allow safe dry-run/fake
testing; `--no-reset-scripts` skips persistence if desired.

## Verification

- `cd driver && make test` — 94 driver tests passing, including mode-6
  H/V tables (Independent/Euclidean/Max, DPI normalization, sign handling,
  sorting/merging/clamping, metric sanitization), bias/dimension/smoothing/
  hand-acceleration stages, and mode-5 regression tests.
- `python3 -m unittest discover -s presets/tests -v` — 32 helper tests,
  including:
  - all 18 official `.cc4` curves against full-precision application
    `GetY()` runtime reference samples (X and Y curves)
  - legacy `.ccurve` fixtures against application reference samples
  - exact legacy conversion semantics (last-point slope anchor, Edge flags,
    slope clamp, ratio/yx-ratio, mode-5/mode-6 classification and
    Independent metric)
  - fixed-point formatting/parsing, driver sort/clamp/merge/slope/evaluation
    simulation
  - LUT size, driver spacing, static-file equality, max-error bounds, and
    DPI scaling (including preset 11–14 H/V static files and mode-6 apply)
  - fake-sysfs apply + reset-script contents and CLI commands.
- The Python driver simulation was also checked against a C harness compiled
  directly with `driver/accel.h`/`driver/accel/lut.h`; all evaluated raw
  fixed-point values matched exactly.
- Preset 11–14 mode-6 output was compared with the exact native
  `DriverProfile` tables and `FUN_140001000` double pipeline using the same
  input sequences; the fixed-point implementation matched within 1 count,
  and table-fit errors are `<= 3.1e-5` for Developer's Curve presets.
- Live verification on this machine (2026-12-25): `presets/apply.sh
  01-natural` and `presets/apply.sh 15-windows-epp` at live 1600 DPI wrote
  `MODE=5`, `SENS_MULT=6871947674` (1.6), `YX_RATIO=4294967296`, and the
  expected 128-row raw LUT tables (`maccel get mode` → Look-up Table;
  sysfs readback and reset scripts matched the generated raw values). Daily
  state was restored exactly: `MODE=0`, `SENS_MULT=2662879724` (0.62),
  `YX_RATIO=4294967296` (1.0), `INPUT_DPI=6871947673600` (1600), empty
  `LUT_X`/`LUT_Y`, and the original 7 reset scripts. Mode 6 was verified in
  driver userspace tests (64-bit and 32-bit), clean kernel module build,
  helper tests, and patched CLI build/apply checks; loading the rebuilt
  module for live probing requires root (see docs/06).
