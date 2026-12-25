# Project documentation — maccel-patched

Complete documentation and summary of all work on this project from its
start through 2026-12-22, plus the Fedora desktop optimization work that was
done alongside it on the same machine (HP EliteDesk 405 G6).

- Repository: <https://github.com/truongvantuan/maccel-patched>
- Upstream: <https://github.com/Gnarus-G/maccel> (maccel 0.6.0 base)
- Driver module version: `0.6.0-fedora` (DKMS package `0.6.0.1`)
- Saved daily mouse profile: **Linear** (Windows-EPP matched), Logitech G305
  at 1600 DPI. Since 2026-12-22 the live profile is **Synchronous Gain
  (mode 4)** configured as a flat 1:1 response matching Windows with
  Enhance Pointer Precision disabled (`0.5 / 0.03 / 1.01 / 16384`,
  sens-mult 1.616); rollback is one script away
  (`~/maccel-backups/20261222-101331-linear-pre-gain/restore.sh`).

## Documents in this folder

| File | Contents |
| --- | --- |
| [01-project-history.md](01-project-history.md) | Full chronology, commit by commit, and session-by-session summary |
| [02-architecture-and-driver.md](02-architecture-and-driver.md) | Driver architecture, hot path, per-device runtime, parameter layer, sanitization |
| [03-modes-and-configuration.md](03-modes-and-configuration.md) | All seven modes (incl. Custom LUT mode 5 and H/V LUT mode 6), math, parameters, CLI/sysfs usage, Custom Curve mapping, Windows-EPP fitting |
| [04-fedora-deployment.md](04-fedora-deployment.md) | Fedora install, DKMS, Secure Boot, udev/boot persistence, CLI builds |
| [05-system-optimization.md](05-system-optimization.md) | Fedora/GNOME desktop tuning done alongside (kernel, BORE, tuned, network, cleanup) |
| [06-testing-and-benchmarks.md](06-testing-and-benchmarks.md) | Test suites, live uinput tests, benchmarks, and measured numbers |
| [07-upstream-pr-triage.md](07-upstream-pr-triage.md) | Every upstream PR reviewed; decisions for #119, #127, others |
| [08-rollback-and-troubleshooting.md](08-rollback-and-troubleshooting.md) | Rollback snapshot, restore procedure, common problems |
| [09-decisions-and-known-limits.md](09-decisions-and-known-limits.md) | Key decisions, rejected options, and known limitations |
| [10-community-forks-review.md](10-community-forks-review.md) | 2026-12-25 survey of all 23 upstream forks/branches: LUT mode, paccel rewrite, classic accel, Nix fixes, security findings |
| [11-custom-curve-presets.md](11-custom-curve-presets.md) | Custom Curve 4 official `.cc4` presets (exact installer definitions), standalone `.cc4`/`.ccurve` evaluator and LUT/H-V helper, mode-6 recovered native driver semantics, legacy conversion, static LUT error table, unsupported presets, usage/verification |

The root [README.md](../README.md) remains the short user-facing overview;
`fedora/README.md` holds Fedora install details. This folder is the complete
record.

## Executive summary

**What the project is.** A patched, hardened build of the upstream maccel
0.6.0 kernel mouse-acceleration driver, packaged with DKMS so it rebuilds on
every kernel update, plus integration for Arch/CachyOS and Fedora. It fixes
known stock-0.6.0 bugs (a divide-by-zero kernel panic, cross-device state
sharing, per-report string parsing, missing input validation) and adds
performance work (prepared configuration published under a seqlock) and an
extra acceleration mode (Synchronous Gain, mode 4).

**Why.** The author needed Windows-like mouse feel (Windows EPP curve) on
Linux with maximum stability for daily development use, on a machine with
small firmware quirks (HP EliteDesk 405 G6) where a kernel panic or frozen
pointer is a real risk.

**State as of 2026-12-24.**

- All commits on `main` are pushed to `origin/main`.
- Driver tests: **94/94 pass** (64-bit full suite; LUT/H-V, gain and
  magnitude suites also green at `FIXEDPT_BITS=32`). Existing mode 0–3
  snapshot outputs unchanged by every integration/optimization.
