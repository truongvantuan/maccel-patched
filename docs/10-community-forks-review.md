# Community forks review (upstream `Gnarus-G/maccel`)

Surveyed 2026-12-25 against upstream `main` head `e398002` (2026-08-02,
"Revert 'Automate and publish the AUR package' (#125)" — no upstream
commits since then; all newer community work sits in forks/branches).

- 23 forks listed by the API; `SimoneMariaRomeo/maccel` is gone/private
  (404).
- Compared every fork's default branch plus every non-default branch to
  upstream `main` (`compare/main...owner:branch`).
- 31 non-default branches are ahead across 11 forks; most are old copies
  of already-merged or already-triaged work. The genuinely new items are
  below.

## Summary of findings

| Fork / branch | Last work | What it adds | Applicable to us? |
| --- | --- | --- | --- |
| `AlexanderVanDamme/maccel` `feature/lut-mode` (commit `9cf3190`, 2026-11-02) | Nov 2026 | Custom user LUT mode (up to 128 points, linear interpolation, flat ends), unit + snapshot tests, Rust core/CLI/TUI hooks | **Integrated 2026-12-25 as mode 5** with clamping, sorting, prepared seqlock, precomputed slopes, comma params; see below |
| `l3afyb0y/paccel` `main` (commit `de96497`, 2026-07-12) | Jul 2026 | Full personal rewrite/rename: ioctl config ABI, per-device state, frame aggregation, timing EWMA fallback, atomic telemetry, bounded read | **Frame aggregation integrated 2026-12-25**; rest no wholesale (breaks ABI/CLI, slower hot path) |
| `nexiumbiz-debug` `classic-accel-mode` (PR #113, May 2026) + `poofeth` `classic-accel-111` + `pxlsec` `main` (May 2025) | May 2026 | Classic power curve `accel·(x-offset)^exponent/x` | No as-is; needs ordinal 5, sanitization, prepared cache, snapshots; LUT can represent it |
| `Immelancholy/main`, `Lukas-C/main`, `chrisheib/fix/nixos-kernel-module-install` (PR #129) | Oct–Dec 2026 | Fix NixOS module install (`modules_install` + `kernelModuleMakeFlags` etc.) | Nix only; our tree has no Nix packaging |
| `SouthPenguinJay/main` | Jan 2026 | "AI SLOP COMPATABILITY WITH 6.8 MINT KERNEL BEWARE" old-kernel hacks + accidentally committed MOK key in history | **Do not adopt** (see security note) |
| Old/superseded branches across `avisek`, `poofeth`, `nexiumbiz-debug`, `l3afyb0y`, `sy3c4ll`, `dougg0k`, `gnusenpai`, `orhun`, `MCPO-Spartan-117`, `AboyBboy`, `lowerclasswarfare` | 2024–2025 | NixOS early work, profiles, angle rotation, no-accel, AUR, TUI tweaks, GCC warnings, custom-function experiment, leetmouse parser, typos/tests | Already merged, superseded, or abandoned |

## 1. `AlexanderVanDamme/maccel` — `feature/lut-mode` (new, not PR'd)

Commit `9cf3190869` (2026-11-02, "Add LUT acceleration mode (custom curve
lookup table)", Co-Authored-By Claude Fable 5.1; 14 files, +130,569/-2, of
which 2 snapshot files are 65,025 lines each). Based exactly on upstream
`main` (ahead=1, behind=0). No open PR exists for it.

**What it does**

- Appends a fifth mode `lut` after `no_accel` (ordinal 4 on upstream base).
- `driver/accel/lut.h`: `LUT_X`/`LUT_Y` module-array parameters, up to
  `LUT_MAX_POINTS` 128 raw fixed-point points; evaluates sensitivity by
  linear interpolation between points and holds the nearest point's value
  flat below/above the table (`lut_eval`, `lut_segment_index`,
  `lut_lerp`). Intended to reproduce Custom Curve `.ccurve` splines.
- `driver/params.h`: `module_param_array_named(LUT_X/LUT_Y, ..., long/int,
  RW_USER_GROUP)` — raw comma-separated fixed-point lists written through
  sysfs.
- Rust `AccelMode::Lut`, CLI/TUI screens added; `set all lut` / `get all
  lut` are placeholders that only print a note (LUT_X/LUT_Y are not in
  `Param`), so real configuration is sysfs-only.
- `driver/tests/lut.test.c`: 10 pure-function tests — empty/NULL identity,
  single point, exact points, outside range flat, linear midpoints,
  segment bracket, duplicate X, non-monotonic table stays bounded, count
  clamping, min(X,Y) counts. Plus two snapshot tests in `accel.test.c`.
- `scripts/install-local-dkms.sh`: simple local DKMS installer.

**Why it is interesting:** It covers the one capability our tree lacks —
arbitrary user curve shapes (e.g. Windows Custom Curve profiles) — and the
pure LUT logic is well tested. A LUT can also approximate Classic mode, so
it is a more general feature than adding classic power curves.

**Issues to fix before porting to us**

1. **Ordinal conflict:** mode 4 in our tree is Synchronous Gain. LUT must
   be mode **5** (`linear=0, natural=1, synchronous=2, no_accel=3,
   synchronous_gain=4, lut=5`).
2. **Not race-safe:** static `LUT_TABLE_X/Y` and counts are read with
   `volatile` reads in `lut_module_view()` while sysfs may rewrite them.
   There is no seqlock/prepared snapshot: a report can observe torn X/Y
   pairs. In our tree the table must be part of the prepared config
   (validated, normalised, published under `accel_args_lock`).
3. **No sanitization:** user Y values can be negative, zero, or huge
   (negative/zero sensitivity can stop or invert the pointer; our final
   clamp only bounds to `[0, 64]`). X must be non-negative and strictly
   increasing; Y should be clamped to a safe positive range.
4. **Hot path cost:** `lut_lerp` performs `fpt_div(s - x0, x1 - x0)` per
   report plus binary search. In our prepared configuration we can
   precompute each segment's slope (`dy/dx`) at parameter-write time so
   evaluation is `y0 + slope·(s-x0)` with no division; 128 segments are
   small next to the existing 97-entry gain LUT.
5. **CLI/TUI incomplete:** no `LUT_X`/`LUT_Y` parameters in Rust `Param`,
   no `set all lut` implementation. A proper port would need parameter
   plumbing (or document sysfs arrays clearly).

Verdict: high-value enhancement candidate, but needs the same hardening
we already applied to our other modes — not a drop-in patch.

## 2. `l3afyb0y/paccel` — full personal rewrite (`main`, 2026-07-12)

A 97-file rewrite committing "Forgot what was changed tbh its been hours
at this point" after two older commits ("Gate rotation event injection to
kernel >= 6.11", "Format code"). Renames everything to `paccel` (module,
device `/dev/paccel`, group, DKMS identity, CLI 0.1.0, `paccel.install`,
`paccel.sysusers`) and says it conflicts with maccel if both are loaded.
Requires Linux >= 6.11. No Synchronous Gain mode.

