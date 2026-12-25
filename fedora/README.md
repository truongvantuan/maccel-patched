# Fedora notes

The driver is distribution independent; only the packaging differs. Fedora
builds kernels with GCC, so no compiler tricks are needed (the Arch package
needed clang for the CachyOS kernel, gcc for the LTS one — DKMS figures this
out per kernel).

## Install

```bash
git clone <this repo> ~/maccel-cachy
cd ~/maccel-cachy
./fedora/install.sh --with-cli
```

`--with-cli` clones upstream and builds `maccel` (the CLI/TUI) with cargo. The
Arch binary shipped in the local `.pkg.tar.zst` is glibc-linked against Arch's
newer glibc and will not run on Fedora; build it there instead.

The installer builds the CLI from upstream PR #119's branch
(`feat/78-synchronous-gain`, reports 0.7.0) by default, because upstream
`main` is still 0.6.0 and cannot select mode 4 (Synchronous Gain). It then
copies this repo's `driver/` over the clone so the CLI's embedded C FFI uses
the same LUT-capable ABI and applies `patches/01-cli-lut.patch` (mode `lut`,
`set/get lut-x`, `set/get lut-y`, `set all lut`, LUT TUI tab). With the
patch, `maccel set mode lut` works, `maccel get mode` reports "Look-up
Table", and `set lut-x/y` persist reset scripts automatically. If the patch
cannot apply (upstream branch changed), the script warns and builds the
stock 0.7.0 CLI; mode 5 then needs sysfs (see docs/03). To force upstream
`main` (0.6.0) instead, run `MACCEL_CLI_REF=main ./fedora/install.sh
--with-cli`. Stock CLI backups: `/usr/local/bin/maccel-0.6.0.bak`,
`/usr/local/bin/maccel-0.7.0-stock.bak`.

The installer only requests `kernel-devel-<running>` when
`/lib/modules/<running>/build` is absent (custom koon kernels already have
it), and refuses to silently reload a stale module if unloading is blocked
(close the TUI first).

The script installs:

| Path | Purpose |
| --- | --- |
| `/usr/src/maccel-0.6.0.1/` | patched driver sources + `dkms.conf` |
| `/usr/lib/udev/rules.d/99-maccel.rules` | restores the saved curve on module load |
| `/usr/lib/udev/maccel_param_ownership_and_resets` | chowns sysfs params to `maccel` and replays `/var/opt/maccel/resets` |
| `/usr/lib/modules-load.d/maccel.conf` | loads the module at boot |
| `/usr/lib/sysusers.d/maccel.conf` | creates the `maccel` group |
| `/usr/bin/maccel` | CLI/TUI (with `--with-cli`) |

Then add yourself to the group and re-login (or `newgrp maccel`):

```bash
sudo usermod -aG maccel "$USER"
```

## Secure Boot

Fedora enforces Secure Boot on most installs. An unsigned module is rejected
with `Key was rejected by service`; `dkms` can sign automatically once a MOK
key exists.

```bash
./fedora/sign-module.sh          # creates MOK.priv/MOK.der, enrolls, signs
```

That script imports the key with `mokutil --import`; you must reboot and
confirm in the blue MOK manager screen once. After that, configure DKMS to sign
every rebuild:

```bash
sudo tee /etc/dkms/sign_helper.sh >/dev/null <<'EOF'
#!/bin/sh
/usr/src/kernels/"$1"/scripts/sign-file sha256 /var/lib/dkms/mok.key /var/lib/dkms/mok.der "$2"
EOF
sudo chmod +x /etc/dkms/sign_helper.sh
sudo sed -i 's|^#\?sign_tool=.*|sign_tool="/etc/dkms/sign_helper.sh"|' /etc/dkms/framework.conf
sudo dkms uninstall maccel/0.6.0.1 && sudo dkms install maccel/0.6.0.1 --force
```

## Fedora-specific checks

```bash
cat /sys/module/maccel/version          # 0.6.0-fedora
cat /sys/module/maccel/parameters/ACCEL # saved profile replayed by udev
maccel get mode
journalctl -k -b | grep -i maccel | tail
```

If the module loads but the curve is not applied, check that the udev rule ran
and that `/var/opt/maccel/resets/` contains the `set_last_*_value.sh` scripts
(the CLI writes them when you change a parameter).

## Desktop performance configuration

This desktop (HP EliteDesk 405 G6 / Ryzen 7 4750G / Radeon Vega / Logitech
G305) is also tuned persistently for stable input and low-latency desktop use:

| Path | Purpose |
| --- | --- |
| `/etc/tuned/profiles/desktop-performance/tuned.conf` | performance governor/EPP, boost, low dirty-write thresholds, 128 KiB NVMe readahead, no C-state pinning |
| `/etc/tuned/ppd.conf` | maps the PPD `performance` profile to `desktop-performance` |
| `/etc/sysctl.d/99-desktop-performance.conf` | `vm.max_map_count`, inotify watches, `vm.page-cluster=0` for zram, `nmi_watchdog=0`, `fq` + BBR |
| `/etc/modules-load.d/network-performance.conf` | loads `tcp_bbr` and `sch_fq` before sysctl runs |
| `/etc/systemd/system/scx-lavd.service` | optional `scx_lavd --performance` unit (installed but disabled; kernel BORE is the daily scheduler) |
| `/etc/NetworkManager/conf.d/wifi-powersave-off.conf` | keeps Wi-Fi out of power-save |
| `/etc/udev/rules.d/80-mouse-performance.rules` | keeps the Logitech Lightspeed receiver out of USB runtime suspend |
| `/etc/kernel/cmdline` + `grubby` entries | passes `nmi_watchdog=0` at boot; `preempt` is already full |

`dkms.conf` builds the module with `-O3 -march=native`; DKMS compiles on the
target machine, so this adapts to the host CPU (Zen 2 / `znver2` here).

## Uninstall

```bash
sudo dkms remove maccel/0.6.0.1 --all
sudo rm -rf /usr/src/maccel-0.6.0.1
sudo rm -f /usr/lib/udev/rules.d/99-maccel.rules \
           /usr/lib/udev/maccel_param_ownership_and_resets \
           /usr/lib/modules-load.d/maccel.conf \
           /usr/lib/sysusers.d/maccel.conf
sudo udevadm control --reload
```

## Notes that carry over from the Arch build

- `input-dpi` must be the mouse's real DPI; maccel multiplies movement by
  `1000/dpi`, so changing DPI shifts both speed and curve.
- GNOME: keep `accel-profile flat` and `speed 0.0`.
- Close the TUI before `modprobe -r maccel`; it holds `/dev/maccel`.
- Raw evdev games see the curve (kernel-level acceleration).
