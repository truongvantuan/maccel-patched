# Maintainer: local build for this machine
pkgname=maccel-dkms
pkgver=0.6.0
pkgrel=4
pkgdesc="Mouse acceleration kernel module (DKMS) with per-device state, prepared config, validated parameters and a non-crashing hot path"
arch=('x86_64')
url="https://github.com/Gnarus-G/maccel"
license=('GPL-2.0-or-later')
install=maccel.install
depends=('dkms' 'glibc' 'libgcc')
provides=('maccel')
options=(!debug !lto)
source=("maccel-cachy-0.6.0.tar.gz")
sha256sums=('7f008b76fd80e504584d6959276361b9b30590c454a36929dd4ef45d861bac3e')

package() {
  # Driver sources live at the root of the DKMS source tree.
  install -d "$pkgdir/usr/src/maccel-0.6.0.1"
  cp -r "$srcdir/maccel/driver/." "$pkgdir/usr/src/maccel-0.6.0.1/"
  install -Dm644 "$srcdir/maccel/dkms.conf" "$pkgdir/usr/src/maccel-0.6.0.1/dkms.conf"

  # CLI/TUI unchanged: same 0.6.0 binary the AUR package ships.
  install -Dm755 "$srcdir/maccel/maccel-cli" "$pkgdir/usr/bin/maccel"

  install -Dm644 "$srcdir/maccel/modules-load.conf" \
    "$pkgdir/usr/lib/modules-load.d/maccel.conf"

  install -Dm644 "$srcdir/maccel/maccel.sysusers" \
    "$pkgdir/usr/lib/sysusers.d/maccel.conf"
  install -Dm644 "$srcdir/maccel/udev_rules/99-maccel.rules" \
    "$pkgdir/usr/lib/udev/rules.d/99-maccel.rules"
  install -Dm755 "$srcdir/maccel/udev_rules/maccel_param_ownership_and_resets" \
    "$pkgdir/usr/lib/udev/maccel_param_ownership_and_resets"
  install -Dm644 "$srcdir/maccel/LICENSE" \
    "$pkgdir/usr/share/licenses/maccel-dkms/LICENSE"
}
