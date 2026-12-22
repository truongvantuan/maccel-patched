# Testing and benchmarks

Every claim in this project was verified by execution. This document is the
test record.

## Userspace test suites (`make -C driver test`)

Greatest-based suites over the same headers the kernel module compiles.
**60 tests total, all passing** at the last full run (64-bit), with the gain
suite also green at `-DFIXEDPT_BITS=32`:

| Suite | Tests | Covers |
| --- | --- | --- |
| `acceleration` | 15 | Snapshot tests: linear (6), natural (4), synchronous (1), no-accel (2), rotation (2) — exact output regression net for modes 0–3 |
| `atofp_conversion` | 5 | Fixed-point parsing/formatting |
| `signed_128_bit_division` | 6 | Saturating `div128_s64_s64` |
| `fp_to_str` | 4 | Fixed-point → string |
| (guard suite) | 5 | Division guards |
| `input_speed_snapshots` | 8 | Speed computation snapshots |
| `stability` | 9 | Per-device isolation, zero/negative interval, DPI 0, cap < 1, negative accel, zero sens, huge input, bounded sensitivity |
| `synchronous_gain_tests` | 8 | Ordinal preservation (0–3 unchanged, gain = 4), Raw Accel reference values, below-first-point clamp, prepared==LUT path, gain≠legacy synchronous separation, invalid-param sanitization (incl. sync-speed upper clamp), extreme-param boundedness, edge speeds (0/negative/16384, high-speed extrapolation) |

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
- `make -C driver build DRIVER_CFLAGS='-DFIXEDPT_BITS=64 -O3 -march=native'`
  on the running 7.4 koon kernel: clean compile, no warnings/errors.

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
echo 5 > MODE          -> -EINVAL     (mode bounds 0–4)
echo 2.0 > SYNC_GAIN_MOTIVITY -> 8589934592   (decimal form works)
```

### Mode-4 live probe (uinput, 60 reports of dx=20 @ ~1 ms, SENS_MULT=1, DPI=1000)

| Configuration | Measured avg/report | Predicted | Notes |
| --- | --- | --- | --- |
| Linear daily curve | 75.70 | ≈78 (cap) | At accel 0.15, cap 3.9 |
| Gain defaults (1.0/0.5/1.5/5.0) | 24.92 | ≈25 | 1.5× motivity region start |
| Gain sens-mult 1.3, real DPI 1600 | 17.93 | — | Double the 0.65 result, as expected |
| Gain Windows-fitted (0.7/0.7/2.1/3, sens 1.91, DPI 1600) | 31.43 | 31.9 | Curve fit confirmed live |
| Daily Linear restored (sens 0.65, DPI 1600) | 22.40 | ≈23 | Post-rollback sanity |

### CLI 0.7.0 round-trip (live)

`set param sync-gain-smooth 0.6` → sysfs `2576980378` (exact), reset script
written; `set mode synchronous-gain` → sysfs MODE=4, `get mode` reads back
the gain curve; `set all synchronous-gain 1.0 0.5 1.5 5.0` → defaults;
`set mode linear` → daily profile intact. All demo changes reverted
(reset-script md5s identical to originals).

## Benchmarks (`tests/bench.c`, Zen 2 / G305 machine, 2M iterations)

| Path | 0.6.0 | Patched (unprepared) | Patched (prepared, 2026-12-22 review) |
| --- | --- | --- | --- |
| 8× `atofp` parses | 67–72 ns | 0 (parse on write) | 0 |
| linear 8×3 | 193 ns | 207 ns | **166–244 ns** (run variance; 165.7 best paired run) |
| natural 8×3 | 228 ns | 248 ns | **219–274 ns** |
| synchronous 8×3 | 420 ns | 437 ns | **342–523 ns** |
| **synchronous_gain 8×3** | n/a | (would rebuild LUT per call — kernel never does) | **169–255 ns** (best paired run 168.7 vs 243.6 old; pinned median ~245–255 vs ~290) |
| Total/report, Linear | ~260 ns | ~207 ns | **~166 ns (≈36% less)** |

At 1000 Hz polling the gain path is ~0.02% of one core; at 8000 Hz ~0.2%.
The paired old/new runs on the same Zen 2 host showed gain prepared dropping
from ~244–356 ns to ~169–255 ns (bit-scan octave + shift index + cached
low-speed value); Linear also benefits from passing the prepared struct by
const pointer instead of copying it. In the kernel the bigger win is
`f_accelerate_cached()`: the 824-byte prepared union (97-entry LUT included)
is no longer copied onto the stack per report, so Linear reports never touch
the LUT cache lines.

LUT preparation (sysfs-write path only): ~50 µs/call pinned (old ~56 µs)
after hoisting activation constants out of the 194 trapezoid samples —
irrelevant to the hot path, and built before the seqlock is taken so readers
never block on it.

## Build verification record

- `make -C driver build`: clean, no warnings (koon kernel, GCC).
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
