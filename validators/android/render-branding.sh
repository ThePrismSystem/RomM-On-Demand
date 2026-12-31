#!/usr/bin/env bash
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
out="$root/android/app/src/main/res/drawable-nodpi"
mkdir -p "$out"
rsvg-convert --width=1024 --height=1024 "$root/branding/connected.svg" -o "$out/brand.png"
