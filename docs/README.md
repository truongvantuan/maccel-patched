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
| [03-modes-and-configuration.md](03-modes-and-configuration.md) | All five modes, math, parameters, CLI/sysfs usage, Windows-EPP fitting |
| [04-fedora-deployment.md](04-fedora-deployment.md) | Fedora install, DKMS, Secure Boot, udev/boot persistence, CLI builds |
| [05-system-optimization.md](05-system-optimization.md) | Fedora/GNOME desktop tuning done alongside (kernel, BORE, tuned, network, cleanup) |
| [06-testing-and-benchmarks.md](06-testing-and-benchmarks.md) | Test suites, live uinput tests, benchmarks, and measured numbers |
| [07-upstream-pr-triage.md](07-upstream-pr-triage.md) | Every upstream PR reviewed; decisions for #119, #127, others |
| [08-rollback-and-troubleshooting.md](08-rollback-and-troubleshooting.md) | Rollback snapshot, restore procedure, common problems |
| [09-decisions-and-known-limits.md](09-decisions-and-known-limits.md) | Key decisions, rejected options, and known limitations |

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

**State as of 2026-12-22.**

- 8 commits on `main`: the 6 earlier commits were pushed to `origin/main`;
  the 2026-12-22 code commit `39ccfdf` and this docs commit are local ahead
  of origin. Working tree clean after this docs commit.
- Driver tests: **60/60 pass** (64-bit full suite; gain suite also green at
  `FIXEDPT_BITS=32`). Existing mode 0–3 snapshot outputs unchanged by the
  mode-4 integration; optimized gain lookup keeps the Raw Accel references.
- Live mouse: switched to flat 1:1 Synchronous Gain
  (0.5 / 0.03 / 1.01 / 16384, sens-mult 1.616, 1600 DPI) because Windows is
  normally used with acceleration disabled; exact fixed-point effective
  sensitivity measured 1.0001 across 0.005–1000 c/ms. The earlier
  Windows-EPP-fitted gain profile (0.5/0.03/2.2/3.65, sens 2.0, RMSE 0.031)
  and saved Linear-profile match remain documented as alternatives. Full
  Linear rollback snapshot verified restore-then-reapply (sysfs diff
  identical).
- Latest review (2026-12-22): gain fitted against Raw Accel's Windows EPP
  velocity points; prepared-config hot path reads directly under
  the seqlock instead of copying the 824-byte prepared union (which includes
  the gain LUT) per report; gain lookup uses bit-scan octave + shift index,
  precomputed below-first sensitivity, and overflow-safe high-speed
  extrapolation; `fedora/install.sh --with-cli` now builds the gain-capable
  0.7.0 CLI by default.
- Bench (Zen 2, G305): Linear prepared ≈166–244 ns/report, synchronous gain
  prepared ≈169–255 ns/report (paired old/new run: gain 244 → 169 ns) —
  ≈0.02% of one core at 1000 Hz polling.
- DKMS builds installed for all koon kernels on the machine; the official
  7.3.8 kernel's headers are no longer in the repos, so it cannot be rebuilt
  until they return.
- CLI: PR #119-built 0.7.0 CLI installed at `/usr/bin/maccel` (0.6.0 binary
  backed up at `/usr/local/bin/maccel-0.6.0.bak`) so mode 4 is configurable
  through the CLI.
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
| Per-report cost (Linear) | ~260 ns (0.6.0) → ~166 ns (prepared), ≈36% less |
| Per-report cost (Gain) | Prepared LUT ~169–255 ns (old ~244–356 ns); kernel path no longer copies 824-byte prepared union |
| Panic risk | Saturating division + dt guards; 200k-report stress bounded, no oops |
| New mode (Synchronous Gain) | Integrated, live-verified (probe avg matched prediction), extreme-value tested, optimized and live-configured Windows-fitted on 2026-12-22 |
| Mouse feel | Live gain mode is flat 1:1 matching Windows acceleration-off (effective 1.0001 from 0.005–1000 c/ms); Windows-EPP gain fit (log-RMSE 0.031) and Linear-profile match (RMSE 0.048) documented as one-command alternatives |