**Notable design points**

- **Atomic config ABI instead of sysfs parameters:** removes `params.h`;
  defines `struct paccel_config_v1` (`driver/config.h`) with
  `abi_version` + `struct_size`, validated by
  `paccel_validate_config()`; GET/SET via ioctl on `/dev/paccel`
  (`driver/input_echo.h`), snapshot under `rwlock` (`config_k.h`).
  Validation rejects invalid values (unlike our clamp-on-write policy).
- **Per-device motion state:** `paccel_motion_state` holds fractional
  carry, timestamp, expected interval; `accel_state.last_input_speed`;
  telemetry published via `atomic64_t` (`telemetry_k.h`) — the same race
  we fixed on 2026-12-24, already solved here.
- **Multi-event frame aggregation (`input_handler.h`):**
  `paccel_events()` copies the event buffer into per-device scratch,
  sums all `REL_X`/`REL_Y` events within each `SYN_REPORT` frame into the
  first occurrence (zeroing the rest), injects missing axes before
  `SYN_REPORT`, and accelerates each frame once. **Our current handler
  keeps only the last `REL_X`/`REL_Y` pointer per frame; earlier
  same-axis events in a frame pass through unaccelerated.** This is an
  edge case for devices that emit multiple relative events per report.
- **Timing EWMA fallback (`driver/timing.h`):** clamps `elapsed_ns` to
  `50 µs..20 ms`; out-of-range uses a fallback (1 ms default, or a 7/8 +
  1/8 EWMA of valid intervals). Tests cover 0 → 1 ms, 3 s → 1 ms,
  125 µs, 1 ms. Our path clamps to `100 ns..1 s` (and `dt==0` identity),
  so a stalled report keeps its large dt instead of a typical interval.
