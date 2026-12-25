# Architecture and driver design

## Repository layout

| Path | Role |
| --- | --- |
| `driver/maccel.c` | Module entry, input-handler registration, device lifecycle |
| `driver/input_handler.h` | Event collection, frame handling, rotation injection gating |
| `driver/mouse_move.h` | Per-device runtime wiring (attach/detach) |
| `driver/accel.h` | Prepared/unprepared sensitivity dispatch, sanitization, `f_accelerate_prepared` |
| `driver/accel_k.h` | Kernel-side prepared-config cache (seqlock), `parse_accel_args`, timing (`accelerate_ctx`) |
| `driver/params.h` | Typed `module_param_cb` parameters (parse-on-write) |
| `driver/accel/linear.h` | Linear curve (+ `offset==0` fast path) |
| `driver/accel/natural.h` | Natural curve |
| `driver/accel/synchronous.h` | Legacy Synchronous curve |
| `driver/accel/synchronous_gain.h` | Synchronous Gain curve (mode 4, integrated LUT) |
| `driver/accel/lut.h` | Custom user LUT curve (mode 5; reusable prepared 128-point table with slopes) |
| `driver/accel/hv_lut.h` | Mode 6 H/V LUTs, `SPEED_METRIC`, and recovered Custom Curve stages (bias, smoothing, hand acceleration, Dimension) |
| `driver/accel/mode.h` | `enum accel_mode` (0 linear, 1 natural, 2 synchronous, 3 no_accel, 4 synchronous_gain, 5 lut, 6 hv_lut) |
| `driver/fixedptc.h`, `math.h`, `speed.h` | Q32.32 fixed point, math helpers, speed computation |
| `driver/tests/` | Userspace test suites (greatest framework), snapshots |
| `tests/uinput_isolation.c` | Real-kernel two-mouse end-to-end test + stress |
| `tests/bench.c` | Userspace per-report cost benchmark |

## Stock 0.6.0 problems this build fixes

| # | Problem in stock 0.6.0 | Consequence | Fix here |
| --- | --- | --- | --- |
| 1 | `div128_s64_s64()` divides without zero check (panic fixed upstream after 0.6.0) | `#DE` in interrupt context on equal timestamps: oops/lockup | Saturating division; `dt==0` identity; `dt` clamped `[100 ns, 1 s]` |
| 2 | Single static `last_time` for the whole module | Two mice measure speed against each other (3–20× errors) | Per-device `maccel_runtime.last_report_ns` |
| 3 | Static shared `carry_x/carry_y` | Fractional remainders leak between devices/CPUs | Per-device `accel_carry` in the runtime struct |
| 4 | Axis pointers cleared only after non-zero frames | Stale pointer into a previous stack buffer → stack corruption | Cleared on **every** `SYN_REPORT` |
| 5 | `SYN_DROPPED` ignored | Stale timestamp/carry applied after dropped frames | `SYN_DROPPED` resets the runtime |
| 6 | Device match = `EV_REL` only | Attaches to wheel nodes, gamepads, encoders | Also requires `BTN_LEFT` |
| 7 | Params parsed with `atofp()` on every report | ~8 string parses/report; garbage reaches curves unchecked | Parsed once on write (`params.h`), `-EINVAL` on garbage |
| 8 | No range checks | `input-dpi 0` freezes pointer; cap <1 inverts; huge deltas overflow | `sanitize_accel_args()` clamps everything (below) |
| 9 | Rotation injection not gated to kernel ≥ 6.11 (fixed upstream) | Buffer overrun on older kernels | Based on upstream `main` which contains the gate |

## Prepared configuration (the performance core)

Upstream PR #127's idea, adapted here: everything derived from parameters
that does not depend on the current report — DPI factor (`1000/input-dpi`),
rotation sin/cos, curve constants, and (for gain mode) the whole lookup
table — is computed **once when a parameter is written**, stored in
`struct prepared_accel_args`, and published under a seqlock
(`accel_args_lock` in `accel_k.h`).

Consequences:

- A report reads one consistent snapshot; concurrent `maccel set all`
  writes (one sysfs file at a time) can never mix new/old values.
