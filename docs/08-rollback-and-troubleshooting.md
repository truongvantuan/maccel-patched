# Rollback and troubleshooting

## The rollback snapshots

Original 2026-12-21 snapshot before first mode-4 testing:

```text
~/maccel-backups/20261221-185821-linear-daily/
```

Fresh snapshot taken 2026-12-22 10:13:31 before switching the live profile to
Synchronous Gain for evaluation:

```text
~/maccel-backups/20261222-101331-linear-pre-gain/
├── sysfs-raw.txt      all live parameters, exact raw values
├── cli-gets.txt       human-readable profile for every mode
├── meta.txt           kernel / module / CLI versions at snapshot time
├── resets/            copy of /var/opt/maccel/resets/*.sh (boot persistence)
└── restore.sh         generated one-command rollback (MODE written last)
```

Both hold the daily Linear profile: MODE=0 linear, ACCEL=644245094 (0.15),
OFFSET=0, OUTPUT_CAP=16750372454 (3.9), SENS_MULT=2791728742 (0.65),
INPUT_DPI=6871947673600 (1600), YX_RATIO=4294967296 (1.0),
ANGLE_ROTATION=0, plus all other modes' parameters (gain params at defaults
1.0/0.5/1.5/5.0). The 2026-12-22 restore was test-run: after restore the
full sysfs dump diff vs `sysfs-raw.txt` was identical, then the fitted gain
profile was re-applied (MODE=4).

## Current live profile (after gain/LUT experiments)

Daily **Linear**, restored after the gain experiments:
`MODE=0`, `ACCEL=644245094` (0.15), `OFFSET=0`,
`OUTPUT_CAP=16750372454` (3.9), `SENS_MULT=2662879724` (0.62; user-tuned),
`INPUT_DPI=1600`, `YX_RATIO=1.0`, `ANGLE_ROTATION=0`.
Gain parameters are back at defaults (1.0 / 0.5 / 1.5 / 5.0) and
`LUT_X`/`LUT_Y` are empty. Reset scripts (7) match the original md5s.

Gain evaluation alternatives (mode 4) and the new Custom LUT (mode 5) are
documented in [03](03-modes-and-configuration.md). The 2026-12-22 gain
experiments included flat 1:1, Windows-EPP-fitted gain, and Linear-matched
gain profiles; all were reverted afterwards.

### Resetting the module to the daily profile

```bash
P=/sys/module/maccel/parameters
sudo tee $P/MODE <<< 0
sudo tee $P/LUT_X <<< ""
sudo tee $P/LUT_Y <<< ""
sudo tee $P/SENS_MULT <<< 2662879724
```

## Roll back (immediate + survives reboot)

```bash
bash ~/maccel-backups/20261222-101331-linear-pre-gain/restore.sh
# or the original snapshot:
bash ~/maccel-backups/20261221-185821-linear-daily/restore.sh
```

`restore.sh` writes every raw sysfs value (MODE last, so the final publish
uses the complete set), replaces `/var/opt/maccel/resets/*.sh` with the
snapshot copies (removing e.g. gain-mode scripts), then prints `get mode` /
`get all linear` / `get all common` / `get all synchronous-gain` for
confirmation. It was test-run at creation: exit 0, post-run sysfs dump
diff vs `sysfs-raw.txt` = identical, reset-script md5s unchanged.

CLI-only equivalent (also rewrites reset scripts):

```bash
maccel set all linear 0.15 0 3.9
maccel set all common 0.65 1 1600 0
maccel set mode linear
```

## Make a fresh snapshot before any experiment

```bash
B=~/maccel-backups/$(date +%Y%m%d-%H%M%S)-<label>; mkdir -p "$B/resets"
for p in $(ls /sys/module/maccel/parameters | sort); do
  echo "$p=$(cat /sys/module/maccel/parameters/$p)"
done > "$B/sysfs-raw.txt"
sudo cp -a /var/opt/maccel/resets/. "$B/resets/"
maccel get mode > "$B/cli-gets.txt"
```

Then generate a `restore.sh` that writes the `KEY=value` lines back
(MODE last) and restores `resets/` — same pattern as the existing snapshot.

## Troubleshooting

| Symptom | Likely cause | Fix |
| --- | --- | --- |
| `maccel set mode synchronous-gain` → "invalid value" | Old 0.6.0 CLI (e.g. forced with `MACCEL_CLI_REF=main` or pre-existing binary) | Re-run `./fedora/install.sh --with-cli` (now builds 0.7.0 gain CLI by default), or use sysfs |
| `set all synchronous-gain …` done but mouse unchanged | `set all` writes params only — mode not switched | `maccel set mode synchronous-gain`, verify with `maccel get mode` (sysfs MODE must be 4) |
| Gain mode feels very slow | Curve starts at 1/motivity; old sens-mult compounds it | Raise `sens-mult` (main knob); Windows-fitted set: gain 0.7/0.7/2.1/3 + sens-mult 1.91 |
| Settings lost after reboot | Reset scripts missing, or module not loading | Check `/var/opt/maccel/resets/`, `modules-load.d`, udev replay; see persistence chain in [02](02-architecture-and-driver.md) |
| Installer fails to unload module | TUI holds `/dev/maccel` | Close TUI, rerun `fedora/install.sh` (now errors clearly instead of keeping stale module) |
| Module won't load | Secure Boot enforcing + unsigned module | `fedora/sign-module.sh` + DKMS sign helper ([04](04-fedora-deployment.md)) |
| DKMS build fails for a kernel | Headers missing for that kernel | `dnf install kernel-devel-<ver>` (7.3.8 headers currently unavailable upstream — rebuild when they return) |
| Pointer still accelerated in games | Expected — kernel-level curve, same as upstream | No fix; raw-evdev games see the curve |
| TUI blocks `modprobe -r` | TUI holds `/dev/maccel` | Close the TUI first |
| Writing params denied | Not in `maccel` group | `sudo usermod -aG maccel $USER`, re-login |
| `MODE=6` write fails | By design (modes 0–5 only) | — |
| `maccel get mode` shows Linear while mode 5 is active | Stock 0.6.0/0.7.0 CLI lacks the LUT variant and falls back on ordinal 5 (the locally patched CLI installed by `--with-cli` shows "Look-up Table") | Use `maccel set/get lut-x`/`lut-y` with the patched CLI, or read/restore sysfs MODE with `echo 0 > …/MODE` |
| LUT configured but mouse stopped / unchanged | Check `LUT_X`/`LUT_Y` counts and units; remember plain integers are raw fixed point (`10` ≠ 10.0) and Y is a multiplier clamped positive | Use decimals with "." or raw `value×2^32`; empty table = identity; see [03](03-modes-and-configuration.md) |

## Verification one-liners

```bash
cat /sys/module/maccel/version                 # 0.6.0-fedora
echo "MODE=$(cat /sys/module/maccel/parameters/MODE)"
maccel get mode                                # Linear Acceleration (daily)
dkms status                                    # installed kernels
grep -A4 'Logitech G305' /proc/bus/input/devices | grep Handlers  # contains maccel
```