- New 2026-12-25 (community recommendations): **custom LUT mode 5**
  (`LUT_X`/`LUT_Y` comma-separated params, up to 128 points, clamped/sorted,
  prepared seqlock with precomputed slopes) and **multi-event frame
  aggregation** (`sum_x/sum_y` per SYN_REPORT in the per-device runtime).
  **CLI support** via local `patches/01-cli-lut.patch` applied by
  `fedora/install.sh --with-cli` (`set mode lut|hv-lut`,
  `set/get lut-x|lut-y|lut-vx|lut-vy`, `set/get speed-metric`, LUT/H-V TUI
  tabs, automatic reset scripts; stock 0.7.0 backup still sysfs-only).
  LUT bench 55.8 ns; single40 = double20 = triple10 live output, cancel
  20+(-20) = 0.
- Custom Curve presets (2026-12-25): replaced the initial preview-SVG
  approximations with the **18 exact official `.cc4` definitions** recovered
  from the Custom Curve installer resources, bundled verbatim under
  `presets/official/` with a SHA-256 manifest. Added standalone
  `presets/maccel_curve.py` with exact Custom Curve 4 weighted B-spline
  `GetY` evaluation, legacy `.ccurve` conversion matching the app importer,
  ≤128-point driver-safe LUT generation (static `presets/*.lut` for 0–8, 15,
  16), sysfs apply + reset-script persistence, SVG plotting, and tests.
  `presets/apply.sh` now delegates to the helper and regenerates DPI-dependent
  presets (15/16, legacy `.ccurve`) for the live `INPUT_DPI`. Developer's
  Curve 1–4 (11–14) and Presets 10/17 are supported via mode 6 stages;
  only Preset 9 (non-default hand-detector smoothing) is refused; Preset 0
  maps to `no_accel`. Added **mode 6 H/V LUT** (`LUT_VX`/`LUT_VY`, `SPEED_METRIC`,
  `hv_lut` ordinal 6) from the recovered native `ccmouaxl.sys` profile
  pipeline: separate horizontal/vertical curves with Independent/Euclidean/
  Max metric, exact Preset 11 support (`.hv`), and added the recovered
  Developer's Curve profile stages (bias/bias table, input/output smoothing,
  hand-accel modulation, Dimension) for Presets 12–14. Verified 32 helper
  tests, 94 driver tests, kernel/CLI warning-free builds, and fixed-point
  equivalence within 1 count of a double simulation of native
  `FUN_140001000` using exact DriverProfile tables.
- Live mouse: daily **Linear** profile restored after the gain experiments
  (accel 0.15, offset 0, output-cap 3.9, sens-mult 0.62, 1600 DPI); gain
  parameters at defaults. Synchronous Gain (mode 4) remains available; the
  flat 1:1 and Windows-EPP gain fits are documented in
  [03-modes-and-configuration.md](03-modes-and-configuration.md) as
  one-command alternatives, and rollback snapshots live under
  `~/maccel-backups/`.
- Latest source work (2026-12-24, on Fedora 45 + koon 7.4.0-59 fc46):
  `math.h` `maccel_sqrt()` seeds Newton from the integer log2 (6 divides
  instead of ~20) and `magnitude()` short-circuits single-axis frames;
  `accel_k.h` replaces the per-report 128-bit ns→ms divide with the exact
  64-bit constant multiply/shift. Stability pass: `/dev/maccel` read honors
  size/offset/EOF with checked init errors; last-speed reporting is
  atomic64; param writes + snapshot refresh serialized by a mutex; gain
  above-table extrapolation precomputed; `fedora/install.sh` pipefail bug
  fixed so the rebuilt module actually reloads and builds all headers-present
  kernels. Kernel build warning-free (also `-Wall -Wextra`); **66 tests**
  at that point; profile verified byte-identical after DKMS reload across all
  three koon 7.4 kernels.
