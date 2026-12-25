#!/usr/bin/env bash
# Apply a Custom Curve LUT preset (presets/*.lut) through the patched maccel CLI.
# Usage:
#   presets/apply.sh --list
#   presets/apply.sh 01-natural            # exact Custom Curve scaling (sens-mult = dpi/1000)
#   SENS_MULT=0.8 presets/apply.sh natural # override the global sensitivity multiplier
set -euo pipefail

dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
arg=${1:-}

if [[ -z "$arg" || "$arg" == "--help" || "$arg" == "-h" ]]; then
  echo "Usage: $0 --list | <preset> [SENS_MULT=<value>]"
  echo "Presets live in $dir/*.lut"
  exit 0
fi

if [[ "$arg" == "--list" ]]; then
  echo "Available Custom Curve LUT presets:"
  for f in "$dir"/*.lut; do
    printf '  %s\n' "$(basename "$f" .lut)"
  done
  exit 0
fi

file="$dir/$arg.lut"
if [[ ! -f "$file" ]]; then
  matches=("$dir"/*-"$arg".lut)
  if [[ ${#matches[@]} -eq 1 && -f "${matches[0]}" ]]; then
    file=${matches[0]}
  else
    echo "Unknown preset: $arg" >&2
    echo "Run '$0 --list' to see available presets." >&2
    exit 1
  fi
fi

command -v maccel >/dev/null 2>&1 || { echo "maccel CLI not found" >&2; exit 1; }
x=$(awk -F= '/^X=/{print $2; exit}' "$file")
y=$(awk -F= '/^Y=/{print $2; exit}' "$file")
if [[ -z "$x" || -z "$y" ]]; then
  echo "Malformed preset file: $file" >&2
  exit 1
fi

prev_sens=$(maccel get param sens-mult)
dpi=$(maccel get param input-dpi)

maccel set lut-x "$x"
maccel set lut-y "$y"
maccel set mode lut

if [[ -n "${SENS_MULT:-}" ]]; then
  sens=$SENS_MULT
  scale_note="SENS_MULT override"
else
  sens=$(awk -v d="$dpi" 'BEGIN { printf "%.5f", d / 1000.0 }')
  scale_note="exact Custom Curve scaling (input-dpi/1000)"
fi
maccel set param sens-mult "$sens"

echo "Applied preset: $(basename "$file" .lut)  [mode 5 = lut]"
echo "  input-dpi=$dpi  sens-mult=$sens ($scale_note)"
echo "  MODE=$(cat /sys/module/maccel/parameters/MODE)"
echo "Stop testing / back to daily Linear:"
echo "  maccel set mode linear; maccel set param sens-mult ${prev_sens}"
