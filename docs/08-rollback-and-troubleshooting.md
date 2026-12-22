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

## Current live profile (for the gain experiment)

MODE=4 `synchronous_gain`, flat 1:1 matching Windows acceleration-off:
`SYNC_GAIN_GAMMA` 0.5 (2147483648),
`SYNC_GAIN_SMOOTH` 0.03 (128849019),
`SYNC_GAIN_MOTIVITY` 1.01 (4337916969),
`SYNC_GAIN_SPEED` 16384 (70368744177664),
`SENS_MULT` 1.616 (6940667150),
`INPUT_DPI` 1600, `YX_RATIO` 1.0, `ANGLE_ROTATION` 0.
Exact fixed-point effective raw sensitivity is 1.0001 from 0.005 to
1000 counts/ms.

(Previously tried in this session: 0.7/0.7/2.1/3.0/1.91; 0.5/0.05/2.2/
3.65/2.0 which hit fixed-point tanh drift; Windows-EPP fit 0.5/0.03/2.2/
3.65/2.0 with log-RMSE 0.031. All remain documented in
[03](03-modes-and-configuration.md).)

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
| `MODE=5` write fails | By design (modes 0–4 only) | — |

## Verification one-liners

```bash
cat /sys/module/maccel/version                 # 0.6.0-fedora
echo "MODE=$(cat /sys/module/maccel/parameters/MODE)"
maccel get mode                                # Linear Acceleration (daily)
dkms status                                    # installed kernels
grep -A4 'Logitech G305' /proc/bus/input/devices | grep Handlers  # contains maccel
```
