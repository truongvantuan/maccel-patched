#!/usr/bin/env bash
# Install the patched maccel driver on Fedora with DKMS.
#
#   ./fedora/install.sh              # driver only
#   ./fedora/install.sh --with-cli   # also build the maccel CLI/TUI from source
#
# Run from anywhere; the script locates the repository itself.
set -euo pipefail

repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
kver=$(uname -r)
src=/usr/src/maccel-0.6.0.1
with_cli=0

for arg in "$@"; do
  case $arg in
    --with-cli) with_cli=1 ;;
    *) echo "unknown option: $arg" >&2; exit 2 ;;
  esac
done

if [[ ${EUID} -ne 0 ]]; then
  exec sudo -- "$0" "$@"
fi

echo "== packages"
dnf install -y dkms "kernel-devel-${kver}" kernel-headers gcc make
if [[ ${with_cli} -eq 1 ]]; then
  dnf install -y cargo rust git
fi

if [[ ! -e /lib/modules/${kver}/build ]]; then
  echo "error: kernel headers for ${kver} are missing." >&2
  echo "       Install kernel-devel-${kver} (or boot the installed kernel first)." >&2
  exit 1
fi

echo "== sources"
install -d "${src}"
cp -r "${repo}/driver/." "${src}/"
cp "${repo}/dkms.conf" "${src}/dkms.conf"
rm -f "${src}"/*.o "${src}"/*.ko "${src}"/.*.cmd "${src}"/*.mod* \
      "${src}/Module.symvers" "${src}/modules.order"
rm -rf "${src}/.tmp_versions"

echo "== dkms"
dkms remove maccel/0.6.0.1 --all >/dev/null 2>&1 || true
dkms add maccel/0.6.0.1
dkms build maccel/0.6.0.1 -k "${kver}"
dkms install maccel/0.6.0.1 -k "${kver}" --force
systemctl enable --now dkms.service >/dev/null 2>&1 || true

echo "== udev, group, autoload"
install -Dm644 "${repo}/udev_rules/99-maccel.rules" \
  /usr/lib/udev/rules.d/99-maccel.rules
install -Dm755 "${repo}/udev_rules/maccel_param_ownership_and_resets" \
  /usr/lib/udev/maccel_param_ownership_and_resets
install -Dm644 "${repo}/maccel.sysusers" /usr/lib/sysusers.d/maccel.conf
install -Dm644 "${repo}/modules-load.conf" /usr/lib/modules-load.d/maccel.conf
systemd-sysusers /usr/lib/sysusers.d/maccel.conf >/dev/null 2>&1 || true
udevadm control --reload

echo "== load"
modprobe -r maccel >/dev/null 2>&1 || true
modprobe maccel
sleep 0.5
cat /sys/module/maccel/version

if [[ ${with_cli} -eq 1 ]]; then
  echo "== CLI/TUI from upstream source"
  tmp=$(mktemp -d)
  trap 'rm -rf "$tmp"' EXIT
  git clone --depth 1 https://github.com/Gnarus-G/maccel "${tmp}/maccel"
  ( cd "${tmp}/maccel" && cargo build --release --bin maccel )
  install -Dm755 "${tmp}/maccel/target/release/maccel" /usr/bin/maccel
  echo "installed /usr/bin/maccel"
else
  echo
  echo "No CLI installed. Either re-run with --with-cli, or drive the driver"
  echo "through sysfs directly (see the README for the parameter names)."
fi

echo
echo "== Secure Boot"
if command -v mokutil >/dev/null 2>&1; then
  mokutil --sb-state 2>&1 || true
  if mokutil --sb-state 2>/dev/null | grep -q "SecureBoot enabled"; then
    echo
    echo "Secure Boot is ON: this unsigned module will not load until you sign"
    echo "it. See fedora/README.md (Signing) or run fedora/sign-module.sh."
  fi
fi

echo
echo "Verify with:"
echo "  cat /sys/module/maccel/version"
echo "  systemctl status systemd-modules-load"
echo "  journalctl -k -b | grep maccel | tail"
