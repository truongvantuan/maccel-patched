# Decisions, rejected options, and known limits

## Key decisions

| Decision | Choice | Rationale |
| --- | --- | --- |
| Base | Upstream `main` + local patches (not the 0.6.0 tag) | `main` already contains the panic fix (#1) and rotation gate (#9); local work covers the rest |
| Param layer | Typed fixed-point params, parse-on-write | Removes per-report parsing **and** enables `-EINVAL` on garbage; sysfs ABI preserved so the CLI is untouched |
| Invalid values | Clamp, don't reject (except unparseable strings/mode>4) | A half-written `set all` must never freeze the pointer mid-sequence |
| Prepared config publication | Seqlock (existing) for all modes incl. gain LUT | One mechanism, no new locking; LUT built before lock taken |
| Mode 4 ordinal | Appended as 4; 0–3 untouched | Matches PR #119's numbering, preserves saved profiles/reset scripts |
| Mode 5 LUT | Appended as 5; LUT from community fork, hardened (clamps, sort/merge, prepared seqlock, precomputed slopes, comma params) | Custom Curve-style curves; doesn't shift 0–4; hot path 55.8 ns; empty = identity |
| Frame aggregation | Sum all REL_X/Y per SYN_REPORT in runtime; zero duplicates; aggregate once | Fixes earlier same-axis events bypassing curve; single-event behavior unchanged |
| Mode 4 integration style | Port math, not merge PR | PR conflicts, assumes old charp params, untested install path; local port is clamped, seqlocked, live-verified |
| CLI for modes 4/5 | PR-built 0.7.0 binary with local `patches/01-cli-lut.patch` (applied by `fedora/install.sh --with-cli` after copying our driver headers); stock 0.7.0/0.6.0 backed up in `/usr/local/bin` | Only CLI that can drive gain + LUT; `lut-x`/`lut-y` commands and reset scripts; `MACCEL_CLI_REF=main` remains an escape hatch (stock CLI, sysfs for modes 4/5) |
| Daily mouse profile | Saved Linear, sens-mult 0.65 (user-tuned); live switched to flat 1:1 Synchronous Gain (0.5/0.03/1.01/16384, sens-mult 1.616) on 2026-12-22 | User wants Windows with acceleration disabled feel in the new mode; exact fixed-point effective sensitivity 1.0001 from 0.005–1000 c/ms; Linear restored in one command from fresh backup `20261222-101331-linear-pre-gain` |
| Windows EPP reference | Raw Accel default EPP velocity points: (1.505,0.8555), (4.375,3.3097), (13.51,15.1748), (140,354.7027) | Documented accelerated fit log-RMSE 0.031 over 0.05–300 c/ms; not live because user disables Windows acceleration |
| Flat gain profile | motivity 1.01, sync-speed 16384, gamma 0.5, smooth 0.03, sens-mult 1.616 | Uses Synchronous Gain's sanitized floor (1/1.01) far below sync speed; exactly cancels 1000/1600 DPI scaling for 1:1 raw response |
| Saved-Linear match alternative | gamma 0.5, smooth 0.03, motivity 2.013, sync-speed 3.094, sens-mult 1.367 | Closest gain-mode approximation to the old Linear daily curve (log-RMSE 0.048, hard cap cannot be matched exactly) |
| Gain smooth parameter | Keep fit at `smooth ≤ 0.03125` (linear-clamp branch) | Avoids fixed-point `pow`/`tanh` precision drift at 0.05 that gave 26% error at 10 c/ms despite a good floating-point fit |
| Prepared-config hot path | Read published config directly under seqlock with retry; const pointers | Avoids copying 824-byte union (gain LUT) per report; retry restores input/carry only if a sysfs write overlaps |
| Gain LUT hot path | Bit-scan octave, shift index, cached low-speed value, slope+intercept high-speed branch | Removes loop and divide, avoids 32-bit intermediate overflow, keeps Raw Accel reference values within tolerance |
| Sync-speed bounds | Capped at 16384 counts/ms | Keeps fixed-point ln/table safe in 64- and 32-bit builds; far above any mouse report rate |
| Kernel default | koon kernel, official Fedora kernel as GRUB fallback | BORE + tuning; fallback retained for stability |
| Scheduler | **BORE daily**, scx_lavd installed-but-disabled | Fewest moving parts for stability; LAVD one command away |
| CPU idle | No C-state pinning | Avoids idle heat on a desktop that idles a lot |
| THP | `madvise` (unchanged) | `always` rejected — latency/throughput regressions on dev workloads |
| Security tweaks | None weakened | No `mitigations=off`, no SELinux/firewall changes — ever |

## Rejected / deferred options

- **Upstream PR #119 as-is:** conflicting, based on the old string-param
  layer without clamping, never install-tested. Ported instead (see
  [07](07-upstream-pr-triage.md)).
- **Mode 4 ordinal collisions (#113 classic acceleration):** not integrated;
  would collide with gain's id 4 and offers no benefit over Linear.
- **`scx_lavd` extras** (`--autopilot`, `--balanced`, `--powersave`,
  `--per-cpu-dsq`, `--enable-cpu-bw`, `--partial`): core-compaction/dynamic
  modes add latency variability; experimental flags not worth it on a
  homogeneous 16-thread desktop.
- **Random LAVD slice/preempt tuning:** defaults kept; no evidence-based
  need.
- **TLP / auto-cpufreq alongside tuned:** conflicting frequency owners.
- **`localsearch` mask, `btop`/`restic` installs, VA-API setup, btrfs scrub
  timer:** suggested, not applied (observed harmless / user choice).

## Known limits

- **Stock upstream CLIs lack LUT (mode 5):** the installed local patched
  0.7.0 CLI supports `set mode lut`, `set/get lut-x|lut-y`, LUT reset
  scripts and displays "Look-up Table". Stock 0.6.0/0.7.0 binaries
  (`/usr/local/bin/maccel-0.6.0.bak`, `maccel-0.7.0-stock.bak`) still need
  sysfs and misreport mode 5 via `get mode`; if `patches/01-cli-lut.patch`
  fails to apply after an upstream rebase, the installer warns and builds
  stock 0.7.0. The LUT is linear interpolation between sampled points
  (≤128), flat above/below; it does not implement Custom Curve
  smoothing/dimension/angle snapping/hand-accel modulation/hotkeys.
  `presets/maccel_curve.py` implements exact Custom Curve 4 `.cc4`/legacy
  `.ccurve` evaluation and mode-5 LUT generation/apply/persistence for the
  velocity-only Euclidean cases; features outside the driver are detected
  and refused by default.
- **CLI split:** upstream `main`'s 0.6.0 CLI/TUI cannot select mode 4;
  `fedora/install.sh --with-cli` now builds the PR #119 0.7.0 branch by
  default (with `MACCEL_CLI_REF=main` to opt out). Until upstream releases
  the gain CLI, a manually installed 0.6.0 CLI needs sysfs for mode 4.
- **DPI coupling:** `input-dpi` must equal the mouse's real DPI; changing
  DPI in G HUB/Solaar shifts speed *and* curve (maccel multiplies by
  `1000/dpi`).
- **Kernel-level curve:** raw-evdev games see the acceleration (upstream
  behavior, by design).
- **Secure Boot:** the module is unsigned; with enforcement on it requires
  MOK signing (`fedora/sign-module.sh`). This machine has it off.
- **TUI holds `/dev/maccel`:** close the TUI before module reload.
- **7.3.8 official kernel:** headers no longer available in repos, so DKMS
  cannot rebuild the module for it until headers return (koon kernels —
  including the default — are covered).
- **32-bit snapshots:** upstream snapshot files are Q32.32-generated; the
  32-bit build is supported for the gain/stability suites (green at
  2026-12-22, including overflow-safe high-speed gain extrapolation) but the
  snapshot suites are 64-bit-only by construction (pre-existing).
- **Desktop noise:** several benign boot warnings (HP ACPI/WMI, r8169
  ASPM, irqbalance MSI-X denials, PipeWire RAOP) are firmware/kernel-managed
  and documented as such in [05](05-system-optimization.md) — not driver
  defects.

## Future work (candidates, in rough priority order)

1. Rebuild/install the optimized module with `sudo ./fedora/install.sh`
   (the 2026-12-22 review build was compiled clean here, but this session
   had no passwordless sudo to replace the running module; live gain profile
   was set through the already-installed 0.6.0-fedora module, whose curve
   math matches the optimized build) and rebuild for the other installed
   koon kernels with headers.
2. Rebuild for the official kernel when its headers return; retire kernels
   that will never be booted again.
3. Upstream the local sanitization + LUT-under-seqlock design (or track
   PR #119/#127 merges) so a future upstream release can replace the local
   tree cleanly; regenerate `patches/00-local-changes.patch` per release.
4. Automated btrfs scrub timer; `restic` backup of home + `~/Github`.
5. `localsearch` exclusions for build trees if I/O noise ever appears.
6. Revisit `scx_lavd` only if a measured interaction-lag problem appears
   under heavy builds/containers.
