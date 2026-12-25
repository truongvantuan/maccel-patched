# Project history

## Origin and goals

The starting point was upstream maccel 0.6.0: a kernel input-handler mouse
acceleration driver with a Rust CLI/TUI. The author's machine (HP EliteDesk
405 G6, Ryzen 7 4750G, 32 GB RAM, 512 GB NVMe, Radeon Vega, Logitech G305)
runs Fedora 45 / GNOME as a daily development desktop, and the goal was
Windows-like mouse feel with maximum stability and responsiveness:

- fix known upstream 0.6.0 bugs before they could bite (one was a real
  divide-by-zero kernel panic class),
- make multi-mouse behavior correct,
- remove per-report string parsing from the interrupt-adjacent hot path,
- validate every parameter so garbage input can never freeze or invert the
  pointer,
- package with DKMS so the module survives kernel updates,
- fit the curve to Windows 11 EPP feel,
- review desktop-level tuning (scheduler, governor, network, power) on the
  same machine without sacrificing stability,
- evaluate the upstream PR backlog and integrate only what is safe and
  useful.

## Commit chronology (this repository)

| Date | Commit | Summary |
| --- | --- | --- |
| 2026-12-10 | `401cb08` | maccel 0.6.0 + per-device state, hardened hot path, validated params — the foundation: per-device `maccel_runtime`, saturating division, timing guards, typed parameters, sanitization, uinput isolation test, stress test |
| 2026-12-14 | `823de2c` | Add Fedora DKMS installer, Secure Boot signing helper, docs — `fedora/install.sh`, `fedora/sign-module.sh`, Fedora notes |
| 2026-12-14 | `aa5b5a4` | Integrate upstream PR #127: prepared acceleration configuration — constants computed on parameter write, seqlock publication, cold rotation injection |
| 2026-12-16 | `0916d81` | Optimize Linear hot path and Fedora desktop tuning — Linear `offset==0` fast path (`accel*speed`, no divide), DKMS `-O3 -march=native`, module version `0.6.0-fedora`, docs |
| 2026-12-21 | `bde71c0` | Add Synchronous Gain as alternative mode 4 — port of upstream PR #119 adapted to the prepared configuration (see 03 and 07) |
| 2026-12-22 | `6a6b43d` | Review Synchronous Gain integration: extreme-value tests, Fedora CLI note, regenerated patch — no driver behavior change |
| 2026-12-22 | `39ccfdf` | Optimize Synchronous Gain hot path + prepared-config publication (no 824-byte per-report copy), cap sync speed, Fedora `--with-cli` default to mode-4 CLI, signing docs fix — see Phase 8 |

## Session-by-session summary

### Phase 1 — Audit and hardening (foundation)

- Reviewed stock 0.6.0 and catalogued nine problems: zero-divisor panic in
  `div128_s64_s64`, a single shared `last_time` timestamp (speed measured
  against the wrong mouse), shared fractional carry across devices/CPUs,
  stale axis pointers after zero frames (stack corruption risk),
  `SYN_DROPPED` ignored, `EV_REL`-only device matching, per-report `atofp()`
  string parsing, no curve range checks, and ungated rotation injection
  (details in [02-architecture-and-driver.md](02-architecture-and-driver.md)).
- Built the patched driver on upstream `main` (which already contained the
  upstream panic and rotation fixes) with local hardening on top.
- Wrote `tests/uinput_isolation.c`: two virtual mice (solo vs interleaved),
  button passthrough, and a 200k-report stress test. Stock 0.6.0 showed the
  shared-timestamp bug (mean 47.65 solo vs 56.40 interleaved, output jumping
  to the clamp on identical movement); the patched build was bit-identical
  (20.40 / 20.40).
- Added `driver/tests/stability.test.c` covering zero/negative interval,
  DPI 0, cap < 1, negative accel, zero sens, huge input, bounded output.
- Parameter layer moved to `module_param_cb` parse-on-write with `-EINVAL`
  on garbage; sysfs ABI unchanged (raw fixed point, decimals also accepted).

### Phase 2 — Fedora install path

