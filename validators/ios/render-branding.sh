#!/usr/bin/env bash
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"
source_svg=validators/branding/connected.svg
catalog=validators/ios/Assets.xcassets
work="$(mktemp -d)"
trap 'rm -rf -- "$work"' EXIT
# Render the complete SVG, including every embedded layer, in its original
# 1024 x 1024 viewBox. Never extract individual embedded rasters.
rsvg-convert --width=1024 --height=1024 "$source_svg" > "$work/BrandLogo.png"
# Flatten the same complete artwork over the existing Desktop background.
rsvg-convert --width=1024 --height=1024 --background-color='#181b25' "$source_svg" > "$work/AppIcon.png"
# iOS home icon must be opaque RGB; remove the now-fully-opaque alpha channel.
sips -s format bmp "$work/AppIcon.png" --out "$work/AppIcon.bmp" >/dev/null
sips -s format png "$work/AppIcon.bmp" --out "$work/AppIcon.png" >/dev/null
for f in BrandLogo AppIcon; do
    sips -g pixelWidth -g pixelHeight "$work/$f.png"
    test "$(sips -g pixelWidth "$work/$f.png" | awk '/pixelWidth:/ {print $2}')" = 1024
    test "$(sips -g pixelHeight "$work/$f.png" | awk '/pixelHeight:/ {print $2}')" = 1024
done
test "$(sips -g hasAlpha "$work/AppIcon.png" | awk '/hasAlpha:/ {print $2}')" = no
cp "$work/BrandLogo.png" "$catalog/BrandLogo.imageset/BrandLogo.png"
cp "$work/AppIcon.png" "$catalog/AppIcon.appiconset/AppIcon.png"
