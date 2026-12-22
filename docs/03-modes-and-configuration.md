# Modes and configuration

All modes share: DPI normalization (`×1000/input-dpi` applied to movement
and speed), `sens-mult` (global), `yx-ratio`, optional angle rotation, and
the sanitization bounds in [02](02-architecture-and-driver.md). Switching
mode never touches other modes' parameters.

| MODE | Name | CLI (0.7.0) | Character |
| --- | --- | --- | --- |
| 0 | `linear` | `linear` | Sensitivity ramps linearly with speed, hard cap — **daily profile** |
| 1 | `natural` | `natural` | Exponential-decay approach to a limit |
| 2 | `synchronous` | `synchronous` | S-curve in log-speed around `SYNC_SPEED` |
| 3 | `no_accel` | `no-accel` | 1× (plus sens-mult/DPI only) |
| 4 | `synchronous_gain` | `synchronous-gain` | Integrated S-curve (Raw Accel parity), LUT — alternative |

## Mode 0 — Linear (daily)

```text
sens(v) = 1 + min(accel · (v-offset)² / v, cap-1)      v > offset
        = 1                                            v ≤ offset
```
Fresh preparations with `offset == 0` use the fast path `accel·v`.
Params: `ACCEL`, `OFFSET`, `OUTPUT_CAP` (+0 = uncapped semantics upstream).

**Daily profile (live, saved):** accel 0.15, offset 0, cap 3.9,
sens-mult 0.65, input-dpi 1600 (G305), yx-ratio 1.0.
Effective range at 1600 DPI: 0.41× low → 1.58× high.

### Windows-EPP fitting (how the daily sens-mult was derived)

Windows 11 EPP at pointer speed 10/20 ≈ 0.57× at low speed rising to a
~2.2× plateau. Because maccel scales movement by `1000/1600 = 0.625`,
matching Windows needs `sens-mult = 0.57/0.625 ≈ 0.91` for a true Windows
feel; the user's tuned daily value is 0.65 (slightly slower/heavier than
stock Windows at pointer speed 10, their preference). Measured check:
`dx 40` in → 20.4 out at sens-mult 0.6.

For the closer gain-mode fit, the reference is Raw Accel's published
default Windows EPP velocity curve (input counts/ms → output velocity):
`(1.505035, 0.85549892)`, `(4.375, 3.30972978)`,
`(13.51, 15.17478447)`, `(140, 354.7026875)` (plus `(0,0)`, piecewise
linear, last segment extrapolated). Its sensitivity `y/x` runs from 0.568
at low speed to ~2.58 at high speed; earlier notes used a simplified ~2.2
plateau. Exercising the exact fixed-point driver against those points
showed the old gain fit had log-RMSE 0.078 in effective sensitivity. The
closest fit found is **gamma 0.5, smooth 0.03, motivity 2.2,
sync-speed 3.65, sens-mult 2.0** (log-RMSE 0.031 over 0.05–300 counts/ms,
low-speed value 0.568, high-speed within ~1–2%). `smooth ≤ 0.03125` selects
the linear-clamp branch, which avoids fixed-point `pow`/`tanh` drift seen
at `smooth 0.05` (where driven fixed-point output diverged 26% at 10
counts/ms despite a good floating-point fit). The remaining max ~15% error
is at the sharp 2 counts/ms kink where the single S-curve cannot reproduce
Windows' piecewise-linear velocity corner.

```bash
maccel set mode linear
maccel set all linear 0.15 0.0 3.9
maccel set param sens-mult 0.91   # exact Windows-equivalent at 1600 DPI
maccel set param input-dpi 1600
maccel set param yx-ratio 1.0
```

GNOME must stay `accel-profile flat`, speed 0.0 (see fedora/README).

## Mode 4 — Synchronous Gain