- The hot path (`f_accelerate_prepared`) does no string parsing, no DPI
  division, and no `fpt_ln`/`fpt_div` for curve constants.
- Linear with `offset == 0` (the daily profile) skips the generic
  `accel*(speed²/speed)` divide entirely: `sens = accel*speed` directly.
- `struct prepared_accel_args` is ~6 KB because its union carries the
  97-entry gain LUT and the mode-5/mode-6 custom LUT tables (two 128-point
  tables with X, Y and precomputed segment slopes for mode 6). The kernel
  path never copies that union per report: `f_accelerate_cached()` reads the
  published struct directly inside the seqlock and retries (restoring
  input/carry) only if a parameter write overlapped. Linear reports touch
  only common + linear cache lines. The build slot for the next snapshot is
  static (`next_cached_args`, used only by serialized writers), so the
  union never lands on a kernel stack.
- Synchronous Gain builds its 97-point LUT at prepare time (~40–50 µs at a
  sysfs write) — readers never wait for it. Activation constants are built
  once per LUT rebuild (not per trapezoid sample); the hot lookup uses a
  bit-scan octave, shift-based interpolation index (no divide), a cached
  below-first sensitivity, and slope + intercept/speed extrapolation above
  the table top (no large intermediate overflow in 32-bit fixed point).
- Custom LUT mode (mode 5, from the community `feature/lut-mode` branch)
  builds its table at parameter-write time: rows are clamped, sorted by X,
  near-duplicates merged (later Y wins), and segment slopes precomputed
  (`prepare_lut_curve_args_into`). The hot path is one bounded binary search
  (≤ 7 iterations for 128 points) plus one multiply — no divide per report.
  Empty table → identity; single point → constant.
- H/V LUT mode (mode 6) reuses the same table preparation for both axes
  (`LUT_X`/`LUT_Y` horizontal, `LUT_VX`/`LUT_VY` vertical) and stores
  `SPEED_METRIC`. Independent uses `|dx|/dt` and `|dy|/dt` per axis;
  Euclidean uses one magnitude speed for both; Max uses the larger axis.
  Lookup speed is floored at the native Custom Curve driver minimum `0.01`
  counts/ms. It also implements the recovered `ccmouaxl.sys` stages:
  BiasTable geometric sensitivity blending, per-device input/output
  smoothing filters, hand-acceleration velocity/sensitivity modulation, and
  Dimension sensitivity table lookup (velocity/sensitivity targets). State
  lives in `struct hv_lut_state` inside the per-device carry and resets when
  the prepared config generation changes. This reproduces the Developer's
  Curve 1–4 profile pipeline.

## Per-device runtime

`struct maccel_runtime` (allocated per `input_handle`, freed on disconnect)
holds: fractional carry, last-report timestamp, primed flag, REL_X/REL_Y
frame pointers, per-frame movement sums, and rotation-injection state. No
file statics remain, so multiple mice are fully independent — proven by
the solo/interleaved uinput test.

**Multi-event frame aggregation** (adapted from `l3afyb0y/paccel`): input
devices may emit several `REL_X`/`REL_Y` events before one `SYN_REPORT`.
`rt_update_mouse_move()` now accumulates every same-axis event into
`sum_x`/`sum_y` in the per-device runtime, keeps the first event's slot as
the output location, and zeros duplicate events so `maccel_events()`'
compaction drops them. `SYN_REPORT` accelerates the clamped sum once.
This fixes a gap where previously only the last axis event per frame was
accelerated and earlier ones passed through unmodified. Single-event
frames behave identically to before; three events 10+15+15 and one 40
produced identical output (`avg=60.10`, 60 events / 60 frames), and
cancelling events 20 + (-20) produced zero movement.

Timing guards: first report per device passes through unchanged (no
invented speed from a huge delta); `dt == 0` is identity; `dt` clamped to
`[100 ns, 1 s]`; input deltas clamped to ±4096 counts.

## Parameter layer

`driver/params.h` uses `module_param_cb` with custom ops:

- **Write:** `parse_fpt()` accepts raw fixed-point integers (what the CLI
  writes, e.g. `644245094` = 0.15·2³²) and plain decimals (`0.15`); garbage
  is rejected with `-EINVAL` and the old value kept. Every accepted write
  calls `refresh_cached_args()` (re-prepare + seqlock publish).
