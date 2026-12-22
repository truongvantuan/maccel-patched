# Upstream PR triage

Every PR in `Gnarus-G/maccel` was reviewed against this tree. Summary table
(first — also in root README), then detailed records for the two PRs that
were integrated (#127, #119) including the #119 build/install audit.

| PR | Subject | Decision |
| --- | --- | --- |
| #127 | Cache driver acceleration configuration | **Integrated** — prepared config + seqlock, adapted to per-device runtime and typed params |
| #129 | Fix NixOS kernel module installation | Not applicable (no Nix packaging here) |
| #126 | Restore AUR publishing automation (draft) | Not applicable (local package) |
| #124 | Restore angle snapping (draft) | Not integrated — draft marked "do not merge without maintainer decision" |
| #119 | Add Synchronous Gain mode | **Integrated locally (adapted)** — mode 4, LUT under seqlock, typed/clamped params; upstream PR still open/conflicting/unmerged |
| #113 / #114 | Add classic acceleration mode | Not integrated — same mode-4 ordinal collision with #119; no benefit over Linear |
| #108 | Update PKGBUILD | Superseded — pkgver-only, this repo has its own PKGBUILD |
| #101 | Profiles support (closed draft) | Not integrated — unfinished |
| #84 | Fix TUI graphs (closed) | Not applicable — TUI is upstream binary |
| #72, #24, #11 | Cargo.lock / Motivity / HID parser | Obsolete or superseded |
| merged PRs | — | Already present (tree bases on upstream `main`) |

## PR #127 — prepared configuration (integrated 2026-12-14)

Adds precomputation of DPI factor, rotation trig, and curve constants on
parameter write. Integrated and further adapted: seqlock publication
(writers are rare sysfs writes; readers retry), cold/out-of-line rotation
injection, and this tree's typed parameters (PR #127 assumed the old
string-param layer in places). Local extension on top: Linear
`offset==0` divide elimination (commit `0916d81`).

## PR #119 — Synchronous Gain: inspection record

PR: <https://github.com/Gnarus-G/maccel/pull/119> — "Add Synchronous Gain
acceleration mode", branch `feat/78-synchronous-gain`, head
`cedcd083de` ("Separate synchronous implementations"), 8 commits,
33 files, +2459/−290. State at inspection (2026-12-21): **open, not draft,
`mergeable=false` (`dirty`/conflicting), not merged**, no reviews (only
Vercel/CodeRabbit bot comments), no activity since 2026-08-02, latest
upstream release still `v0.6.0`.

### What it adds

- New mode ordinal **4** (`synchronous_gain`); ordinals 0–3 preserved.
- Params `SYNC_GAIN_GAMMA/SMOOTH/MOTIVITY/SYNC_GAIN_SPEED`.
- `driver/accel/synchronous_gain.h`: the synchronous S-curve treated as
  output-velocity slope and integrated into a **97-point log-spaced LUT**
  (speeds 2⁻³…2⁹ counts/ms, 8 points/octave, trapezoidal integration with
  2 partitions/interval), rebuilt only when gain params change; PR
  publishes it via a private `rwlock`+`mutex` (kernel) / thread-local
  cache (userspace).
- CLI/TUI 0.7.0 in-branch, NixOS module support, Raw Accel parity tests.

### Build/install audit (the specific question asked)

**Build: yes (with a gap). Install: no.**

| Evidence | Result |
| --- | --- |
| Actions `Tests` runs on the branch | 3 runs, all success — `30725943914` (89a985f), `30726029417` (ed856b5), `30726875730` (3878a48) |
| Final head `cedcd08` in CI | **Never tested** — pushed 01:37 UTC, last CI run 01:20 UTC; only check-run is Vercel. That commit adds the 215-line `synchronous_gain.h` + refactors `synchronous.h` |
| CI coverage (`.github/workflows/Tests.yml`) | Only `make test` + `cargo test --all`. **Never** `make build`, DKMS, or module loading — kernel compilation is not CI-verified upstream at all |
| PR-body claimed verification | Lists `make test`, 32-bit test, `make build`, `cargo test`, fmt, clang-format (unverifiable from GitHub now — run logs expired, HTTP 410; no artifacts) |
| Author's own checklist | ❌ *"Exercise the installed module and mouse flow on a test machine"* unchecked; Nix parse explicitly not run |
| Local reproduction at `cedcd08` (sandbox clone, this machine) | `make test` ✅ (incl. gain suite 3/3), `make build` ✅ (`maccel.ko` 940K vs koon headers), `cargo test --all` ✅, `make build_cli` ✅ (2.4M, reports 0.7.0, `set mode` lists `synchronous-gain`) |
| Release | None — no `v0.7.0` tag/release; default `install.sh` downloads the latest *release* CLI, so it wouldn't fetch this CLI without `BUILD_CLI_FROM_SOURCE=1` |

### How it was integrated here (adaptation, not merge)

The PR was **not** merged (it conflicts and is based on the old charp
param layer). Instead the LUT math was ported into this tree's prepared
configuration:

- Gains its own `prepare_…`/`__prepared_…_sens_fun` pair; the LUT lives in
  `prepared_accel_args` and is published by the existing seqlock — the
  PR's rwlock/mutex and userspace thread-local cache are deleted.
- Parameters are typed `module_param_cb` values clamped by the shared
  `sanitize_sync_curve` (the PR's string path had no clamping for
  zero/negative motivity/sync-speed — a real hazard ported safely here).
- Hot path for Linear and modes 0–3 is untouched (snapshots byte-identical).

…which is also the missing install/mouse-flow verification, now supplied:
DKMS install + uinput live probe + CLI round-trip (see
[06-testing-and-benchmarks.md](06-testing-and-benchmarks.md)). The 2026-12-22
review further optimized the prepared hot path and gain lookup under this
same design (see [01](01-project-history.md) Phase 8).

## Raw Accel Synchronous Gain vs Linear (reference)

| Property | Linear (mode 0) | Synchronous Gain (mode 4) |
| --- | --- | --- |
| Curve meaning | Sensitivity multiplier directly | Slope of output velocity, integrated |
| Shape | Straight ramp + hard cap | S-curve in log-speed; effective sens lags (integral average) |
| Low speed | ≥1× (never slows vs baseline) | Can be **below** 1× (`1/motivity`) |
| High speed | Flat clamp at `output_cap` | Smooth approach to `motivity` |
| Params | accel, offset, output_cap | gamma, smooth, motivity, sync_speed |
| Driver cost | 1 mul (offset=0 fast path) | LUT lookup + interpolate + divide |

For the author's daily profile (Linear) PR #119 offered no benefit by
itself — it is a different feel, integrated as an alternative, not a
replacement (see [03](03-modes-and-configuration.md)).
