#!/usr/bin/env bash
# Build the validator only, using the existing native iOS 1.2.0 SDK.
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"
: "${ROMM_IOS_SDK:?Set ROMM_IOS_SDK to extracted SDK containing Headers and libRomMOnDemand.a}"
sdk_dir="$(cd "$ROMM_IOS_SDK" && pwd)"
test -f "$sdk_dir/Headers/romm/romm.h"
test -f "$sdk_dir/Headers/module.modulemap"
test -f "$sdk_dir/libRomMOnDemand.a"
grep -q romm_engine_list_content "$sdk_dir/Headers/romm/romm.h"
xcrun lipo "$sdk_dir/libRomMOnDemand.a" -verify_arch arm64
sdk="$(xcrun --sdk iphoneos --show-sdk-path)"
target=arm64-apple-ios17.0
shared="$PWD/validators/shared"
src="$PWD/validators/ios"
out="$PWD/dist/validator-ios"
work="$(mktemp -d)"
trap 'rm -rf -- "$work"' EXIT
app="$work/Payload/Validator.app"
mkdir -p "$app" "$out"
bash "$src/render-branding.sh"
for file in validator_checks.cpp hash/md5.cpp hash/sha1.cpp; do
    xcrun --sdk iphoneos clang++ -std=c++17 -O2 -target "$target" -isysroot "$sdk" \
      -I "$sdk_dir/Headers" -I "$shared/vendor" -c "$shared/$file" -o "$work/$(basename "$file").o"
done
cp "$src/Info.plist" "$app/Info.plist"
xcrun actool "$src/Assets.xcassets" --compile "$app" --platform iphoneos \
  --minimum-deployment-target 17.0 --target-device iphone --target-device ipad \
  --app-icon AppIcon --output-partial-info-plist "$work/assets.plist"
# Merge the actual asset catalog's icon declarations.
for key in CFBundleIcons 'CFBundleIcons~ipad'; do
    if xml="$(plutil -extract "$key" xml1 -o - "$work/assets.plist" 2>/dev/null)"; then
        plutil -replace "$key" -xml "$xml" "$app/Info.plist"
    fi
done
cp validators/branding/fonts/*.ttf "$app/"
mkdir -p "$app/Licenses"
cp validators/branding/fonts/OFL.txt "$app/Licenses/Noto-OFL.txt"
cp validators/branding/fonts/ATTRIBUTION.md "$app/Licenses/Font-Attribution.txt"
if [[ -d "$sdk_dir/Licenses" ]]; then cp -R "$sdk_dir/Licenses" "$app/Licenses/Engine"; fi
cp "$shared/hash/LICENSE" "$app/Licenses/hash-library.txt"
cp "$shared/vendor/nlohmann/LICENSE.MIT" "$app/Licenses/nlohmann-json.txt"
cp validators/branding/ATTRIBUTION.md "$app/Licenses/Artwork-Attribution.txt"
cp LICENSE "$app/Licenses/RomM-On-Demand.txt"
xcrun --sdk iphoneos swiftc -swift-version 5 -parse-as-library -O -target "$target" -sdk "$sdk" \
  -I "$sdk_dir/Headers" -import-objc-header "$shared/validator_checks.h" \
  "$src/ValidatorApp.swift" "$work/"*.o "$sdk_dir/libRomMOnDemand.a" \
  -lc++ -lz -framework Security -framework CoreFoundation -framework SystemConfiguration \
  -o "$app/Validator"
xcrun lipo "$app/Validator" -verify_arch arm64
plutil -lint "$app/Info.plist"
# Unsigned IPA, suitable for the existing developer signing/sideloading workflow.
(cd "$work" && ditto -c -k --keepParent Payload "$out/RomM-On-Demand-Validator-iOS-1.2.0.ipa")
(cd "$out" && shasum -a 256 RomM-On-Demand-Validator-iOS-1.2.0.ipa > SHA256SUMS)
