# Fedora deployment

Target machine: HP EliteDesk 405 G6 Desktop Mini, Ryzen 7 4750G (Zen 2,
8C/16T), 32 GB RAM, 512 GB NVMe, Radeon Vega iGPU, Logitech G305
(Lightspeed, 1600 DPI, 1000 Hz), 2560×1440 @ 144 Hz. Fedora Linux 45
Workstation, GNOME Shell 51.2. The driver itself is distro-independent;
only packaging differs (Arch uses `PKGBUILD`/`make-package.sh`, Fedora uses
DKMS via `fedora/install.sh`).

## Install

```bash
git clone https://github.com/truongvantuan/maccel-patched ~/Github/maccel-patched
cd ~/Github/maccel-patched
./fedora/install.sh            # driver only
./fedora/install.sh --with-cli # + build CLI/TUI from source
```

`install.sh` (run as root via sudo re-exec):

1. `dnf install dkms gcc make` (+ `kernel-devel-<running kernel>`
   `kernel-headers` only when `/lib/modules/<running>/build` is missing, and
   `cargo rust git` with `--with-cli`). Fails clearly if headers for the
   running kernel are absent.
2. Copies `driver/` + `dkms.conf` to `/usr/src/maccel-0.6.0.1`, strips build
   artifacts.
3. `dkms remove` any old copy, `dkms add`, `build -k <running>`,
   `install --force`, enables `dkms.service`. Refuses to report success if
   the running module cannot be unloaded (e.g. TUI still holds `/dev/maccel`).
4. Installs udev rule + `maccel_param_ownership_and_resets` helper,
   sysusers `maccel` group, and `modules-load.d/maccel.conf`.
5. Reloads the module and prints `/sys/module/maccel/version` (`0.6.0-fedora`).

Then: `sudo usermod -aG maccel "$USER"` and re-login / `newgrp maccel`.

For other installed kernels with headers present, the installer now also
runs a best-effort `dkms install ... --force` loop and prints
`installed for <kernel>` (warnings instead of aborting if one fails).
Manual equivalent:

```bash
sudo dkms install maccel/0.6.0.1 -k <kernelver> --force
```

As of 2026-12-24: installed for all three koon 7.4 kernels
(74d/74e/74f, all with headers). `fedora/install.sh` also now actually
reloads an already-loaded module (the earlier `lsmod | grep -q` under
`pipefail` could skip `modprobe -r` and leave the old build running until
reboot); after installing, the loaded module build-id matches the on-disk
one.

## Build flags

`dkms.conf`: `-DFIXEDPT_BITS=64 -O3 -march=native`. DKMS compiles on the
target host, so this adapts to the CPU (Zen 2 here). `AUTOINSTALL=yes`
rebuilds for new kernels automatically.

## CLI versions — read this before configuring modes 4 / 5 / 6

| CLI | Mode gain / LUT / H-V? | Notes |
| --- | --- | --- |
| Upstream 0.6.0 (only if `MACCEL_CLI_REF=main` or a manual upstream build) | **No / No / No** — `set mode` rejects `synchronous-gain`, `lut`, `hv-lut`; `set param` has no `sync-gain-*` or LUT names; mode 4/5/6 sysfs writes still work at driver level | Backup kept at `/usr/local/bin/maccel-0.6.0.bak` |
| Stock PR #119-built 0.7.0 (`/usr/local/bin/maccel-0.7.0-stock.bak`) | **Gain yes / LUT no / H-V no** — `set mode synchronous-gain`, `set all synchronous-gain`, `sync-gain-*` params, TUI gain screen; no `lut`/`hv-lut` modes or `LUT_*`/`SPEED_METRIC` params | Gain works; for modes 5/6 use sysfs (its `maccel get mode` misreports ordinals 5/6) |
| **Local patched 0.7.0 (`/usr/bin/maccel`, built from this patch)** | **Gain yes / LUT yes / H-V yes** — adds `set mode lut`/`hv-lut`, `set/get lut-x/lut-y`, `set/get lut-vx/lut-vy`, `set/get speed-metric`, editable H/V stage parameters (`BIAS_*`, smoothing, hand, Dimension), `set/get all hv-lut`, LUT/H-V TUI tabs; writes LUT/H-V/stage/MODE reset scripts | Built by `fedora/install.sh --with-cli`: copies this repo's driver headers + applies `patches/01-cli-lut.patch`. `maccel get mode` shows "Look-up Table" / "H/V Look-up Table" and the applied helper preset (`Preset: 07-precision`) from the driver `PRESET` parameter |