- Added `fedora/install.sh`: installs DKMS + `kernel-devel` for the running
  kernel, copies driver sources to `/usr/src/maccel-0.6.0.1`, builds/installs
  via DKMS, installs udev rules (sysfs ownership + reset-script replay),
  sysusers group, and `modules-load.d` so the module loads at boot.
- `--with-cli` builds the upstream CLI/TUI from source with cargo (the Arch
  binary is glibc-incompatible with Fedora).
- Added `fedora/sign-module.sh` for Secure Boot MOK signing.

### Phase 3 — Prepared configuration (upstream PR #127)

- Integrated upstream PR #127 ("cache driver acceleration configuration"):
  DPI factor, rotation sin/cos, and all curve constants are derived once
  when a parameter is written and published under a seqlock, so a report can
  never observe a half-applied `maccel set all`.
- Userspace bench (same headers): Linear prepared ≈166 ns/report vs ~260 ns
  total for 0.6.0 (≈36% less); string parsing eliminated from the hot path.

### Phase 4 — Fedora desktop optimization (same machine, parallel work)

Full detail in [05-system-optimization.md](05-system-optimization.md).
Highlights:

- Custom tuned profile `desktop-performance` (performance governor/EPP,
  boost on, low dirty thresholds, 128 KiB NVMe readahead, swappiness 10,
  `page-cluster=0`), mapped from PPD `performance`.
- Sysctl: `max_map_count`, inotify watches, `fq`+BBR, `nmi_watchdog=0`
  (also in kernel cmdline), `nmi_watchdog` watchdog kept at 1/10s.
- Wi-Fi power-save off; USB receiver `power/control=on`.
- `scx_lavd --performance` was installed and run, then the stability-first
  decision was taken: **BORE** (in-kernel, part of the koon kernel) became
  the daily scheduler and the scx unit was disabled; LAVD remains one
  command away (`systemctl enable --now scx-lavd`).
- Removed guest-only/wrong-arch packages and `polkit-pkla-compat` (source
  of recurring login errors); `anaconda-live` removed with `--noautoremove`
  to preserve Cockpit/Zenity deps.
- Full dev toolchain installed and build-verified (GCC 16, Clang 23, Rust,
  Node, Java, Vala/GTK4 stack, Valgrind, perf, …); git identity + Ed25519
  SSH key configured (push by SSH pending the key being added to GitHub;
  HTTPS/gh worked meanwhile).
- Persistent module version named `0.6.0-fedora`; DKMS flags
  `-O3 -march=native` (resolves to `znver2` on this Zen 2 CPU).
- Post-reboot verification confirmed all persistent settings survived;
  benign firmware/desktop log noise documented.

### Phase 5 — Synchronous Gain: analysis, integration, live test

- Analyzed upstream PR #119 ("Add Synchronous Gain acceleration mode"):
  open, conflicting, unmerged; its own checklist left "exercise the
  installed module and mouse flow on a test machine" unchecked.
- Build/install audit: GitHub Actions `Tests` passed on the first three of
  four feature commits (`make test` + `cargo test --all` only — CI never
  compiles the kernel module); the final head commit `cedcd08` was never
  CI-tested. Reproduced locally in a sandbox clone: `make test`,
  `make build` (kernel module), `cargo test --all`, and `make build_cli`
  all pass at head. **Install: never completed** — no DKMS/modprobe/mouse
  evidence in the PR, no release (latest upstream release still v0.6.0).
  Conclusion recorded, then the mode was ported properly (next bullet).
- **Migrated PR #119 into this tree as alternative mode 4 without breaking
  modes 0–3** (commit `bde71c0`): the 97-point log-spaced LUT math was kept,
  but the table now lives in the prepared configuration (built on parameter
  write, published by the existing seqlock) instead of the PR's private
  rwlock/mutex + userspace thread-local cache. New typed parameters
  `SYNC_GAIN_*`, clamped exactly like legacy Synchronous. Mode ordinals
  0–3 preserved and guarded by a test; snapshot outputs unchanged.
- Bench: synchronous gain prepared = 185 ns/report (Linear prepared ≈168 ns
  in the same run).