- **Proper read bounds:** uses `simple_read_from_buffer` (equivalent to
  our 2026-12-24 `/dev/maccel` fix); checks `cdev_add`/`device_create`
  results.
- **Device matching:** `REL_X` and `REL_Y` bits plus `BTN_MOUSE` /
  pointer/direct properties; our handler requires `EV_REL` + `BTN_LEFT`.
- Adds `tests/config.test.c`, `timing.test.c`, `state.test.c` and an
  identity-renaming shell test; README insists "Runtime driver tests
  belong in a VM, not on the development host."
- TOML config file save/load/import from legacy maccel; systemd user
  service `paccel-apply.service`.

**Why not adopt wholesale**

- Breaks the entire ABI we support: no sysfs `module_param_cb`, no
  `/dev/maccel` speed-read ABI for the existing TUI/CLI/reset scripts;
  different module/device/group names.
- **Hot-path regression vs our prepared config:** `paccel_accelerate()`
  snapshots the whole config, converts to `struct accel_args`, recomputes
  `dpi_factor = fpt_div(...)` and curve constants (logs/pow for
  natural/synchronous) on every report via old `f_accelerate()`; no
  seqlock-prepared constants, no cached curve/LUT. On this Zen 2/G305
  host our prepared path is 55–66 ns; paccel would be slower, especially
  for synchronous/natural.
- Requires 6.11+ only (our version gates still preserve older kernels),
  and its validation misses bounds on `output_cap` etc.
- Scratch buffer allocation + memcpy of the whole event buffer per
  `paccel_events()` call adds overhead vs our in-place handling.

**Ideas worth borrowing selectively**

1. **Frame aggregation of multiple REL events per SYN_REPORT** (can be
   done in our per-device runtime: accumulate sums + first pointers,
   zero duplicate events; no scratch allocation needed).
2. **Expected-interval fallback for jitter/stalls** (optional; test
   desktop feel before changing our [100 ns, 1 s] clamp).
3. **Versioned typed config structure + validate function** as an
   internal library/API improvement; we already get atomicity with
   `maccel_param_lock` + seqlock + prepared config without changing the
   sysfs ABI.

## 3. Classic acceleration forks

