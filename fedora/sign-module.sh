#!/usr/bin/env bash
# Sign the installed maccel module for Secure Boot, and make DKMS keep doing it.
#
# Run once. It creates a Machine Owner Key under /var/lib/dkms, signs the
# current module, imports the key with mokutil (you confirm it in the blue MOK
# screen after the next reboot) and points DKMS at a signing helper.
set -euo pipefail

if [[ ${EUID} -ne 0 ]]; then
  exec sudo -- "$0" "$@"
fi

keydir=/var/lib/dkms
kver=$(uname -r)
sign_file=/usr/src/kernels/${kver}/scripts/sign-file

dnf install -y openssl mokutil >/dev/null

if [[ ! -x ${sign_file} ]]; then
  echo "error: ${sign_file} not found; install kernel-devel-${kver}." >&2
  exit 1
fi

if [[ ! -f ${keydir}/mok.key ]]; then
  echo "== generating Machine Owner Key"
  openssl req -new -x509 -newkey rsa:2048 \
    -keyout "${keydir}/mok.key" -outform DER -out "${keydir}/mok.der" \
    -nodes -days 36500 -subj "/CN=maccel local signing/" >/dev/null 2>&1
fi
chmod 600 "${keydir}/mok.key"

echo "== signing current module"
module=$(modinfo -n maccel)
"${sign_file}" sha256 "${keydir}/mok.key" "${keydir}/mok.der" "${module}"

echo "== DKMS signing helper"
cat > /etc/dkms/sign_helper.sh <<'EOF'
#!/bin/sh
/usr/src/kernels/"$1"/scripts/sign-file sha256 \
  /var/lib/dkms/mok.key /var/lib/dkms/mok.der "$2"
EOF
chmod +x /etc/dkms/sign_helper.sh
if [[ -f /etc/dkms/framework.conf ]]; then
  sed -i 's|^#\?sign_tool=.*|sign_tool="/etc/dkms/sign_helper.sh"|' \
    /etc/dkms/framework.conf
fi

echo "== enrolling key (one reboot required)"
if mokutil --import "${keydir}/mok.der" 2>/dev/null; then
  echo "Reboot, choose 'Enroll MOK', and confirm. The module then loads with"
  echo "Secure Boot enabled, and DKMS signs every future rebuild."
else
  echo "mokutil --import failed or the key is already enrolled."
  echo "Check with: mokutil --list-enrolled"
fi