- Installed via `fedora/install.sh`; DKMS for running + koon kernels.
  Before/after sysfs diff: daily Linear profile byte-identical, new gain
  params at defaults; reset scripts untouched.
- Live uinput probe through the real input handler: Linear averaged
  75.7/report (≈78 predicted at cap), gain defaults averaged 24.9 (≈25
  predicted) — mode 4 genuinely drives the mouse. `MODE=5` correctly
  rejected.
- Installed the PR-built 0.7.0 CLI (mode `synchronous-gain`, `set all
  synchronous-gain`, `sync-gain-*` params) with the 0.6.0 binary backed up;
  verified a full CLI round-trip (set param → sysfs → get; set mode →
  MODE=4 → back to linear), then reverted demo changes (reset scripts
  md5-identical).
- Saved a complete rollback snapshot
  (`~/maccel-backups/20261221-185821-linear-daily/`: raw sysfs dump, CLI
  reads, reset scripts, generated `restore.sh` + `cli-rollback.txt`) and
  test-ran `restore.sh` (sysfs identical afterwards).
- User tested gain mode: initially slow (expected — gain curve starts at
  1/motivity and the old sens-mult 0.65 compounded it). Raised sens-mult to
  1.3, then fitted the gain curve numerically to the Windows EPP target
  (gamma 0.7, smooth 0.7, motivity 2.1, sync-speed 3, sens-mult 1.91; log-RMSE
  0.059 vs target over speeds 0.1–150 counts/ms). Live probe: 31.4 avg vs
  31.9 predicted.
- Reverted to daily Linear with the snapshot; verified sysfs identical,
  gain reset scripts removed, original reset-script md5s intact.
- (2026-12-22 follow-up: switched the live profile back to the fitted gain
  curve for a longer experiment after taking a fresh Linear snapshot
  `20261222-101331-linear-pre-gain`; restore-then-reapply verified.)

### Phase 6 — Review of the new mode (2026-12-22)

- Warning-free kernel build on the koon kernel; gain suite green at both
  `FIXEDPT_BITS=64` and `=32`.
- Measured LUT prepare cost: 42 µs per parameter write (negligible; built
  before the seqlock is taken, so readers never wait).
- Re-benched: gain prepared 184 ns/report (0.018% of one core @1 kHz —
  cheaper than legacy Synchronous at 340 ns; no hot-path optimization
  warranted). LUT envelope 0.125–512 counts/ms covers the G305's real
  range at 1600 DPI (≈400 max).
- Added extreme-parameter tests (motivity 1.01/16, gamma 0/8, smooth 0/1,
  sync-speed 0.01/100000, speeds 0→100000; in Phase 8 the test inputs were
  lowered to the 16384 c/ms cap so they are valid at 32-bit too):
  sensitivity stays positive and within `[1/motivity, motivity]`. (First run of the new tests exposed two
  bugs in the *assertions* — a raw fixed-point multiply instead of
  `fpt_mul`, and a wrong past-table expectation — diagnosed with values and
  fixed; driver code was correct throughout.)
- Documented in `fedora/README.md` that `--with-cli` builds upstream's
  0.6.0 CLI which cannot select mode 4, with exact PR-branch CLI build
  commands. Corrected test count to 60; regenerated
  `patches/00-local-changes.patch`.

### Phase 7 — This documentation (2026-12-22)

- Wrote this `docs/` set summarizing all of the above: history, architecture,
  modes/configuration, Fedora deployment, system optimization, testing,
  upstream PR triage, rollback/troubleshooting, and decisions/limits.

### Phase 8 — Review, optimize, and Fedora device tuning (2026-12-22)

- Reviewed the mode-4 hot path and found the LUT had made
  `struct prepared_accel_args` 824 bytes while `collect_args()` still copied
  the whole struct by value per report (plus more by-value copies through
  `f_accelerate_prepared`/`prepared_sensitivity`). Changed the kernel path to
  read the published struct directly under the seqlock with retry
  (`f_accelerate_cached`), restoring input/carry only if a sysfs write
  overlaps; curve functions now take const pointers. Linear reports no longer
  touch the LUT's cache lines, and stack/traffic per report drops sharply.
