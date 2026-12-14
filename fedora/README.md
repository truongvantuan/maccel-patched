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
/usr/src/kernels/"$1"/scripts/sign-file sha256 /var/lib/dkms/mok.key /var/lib/dkms/mok.pub "$2"
EOF
sudo chmod +x /etc/dkms/sign_helper.sh
sudo sed -i 's|^#\?sign_tool=.*|sign_tool="/etc/dkms/sign_helper.sh"|' /etc/dkms/framework.conf
sudo dkms uninstall maccel/0.6.0.1 && sudo dkms install maccel/0.6.0.1 --force
```

## Fedora-specific checks

```bash
cat /sys/module/maccel/version          # 0.6.0-cachy1
cat /sys/module/maccel/parameters/ACCEL # saved profile replayed by udev
maccel get mode
journalctl -k -b | grep -i maccel | tail
```

If the module loads but the curve is not applied, check that the udev rule ran
and that `/var/opt/maccel/resets/` contains the `set_last_*_value.sh` scripts
(the CLI writes them when you change a parameter).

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