- `nexiumbiz-debug/classic-accel-mode` = **open PR #113** ("Add classic
  acceleration mode", fixes #111) plus two older gate/format commits;
  5 commits ahead / 10 behind. `poofeth/classic-accel-111` is a parallel
  fork (4 commits, "Add classic acceleration mode" + "Polish classic
  acceleration docs and tests"). `pxlsec/main` (May 2025) is an older
  attempt: inserts `classic` at ordinal 1 (shifting natural/synchronous
  — breaks saved profiles), uses `<cmath>` in a kernel header, no tests.
- Formula: `sens = 1 + min(accel · (x − offset)^exponent / x, cap − 1)`,
  new `EXPONENT` parameter; exponent 2 reproduces Linear (explicit test).
  Modes appended after `no_accel` (ordinal 4 on upstream base; in our tree
  would be 5 or 6 because 4 is gain). Wired into CLI/TUI/Nix module;
  Rust core mode label "Classic Acceleration".
- PR #113 body admits verification was only `git diff --check`; `cargo
  fmt`, `cargo test`, `make test` were **not run** (prepared on a Windows
  Codex environment without cargo/gcc/make). Neither nexiumbiz nor
  poofeth commits any `Classic__*.snapshot` files (only a small direct
  assertion in `accel.test.c`); the snapshot tests would create new files
  on first run, so there is no regression lock.
- Implementation has no sanitization for `exponent`, `accel`, `offset`,
  or `output_cap`; `fpt_pow` and `fpt_div` run per report (no prepared
  constants); nexiumbiz returns identity for `exponent <= 0`, poofeth for
  `exponent <= FIXEDPT_ONE` — both still allow huge exponents and
  negative accel/cap before our clamp layer.
- **Assessment:** do not adopt as-is. If desired, it is a clean candidate
  as a new appended ordinal with proper clamping/precomputed constants and
  committed snapshots. However the LUT mode above is more general (it can
  sample any classic curve), so investing in LUT mode first is more
  valuable.

## 4. NixOS packaging fixes: `Immelancholy`, `Lukas-C`, `chrisheib` (PR #129)

Issue #128: NixOS module aggregation fails with `kernel/drivers/usb/maccel.ko.cer:
No such file or directory` (Nixpkgs #575192) because the upstream
`module.nix` installPhase manually `cp maccel.ko` instead of using kbuild's
`modules_install`, missing generated/compressed/signed artifacts.

- `chrisheib/fix/nixos-kernel-module-install` (commit `0d16625`, Oct 20
  2026, open PR #129, +14/-5): adds `kernelModuleMakeFlags`,
  `INSTALL_MOD_PATH=${placeholder "out"}`, `INSTALL_MOD_DIR`, `DEPMOD=true`,
  switches to `installTargets = ["modules_install"]` with kbuild
  `-C .../build M=$(PWD)`.
- `Lukas-C/main` (commit `c081add`, Nov 1 2026, 11 lines): same core fix,
  fewer flags.
- `Immelancholy/main` (commit `6f428c1`, Dec 6 2026, 128 lines including
  nixfmt): superset — adds `INSTALL_MOD_STRIP=1`, `DEPMOD=true`,
  `INSTALL_MOD_DIR`, `preBuild = "cd driver || exit"`, plus formatting.

**Relevance:** none directly for our Fedora-only tree (no `module.nix`,
`package.nix`). If we ever ship Nix packaging, use `Immelancholy`/PR #129
approach. Do not backport their manual edit into Fedora files.

## 5. `SouthPenguinJay` — old-kernel hack + committed private key

3 commits Jan 2026:

1. `66d9c3a` "AI SLOP COMPATABILITY WITH 6.8 MINT KERNEL BEWARE"
   - filters `-ftrivial-auto-var-init=zero` out of `KBUILD_CFLAGS` in
     `driver/Makefile` (Mint 6.8 kernel build workaround);
   - converts C23-style `enum accel_mode : unsigned char` to a plain
     `typedef enum { ... } accel_mode` and updates usages (older compiler
     compatibility);
   - **adds `MOK.priv` (EC private key) and `MOK.der` to the repo.**
2. `7d95ab3` "Delete exposed secure boot key" — removes `MOK.priv`.
3. `135687e` "Delete exposed secure boot key" — removes `MOK.der`.

The private key is **still in commit history** and must be treated as
compromised. Do not reuse any key material from this fork; the commit
message itself labels the work AI slop. None of these hacks are needed for
our GCC 16 / 7.4 koon build (warning-free, clean). This is also a reminder
not to commit private keys; our repository never stores MOK keys (signing
script generates them under `/var/lib/dkms/` or user-chosen path).

## 6. Older / superseded branches (no new action)

| Fork(s) | Branch(es) | Status |
| --- | --- | --- |
| `poofeth`, `nexiumbiz-debug`, `l3afyb0y` | `feature/profiles` (4 commits, Feb 2026) | Profiles support = PR #101 (closed draft, not merged) |
| `poofeth`, `nexiumbiz-debug`, `l3afyb0y`, `avisek`, `sy3c4ll` | `feat/angle_rotation`, `feat/noaccel-accel` | Already present upstream (`ANGLE_ROTATION`, `no_accel`) |
| `poofeth`, `nexiumbiz-debug`, `l3afyb0y`, `dougg0k` | `chore/aur`, `fix/PKGBUILD`, `remove-deprecated-dkms-prop` | AUR workflow was reverted upstream (#126); `CLEAN="make clean"` cleanup already absent from our `dkms.conf` |
| `avisek` | `nixos`, `nixos-flakes*`, `nixos-wrap-up`, `feat/nixos-support` (2025) | Pre-upstream NixOS packaging development; superseded by upstream `module.nix` and PR #129 fixes |
| `gnusenpai` | `gcc-warnings` (2024–25, 5 commits) | Non-Clang debug printer / inline keyword ordering; behind 147; our `dbg.h` already handles GCC/Clang and builds clean with `-Wall -Wextra` |
| `AlexanderVanDamme` | `feature/adding-custom-functions` (Aug 2024–Apr 2025, 15 commits) | Experimental custom-function prototype ("Absolutely not sure if it will work"); abandoned predecessor to LUT mode |
| `dougg0k` | `ui-improvements` (Mar 2025) | Old TUI tweaks; behind 55 |
| `MCPO-Spartan-117` | `feat/current-accel-viz` | Old TUI visualization experiment |
| `AboyBboy` | `feat/leetmouse-hid-parser` (Apr 2024, 86 commits) | Old fork experiment; behind 225 |
| `orhun` | `chore/fix_typos`, `tests` (2024) | Old typo/test tweaks; behind 239 |
| `lowerclasswarfare` | `script-rework` | Only the gate-rotation commit (same as PR #119 base), no new enhancement |
| `poofeth`, `nexiumbiz-debug` | default `main` | Only old gate/format commits; otherwise behind upstream |
| `IzetopeDev`, `GG2R10`, `AstroJesCode` | default `main` | Identical to upstream `main` |
| `avisek`, `donborkowskij`, `sy3c4ll`, `dougg0k`, `gnusenpai`, `MCPO-Spartan-117`, `bx-sa1`, `AlexanderVanDamme`, `AboyBboy`, `orhun` | default `main` | Behind upstream (no unique work) |

## Recommendations for this project

1. **Consider porting LUT mode as mode 5** (highest-value community
   feature): require sorted/non-negative X, clamped positive Y, prepared
   table with precomputed segment slopes under the existing seqlock, and
   proper CLI `set all lut`/params support. It enables arbitrary curves
   and makes a separate Classic mode largely unnecessary.
2. **Consider frame aggregation** from `paccel` (sum multiple `REL_X`/
   `REL_Y` events per `SYN_REPORT` in our per-device runtime) — small edge
   case fix, no behavior change for normal one-axis-per-frame mice.
3. **Do not adopt wholesale:** `paccel` (ABI/performance regressions),
   `SouthPenguinJay` (hacks + leaked key in history), classic PR #113
   as-is (unverified, unsanitized, missing snapshots), or Nix fixes (not
   applicable to Fedora-only tree).
4. **Keep our optimization lead:** compared with all forks, our tree
   retains the prepared/seqlock config, now 76 tests, hardened read/param
   layers, gain mode 4 + LUT mode 5, frame aggregation, and 56–67 ns hot path; paccel's atomic config and
   frame aggregation are the only genuinely competitive ideas, and we
   already have equivalent/better atomic telemetry, read bounds, and
   per-device state.
5. Upstream has had no commits since 2026-08-02; open PRs (#113, #119,
   #124, #126, #127, #129) remain unmerged. Our adapted implementations
   and docs are the current maintained path for this Fedora desktop.

## Integration status (2026-12-25)

- **LUT mode — integrated as mode 5** (`driver/accel/lut.h`, params
  `LUT_X`/`LUT_Y`, enum append only): clamps X `[0,16384]` / Y
  `[0.01,64]`, sorts rows, merges near-duplicates (0.0001 c/ms, later Y
  wins), precomputes segment slopes into the prepared configuration under
  the existing seqlock, comma-separated decimal/raw params with invalid and
  >128 rejection, empty table identity, 10 unit tests + live sysfs/probe
  tests. Hot path 55.8 ns prepared. **CLI support added** via
  `patches/01-cli-lut.patch` applied by `fedora/install.sh --with-cli`
  (`set mode lut`, `set/get lut-x|lut-y`, LUT TUI tab, automatic reset
  scripts; stock 0.7.0 remains sysfs-only and is backed up).
- **Frame aggregation — integrated** in `driver/mouse_move.h` /
  `input_handler.h` / `accel_k.h`: `sum_x`/`sum_y` per frame, first event
  slot for output, duplicate zeroing dropped by compaction; live
  single40 = double20 = triple10, cancel = 0.
- **Not integrated:** paccel rewrite/ioctl/timing EWMA, classic PR #113,
  Nix fixes, SouthPenguinJay hacks/leaked key.
- Docs: `docs/02`, `03`, `04`, `06`, `08`, `09`, `README`, root README and
  `patches/00-local-changes.patch` updated; tests 76/76.