- Optimized Synchronous Gain: hoisted activation constants (logs, divides,
  reciprocals) out of the 194 trapezoid samples per LUT build; replaced the
  up-to-11-iteration octave scan with one bit scan; replaced the interpolation
  index divide with exact power-of-two shifts; cached the below-first-point
  sensitivity; added slope + intercept/speed extrapolation above the table
  top, which also fixes a 32-bit intermediate overflow found by the expanded
  32-bit test at 16384 c/ms (needs a `> table top` branch; Raw Accel reference
  values preserved within tolerance).
- Added sanitization cap `SYNC_GAIN_SPEED`/`SYNC_SPEED` ≤ 16384 (keeps
  64/32-bit fixed point safe and matches the speed cap); test assertions added
  (still 60 tests).
- Fedora: `--with-cli` now builds upstream PR #119's 0.7.0 gain-capable CLI
  by default (`MACCEL_CLI_REF=main` overrides), only requests
  `kernel-devel-<running>` when the build symlink is missing, and fails
  clearly if the running module cannot be unloaded instead of keeping a stale
  module. Fixed `mok.pub` → `mok.der` mismatch in signing docs.
- Test/bench evidence: `make -C driver test` 60/60 at 64-bit; gain suite 8/8
  at 32-bit; kernel compile clean with `-O3 -march=native`; paired benches
  gain prepared ~244 → ~169 ns best run (threshold ranges in 06); LUT prepare
  ~56 → ~50 µs pinned.
- Live experiment: took fresh Linear snapshot and switched the live module
  to fitted gain (0.7/0.7/2.1/3.0, sens-mult 1.91, DPI 1600, MODE=4).
  Restored the snapshot, verified sysfs diff identical, re-applied gain, and
  verified CLI reads/sysfs values and reset scripts. Installing the optimized
  module needs a user-run `sudo ./fedora/install.sh` because this session's
  sudo required a password.
- Follow-up ("most like Windows"): fitted the exact fixed-point driver to
  Raw Accel's default Windows EPP velocity points (1.505,0.8555),
  (4.375,3.3097), (13.51,15.1748), (140,354.7027). The previous 0.7/0.7 fit
  had log-RMSE 0.078; a floating-point fit at smooth 0.05 exposed a 26%
  fixed-point tanh/pow drift in C, so the fit uses the linear-clamp branch:
  gamma 0.5, smooth 0.03, motivity 2.2, sync-speed 3.65, sens-mult 2.0 —
  exact fixed-point log-RMSE 0.031 over 0.05–300 c/ms.
- Final follow-up: user clarified they normally disable mouse acceleration
  on Windows and want "linear" feel in the new mode. Also fitted a mode-4
  approximation to the saved Linear daily curve (gamma 0.5, smooth 0.03,
  motivity 2.013, sync-speed 3.094, sens-mult 1.367; log-RMSE 0.048), then
  switched the live profile to a flat 1:1 gain configuration (gamma 0.5,
  smooth 0.03, motivity 1.01, sync-speed 16384, sens-mult 1.616). Exact
  fixed-point effective sensitivity measured 1.0001 across 0.005–1000
  counts/ms, matching Windows acceleration-off. All alternatives documented
  in [03](03-modes-and-configuration.md).
- Later user adjustments (2026-12-22/24): live profile settled back to
  daily Linear with sens-mult 0.62 (user-tuned); gain parameters returned
  to defaults. The rollback snapshot remains the fallback reference.

### Phase 8 — System-stage re-audit on the FC46 koon kernels (2026-12-24)

