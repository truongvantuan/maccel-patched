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
pkgs=(dkms gcc make)
if [[ ! -e /lib/modules/${kver}/build ]]; then
  pkgs+=("kernel-devel-${kver}" kernel-headers)
fi
if [[ ${with_cli} -eq 1 ]]; then
  pkgs+=(cargo rust git)
fi
dnf install -y "${pkgs[@]}"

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
# Keep the module available for other installed kernels that have headers
# (best effort: an old/mismatched kernel tree must not fail the install).
for build_dir in /lib/modules/*/build; do
  [[ -d "${build_dir}" ]] || continue
  other=${build_dir%/build}
  other=${other##*/}
  [[ "${other}" == "${kver}" ]] && continue
  if dkms install maccel/0.6.0.1 -k "${other}" --force >/dev/null 2>&1; then
    echo "installed for ${other}"
  else
    echo "warning: could not build for ${other} (check its kernel headers)" >&2
  fi
done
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
if [ -d /sys/module/maccel ]; then
  if ! modprobe -r maccel; then
    echo "error: could not unload the running maccel module." >&2
    echo "       Close the TUI (it holds /dev/maccel) and rerun." >&2
    exit 1
  fi
fi
modprobe maccel
sleep 0.5
cat /sys/module/maccel/version

if [[ ${with_cli} -eq 1 ]]; then
  echo "== CLI/TUI from upstream source (Synchronous Gain + LUT via local patch)"
  tmp=$(mktemp -d)
  trap 'rm -rf "$tmp"' EXIT
  # Upstream main is still 0.6.0 and cannot select driver mode 4. Build PR
  # #119's branch by default; override with MACCEL_CLI_REF=main if desired.
  cli_ref=${MACCEL_CLI_REF:-feat/78-synchronous-gain}
  if ! git clone --depth 1 --branch "${cli_ref}" \
      https://github.com/Gnarus-G/maccel "${tmp}/maccel" 2>/dev/null; then
    rm -rf "${tmp}/maccel"
    echo "warning: could not fetch ${cli_ref}; using upstream main (mode 4" >&2
    echo "         will need sysfs configuration instead of the CLI)" >&2
    git clone --depth 1 https://github.com/Gnarus-G/maccel "${tmp}/maccel"
  fi
  # Compile the CLI's embedded C FFI against this driver's headers (so the
  # AccelMode/AccelParams ABI includes mode 5) and add the local LUT CLI patch:
  # mode lut + `set/get lut-x`, `set/get lut-y`, `set all lut`, LUT TUI tab.
  rm -rf "${tmp}/maccel/driver"
  cp -r "${repo}/driver" "${tmp}/maccel/driver"
  if [[ -f "${repo}/patches/01-cli-lut.patch" ]]; then
    if git -C "${tmp}/maccel" apply --whitespace=nowarn \
        "${repo}/patches/01-cli-lut.patch"; then
      echo "applied local CLI LUT patch"
    else
      echo "warning: could not apply CLI LUT patch; building stock CLI" >&2
      echo "         (mode 5 and LUT_X/LUT_Y will then need sysfs)" >&2
    fi
  fi
  ( cd "${tmp}/maccel" && cargo build --release --bin maccel )
  install -Dm755 "${tmp}/maccel/target/release/maccel" /usr/bin/maccel
  echo "installed /usr/bin/maccel ($( /usr/bin/maccel --version 2>/dev/null || echo unknown))"
else
  echo
  echo "No CLI installed. Either re-run with --with-cli, or drive the driver"
  echo "through sysfs directly (see the README for the parameter names)."
fi

echo
echo "== Secure Boot"
if command -v mokutil >/dev/null 2>&1; then
  mokutil --sb-state 2>&1 || true
  if mokutil --sb-state 2>/dev/null | grep "SecureBoot enabled" >/dev/null; then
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
