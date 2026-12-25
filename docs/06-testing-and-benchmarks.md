# Testing and benchmarks

Every claim in this project was verified by execution. This document is the
test record.

## Userspace test suites (`make -C driver test`)

Greatest-based suites over the same headers the kernel module compiles.
**94 tests total, all passing** at the last full run (64-bit), with the LUT,
H/V LUT, gain and magnitude suites also green at `-DFIXEDPT_BITS=32`:

| Suite | Tests | Covers |
| --- | --- | --- |
| `acceleration` | 15 | Snapshot tests: linear (6), natural (4), synchronous (1), no-accel (2), rotation (2) — exact output regression net for modes 0–3 |
| `atofp_conversion` | 5 | Fixed-point parsing/formatting |
| `signed_128_bit_division` | 6 | Saturating `div128_s64_s64` |
| `fp_to_str` | 4 | Fixed-point → string |
| (guard suite) | 5 | Division guards |
| `input_speed_snapshots` | 8 | Speed computation snapshots |
| `lut_tests` | 10 | Mode ordinal 5; empty table identity; single point constant; exact points/midpoints/flat ends; unsorted rows sorted; duplicate & near-duplicate X merge (later Y wins); extreme clamp bounds (X 0–16384, Y 0.01–64); mismatched count = min and capped at 128; prepared pipeline with sens-mult/yx-ratio matches raw lookup |
| `hv_lut_tests` | 18 | Mode ordinal 6; empty H/V identity; separate axis speeds (Independent); Euclidean magnitude for both curves; Max component; DPI/sens cancellation; yx-ratio; reference minimum speed `0.01`; sign preservation; metric sanitization; vertical/horizontal sort/merge/clamp/mismatched counts; flat hold beyond last point; mode-5 regression; bias angle blending; Dimension direction scaling; input/output smoothing + hand modulation sequence; stage sanitization/default tables |
| `magnitude_tests` | 5 | Single-axis exact magnitude (sign-symmetric), Pythagoras diagonals (3-4-5 etc.), sqrt edge cases and square-rounding bound, differential `maccel_sqrt` vs `fpt_sqrt` within 2 ulp over 3,000 pseudo-random values |
| `stability` | 9 | Per-device isolation, zero/negative interval, DPI 0, cap < 1, negative accel, zero sens, huge input, bounded sensitivity |
| `synchronous_gain_tests` | 9 | Ordinal preservation (0–3 unchanged, gain = 4), Raw Accel reference values, below-first-point clamp, prepared==LUT path, prepared high-speed extrapolation equality (0.125/512/1024/100000), gain≠legacy synchronous separation, invalid-param sanitization (incl. sync-speed upper clamp), extreme-param boundedness, edge speeds (0/negative/16384, high-speed extrapolation) |

Notes:

- Mode-4 integration added **zero snapshot churn**: all mode 0–3 snapshots
  byte-identical before/after (verified via `git status` — no snapshot
  files modified).
- 32-bit snapshot suites were already not applicable pre-existing (snapshots
  are Q32.32-generated); the gain suite passes at 32-bit by design.
- Two assertion bugs were caught and fixed during the 2026-12-22 review
  (raw `sens*cap` overflow presented as fixed-point; past-table expectation)
  — diagnosed with printed values, driver code was correct.
- The later 2026-12-22 optimization review kept all 60 tests green at 64-bit
  and the gain suite green at 32-bit after adding the 32-bit high-speed
  extrapolation branch (above-table speeds previously overflowed the 32-bit
  intermediate velocity). Test speeds use 16384 c/ms, matching the cap.
- The 2026-12-24 source pass added `magnitude_tests` (4) and the fast sqrt /
  exact interval conversion in `math.h` / `accel_k.h`; all **64 tests pass**
  at 64-bit, the magnitude and gain suites pass at 32-bit, and **no snapshot
  changed**. The interval conversion was separately compared with the old
  `fpt_div` path over 243,014 timestamps (100 ns–1 s): 0 mismatches.
- `make -C driver build DRIVER_CFLAGS='-DFIXEDPT_BITS=64 -O3 -march=native'`
  on the running 7.4 koon kernel: clean compile, no warnings/errors (also
  clean with `-Wall -Wextra`). Re-verified 2026-12-25 on
  `7.4.0-59.koon.hp.74g.fc46.x86_64` (CONFIG_FRAME_WARN=2048), including
  LUT + frame aggregation changes.