- Earlier 2026-12-22 source work (`39ccfdf`, `f51d82d`, `1f37c16`):
  prepared-config hot path reads directly under the seqlock instead of
  copying the 824-byte union per report; gain lookup uses bit-scan octave +
  shift index, precomputed below-first sensitivity and overflow-safe
  high-speed extrapolation; gain curve fitted to Raw Accel Windows EPP and
  flat 1:1 points; `fedora/install.sh --with-cli` builds the gain-capable
  0.7.0 CLI by default.
- Bench (Zen 2, G305, paired 2026-12-24): Linear prepared **164 → 55
  ns/report** (3.0×), synchronous_gain prepared **166 → 65 ns** (2.6×),
  natural 196 → 96 ns, synchronous 340 → 232 ns — ~0.005% of one core at
  1000 Hz polling.
- DKMS builds installed for all three koon 7.4 kernels (74d/74e/74g;
  machine rebooted into 74g during the 2026-12-25 work);
  the old 7.3.8 official kernel headers are no longer available in the
  repos.
- System audit (2026-12-24, see [05-system-optimization.md](05-system-optimization.md)):
  NextDNS 10-second DNS reactivation loop fixed (10,893 reactivations →
  0), journal capped at 200M plus vacuumed, weekly btrfs scrub timer added,
  updates applied, PSI-io false positive traced to amdgpu flip waits.
  Note: `/etc/selinux/config` is currently `SELINUX=disabled` (set
  2026-12-17) — not changed by this work; restore `enforcing` if desired.
- CLI: locally patched 0.7.0 (PR #119 branch + `patches/01-cli-lut.patch`),
  supporting modes 0–6, `lut-x`/`lut-y`/`lut-vx`/`lut-vy`/`speed-metric`, and
  automatic reset scripts; rebuild/reinstall via `fedora/install.sh --with-cli`
  to update `/usr/bin/maccel` to the mode-6-patched binary. Stock binaries backed up at
  `/usr/local/bin/maccel-0.6.0.bak` and
  `/usr/local/bin/maccel-0.7.0-stock.bak`.
- Desktop (same sessions): BORE scheduler adopted (scx_lavd unit kept but
  disabled), custom tuned `desktop-performance` profile, BBR+fq, Wi-Fi/USB
  power-save off, guest-agent and error-source packages removed, full dev
  toolchain installed and verified. Details in
  [05-system-optimization.md](05-system-optimization.md).
- Rollback snapshots of the daily Linear profile:
  `~/maccel-backups/20261222-101331-linear-pre-gain/` (fresh, pre-gain
  experiment) and `~/maccel-backups/20261221-185821-linear-daily/` (original;
  see [08-rollback-and-troubleshooting.md](08-rollback-and-troubleshooting.md)).

**Headline results.**

| Area | Result |
| --- | --- |
| Stock 0.6.0 multi-mouse bug | Reproduced (solo mean 47.65 vs interleaved 56.40 counts); patched build identical (20.40 / 20.40) |
| Parameter parsing | Was ~8× `atofp()` per report; now parsed once on write, hot path = 0 parses |
| Per-report cost (Linear, prepared) | ~260 ns (0.6.0) → 164 ns (prepared) → **55–57 ns** after 2026-12-24 sqrt/interval optimization (~78% less than 0.6.0) |
| Per-report cost (Gain, prepared) | Prepared LUT **65–66 ns** after 2026-12-24 optimization (was 166 ns); high-speed extrapolation line precomputed; kernel path no longer copies prepared union |
| Per-report cost (Custom LUT, prepared) | **55.8 ns** (mode 5, 2026-12-25): bounded binary search + one multiply; precomputed slopes under prepared seqlock |
| H/V LUT (mode 6) + stages | Separate H/V prepared tables, Independent/Euclidean/Max metric, bias/smoothing/hand/Dimension stages, Developer's Curve 1–4 exact mapping; 94 driver tests pass; native double simulation matched within 1 count |
| Panic risk | Saturating division + dt guards; 200k-report stress bounded, no oops |
| New mode (Synchronous Gain) | Integrated, live-verified (probe avg matched prediction), extreme-value tested, optimized on 2026-12-22/24 |
| Mouse feel | Daily profile is Linear (sens-mult 0.62 at 1600 DPI); Synchronous Gain mode 4 integrated as an alternative with flat-1:1 and Windows-EPP fits documented |
