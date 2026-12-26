# Modes and configuration

All modes share: DPI normalization (`×1000/input-dpi` applied to movement
and speed), `sens-mult` (global), `yx-ratio`, optional angle rotation, and
the sanitization bounds in [02](02-architecture-and-driver.md). Switching
mode never touches other modes' parameters.

| MODE | Name | CLI (0.7.0) | Character |
| --- | --- | --- | --- |
| 0 | `linear` | `linear` | Sensitivity ramps linearly with speed, hard cap — **daily profile** |
| 1 | `natural` | `natural` | Exponential-decay approach to a limit |
| 2 | `synchronous` | `synchronous` | S-curve in log-speed around `SYNC_SPEED` |
| 3 | `no_accel` | `no-accel` | 1× (plus sens-mult/DPI only) |
| 4 | `synchronous_gain` | `synchronous-gain` | Integrated S-curve (Raw Accel parity), LUT — alternative |
| 5 | `lut` | `lut` | Custom user look-up table (≤128 points, linear interpolation, flat ends); prepared + precomputed slopes |
| 6 | `hv_lut` | `hv-lut` | Separate horizontal/vertical look-up tables with Independent, Euclidean, or Max speed metric |

## Mode 0 — Linear (daily)

```text
sens(v) = 1 + min(accel · (v-offset)² / v, cap-1)      v > offset
        = 1                                            v ≤ offset
```
Fresh preparations with `offset == 0` use the fast path `accel·v`.
Params: `ACCEL`, `OFFSET`, `OUTPUT_CAP` (+0 = uncapped semantics upstream).

**Current daily live profile (restored after experiments):** Linear,
accel 0.15, offset 0, cap 3.9, **sens-mult 0.62** (user-tuned), input-dpi
1600 (G305), yx-ratio 1.0, MODE=0. Effective range at 1600 DPI: ~0.39×
low → ~1.51× high. (The earlier 0.65 observation and 0.91 Windows-equivalent
fit are kept below as reference.)

### Windows-EPP fitting (how the daily sens-mult was derived)

Windows 11 EPP at pointer speed 10/20 ≈ 0.57× at low speed rising to a
~2.2× plateau. Because maccel scales movement by `1000/1600 = 0.625`,
matching Windows needs `sens-mult = 0.57/0.625 ≈ 0.91` for a true Windows
feel; the user's tuned daily value is 0.65 (slightly slower/heavier than
stock Windows at pointer speed 10, their preference). Measured check:
`dx 40` in → 20.4 out at sens-mult 0.6.

For the closer gain-mode fit, the reference is Raw Accel's published
default Windows EPP velocity curve (input counts/ms → output velocity):
`(1.505035, 0.85549892)`, `(4.375, 3.30972978)`,
`(13.51, 15.17478447)`, `(140, 354.7026875)` (plus `(0,0)`, piecewise
linear, last segment extrapolated). Its sensitivity `y/x` runs from 0.568
at low speed to ~2.58 at high speed; earlier notes used a simplified ~2.2
plateau. Exercising the exact fixed-point driver against those points
showed the old gain fit had log-RMSE 0.078 in effective sensitivity. The
closest fit found is **gamma 0.5, smooth 0.03, motivity 2.2,
sync-speed 3.65, sens-mult 2.0** (log-RMSE 0.031 over 0.05–300 counts/ms,
low-speed value 0.568, high-speed within ~1–2%). `smooth ≤ 0.03125` selects
the linear-clamp branch, which avoids fixed-point `pow`/`tanh` drift seen
at `smooth 0.05` (where driven fixed-point output diverged 26% at 10
counts/ms despite a good floating-point fit). The remaining max ~15% error
is at the sharp 2 counts/ms kink where the single S-curve cannot reproduce
Windows' piecewise-linear velocity corner.

```bash
maccel set mode linear
maccel set all linear 0.15 0.0 3.9
maccel set param sens-mult 0.91   # exact Windows-equivalent at 1600 DPI
maccel set param input-dpi 1600
maccel set param yx-ratio 1.0
```

GNOME must stay `accel-profile flat`, speed 0.0 (see fedora/README).

## Mode 4 — Synchronous Gain