- Stability pass 2026-12-24 (see `docs/02`): 66/66 tests at 64-bit after
  adding the above-table prepared extrapolation test and the sqrt
  differential test; live `/dev/maccel` pread verified for sizes 1–8,
  offsets 0–8, size 0 and EOF; 200-iteration concurrent sysfs write stress
  left the profile identical with no kernel warnings; DKMS install verified
  to actually reload the new module (loaded build-id == on-disk build-id)
  and installed for all three koon 7.4 kernels; two-mouse isolation
  (solo 21.10 / interleaved 21.05 mean), buttons PASS, temp MODE=4 probe
  worked (8.73 avg) and profile restored identical; bench unchanged within
  noise (Linear prepared 57.2 ns, gain prepared 66.0 ns).
- 2026-12-25 community integration: added `lut_tests` (10) and frame
  aggregation; **76/76 tests pass** at 64-bit, LUT 10/10 and gain 9/9 at
  32-bit, kernel build clean with `-Wall -Wextra` on `7.4.0-59…74g`, all
  modes 0–4 snapshot tests unchanged. Live LUT checks: decimal config/readback
  exact, invalid row and 129-row rejections preserved old table, mode 5
  accepted, live Y update changed probe from 26.48 to 52.27 avg, empty table
  identity 15.90 avg (predictions 28.0/56.1/15.5; timing run ~1.06 ms/frame),
  profile restored byte-identical after test. Live frame aggregation:
  `single40`, `double20`, `triple10` all produced `sum=3606 avg=60.10` with
  `out_events=60`, `cancel` (20, -20) produced 0 events/sum. LUT prepared
  bench 55.8 ns/report.

## Custom Curve helper tests (`presets/tests`)

`python3 -m unittest discover -s presets/tests -v`: **32 tests pass**.
They cover the 18 exact official `.cc4` files (SHA-256 manifest and runtime
`GetY` reference values for both X and Y curves), legacy `.ccurve` importer
mapping/fixtures (last-point slope anchor, corner→Edge, slope clamp, ratio/
`yx-ratio`, mode-5/mode-6 classification, Independent metric), fixed-point
decimal/raw parsing, the exact driver sort/clamp/merge/slope/evaluation
model, LUT size ≤128, driver minimum X spacing, static `.lut`/`.hv`
consistency, DPI-dependent scaling (800/1600/3200), presets 11–14 mode-6
H/V tables and recovered stage parameters, fake-sysfs apply + reset-script
format (modes 5 and 6), CLI commands and SVG plotting. The Python fixed-point LUT model was
separately compared against a C harness compiled with
`driver/accel.h`/`driver/accel/lut.h`; all raw fixed-point evaluations
matched exactly.

Live helper verification (2026-12-25): `presets/apply.sh 01-natural` and
`presets/apply.sh 15-windows-epp` applied through sysfs at the live 1600 DPI
(`MODE=5`, `SENS_MULT=6871947674` = 1.6, `YX_RATIO=4294967296`, 128-row
tables matching generated raw values); reset scripts for `LUT_X`, `LUT_Y`,
`MODE`, `SENS_MULT`, `YX_RATIO` matched the helper format. Restored daily
state: `MODE=0`, `SENS_MULT=2662879724` (0.62), `YX_RATIO=4294967296`
(1.0), `INPUT_DPI=6871947673600` (1600), empty `LUT_X`/`LUT_Y`, and the
original 7 reset scripts (content, mode, mtime, owner all identical).

## Live-kernel tests (real input handler)

### Two-mouse isolation (`tests/uinput_isolation.c`)

Mouse A: 40 counts every 10 ms, solo vs interleaved with mouse B at 1 ms.

| Build | Solo mean | Interleaved mean | Verdict |
| --- | --- | --- | --- |
| Stock 0.6.0 | 47.65 (ratio 1.191) | 56.40 (ratio 1.410), spikes to clamp | **FAIL** — shared timestamp |
| Patched | 20.40 (ratio 0.510) | 20.40 (ratio 0.510) | **PASS** — bit-identical |

