#!/usr/bin/env bash
# Build the local maccel-dkms package from this tree.
set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
cd "$root"

# Package sources: patched driver, DKMS metadata, udev helpers, CLI binary.
rm -rf build-src
mkdir -p build-src/maccel
cp -r driver build-src/maccel/driver
rm -f build-src/maccel/driver/*.o build-src/maccel/driver/*.ko \
      build-src/maccel/driver/*.mod* build-src/maccel/driver/Module.symvers \
      build-src/maccel/driver/modules.order
rm -rf build-src/maccel/driver/.tmp_versions build-src/maccel/driver/tests/snapshots
cp dkms.conf maccel.install LICENSE maccel.sysusers modules-load.conf build-src/maccel/
cp -r udev_rules build-src/maccel/udev_rules
install -m755 /usr/bin/maccel build-src/maccel/maccel-cli

tar -czf maccel-cachy-0.6.0.tar.gz -C build-src maccel
rm -rf build-src

sum=$(sha256sum maccel-cachy-0.6.0.tar.gz | cut -d' ' -f1)
sed -i "s/^sha256sums=.*/sha256sums=('$sum')/" PKGBUILD

makepkg -f --noconfirm
ls -l maccel-dkms-*.pkg.tar.zst