The S-curve is interpreted as the **slope of output velocity** and
integrated (Raw Accel's Synchronous Gain):

```text
g(v)   = synchronous S-curve (bounded [1/motivity, motivity], centred at sync_speed)
v_out  = ∫ g(u) du        (tabulated: 97 log-spaced points, 0.125–512 c/ms)
sens(v)= v_out / v        (running average of g — rises slowly, no hard plateau)
```

Params: `SYNC_GAIN_GAMMA`, `SYNC_GAIN_SMOOTH`, `SYNC_GAIN_MOTIVITY`,
`SYNC_GAIN_SPEED` (defaults 1.0 / 0.5 / 1.5 / 5.0). The LUT is rebuilt only
when a gain parameter (or any parameter, via re-prepare) is written — tens
of µs — never per report. Lookup is one bit-scan octave + shift-based
interpolation + one divide; speeds below 2⁻³ c/ms return a precomputed
constant, and speeds above 2⁹ c/ms use an overflow-safe linear extrapolation.
Sanitization caps `SYNC_GAIN_SPEED`/`SYNC_SPEED` at 16384 counts/ms.

**Configuring (locally patched CLI 0.7.0 installed at `/usr/bin/maccel`):**

```bash
maccel set all synchronous-gain <GAMMA> <SMOOTH> <MOTIVITY> <SYNC_SPEED>
maccel set param sync-gain-gamma 1.0        # or one at a time:
maccel set param sync-gain-smooth 0.5
maccel set param sync-gain-motivity 1.5
maccel set param sync-gain-speed 5.0
maccel set mode synchronous-gain            # ← separate step! set all ≠ activate
maccel get mode / get all synchronous-gain
maccel set mode linear                      # back to daily
```

Important: `set all synchronous-gain …` only writes that curve's
parameters. The mode switch (`set mode synchronous-gain`) is a separate
command — omitting it leaves the previous mode active (this bit once during
testing; `maccel get mode` always shows what's really running).

**Gain-mode profiles evaluated (2026-12-22):**

1. **Flat 1:1 evaluation profile (documented alternative; daily is Linear).**
   The user normally disables Enhance Pointer Precision on Windows, so the
   live mode-4 profile is set to reproduce a constant 1:1 response while
   still exercising Synchronous Gain:
   `gamma 0.5, smooth 0.03, motivity 1.01, sync-speed 16384,
   sens-mult 1.616` at 1600 DPI. `motivity 1.01` is the sanitized minimum
   (curve floor `1/1.01`), `sync-speed 16384` is far above any real mouse
   speed so the gain curve stays at that floor, and `sens-mult 1.616 =
   (1/0.625)·1.01` cancels the 1600-DPI normalization. Exact fixed-point
   measurement gives effective raw sensitivity `1.0001` at every speed from
   0.005 to 1000 counts/ms.
2. **Windows EPP accelerated fit (previous live profile, reference).**
   `gamma 0.5, smooth 0.03, motivity 2.2, sync-speed 3.65, sens-mult 2.0`:
   exact fixed-point log-RMSE 0.031 against the Raw Accel Windows EPP
   velocity points (0.05–300 counts/ms; low 0.568, high within 1–2%).
3. **Saved Linear-profile match (alternative).**
   To make mode 4 track the saved daily Linear mode (accel 0.15, offset 0,
   cap 3.9, sens-mult 0.65 at 1600 DPI): `gamma 0.5, smooth 0.03,
   motivity 2.013, sync-speed 3.094, sens-mult 1.367` — exact fixed-point
   log-RMSE 0.048. Synchronous Gain has an S-shape/asymptotic approach and
   cannot duplicate Linear's hard cap, so its error is largest at the
   30–40 counts/ms corner (~13%) and high speeds overshoot ~5%.

`Smooth ≤ 0.03125` selects the linear-clamp branch, avoiding fixed-point
`pow`/`tanh` precision drift seen with `smooth 0.05`. Gain mode at defaults
feels slow because its low-speed factor is `1/motivity` compounded through
sens-mult and the 0.625 DPI factor. The saved Linear profile is at
`~/maccel-backups/20261222-101331-linear-pre-gain/` (see
[08](08-rollback-and-troubleshooting.md)) and restores in one command.

**Sysfs-only path** (only needed with the old upstream 0.6.0 CLI; the
`fedora/install.sh --with-cli` default now installs the gain-capable 0.7.0
CLI): raw fixed-point (`2^32` = 1.0) or decimal writes to
`/sys/module/maccel/parameters/{SYNC_GAIN_*,MODE}` — see root README.

## Mode 5 — Custom LUT (look-up table)

Integrated from the community `AlexanderVanDamme/maccel feature/lut-mode`
fork, hardened for this tree. Sensitivity is read directly from a user
table: input speed (normalized counts/ms at 1000 DPI) → **sensitivity
multiplier**, linear interpolation between points, flat below the first and
above the last point (same default "Flat / Limit" end behaviour as Custom
Curve). Up to **128 points**. Mode 6 adds separate H/V tables; modes 0–4 are
unchanged and mode 5 remains compatible.

### Configuration — patched CLI (installed) or sysfs

```bash
maccel set lut-x "0.0,10.0,50.0,500.0"   # X = speeds (counts/ms @1000 DPI)
maccel set lut-y "0.5,0.5,4.0,4.0"       # Y = one sensitivity per X
maccel get lut-x                         # raw fixed-point readback
maccel get lut-y
maccel set mode lut                      # MODE=5 (writes MODE reset script)
maccel get mode                          # -> Look-up Table (+ Preset: <id-slug>)
maccel set mode linear                   # back to daily Linear
```

Official presets applied through `presets/maccel_curve.py`/`presets/apply.sh`
also write the `PRESET` sysfs parameter (e.g. `07-precision`, `12-developers-curve-2`)
and its reset script. `maccel get mode` prints it as `Preset: <id-slug>` right
under the mode title. Changing `MODE` or manually editing a LUT/stage table
clears `PRESET` so stale metadata is not shown.

The local CLI patch (`patches/01-cli-lut.patch`, applied automatically by
`fedora/install.sh --with-cli`) adds `lut` and `hv-lut` modes,
`set/get lut-x/lut-y`, `set/get lut-vx/lut-vy`, `set/get speed-metric`,
the full set of H/V LUT stage parameters, and LUT/H-V tabs in the TUI. The
H/V TUI screen shows the common parameters plus editable fields for
`BIAS_MODE`, `IN_SMOOTH`, `OUT_SMOOTH`, `SMOOTH_HAND`, `HAND_AXL_SCALE`,
`HAND_AXL_CAP`, `SPEED_METRIC`, `HAND_AXL_MODE`, `HAND_AXL_TARGET`, and
`DIMENSION_TARGET`; selecting an item and pressing `i`/Enter edits it and
persists the matching reset script. `maccel get all hv-lut` prints the
same scalar stage parameters and `maccel set all hv-lut` writes them in
one call. Table arrays (`LUT_*`, `BIAS_TABLE`, `DIMENSION_TABLE`) remain
available through the dedicated CLI commands, helper, or sysfs. The TUI
sensitivity graph now reads the live `LUT_X`/`LUT_Y` and `LUT_VX`/`LUT_VY`
sysfs tables on each refresh, so mode-5 LUT and mode-6 H/V curves render
the actual table shapes (the mode-6 bias/smoothing/hand/Dimension runtime
stages are direction/time dependent and are not part of the speed-only
graph). It writes
reset scripts for `LUT_X`, `LUT_Y` (and `LUT_VX`, `LUT_VY`,
`SPEED_METRIC`, and the mode-6 stage parameters), and `MODE`
automatically. Stock 0.7.0 CLI backups lack this support (sysfs fallback
below follows the same wire format):

```bash
P=/sys/module/maccel/parameters
echo "0.0,10.0,50.0,500.0" > $P/LUT_X
echo "0.5,0.5,4.0,4.0"     > $P/LUT_Y
echo 5 > $P/MODE
# back to daily:
echo 0 > $P/MODE
echo > $P/LUT_X; echo > $P/LUT_Y          # clear table (empty = identity)
```

- **Value syntax:** the same as every maccel parameter — **decimals need a
  dot** (`10.0` = 10.0, `0.5` = 0.5); a plain integer is raw fixed point
  (`10` = 10/2³², `4294967296` = 1.0). Comma-separated, spaces allowed,
  empty/blank clears the table (in which case mode 5 is identity 1.0).
- **Validation / sanitization:** malformed tokens, more than 128 entries,
  or negative-invalid decimals are rejected with `-EINVAL` and the previous
  table is kept. Valid rows are clamped (X to `[0, 16384]`, Y to
  `[0.01, 64]`), sorted by X, and rows closer than `0.0001` c/ms are
  merged (later Y wins). This prevents negative/zero Y from freezing or
  inverting the pointer, and keeps precomputed slopes finite.
- **Prepared performance:** the sorted table, clamped Y values and
  per-segment slopes are built in `synchronous`-style prepared config at
  parameter-write time and published under the same seqlock; a report does
  one bounded binary search (≤ 7 steps) + one multiply, no divide, no
  allocation. Bench: **55.8 ns/report** prepared (Linear 58.4, gain 66.9 in
  the same run).
- **CLI support:** the installed CLI is the locally patched 0.7.0
  (`patches/01-cli-lut.patch`) and handles mode 5, `lut-x`/`lut-y`, and LUT
  reset scripts. The stock backup `/usr/local/bin/maccel-0.7.0-stock.bak`
  (and `/usr/local/bin/maccel-0.6.0.bak`) lack the LUT variant: with those,
  `set mode lut` is rejected and `get mode` falls back to Linear for
  ordinal 5; use sysfs `MODE` in that case.

### Persisting a LUT profile across reboot

The patched CLI's `set lut-x`, `set lut-y` and `set mode lut` write
`set_last_LUT_X_value.sh`, `set_last_LUT_Y_value.sh` and
`set_last_MODE_value.sh` automatically (verified live; script contains the
kernel-normalized raw table in quotes). `presets/maccel_curve.py apply` (and
`presets/apply.sh`) writes those scripts plus `SENS_MULT` and `YX_RATIO` in
the same raw fixed-point format. Raw sysfs writes do not update reset
scripts; in that case create them yourself in `/var/opt/maccel/resets/`
(udev replays `set_last_*_value.sh` alphabetically, so `LUT_*` run before
`MODE`):

```bash
sudo tee /var/opt/maccel/resets/set_last_LUT_X_value.sh <<'EOF'
echo "0.0,10.0,50.0,500.0" > /sys/module/maccel/parameters/LUT_X;
EOF
sudo tee /var/opt/maccel/resets/set_last_LUT_Y_value.sh <<'EOF'
echo "0.5,0.5,4.0,4.0" > /sys/module/maccel/parameters/LUT_Y;
EOF
sudo tee /var/opt/maccel/resets/set_last_MODE_value.sh <<'EOF'
echo 5 > /sys/module/maccel/parameters/MODE;
EOF
```

(Leave `set_last_MODE_value.sh` writing `0` to return to Linear at boot.)

## Mode 6 — H/V LUT (separate horizontal and vertical curves)

Mode 6 reproduces the recovered Custom Curve driver profile for exact
separate H/V curves. It keeps the mode-5 horizontal table in `LUT_X`/`LUT_Y`
and adds the vertical table in `LUT_VX`/`LUT_VY`, plus `SPEED_METRIC`:

| `SPEED_METRIC` | Name | Input speed for lookup |
| ---: | --- | --- |
| 0 | Independent | Per axis: `abs(dx_norm)/dt` drives H, `abs(dy_norm)/dt` drives V |
| 1 | Euclidean | One magnitude `sqrt(dx_norm² + dy_norm²)/dt` drives both curves |
| 2 | Max component | `max(abs(dx_norm), abs(dy_norm))/dt` drives both curves |

Curves use the same ≤128-point table format, clamping/sorting/merging, and
prepared seqlock design as mode 5. Lookup speed is floored at the native
Custom Curve driver minimum `0.01` counts/ms and report `dt` is clamped to
the native `[0.1, 100]` ms range for mode 6. Empty tables are identity.
This is the mapping for official Preset 11 (Developer's Curve 1:
`InputSpeedMetric=Independent`, separate X/Y curves).

Mode 6 also implements the recovered stage pipeline needed by Developer's
Curve 2–4:

| Parameter(s) | Meaning |
| --- | --- |
| `BIAS_MODE`, `BIAS_TABLE` | Geometric blend of H/V sensitivities by movement angle (128 samples over 0–90°) |
| `IN_SMOOTH`, `OUT_SMOOTH` | `-ln(2)/time_ms` coefficients; per-device two-state input/output filters |
| `SMOOTH_HAND`, `HAND_AXL_SCALE`, `HAND_AXL_CAP` | Hand-acceleration detector/modulation; `HAND_AXL_MODE` 0 = deceleration trigger, 1 = acceleration trigger |
| `HAND_AXL_TARGET` | 0 = off, 1 = velocity modulation, 2 = sensitivity modulation |
| `DIMENSION_TARGET`, `DIMENSION_TABLE` | 0 = off, 1 = velocity scaling, 2 = sensitivity scaling; 360° table |

All stage filters are per-device runtime state (reset on config generation
change or dropped frames) and prepared under the same seqlock as the LUTs.
Rotation/snap/inversion remain outside mode 6 and are refused by the
helper. Preset 9 is refused because its hand-detector smoothing differs
from the recovered default; Presets 10–17 (including all four Developer's
Curve presets 11–14) are supported through helper apply.

```bash
maccel set lut-x "<horizontal speeds>"   # same format as mode 5
maccel set lut-y "<horizontal sensitivities>"
maccel set lut-vx "<vertical speeds>"
maccel set lut-vy "<vertical sensitivities>"
maccel set speed-metric 0                # 0 Independent, 1 Euclidean, 2 Max
maccel set mode hv-lut                   # MODE=6
maccel get mode                           # -> H/V Look-up Table (+ Preset: <id-slug>)
maccel get lut-vx; maccel get lut-vy; maccel get speed-metric
maccel set mode linear                   # back to daily Linear
```

Sysfs fallback:

```bash
P=/sys/module/maccel/parameters
echo "<H speeds>" > $P/LUT_X
echo "<H sens>"   > $P/LUT_Y
echo "<V speeds>" > $P/LUT_VX
echo "<V sens>"   > $P/LUT_VY
echo 0            > $P/SPEED_METRIC
echo 6            > $P/MODE
# back to daily:
echo 0 > $P/MODE
: > $P/LUT_X; : > $P/LUT_Y; : > $P/LUT_VX; : > $P/LUT_VY
```

`presets/maccel_curve.py apply 11` / `presets/apply.sh
11-developers-curve-1` generates both 128-point tables, selects
`SPEED_METRIC=0`, sets exact Custom Curve scaling (`sens-mult =
input-dpi/1000`, `yx-ratio=1.0`), and writes all reset scripts including
`PRESET`. Apply Presets 12–14 with the same helper:

```bash
presets/apply.sh 12-developers-curve-2   # bias + smoothing + hand + Dimension
presets/apply.sh 13-developers-curve-3   # bias + input smoothing
presets/apply.sh 14-developers-curve-4   # bias + input smoothing
```

The helper writes the stage parameters and reset scripts automatically;
they can also be inspected/written directly under
`/sys/module/maccel/parameters/`. The patched CLI/TUI exposes them as
first-class fields/commands, for example:

```bash
maccel get all hv-lut
maccel set param speed-metric 1
maccel set all hv-lut 1.0 -0.034657359 -0.34657359 \
  -0.094951669 -1.0 3.5 0 1 1 2
maccel tui   # H/V Look-up Table screen: common + all stage parameters
```

### Importing a Custom Curve (mouseacceleration.com) profile

From the Custom Curve user guide: its graph is **input velocity (X) →
sensitivity multiplier (Y)** applied to each mouse input packet; the curve
is a weighted cubic B-spline through control points; offset/slope
default to **Flat / Limit**; input metric is **Euclidean** by default and
output normalization uses **Sensitivity**. Those map directly to this LUT
mode with Euclidean speed (`input_speed`), flat ends, and a direct Y
multiplier. Mode 5 supports the single Euclidean curve; mode 6 adds
separate H/V curves and the Independent/Euclidean/Max input metric.
Mode 6 also reproduces the recovered profile stages for the Developer's
Curve presets (bias, smoothing, hand-accel modulation, Dimension
sensitivity). Features still not reproduced: angle snapping,
rotation/inversion, rules/profile hotkeys, and the non-default
hand-detector smoothing of Preset 9.

The exact official `.cc4` preset definitions and a standalone core helper
are bundled in this repo:

```bash
python3 presets/maccel_curve.py list          # official presets + LUT status
python3 presets/maccel_curve.py show 1        # exact curve points/slopes/features
python3 presets/maccel_curve.py generate 1 --out /tmp/preset1.lut
python3 presets/maccel_curve.py apply 1       # sysfs + reset scripts, live DPI
presets/apply.sh 01-natural                   # same apply helper wrapper
SENS_MULT=0.8 presets/apply.sh 05-s-shaped    # override global sensitivity
python3 presets/maccel_curve.py generate /path/profile.ccurve --dpi 1600
```

The helper implements the exact Custom Curve 4 weighted cubic B-spline
evaluator (including Edge points, Flat/Linear/Custom slopes, 512 samples and
the application's `GetY` interpolation) and converts legacy `.ccurve` files
using the same mapping as Custom Curve 4 (Weight 0.5, corner flag → Edge,
trailing point as right-slope anchor, right slope clamped to `[-1,1]`).
Mode-5 single LUTs and mode-6 H/V LUTs are generated at ≤128 points per
table with driver-safe X spacing and Y clamping.

Alignment with maccel's 1000-DPI normalization:

- maccel sees normalized speed `v_norm = v_raw * 1000 / input_dpi` and
  outputs `raw * (1000/input_dpi) * sens_mult * LUT_Y(v_norm)`.
- For a Custom Curve profile whose Y is the desired raw-input multiplier
  `S(v_raw)` at a mouse of `dpi`: when Custom Curve uses raw counts/ms
  (`UseMouseDpi: false`), `LUT_X = v_raw * (1000/dpi)`, `LUT_Y = S(v_raw)`,
  `input-dpi = dpi`, `sens-mult = dpi/1000` (e.g. `1.6` at 1600 DPI); then
  output multiplier = `(1000/dpi)·(dpi/1000)·S = S`.
  The helper regenerates this table for the live `INPUT_DPI`.
- If Custom Curve uses **Inches/sec** (`UseMouseDpi: true`), its X already
  equals normalized counts/ms at 1000 DPI (`v_in_s * dpi / 1000 * 1000/dpi
  = v_in_s`), so LUT_X is the inches/sec numbers directly and the table is
  DPI-independent.
- If Custom Curve **Output: Effective DPI** is used, convert to a
  sensitivity multiplier first: `S = effective_dpi / dpi`.
- The helper sets `yx-ratio` to the profile's required ratio (`1.0` for
  official presets; legacy/scaled vertical curves use their scalar factor).

Exact official presets 0–8, 10–17 (except 9) are provided as generated
static tables under `presets/` and apply through `presets/apply.sh`
(presets 10–14 and 17 use mode 6 `.hv` files); Preset 9 is refused because
its hand-detector smoothing constant differs from the recovered default.
See [11-custom-curve-presets.md](11-custom-curve-presets.md). The static
files for presets 15/16 assume DPI=1600; `apply.sh` always regenerates them
for the live DPI.

## Common parameters

| CLI name | Sysfs | Meaning |
| --- | --- | --- |
| `sens-mult` | `SENS_MULT` | Global multiplier after the curve (main speed knob) |
| `yx-ratio` | `YX_RATIO` | Y-axis extra factor |
| `input-dpi` | `INPUT_DPI` | Mouse DPI; must match hardware (1000/dpi scaling) |
| `angle-rotation` | `ANGLE_ROTATION` | Rotation in degrees |

```bash
maccel set all common <SENS_MULT> <YX_RATIO> <INPUT_DPI> <ANGLE_ROTATION>
maccel get all common
```

## Persistence warning

Every CLI `set` (including `set mode`) persists via reset scripts in
`/var/opt/maccel/resets/` and is replayed at boot. Switching modes therefore
survives reboots until switched back — intended behavior, same as upstream.