- **Read:** emits the raw fixed-point integer, so the sysfs ABI and CLI are
  unchanged from upstream.
- **MODE:** accepts 0–6 (`linear`…`synchronous_gain`, `lut`, `hv_lut`).
  `LUT_X`/`LUT_Y` and `LUT_VX`/`LUT_VY` are custom comma-separated array
  callbacks using the same `parse_fpt()` syntax (raw fixed-point integers or
  decimals), reject malformed input and more than 128 values, preserve the
  old table on error, and publish through the same lock + seqlock refresh.
  `SPEED_METRIC` accepts `0` (Independent), `1` (Euclidean), or `2` (Max).
  Mode-6 stage parameters: `BIAS_MODE`, `BIAS_TABLE` (128), `IN_SMOOTH`,
  `OUT_SMOOTH`, `SMOOTH_HAND`, `HAND_AXL_SCALE`, `HAND_AXL_CAP`,
  `HAND_AXL_MODE` (0 decel/1 accel), `HAND_AXL_TARGET` (0/1/2),
  `DIMENSION_TARGET` (0/1/2), and `DIMENSION_TABLE` (360).

## Sanitization bounds (`sanitize_accel_args`, `accel.h`)

| Parameter | Rule |
| --- | --- |
| `input_dpi` | ≤0 → 1000; floored at 1, capped at 100000 |
| `sens_mult`, `yx_ratio` | clamped `[0.01, 16]` |
| `angle_rotation_deg` | clamped `[-360, 360]` |
| Linear `accel` / `offset` | `[0, 128]` / `[0, 1000]`; `output_cap>0` clamped `[1, 64]` |
| Natural | denormal decay/limit lifted off their edges; offset `[0, 1000]` |
| Synchronous **and** Synchronous Gain (shared `sanitize_sync_curve`) | gamma `(→1 if ≤0)` then `[0.001, 8]`; smooth `[0, 1]`; motivity ≤1.01→1.01 then `[1.01, 16]`; sync-speed ≤0.01→0.01 then capped `[0.01, 16384]` |
| Custom LUT / H-V LUT (`lut.h`, `hv_lut.h`) | X clamped `[0, 16384]` and sorted; Y clamped `[0.01, 64]`; rows within `0.0001` c/ms merged (later Y wins, preserving a safe segment slope); empty table = 1.0; mode-6 metric >2 sanitized to Euclidean; lookup speed floor `0.01` c/ms; bias `[0,1]`, smoothing `[-16,0]`, Dimension table `[0,16]`, trigger/target ranges validated |
| Final sensitivity | clamped `[0, 64]` per axis |
| Input deltas / speed | ±4096 counts; speed bounded in `speed.h` |

Out-of-range values degrade to something sane instead of a frozen, inverted,
or overflowing cursor. The gain curve's extremes were additionally verified
by test at every sanitized corner (motivity 1.01/16, gamma 0/8, smooth 0/1,
sync-speed 0.01/16384, speeds 0→16384) at both 64-bit and 32-bit fixed point.

## Build

- `dkms.conf`: `PACKAGE_VERSION=0.6.0.1`,
  `MAKE="make KVER=$kernelver DRIVER_CFLAGS='-DFIXEDPT_BITS=64 -O3 -march=native'"`,
  `AUTOINSTALL=yes`. DKMS compiles on the target machine, so `-march=native`
  adapts per host (Zen 2 → `znver2` here).
- Module version string: `0.6.0-fedora` (`/sys/module/maccel/version`).
- Userspace tests build the same headers with plain gcc
  (`make -C driver test`), at 64-bit (default) or `-DFIXEDPT_BITS=32`.

## Hot-path optimization (2026-12-24)

Two per-report costs dominated the report path and were removed:

- **Square root (`math.h`).** `magnitude()` used `fpt_sqrt()`, whose Newton
  loop starts at A/2 and runs one iteration per two operand bits (~18–20
  128-bit fixed-point divides per report; measured 154 ns of the ~155 ns
  Linear prepared path). `maccel_sqrt()` seeds Newton from the operand's
  integer log2 via `__builtin_clzll`, so the first guess is within a factor
  of two and 6 iterations reach full 32-bit fractional precision. Single-axis
  frames (`x == 0` or `y == 0`, common at high report rates) return exact
  `|y|`/`|x|` with no sqrt at all. All mode snapshot outputs remain
  byte-identical (the root differs by at most a couple of Q32.32 ulps from
  the old inverse-branch rounding, i.e. ~2e-10 relative).
- **Time interval (`accel_k.h`).** For 64-bit fixed point the `delta_ns` →
  millisecond conversion now computes `(delta_ns << 32) / 1e6` in 64-bit
  arithmetic (fits for the 1 s clamp), which compiles to a constant
  multiply+shift instead of a 128-bit `fpt_div` per report. Verified exact
  against the old expression over 243,014 timestamps (100 ns–1 s). The
  32-bit build keeps the old `fpt_div` path.

Measured effect (paired, same host): Linear prepared 164.1 → 54.7 ns,
synchronous_gain prepared 165.6 → 64.5 ns, natural 196.5 → 96.4 ns,
synchronous 340.0 → 231.6 ns, Linear 40×0 unprepared 221.8 → 47.0 ns.
At 1000 Hz the prepared Linear path is ~0.005% of one core.

## Stability hardening pass (2026-12-24)

- **`/dev/maccel` read semantics (`input_echo.h`).** `maccel_read()` now
  respects the caller's buffer size and file offset: short reads copy only
  the requested bytes, sequential reads advance to EOF after 8 bytes, and a
  negative offset returns `-EINVAL`. Previously it ignored both and always
  copied `sizeof(fpt)` bytes (8), which could overrun a small user buffer.
  `create_char_device()` also checks `cdev_add()`/`device_create()` errors
  and unwinds cleanly instead of ignoring them.
- **No more global speed data race (`speed.h`, `input_echo.h`).** The last
  input speed reported to userspace was a plain module-global `fpt` written
  from report context on any CPU and read by the char device. In the kernel
  it is now an `atomic64_t` accessed through `maccel_set_last_speed()` /
  `maccel_get_last_speed()`; userspace tests keep the plain variable behind
  the same macros.
- **Serialized parameter updates (`params.h`).** A `maccel_param_lock`
  mutex now covers the parameter write plus `refresh_cached_args()`. Before,
  the refresh parsed and prepared all parameters *before* taking the seqlock
  write lock, so two concurrent sysfs writers could publish overlapping
  snapshots out of order. `WRITE_ONCE`/`READ_ONCE` are used on the parameter
  values and `rotation_is_enabled()` reads the angle with `READ_ONCE`.
  `parse_fpt()` now also rejects a trailing decimal point with no digits.
- **Precomputed gain extrapolation (`synchronous_gain.h`).** The two
  fixed-point divides that built the above-table line (`slope`, `intercept`)
  were moved from the per-report lookup into the prepared configuration
  (`prepare_synchronous_gain_curve_args`). The generic
  `__synchronous_gain_lut_lookup()` used by tests computes the same line on
  demand, so results stay bit-identical.
- **Installer fixes (`fedora/install.sh`).** Under `set -o pipefail`,
  `lsmod | grep -q '^maccel '` made the pipeline fail with SIGPIPE from
  `grep -q`, so the script skipped `modprobe -r` and `modprobe maccel` was a
  no-op — an updated module on disk was not loaded until reboot. Replaced
  with a `/sys/module/maccel` directory check (and de-flaked the `mokutil`
  pipeline the same way). The script now also best-effort builds the module
  for other installed kernels that have headers.

## Persistence chain (why settings survive reboot)

1. CLI `set` writes sysfs **and** a reset script
   `/var/opt/maccel/resets/set_last_<PARAM>_value.sh`.
2. `modules-load.d/maccel.conf` loads the module at boot.
3. The udev rule (`99-maccel.rules`) runs
   `maccel_param_ownership_and_resets`, which chowns sysfs params to the
   `maccel` group and replays the reset scripts — so the saved profile
   (including MODE) is restored on every boot without opening the TUI.