Buttons and wheel pass through unchanged. 200,000-report stress (µs-range
dt, clamp-limit deltas): largest output 5990 counts, bound 262144 → PASS,
no oops.

### Parameter layer (live sysfs)

```text
ACCEL before: 644245094
echo 0.15 > ACCEL      -> 644245094   (decimal accepted)
echo abc > ACCEL       -> -EINVAL     (rejected, old value kept)
echo 644245094 > ACCEL -> 644245094   (CLI raw form unchanged)
echo 5 > MODE          -> 5           (mode bounds 0–5; echo 6 -> -EINVAL)
echo 2.0 > SYNC_GAIN_MOTIVITY -> 8589934592   (decimal form works)
echo "0.0,10.0,50.0,500.0" > LUT_X -> 0,42949672960,214748364800,2147483648000
echo "1.0,abc" > LUT_Y -> -EINVAL      (old table preserved)
```

### Live LUT + frame aggregation (uinput, Linear daily profile)

- Probe: 60 frames of dx=40 at ~1 ms; with daily Linear/sens 0.62 result
  avg=60.10, 60 events/frame. Frame aggregation: sending 20+20 or 10+15+15 in
  one frame produced identical `sum=3606 avg=60.10 out_events=60`; sending
  20 + (-20) in one frame produced 0 events / sum 0. Previously only the last
  axis event in a frame was accelerated and the earlier ones passed through
  raw; single-event behavior is unchanged.
- LUT mode 5 with table `(0,0.5),(10,0.5),(50,4.0),(500,4.0)` (normalized
  speed at dx=40 × 0.625 ≈ 25): 26.48 avg ≈ prediction ~28 (actual cadence
  ~1.06 ms); doubling Y live gave 52.27 avg; clearing the table (identity)
  gave 15.90 avg (prediction ~15.5). Mode restored to 0, table cleared,
  old sysfs profile diff = identical, 7 reset scripts md5-unchanged.

### Mode-4 live probe (uinput, 60 reports of dx=20 @ ~1 ms, SENS_MULT=1, DPI=1000)

| Configuration | Measured avg/report | Predicted | Notes |
| --- | --- | --- | --- |
| Linear daily curve | 75.70 | ≈78 (cap) | At accel 0.15, cap 3.9 |
| Gain defaults (1.0/0.5/1.5/5.0) | 24.92 | ≈25 | 1.5× motivity region start |
| Gain sens-mult 1.3, real DPI 1600 | 17.93 | — | Double the 0.65 result, as expected |
| Gain Windows-fitted (0.7/0.7/2.1/3, sens 1.91, DPI 1600) | 31.43 | 31.9 | Curve fit confirmed live |
| Daily Linear restored (sens 0.65, DPI 1600) | 22.40 | ≈23 | Post-rollback sanity |

### CLI 0.7.0 round-trip (stock PR #119 binary, live)

`set param sync-gain-smooth 0.6` → sysfs `2576980378` (exact), reset script
written; `set mode synchronous-gain` → sysfs MODE=4, `get mode` reads back
the gain curve; `set all synchronous-gain 1.0 0.5 1.5 5.0` → defaults;
`set mode linear` → daily profile intact. All demo changes reverted
(reset-script md5s identical to originals).

### Local patched CLI 0.7.0 LUT round-trip (2026-12-25)