The S-curve is interpreted as the **slope of output velocity** and
integrated (Raw Accel's Synchronous Gain):

```text
g(v)   = synchronous S-curve (bounded [1/motivity, motivity], centred at sync_speed)
v_out  = ∫ g(u) du        (tabulated: 97 log-spaced points, 0.125–512 c/ms)
sens(v)= v_out / v        (running average of g — rises slowly, no hard plateau)
```

Params: `SYNC_GAIN_GAMMA`, `SYNC_GAIN_SMOOTH`, `SYNC_GAIN_MOTIVITY`,
`SYNC_GAIN_SPEED` (defaults 1.0 / 0.5 / 1.5 / 5.0). The LUT is rebuilt only
when a gain parameter (or any parameter, via re-prepare) is written — tens
of µs — never per report. Lookup is one bit-scan octave + shift-based
interpolation + one divide; speeds below 2⁻³ c/ms return a precomputed
constant, and speeds above 2⁹ c/ms use an overflow-safe linear extrapolation.
Sanitization caps `SYNC_GAIN_SPEED`/`SYNC_SPEED` at 16384 counts/ms.

**Configuring (CLI 0.7.0 installed at `/usr/bin/maccel`):**

```bash
maccel set all synchronous-gain <GAMMA> <SMOOTH> <MOTIVITY> <SYNC_SPEED>
maccel set param sync-gain-gamma 1.0        # or one at a time:
maccel set param sync-gain-smooth 0.5
maccel set param sync-gain-motivity 1.5
maccel set param sync-gain-speed 5.0
maccel set mode synchronous-gain            # ← separate step! set all ≠ activate
maccel get mode / get all synchronous-gain
maccel set mode linear                      # back to daily
```

Important: `set all synchronous-gain …` only writes that curve's
parameters. The mode switch (`set mode synchronous-gain`) is a separate
command — omitting it leaves the previous mode active (this bit once during
testing; `maccel get mode` always shows what's really running).

**Gain-mode profiles evaluated (2026-12-22):**

1. **Current live profile — Windows acceleration off, flat 1:1.**
   The user normally disables Enhance Pointer Precision on Windows, so the
   live mode-4 profile is set to reproduce a constant 1:1 response while
   still exercising Synchronous Gain:
   `gamma 0.5, smooth 0.03, motivity 1.01, sync-speed 16384,
   sens-mult 1.616` at 1600 DPI. `motivity 1.01` is the sanitized minimum
   (curve floor `1/1.01`), `sync-speed 16384` is far above any real mouse
   speed so the gain curve stays at that floor, and `sens-mult 1.616 =
   (1/0.625)·1.01` cancels the 1600-DPI normalization. Exact fixed-point
   measurement gives effective raw sensitivity `1.0001` at every speed from
   0.005 to 1000 counts/ms.
2. **Windows EPP accelerated fit (previous live profile, reference).**
   `gamma 0.5, smooth 0.03, motivity 2.2, sync-speed 3.65, sens-mult 2.0`:
   exact fixed-point log-RMSE 0.031 against the Raw Accel Windows EPP
   velocity points (0.05–300 counts/ms; low 0.568, high within 1–2%).
3. **Saved Linear-profile match (alternative).**
   To make mode 4 track the saved daily Linear mode (accel 0.15, offset 0,
   cap 3.9, sens-mult 0.65 at 1600 DPI): `gamma 0.5, smooth 0.03,
   motivity 2.013, sync-speed 3.094, sens-mult 1.367` — exact fixed-point
   log-RMSE 0.048. Synchronous Gain has an S-shape/asymptotic approach and
   cannot duplicate Linear's hard cap, so its error is largest at the
   30–40 counts/ms corner (~13%) and high speeds overshoot ~5%.

`Smooth ≤ 0.03125` selects the linear-clamp branch, avoiding fixed-point
`pow`/`tanh` precision drift seen with `smooth 0.05`. Gain mode at defaults
feels slow because its low-speed factor is `1/motivity` compounded through
sens-mult and the 0.625 DPI factor. The saved Linear profile is at
`~/maccel-backups/20261222-101331-linear-pre-gain/` (see
[08](08-rollback-and-troubleshooting.md)) and restores in one command.

**Sysfs-only path** (only needed with the old upstream 0.6.0 CLI; the
`fedora/install.sh --with-cli` default now installs the gain-capable 0.7.0
CLI): raw fixed-point (`2^32` = 1.0) or decimal writes to
`/sys/module/maccel/parameters/{SYNC_GAIN_*,MODE}` — see root README.

## Common parameters

| CLI name | Sysfs | Meaning |
| --- | --- | --- |
| `sens-mult` | `SENS_MULT` | Global multiplier after the curve (main speed knob) |
| `yx-ratio` | `YX_RATIO` | Y-axis extra factor |
| `input-dpi` | `INPUT_DPI` | Mouse DPI; must match hardware (1000/dpi scaling) |
| `angle-rotation` | `ANGLE_ROTATION` | Rotation in degrees |

```bash
maccel set all common <SENS_MULT> <YX_RATIO> <INPUT_DPI> <ANGLE_ROTATION>
maccel get all common
```

## Persistence warning

Every CLI `set` (including `set mode`) persists via reset scripts in
`/var/opt/maccel/resets/` and is replayed at boot. Switching modes therefore
survives reboots until switched back — intended behavior, same as upstream.