Rebuild the CLI anytime (`--with-cli` does this automatically, copies this
repo's driver headers, applies `patches/01-cli-lut.patch`, and falls back to
upstream `main` with a warning only if the branch is unreachable; set
`MACCEL_CLI_REF=main` to force the 0.6.0 CLI):

```bash
git clone --depth 1 --branch feat/78-synchronous-gain \
  https://github.com/Gnarus-G/maccel /tmp/maccel-pr119
( cd /tmp/maccel-pr119 && cargo build --release --bin maccel )
sudo install -m755 /tmp/maccel-pr119/target/release/maccel /usr/bin/maccel
```

With only the old 0.6.0 CLI, mode 4 is configured via sysfs (root README /
[03-modes-and-configuration.md](03-modes-and-configuration.md)).

**Modes 5/6 (Custom LUT / H/V LUT)** work through the locally patched CLI
installed by `--with-cli` (`maccel set lut-x/lut-y`, `lut-vx/lut-vy`,
`speed-metric` + `maccel set mode lut|hv-lut`; reset scripts written
automatically). Stock 0.6.0/0.7.0 binaries lack the LUT/H-V variants and
need sysfs (see [03](03-modes-and-configuration.md)); if the CLI patch fails
to apply, the installer warns and builds stock 0.7.0. Modes 0–4 remain
compatible across all CLI versions.

## Secure Boot

This machine has Secure Boot **disabled**, so the unsigned module loads and
the kernel notes the expected taint. On enforcing systems, sign with MOK:

```bash
./fedora/sign-module.sh   # creates MOK.priv/MOK.der, mokutil --import
# reboot, confirm once in the blue MOK manager, then configure DKMS signing:
sudo tee /etc/dkms/sign_helper.sh >/dev/null <<'EOF'
#!/bin/sh
/usr/src/kernels/"$1"/scripts/sign-file sha256 /var/lib/dkms/mok.key /var/lib/dkms/mok.der "$2"
EOF
sudo chmod +x /etc/dkms/sign_helper.sh
sudo sed -i 's|^#\?sign_tool=.*|sign_tool="/etc/dkms/sign_helper.sh"|' /etc/dkms/framework.conf
sudo dkms uninstall maccel/0.6.0.1 && sudo dkms install maccel/0.6.0.1 --force
```

## Verification commands

```bash
cat /sys/module/maccel/version              # 0.6.0-fedora
maccel get mode                             # active mode + params
dkms status                                 # installed kernels
lsmod | grep maccel
grep -A4 'Logitech G305' /proc/bus/input/devices | grep Handlers   # maccel attached
journalctl -k -b | grep -i maccel | tail
```

## Uninstall (Fedora)

```bash
sudo dkms remove maccel/0.6.0.1 --all
sudo rm -rf /usr/src/maccel-0.6.0.1
sudo rm -f /usr/lib/udev/rules.d/99-maccel.rules \
           /usr/lib/udev/maccel_param_ownership_and_resets \
           /usr/lib/modules-load.d/maccel.conf \
           /usr/lib/sysusers.d/maccel.conf
sudo udevadm control --reload
```

## Arch/CachyOS (original platform)

```bash
./make-package.sh && sudo pacman -U maccel-dkms-0.6.0-4-x86_64.pkg.tar.zst
```

Same DKMS sources; the package reloads the module and lets udev restore the
saved profile. (CachyOS needed clang for its kernel, gcc for LTS — DKMS
selects per kernel.)