Goal: re-analyze logs + system state on the *current* stage (Fedora 45 OS
booting koon `7.4.0-59` fc46 kernels 74d/74e/74f), fix real issues, and
adapt optimizations. Full detail in
[05-system-optimization.md](05-system-optimization.md#2026-12-24-audit-addendum).

- Kernel: `threadirqs` found embedded in the koon 7.4 build
  (`CONFIG_CMDLINE="threadirqs"`) — not from grubby/tuned; left as the
  kernel author's choice and documented. DKMS covers all three installed
  kernels; module `0.6.0-fedora` live, Linear profile verified by uinput
  probe (21.45 avg vs ~21.8 predicted at sens-mult 0.62).
- **NextDNS loop fixed:** `auto-activate true` re-applied system DNS every
  10 s (10,893 reactivations; each flushed the systemd-resolved cache).
  Now: NM carries static DNS `127.0.0.1`/`::1` (`ignore-auto-dns yes`) on
  Wi-Fi + wired, `auto-activate false`, `Restart=on-failure` drop-in.
  Verified: zero new reactivations/flushes in 45 s, `dig` healthy.
- I/O PSI investigated and **cleared**: ~80% "io full" with an idle disk
  is amdgpu flip-done vblank waits (`drm_atomic_helper_wait_for_flip_done`
  stacks) misattributed by PSI — diskstats show ~13% cumulative util,
  btrfs device stats all zero errors, scrub clean. No IOMMU/NVMe change
  warranted (3 AMD-Vi faults/boot, no resets; monitor only).
- Applied pending updates (kernel-tools/perf 7.3.10); journal vacuumed
  421 MB → 189 MB and capped (`SystemMaxUse=200M` drop-in).
- Added weekly **btrfs scrub timer** (Sun ~03:00, persistent, idle I/O).
- gnome-shell `INT64_MAX` JS warnings (201×, Vitals extension suspected)
  and Helium SSL-spam (160×) both stopped at 16:08:55 unactioned —
  monitored, no change. Driver gain tests re-verified 8/8.

### Phase 9 — maccel source hot-path optimization on current stage (2026-12-24)

Focused on the driver source against Fedora 45 + koon `7.4.0-59` fc46:

- Rebuilt on the running kernel: clean, warning-free (also with
  `-Wall -Wextra`); full 60-test suite green, live profile verified.
- Profiled the report path: `fpt_sqrt()` was **154 ns of the ~155 ns**
  Linear prepared path — `magnitude()` ran Newton from A/2 with one
  128-bit fixed-point divide every two operand bits (~18–20 divides per
  report).
- `driver/math.h`: added `maccel_sqrt()` seeded from the operand's integer
  log2 (`__builtin_clzll`), so six Newton iterations reach the same 32-bit
  fractional precision; `magnitude()` returns exact `|x|`/`|y|` for
  single-axis frames (the common high-rate case) without any sqrt.
- `driver/accel_k.h`: 64-bit `delta_ns`→ms conversion now uses the exact
  64-bit `(delta_ns << 32) / 1e6` multiply/shift instead of a 128-bit
  divide per report (tested against old path over 243,014 timestamps:
  0 mismatches; 32-bit keeps old path).
- Added `driver/tests/magnitude.test.c` (4 tests: exact axis, Pythagorean
  diagonals, sign independence, sqrt edges/rounding bound). **64/64 tests
  pass** at 64-bit; magnitude and gain suites pass at 32-bit; **no snapshot
  changed**.
- Paired bench (same Zen 2 host): Linear prepared **164.1 → 54.7 ns**
  (3.0× faster), synchronous_gain prepared **165.6 → 64.5 ns** (2.6×),
  natural 196.5 → 96.4 ns, synchronous 340 → 231.6 ns, single-axis
  221.8 → 47.0 ns.
- Rebuilt and DKMS-installed the module for all three koon 7.4 kernels
  (74d/74e/74f). Reloaded cleanly; live sysfs profile diff vs pre-change
  = identical; reset scripts md5-unchanged; handler attached to G305;
  uinput probe 21.47 avg (unchanged from 21.45 at sens-mult 0.62);
  isolation test solo/interleaved 21.10/21.05, buttons PASS; temporary
  MODE=4 probe worked (8.73 avg), MODE restored to 0 and profile verified
  identical.

### Phase 10 — Stability hardening & installer fix (2026-12-24)

- `input_echo.h`: `/dev/maccel` read now honors buffer size and offset
  (short reads, sequential EOF, negative offset rejected); previously it
  always copied `sizeof(fpt)` bytes regardless, risking a user-buffer
  overrun. `cdev_add()`/`device_create()` results checked with correct
  unwind. Live pread test passed for sizes 1–8, offsets 0–8, size 0, EOF.
- `speed.h` / `input_echo.h`: last-speed reporting is race-free — an
  `atomic64_t` in the kernel (`maccel_set_last_speed` /
  `maccel_get_last_speed`), plain variable in userspace tests.
- `params.h`: parameter writes + snapshot refresh serialized under
  `maccel_param_lock` (concurrent sysfs writers can no longer publish stale
  snapshots); `WRITE_ONCE`/`READ_ONCE` on params and rotation flag;
  `parse_fpt` rejects a trailing `1.` with no digits. Live 2×200 concurrent
  sysfs write stress left the profile identical.
- `synchronous_gain.h`: above-table (speed > 512 c/ms) slope/intercept are
  precomputed in the prepared args instead of two divides per report;
  generic lookup unchanged for tests.
- `fedora/install.sh` bug fixed: `lsmod | grep -q` under `pipefail` caused
  SIGPIPE and skipped `modprobe -r`, so a rebuilt module stayed unloaded
  until reboot. Replaced with `/sys/module/maccel` check; added best-effort
  DKMS builds for other installed kernels with headers. Verified loaded
  build-id now equals on-disk build-id and all three koon 7.4 kernels have
  the module.
- Tests grew to **66/66** (magnitude differential 3,000 values vs
  `fpt_sqrt` within 2 ulp; gain prepared high-speed extrapolation equality);
  kernel build clean with `-Wall -Wextra`; bench unchanged within noise
  (Linear prepared 57.2 ns, gain 66.0 ns); live probe 21.47, gain probe
  8.73, isolation + buttons PASS, profile byte-identical throughout.

### Phase 11 — Community recommendations integrated (2026-12-25)

- **Custom LUT mode integrated as mode 5** (`driver/accel/lut.h`, from
  `AlexanderVanDamme/maccel feature/lut-mode`): up to 128 points, linear
  interpolation, flat ends; new `LUT_X`/`LUT_Y` comma-separated params using
  the existing fixed-point/decimal parser; rows clamped (X 0–16384, Y
  0.01–64), sorted, near-duplicates merged, prepared in `prepare_accel_args_into`
  with precomputed slopes and published under the seqlock. Hot path = bounded
  binary search + one multiply (no divide). The build slot moved to static
  `next_cached_args` so the ~3 KB prepared union stays off kernel stacks
  (CONFIG_FRAME_WARN=2048 clean). Mode 5 appended after modes 0–4; all old
  snapshots unchanged. **CLI support added**: `patches/01-cli-lut.patch`
  (applied by `fedora/install.sh --with-cli` after copying this driver's
  headers) adds `set mode lut`, `set/get lut-x`, `set/get lut-y`,
  `set all lut` hint, LUT TUI tab; reset scripts written automatically.
  Patched CLI live round-trip passed and old modes 4/0 still work; stock
  0.7.0 backup at `/usr/local/bin/maccel-0.7.0-stock.bak` still needs sysfs
  for mode 5. LUT params validated against malformed / >128 entries; empty
  table = identity.
- **Multi-event frame aggregation** (from `l3afyb0y/paccel`): `maccel_runtime`
  now sums every `REL_X`/`REL_Y` event in a `SYN_REPORT` frame (`sum_x/sum_y`),
  keeps the first event's slot for output, and zeroes duplicate events so
  compaction drops them. Single-event frames unchanged; live probes:
  single40 = double20 = triple10 (`sum=3606 avg=60.10 out_events=60`),
  cancel 20+(-20) = 0 movement; previously earlier same-axis events passed
  through raw.
- **Mouseacceleration.com Custom Curve guide mapped**: documented that LUT_Y
  is the curve's sensitivity multiplier, LUT_X is normalized counts/ms at
  1000 DPI; flat ends match Offset/Slope Flat/Limit; Euclidean metric matches
  `input_speed`; conversion formula (`LUT_X = v_raw·1000/dpi`, `sens-mult =
  dpi/1000`) and persistence reset scripts documented in
  [03](03-modes-and-configuration.md); profile hotkeys/smoothing/dimension
  features are outside the static LUT.
- Tests **76/76** at 64-bit (10 new LUT tests; LUT 10/10 + gain 9/9 at
  32-bit); kernel build warning-free on `7.4.0-59…74g`; DKMS installed for
  `74d/74e/74g`; live LUT/probe/profile checks passed; bench LUT prepared
  55.8 ns (Linear 58.4, gain 66.9 in same run); docs + patch regenerated.
  Not adopted from forks: paccel wholesale rewrite, classic PR #113 as-is,
  Nix module fixes (no Nix packaging), SouthPenguinJay hacks/leaked key.

### Phase 12 — Custom Curve presets extracted into LUT files (2026-12-25)

- Analysed mouseacceleration.com/user_guide.html#presets (18 presets):
  page embeds 201-sample SVG preview graphs with plot axes x=12.3..160,
  y=110.8..0. Calibrated X = 0–35 inches/sec linear (Preset 4 Offset Linear
  kink at 5 in/s; Preset 6 linear) and Y = 0–2.4 sensitivity linear
  (Preset 0/17 baseline y=64.6 → 1.0; Preset 7 starts y=110.8 → 0).
- Generated `presets/*.lut` for velocity-only presets 1–8, 15, 16 by RDP
  (tol 0.002 sensitivity, 2–28 points each) from the preview paths; added
  `presets/apply.sh` (list, apply by name, optional SENS_MULT override;
  default exact scaling sens-mult = input-dpi/1000 which writes CLI reset
  scripts automatically).
- Presets 9/10/17 not shipped as equivalent (Hand Accel Modulation; 9/10
  static curves identical to 7/8; 17 static 1.0); 11–14 not shipped (two
  separate H/V curves + Independent metric/Bias/Dimension; one shared
  curve + yx-ratio cannot reproduce); Preset 0 maps to mode 3 no_accel.
- Tested `presets/apply.sh natural` live: mode 5, LUT_X/Y readback match,
  sens-mult=1.6, reset scripts written, uinput probe 78.75 avg vs 60.10
  Linear in same probe; restored daily state (MODE 0, sens 0.62, LUT
  empty, original 7 reset scripts md5 identical, old sysfs profile
  identical). Also caught and restored stray LUT/MODE reset scripts from
  the earlier CLI round-trip; reset dir now exact 7 originals.
- Docs: `docs/11-custom-curve-presets.md`, index/README/03 history links.

### Phase 13 — Exact official `.cc4` presets + standalone core helper (2026-12-25)

- Replaced all preview-SVG-derived approximations with the exact 18 official
  Custom Curve `.cc4` definitions extracted from the installer Avalonia
  resources (`/Assets/Presets/Preset *.cc4`), copied byte-for-byte to
  `presets/official/` with a SHA-256 manifest.
- Recovered and verified the exact Custom Curve 4 weighted cubic B-spline
  evaluator, Edge expansion (`3` copies, weight `0.5`), endpoint slopes,
  512-sample `GetY`, and legacy `.ccurve` importer conversion (Weight 0.5,
  corner flags → Edge, trailing point as right-slope anchor, right slope
  clamped `[-1,1]`, ratio/vertical handling) against application runtime
  reference values.
- Added `presets/maccel_curve.py`: `.cc4`/`.ccurve` parsing, exact
  evaluation, feature classification, driver-fixed-point-accurate mode-5 LUT
  generation (≤128 points, minimum X spacing, 9-decimal formatting always
  containing a dot), static `.lut` generation for presets 0–8/15/16, DPI
  regeneration, sysfs apply + reset scripts, SVG plot, and CLI.
- Updated `presets/apply.sh` to regenerate/apply through the helper using
  live `INPUT_DPI`; added `presets/tests/` with 28 tests (official app
  reference values, legacy conversion, fixed-point/driver model, LUT bounds,
  fake sysfs/reset scripts, CLI). Driver suite unchanged and green.
- Supersedes the Phase 12 approximate `presets/*.lut` tables (same file
  names, now generated from the exact official `.cc4` definitions).