Cargo workspace tests passed (`cargo test --all`: 6 tests) and release build
installed via `fedora/install.sh --with-cli` (log: "applied local CLI LUT
patch", `maccel-cli 0.7.0`; stock backup `/usr/local/bin/maccel-0.7.0-stock.bak`).
Live:
- `maccel set lut-x "0.0,10.0,50.0,500.0"` → `get lut-x` =
  `0,42949672960,214748364800,2147483648000`; `maccel set lut-y
  "0.5,0.5,4.0,4.0"` → `get lut-y` =
  `2147483648,2147483648,17179869184,17179869184`.
- Reset scripts created with kernel-normalized raw tables:
  `echo "0,42949672960,..." > .../LUT_X;` and same for LUT_Y.
- `maccel set mode lut` → sysfs MODE=5; `maccel get mode` →
  `Look-up Table` + common params + note to use `get lut-x`/`get lut-y`.
- `maccel set all lut` → prints hint; `maccel get all lut` → note + common.
- Old modes: `set mode synchronous-gain` → MODE=4, `get mode` gain values;
  `set mode linear` → MODE=0; `get all synchronous-gain` / `get all linear`
  still work.
- Restored LUT_X/Y empty, MODE=0, reset dir backup restored: old sysfs diff
  identical, 7 reset scripts md5 OK, CLI `get mode` Linear.

## Benchmarks (`tests/bench.c`, Zen 2 / G305 machine, 2M iterations)

Paired runs on the same host, before and after the 2026-12-24 sqrt/interval
optimization (prepared configuration):

| Path | 0.6.0 | Patched before 12-24 | Patched after 12-24 |
| --- | --- | --- | --- |
| 8× `atofp` parses | 67–72 ns | 0 (parse on write) | 0 |
| linear 8×3, unprepared | 193 ns | 206 ns | 109 ns |
| linear 8×3, prepared | ~260 ns total | 164.1 ns | **54.7 ns (3.0× faster)** |
| linear 40×0 (single axis) unprepared | — | 221.8 ns | 47.0 ns (4.7× faster) |
| natural 8×3, prepared | 228 ns | 196.5 ns | **96.4 ns** |
| synchronous 8×3, prepared | 420 ns | 340.0 ns | **231.6 ns** |
| synchronous_gain 8×3, prepared | — | 165.6 ns | **64.5 ns (2.6× faster)** |
| lut 8×3, prepared (2026-12-25) | — | — | **55.8 ns** (same run: Linear 58.4, gain 66.9) |

Why: profiling showed `fpt_sqrt()` was ~154 ns of the ~155 ns report path
(`magnitude()` ran Newton from A/2 with one 128-bit fixed-point divide per
two operand bits, ~18–20 divides/report). `math.h` now seeds Newton from the
operand's integer log2 (`__builtin_clzll`), landing within 2× of the root so
six iterations give full 32-bit fractional precision; single-axis frames
return exact `|x|`/`|y|` without any sqrt. `accel_k.h` also replaces the
per-report 128-bit divide that converts `delta_ns` to milliseconds with the
exact 64-bit `delta_ns << 32 / 1e6` multiply/shift (verified 0 mismatches
against the old path over 243,014 timestamps from 100 ns to 1 s). All mode
snapshot tests remain byte-identical.

At 1000 Hz polling the prepared Linear path is ~0.005% of one core (0.044%
at 8000 Hz), and synchronous_gain ~0.006% (0.052% at 8000 Hz). The earlier
2026-12-22 optimization review (bit-scan octave, shift interpolation index,
cached below-first sensitivity, prepared-config pointer under seqlock, no
824-byte union copy per report) also remains in place.

LUT preparation (sysfs-write path only): ~50 µs/call pinned (old ~56 µs)
after hoisting activation constants out of the 194 trapezoid samples —
irrelevant to the hot path, and built before the seqlock is taken so readers
never block on it.

## Build verification record

- `make -C driver build`: clean, no warnings (koon kernel, GCC; re-verified
  2026-12-25 on `7.4.0-59.koon.hp.74g.fc46.x86_64` with `-Wall -Wextra`,
  CONFIG_FRAME_WARN=2048 — static build slot keeps frames small).
- DKMS installed for: running koon kernel, 7.3.9 koon, 7.4.0-rc koon
  (×2 variants). Official 7.3.8: no headers available in repos (upstream
  fact, recorded).
- PR #119 sandbox reproduction (upstream clone): `make test` PASS,
  `make build` PASS (940K `maccel.ko`), `cargo test --all` PASS,
  `make build_cli` PASS — evidence for the build/install audit in
  [07-upstream-pr-triage.md](07-upstream-pr-triage.md).

## Regression discipline

Every change in this repo was gated by: full `make test` (snapshots =
byte-exact for existing modes), kernel compile, DKMS install, live sysfs
diff vs the pre-change profile snapshot, and a uinput probe. The daily
profile snapshot used for diffs lives in
`~/maccel-backups/20261221-185821-linear-daily/` (see
[08-rollback-and-troubleshooting.md](08-rollback-and-troubleshooting.md)).
