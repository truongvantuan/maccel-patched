# maccel-cachy

A patched build of [maccel](https://github.com/Gnarus-G/maccel) 0.6.0. Built and
verified on CachyOS (kernel 7.3.8 / 6.18 LTS, Logitech G305 at 1600 DPI @
1000 Hz); the driver is distribution independent and installs on Fedora with
`fedora/install.sh` (DKMS, optional CLI build, Secure Boot signing helper).

The upstream 0.6.0 driver is good at what it does, but it has a kernel panic
fixed upstream *after* the release, and several hot-path bugs that only show up
with more than one pointing device. This tree carries those upstream fixes plus
a set of local stability and parameter-validation patches, packaged as a DKMS
module so it rebuilds on every kernel update.

The sysfs ABI is identical, so saved profiles and reset scripts keep working.
The installed CLI/TUI is upstream PR #119's 0.7.0 branch plus a local patch
(`patches/01-cli-lut.patch`, applied by `fedora/install.sh --with-cli`) that
adds Synchronous Gain and Custom LUT/H-V LUT commands (`lut-x`/`lut-y`,
`lut-vx`/`lut-vy`, `speed-metric`, `mode lut`, `mode hv-lut`).

## What is wrong with stock 0.6.0

| # | Problem | Consequence |
|---|---------|-------------|
| 1 | `fpt_div()` / `div128_s64_s64()` divide without checking for a zero divisor (fixed upstream in `71ddcdc`, not in 0.6.0) | Two reports with the same `ktime_get()` timestamp produce a #DE in interrupt context: **kernel oops / lockup** |
| 2 | `kinetic` timestamp `static ktime_t last_time` is one variable for the whole module | With two mice, each measures its speed against the *other* mouse's last report: 3x to 20x too fast, random acceleration |
| 3 | `static fpt carry_x/carry_y` is shared by all devices and CPUs | Fractional remainders are added to whichever mouse reports next; two devices also race on it |
| 4 | `MOVEMENT` (pointers into the caller's event buffer) is only cleared after a *non-zero* frame | A report with `REL_X=0`/`REL_Y=0` leaves a pointer into the previous report's stack buffer alive; the next single-axis report writes through it: **stack corruption** |
| 5 | `SYN_DROPPED` is ignored | After a dropped frame the driver applies a stale timestamp and stale carry to unrelated movement |
| 6 | Device match is `EV_REL` only | The handler attaches to wheel-only nodes, relative gamepads and encoders |
| 7 | Parameters are strings parsed with `atofp()` on **every report** | ~8 string parses per report; garbage (`""`, `"abc"`) reaches the curve unchecked |
| 8 | No range checks in the curve | `input-dpi 0` freezes the pointer, `output-cap < 1` inverts it, negative `accel` reverses the axis, huge deltas overflow fixed point |
| 9 | Rotation injection is not gated to kernel >= 6.11 (fixed upstream in `3283e44`) | Writing past the event buffer on older kernels |

## What this build changes

`driver/` is upstream `main` (which already contains #1 and #9) plus:

- **Prepared configuration** (`accel.h`, `accel_k.h`, curve headers, from
  upstream PR #127): DPI factor, rotation sine/cosine and every curve constant
  are derived once when a parameter changes, then published under a seqlock.
  A report can no longer observe a half-applied `maccel set all`, and the hot
  path does no string parsing, no `fpt_div` for the DPI factor and no
  `fpt_ln`/`fpt_div` for synchronous/natural constants. For the Linear curve
  with `offset == 0` (the common case) the `speed^2 / speed` divide is replaced
  by `accel * speed`, removing a 64-bit fixed-point divide per report without
  changing any snapshot output. Rotation injection is out-of-line and cold.
- **Per-device runtime** (`accel_k.h`, `mouse_move.h`, `input_handler.h`):
  carry, timestamp, primed flag, axis pointers and rotation injection state
  live in `struct maccel_runtime`, allocated per `input_handle` and freed on
  disconnect. Nothing is a file static any more.
- **Frame hygiene**: `SYN_DROPPED` resets the runtime; the axis pointer is
  cleared on *every* `SYN_REPORT`, not just non-zero ones.
- **Timing guards**: first report per device is passed through (no invented
  speed from a huge delta), `dt == 0` is identity, `dt` is clamped to
  `[100 ns, 1 s]`.
- **Saturating fixed-point division**: `div128_s64_s64()` detects a quotient
  that would not fit in 64 bits and saturates instead of trapping (`#DE`).
- **Parameter layer** (`params.h`): `module_param_cb` with parse-on-write and
  `-EINVAL` for garbage; sysfs still exposes `SENS_MULT`, `ACCEL`, ... and
  still reads back raw fixed point, so the CLI is unchanged. Decimal values
  (`echo 0.15 > ACCEL`) are accepted too.
- **Sanitised curve arguments** (`accel.h`): DPI is floored at 1 and capped,
  `sens-mult`/`yx-ratio` in `[0.01, 16]`, `accel` in `[0, 128]`, offset in
  `[0, 1000]`, `output-cap` never below 1, final sensitivity clamped to
  `[0, 64]`, input deltas clamped to +-4096 counts and speed to 16384
  counts/ms. Out-of-range values degrade to something sane instead of a frozen
  or inverted cursor.
- **Synchronous Gain mode** (`accel/synchronous_gain.h`, mode 4, adapted from
  upstream PR #119): the synchronous S-curve integrated as output-velocity
  slope (Raw Accel parity), tabulated as a 97-point log-spaced lookup table
  that is built into the prepared configuration when a parameter changes and
  published under the same seqlock — no extra locks or global state. New
  typed params `SYNC_GAIN_GAMMA/SMOOTH/MOTIVITY/SYNC_GAIN_SPEED`, clamped like
  legacy Synchronous. Modes 0-3 keep their ordinals and snapshot output; the
  stock 0.6.0 CLI/TUI cannot select mode 4, so configure it through sysfs
  (see below).
- **H/V LUT mode 6 + Developer's Curve stages** (`accel/hv_lut.h`,
  `LUT_VX`/`LUT_VY`, `SPEED_METRIC`, `BIAS_MODE`/`BIAS_TABLE`,
  `IN_SMOOTH`/`OUT_SMOOTH`, `HAND_AXL_*`, `DIMENSION_*`): separate H/V
  ≤128-point tables with Independent/Euclidean/Max metric plus recovered
  bias, smoothing, hand-acceleration, and Dimension stages. This supports
  official Developer's Curve 1–4 (Presets 11–14) exactly. Modes 0–5 are
  unchanged.
- **Device match** also requires `BTN_LEFT`, so only actual pointers attach.
- **Reference counting**: `input_put_device()` on disconnect (upstream leaks the
  device reference).

## Evidence

### End-to-end, real kernel, two uinput mice

`tests/uinput_isolation.c` drives mouse A with 40 counts every 10 ms and,
in the interleaved run, has mouse B report every 1 ms in between. Same A
movement in both runs, so the output should be identical.

Stock 0.6.0:

```
-- solo         accelerated dx: 59 58 59 58 53 59 ... 22 21 20 21 21 38 59 ...  mean=47.65 ratio=1.191
-- interleaved  accelerated dx: 58 59 59 59 59 58 ...                    mean=56.40 ratio=1.410
```

Patched:

```
-- solo         accelerated dx: 16 21 21 20 21 20 21 21 ...                mean=20.40 ratio=0.510
-- interleaved  accelerated dx: 16 20 21 21 20 21 20 21 21 ...            mean=20.40 ratio=0.510
```

The patched build gives bit-identical output whether or not a second mouse is
moving. Stock jumps between ~20 and the 59-count clamp on the *same* physical
movement, because the G305 and the test device share one timestamp. Buttons and
wheel events pass through unchanged in both builds.

### Parameter layer on the running kernel

```
ACCEL before: 644245094
echo 0.15 > ACCEL -> 644245094        (decimal accepted, stored as fixed point)
echo abc > ACCEL  -> rejected with EINVAL (good)
ACCEL after reject: 644245094
echo 644245094 > ACCEL -> 644245094   (CLI raw form unchanged)
```

### Stress

200000 back-to-back reports (dt in the microsecond range, deltas at the clamp
limit):

```
stress: 200000 reports, largest output 5990 counts (bound 262144) -> PASS
```

No oops, no divide error, output bounded. Buttons and wheel pass through.

### Test suite

`make test` in `driver/`: 94 tests, all passing — upstream snapshot/guard
tests plus `tests/stability.test.c` (per-device isolation, zero/negative
interval, DPI 0, cap < 1, negative accel, zero sens, huge input, bounded
sensitivity), `tests/synchronous_gain.test.c`, `tests/magnitude.test.c`,
`tests/lut.test.c` (custom LUT mode 5), and `tests/hv_lut.test.c` (mode 6
H/V curves, metrics, bias, Dimension, smoothing, and hand acceleration).

### Cost per report (userspace bench, same headers)

| Path | 0.6.0 | this build (unprepared) | this build (prepared) |
| --- | --- | --- | --- |
| 8 x `atofp` parameter parses | 67-70 ns | 0 (parsed on write) | 0 |
| linear, 8x3 counts/ms | 193 ns | 109 ns | **55 ns** |
| natural, 8x3 counts/ms | 228 ns | 153 ns | **96 ns** |
| synchronous, 8x3 counts/ms | 420 ns | 341 ns | **232 ns** |
| synchronous_gain, 8x3 counts/ms | — | — | **65–67 ns** |
| lut (mode 5), 8x3 counts/ms | — | — | **56 ns** |
| total per report (linear) | ~260 ns | ~109 ns | **~55–58 ns (~78 % less)** |

At 1000 Hz that is 0.005 % of one core; at 8000 Hz 0.044 %. The practical win
is not CPU, it is that the hot path no longer depends on string contents and
does not do a full-precision sqrt + 128-bit divide per report (the 2026-12-24
`maccel_sqrt` / exact interval-conversion optimization).

## Windows-EPP profile (corrected)

maccel normalises the *output* as well as the speed: it multiplies the movement
by `1000 / input-dpi` before applying sensitivity. At 1600 DPI that is 0.625x,
so the effective low-speed ratio is `0.625 * sens_mult`, not `sens_mult`.
Measured on this machine: `dx 40` in, 20.4 out with `sens-mult 0.6`.

To match Windows 11 EPP at pointer speed 10/20 (0.57x at low speed, ~2.2x
plateau), use:

```bash
maccel set mode linear
maccel set all linear 0.15 0.0 3.9     # ACCEL OFFSET OUTPUT_CAP
maccel set param sens-mult 0.91        # = 0.57 / 0.625
maccel set param input-dpi 1600
maccel set param yx-ratio 1.0
```

The previous `sens-mult 0.6` renders 0.375x at low speed (slower than Windows)
and only 1.46x at the top end. `0.91` is the Windows-equivalent value for this
mouse; scale it by the GNOME display scale (1.14 at 125 %, 1.37 at 150 %) if you
change display scaling, or leave `input-dpi` at the real DPI and keep the ratio
`0.57 / (1000 / dpi)`.

## Synchronous Gain (alternative mode)

Mode 4 treats the synchronous S-curve as the slope of output velocity and
integrates it (Raw Accel's Synchronous Gain), so the effective sensitivity is
the running average of the curve: it rises smoothly from `1/motivity` toward
`motivity` around `SYNC_GAIN_SPEED`, with no hard plateau. It is an
alternative to the Linear profile above, not a replacement — switching modes
never touches the other modes' parameters. The 0.6.0 CLI cannot select it;
use sysfs (values are fixed point, `2^32` == 1.0, or plain decimals):

```bash
P=/sys/module/maccel/parameters
sudo tee $P/SYNC_GAIN_GAMMA    <<< 4294967296    # 1.0
sudo tee $P/SYNC_GAIN_SMOOTH   <<< 2147483648    # 0.5
sudo tee $P/SYNC_GAIN_MOTIVITY <<< 6442450944    # 1.5
sudo tee $P/SYNC_GAIN_SPEED    <<< 21474836480   # 5.0 counts/ms
sudo tee $P/MODE               <<< 4             # synchronous_gain
# back to the daily Linear profile:
sudo tee $P/MODE               <<< 0             # linear
```

Evaluation profile (documented alternative; the live daily profile is
Linear): flat 1:1 matching Windows acceleration-off:
`maccel set all synchronous-gain 0.5 0.03 1.01 16384`, then
`maccel set param sens-mult 1.616` at 1600 DPI. Exact fixed-point effective
sensitivity is 1.0001 from 0.005–1000 counts/ms. Fits to Raw Accel Windows
EPP (log-RMSE 0.031) and to the saved Linear daily curve (log-RMSE 0.048)
are recorded in `docs/03-modes-and-configuration.md`.

## Custom LUT (mode 5, alternative)

Mode 5 maps normalized input speed (counts/ms at 1000 DPI) to a sensitivity
multiplier through up to 128 user points, linearly interpolated, flat beyond
both ends — useful for reproducing Custom Curve (mouseacceleration.com)
curves. `LUT_X`/`LUT_Y` are comma-separated values (decimals need a dot;
plain integers are raw fixed point, `2^32` == 1.0). Rows are clamped
(X `[0,16384]`, Y `[0.01,64]`), sorted and merged at prepare time under the
seqlock; empty table = identity; malformed or >128 entries are rejected.
The locally patched 0.7.0 CLI (installed by `fedora/install.sh --with-cli`;
stock backup at `/usr/local/bin/maccel-0.7.0-stock.bak`) supports LUT
directly and persists reset scripts automatically:

```bash
maccel set lut-x "0.0,10.0,50.0,500.0"
maccel set lut-y "0.5,0.5,4.0,4.0"
maccel get lut-x                 # raw fixed-point readback
maccel set mode lut              # MODE=5; maccel get mode -> Look-up Table
maccel set mode linear           # back to daily Linear
```

Sysfs remains available (including with the stock 0.7.0 CLI):

```bash
P=/sys/module/maccel/parameters
echo "0.0,10.0,50.0,500.0" > $P/LUT_X
echo "0.5,0.5,4.0,4.0"     > $P/LUT_Y
echo 5 > $P/MODE
echo 0 > $P/MODE
```

Importing a Custom Curve profile: the repo bundles exact official `.cc4`
preset definitions and a standalone helper (`.cc4` and legacy `.ccurve`
parsing, exact weighted cubic B-spline evaluation, ≤128-point driver-safe
LUT generation, sysfs apply + reset-script persistence):

```bash
python3 presets/maccel_curve.py list
python3 presets/maccel_curve.py show 1
python3 presets/maccel_curve.py generate 01-natural --out /tmp/natural.lut
python3 presets/maccel_curve.py apply 01-natural
python3 presets/maccel_curve.py generate 11 --out /tmp/preset11.hv
presets/apply.sh --list
presets/apply.sh 01-natural                  # mode 5, sens-mult = live input-dpi/1000
presets/apply.sh 11-developers-curve-1       # mode 6 H/V, Independent metric
SENS_MULT=0.8 presets/apply.sh 05-s-shaped   # or scale globally
maccel get mode                              # shows preset id/slug (e.g. Preset: 01-natural)
maccel set mode linear; maccel set param sens-mult 0.62   # back to daily
```

With `input-dpi` set to the real DPI and `sens-mult = dpi/1000`, the
effective raw-input multiplier equals `LUT_Y` exactly. Profiles with
`UseMouseDpi=false` (official presets 15/16 and legacy `.ccurve`) have
`LUT_X = curve_x * 1000/live_dpi`; `apply.sh`/the helper regenerates them
for the live DPI. Mode 5 serves single Euclidean tables; mode 6 serves
separate H/V shapes, the Independent/Euclidean/Max metric, and the recovered
Developer's Curve stages (bias, smoothing, hand accel, Dimension). Official
presets 0–8, 10–17 (including Developer's Curve 11–14; except Preset 9) are
supported; the helper stores the applied preset's id/slug in `PRESET` so
`maccel get mode` reports `Preset: <id-slug>` (setting the mode or editing a
LUT/stage table manually clears that metadata). Only Preset 9's non-default
hand-detector smoothing is refused
unless `--allow-unsupported` is passed. See
`docs/11-custom-curve-presets.md` for all 18 exact official presets,
provenance/SHA-256 manifest, curve model, legacy `.ccurve` semantics,
generated LUT/H-V error table, and unsupported-feature details.

## H/V LUT (mode 6, alternative)

Mode 6 mirrors Custom Curve 4's full profile curve pipeline: horizontal
curves stay in `LUT_X`/`LUT_Y`, vertical curves use `LUT_VX`/`LUT_VY`, and
`SPEED_METRIC` selects `0` Independent (per-axis `|dx|/dt`, `|dy|/dt`),
`1` Euclidean (magnitude speed for both), or `2` Max component. Optional
stage parameters `BIAS_MODE`/`BIAS_TABLE`, `IN_SMOOTH`, `OUT_SMOOTH`,
`SMOOTH_HAND`, `HAND_AXL_SCALE`/`CAP`/`MODE`/`TARGET`, and
`DIMENSION_TARGET`/`DIMENSION_TABLE` reproduce the recovered Custom Curve
stages used by Developer's Curve 2–4. Curves use the same ≤128-point format
and clamping/merge rules as mode 5; empty tables are identity; lookup
floors speed at the native driver's `0.01` counts/ms.

```bash
maccel set lut-x "0.0,0.5,10.0"          # horizontal
maccel set lut-y "0.333,0.75,1.0"
maccel set lut-vx "0.0,0.5,10.0"         # vertical
maccel set lut-vy "0.4995,0.8,1.0"
maccel set speed-metric 0                # 0 Independent, 1 Euclidean, 2 Max
maccel set mode hv-lut                   # MODE=6
# or apply official Developer's Curve presets exactly:
presets/apply.sh 11-developers-curve-1
presets/apply.sh 12-developers-curve-2   # bias + smoothing + hand + Dimension
presets/apply.sh 13-developers-curve-3
presets/apply.sh 14-developers-curve-4
maccel set mode linear                   # back to daily Linear
```

Sysfs equivalent: write `LUT_X`, `LUT_Y`, `LUT_VX`, `LUT_VY`,
`SPEED_METRIC` (plain `0`/`1`/`2`), the optional stage parameters
(`BIAS_MODE`/`BIAS_TABLE`, `IN_SMOOTH`, `OUT_SMOOTH`, `SMOOTH_HAND`,
`HAND_AXL_SCALE`/`CAP`/`MODE`/`TARGET`, `DIMENSION_TARGET`/`TABLE`), then
`MODE=6`. The patched TUI's H/V Look-up Table screen shows the common and
all stage parameters as editable fields; `maccel get all hv-lut` /
`maccel set all hv-lut ...` provide the same scalar controls from the CLI.
Table arrays are written via `lut-x`/`lut-y`/`lut-vx`/`lut-vy` or the helper;
the TUI graph refreshes these live tables from sysfs so it plots the real
mode-5/mode-6 curves instead of the empty-table identity.
Helper `apply 11` sets exact Custom Curve scaling (`sens-mult = dpi/1000`,
`yx-ratio=1.0`) and 128-point H/V tables generated from Preset 11's exact
`.cc4` curves; `apply 12`–`14` also emit the recovered stage configuration.

## Build, install, uninstall

### Arch / CachyOS

```bash
./make-package.sh                       # builds maccel-dkms-0.6.0-4-x86_64.pkg.tar.zst
sudo pacman -U maccel-dkms-0.6.0-4-x86_64.pkg.tar.zst
```

The package installs the driver into `/usr/src/maccel-0.6.0.1`, registers it
with DKMS, builds for every installed kernel, reloads the module and lets the
udev rule restore the saved profile.

### Fedora

```bash
./fedora/install.sh --with-cli
```

Installs DKMS + kernel headers (only requests `kernel-devel-<running>` when
the build symlink is missing), builds the driver for the running kernel, and
optionally builds the CLI/TUI from upstream PR #119's branch (0.7.0, mode-4
capable; `MACCEL_CLI_REF=main` forces upstream 0.6.0). The Arch binary is
linked against a newer glibc and will not run on Fedora. Secure Boot signing:
`./fedora/sign-module.sh`. Details in `fedora/README.md`.

`/usr/lib/modules-load.d/maccel.conf` makes the module load at boot: stock
maccel only appears after a manual `modprobe`, so after a reboot the pointer
came back unaccelerated until the user opened the TUI.

Uninstall restores the stock package (Arch):

```bash
sudo pacman -R maccel-dkms && sudo pacman -S maccel-dkms
```

On Fedora, see `fedora/README.md` for the uninstall block.

## Repository layout

| Path | Contents |
| --- | --- |
| `driver/` | patched kernel module sources (upstream `main` + local changes) |
| `driver/tests/` | upstream test suite + `stability.test.c` + `synchronous_gain.test.c` + `magnitude.test.c` + `lut.test.c` + `hv_lut.test.c` (94 tests total) |
| `presets/` | `maccel_curve.py` standalone `.cc4`/`.ccurve` evaluator + LUT/H-V helper, exact official `.cc4` definitions under `presets/official/` with SHA-256 manifest, generated `*.lut`/`*.hv` tables, `apply.sh` wrapper |
| `presets/tests/` | helper tests (32 tests) + runtime Custom Curve `GetY` reference values + legacy `.ccurve` fixtures |
| `patches/00-local-changes.patch` | diff against upstream `main` |
| `tests/uinput_isolation.c` | end-to-end two-mouse test (solo / interleaved / stress / buttons) |
| `tests/bench.c` | per-report cost benchmark |
| `PKGBUILD`, `dkms.conf`, `maccel.install` | Arch packaging (DKMS 0.6.0.1, pkgrel 4) |
| `fedora/` | Fedora installer, Secure Boot signing helper, notes |
| `udev_rules/`, `maccel.sysusers`, `modules-load.conf` | distro independent integration |

## Upstream PR triage

Every PR in `Gnarus-G/maccel` was reviewed against this tree:

| PR | Subject | Decision |
| --- | --- | --- |
| #127 | Cache driver acceleration configuration | **Integrated** (prepared config, seqlock publication, cold rotation injection, C11 test fixups), adapted to the per-device runtime and typed parameters here |
| #129 | Fix NixOS kernel module installation | Not applicable: this repo ships no Nix packaging |
| #126 | Restore AUR publishing automation (draft) | Not applicable: local package, no CI publishing |
| #124 | Restore angle snapping (draft) | Not integrated: draft marked "do not merge without maintainer decision", feature only |
| #119 | Add Synchronous Gain mode | **Integrated locally** (adapted): mode 4 with the same LUT math, but the table lives in the prepared configuration under the seqlock, params are typed/clamped like the other modes, and modes 0-3 are unchanged. The shipped 0.6.0 CLI/TUI still cannot select it (sysfs only); upstream PR remains unmerged/conflicting |
| #113 / #114 | Add classic acceleration mode | Not integrated: same mode-id collision; unmerged feature, no stability benefit |
| #108 | Update PKGBUILD | Superseded: pkgver-only bump, this repo has its own PKGBUILD |
| #101 | Profiles support (closed draft) | Not integrated: unfinished feature |
| #84 | Fix TUI graphs (closed) | Not applicable: the TUI is the upstream binary |
| #72, #24, #11 | Cargo.lock / Motivity / HID parser | Obsolete or superseded |
| fork `AlexanderVanDamme` `feature/lut-mode` | Custom LUT acceleration mode (not PR'd upstream) | **Integrated 2026-12-25 as mode 5**, hardened: clamped/sorted rows, prepared seqlock with precomputed slopes, comma-separated `LUT_X`/`LUT_Y`, empty = identity |
| fork `l3afyb0y/paccel` | Full rewrite with frame aggregation/timing fallback | Frame aggregation **integrated** in our runtime; rewrite ABI/hot-path regressions not adopted |
| all merged PRs | (listed as merged upstream) | Already present by basing on upstream `main` |

Everything that was merged upstream is in this tree by construction; the open
PRs that remain are features with unresolved design questions, not fixes.

## Known limits

- Raw evdev games see the curve (kernel-level acceleration, same as upstream).
- `input-dpi` must match the mouse's real DPI; changing DPI in G HUB/Solaar
  shifts the whole curve.
- Secure Boot: the module is unsigned. It loads here because enforcement is
  off; with Secure Boot enforcing you would have to sign it with your MOK
  (`fedora/sign-module.sh`).
- The TUI must be closed before a module reload (it holds `/dev/maccel`).
