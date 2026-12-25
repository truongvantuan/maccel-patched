#!/usr/bin/env bash
# Apply an official Custom Curve preset through the standalone helper and the
# patched maccel LUT modes (mode 5 single table, mode 6 H/V tables).
#
# Usage:
#   presets/apply.sh --list
#   presets/apply.sh 01-natural          # exact Custom Curve scaling (sens-mult = dpi/1000)
#   SENS_MULT=0.8 presets/apply.sh 05-s-shaped   # override the global sensitivity multiplier
#
# The helper regenerates the LUT from presets/official/*.cc4 using the live
# INPUT_DPI (needed for UseMouseDpi=false presets 15/16), writes LUT_X/LUT_Y/
# MODE/SENS_MULT/YX_RATIO to sysfs, and updates the maccel reset scripts.
set -euo pipefail

dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
py=${PYTHON:-python3}
arg=${1:-}

if [[ -z "$arg" || "$arg" == "--help" || "$arg" == "-h" ]]; then
  cat <<EOF
Usage: $0 --list | <preset> [SENS_MULT=<value>]
       $0 <preset> [helper apply options...]

Presets and official .cc4 definitions live in $dir.
The helper regenerates the mode-5 or mode-6 LUT for the live maccel
INPUT_DPI and writes the sysfs parameters plus /var/opt/maccel/resets reset
scripts.
EOF
  exit 0
fi

if [[ "$arg" == "--list" ]]; then
  echo "Available Custom Curve LUT presets:"
  for f in "$dir"/*.lut "$dir"/*.hv; do
    [[ -e "$f" ]] || continue
    basename "${f%.*}"
  done | sort | sed 's/^/  /'
  exit 0
fi

shift || true
helper_args=(apply "$arg" --dpi auto)
if [[ -n "${SENS_MULT:-}" ]]; then
  helper_args+=(--sens-mult "$SENS_MULT")
fi
exec "$py" "$dir/maccel_curve.py" "${helper_args[@]}" "$@"
