#!/usr/bin/env bash
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"
: "${VCPKG_ROOT:?Set VCPKG_ROOT to a bootstrapped vcpkg checkout}"
target=arm64-ios
out="$PWD/dist/ios"
build="$PWD/build/ios-arm64"
deps="$build/vcpkg-installed"
mkdir -p "$out" "$build"
export IPHONEOS_DEPLOYMENT_TARGET=17.0
# Generate an iOS-only overlay from the pinned upstream port; do not modify
# the desktop dependency configuration or the vcpkg checkout.
overlay="$build/overlays"
mkdir -p "$overlay"
rm -rf "$overlay/curl"
cp -R "$VCPKG_ROOT/ports/curl" "$overlay/curl"
python3 - "$overlay/curl" <<'PY'
import json, pathlib, sys
p = pathlib.Path(sys.argv[1])
assert json.loads((p/'vcpkg.json').read_text())['version'] == '8.23.0', 'Unexpected curl port version'
f = p/'portfile.cmake'
s = f.read_text()
needle = '        ${FEATURE_OPTIONS}\n        ${OPTIONS}'
assert s.count(needle) == 1, 'Upstream curl port changed'
s = s.replace(needle, needle + '\n        -DUSE_APPLE_SECTRUST=ON\n        -DCURL_CA_FALLBACK=OFF\n        -DCURL_CA_BUNDLE=none\n        -DCURL_CA_PATH=none')
f.write_text(s)
PY
"$VCPKG_ROOT/vcpkg" install 'curl[core,openssl]:arm64-ios' openssl:arm64-ios sqlite3:arm64-ios nlohmann-json:arm64-ios --overlay-ports="$overlay" --x-install-root="$deps"
# Fail closed if curl was not built with SecTrust, including stale cache cases.
config="$(find "$VCPKG_ROOT/buildtrees/curl" -path '*/arm64-ios-rel/lib/curl_config.h' -print -quit)"
test -n "$config"
grep -Eq '^#define USE_APPLE_SECTRUST 1' "$config"
grep -Eq '^#define USE_OPENSSL 1' "$config"
printf 'Engine source: %s\nlibcurl: 8.23.0\nApple SecTrust: enabled (generated curl_config.h)\n' "$(git rev-parse HEAD)" > "$out/engine-build-info.txt"
cmake -S . -B "$build" -G Ninja \
  -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphoneos \
  -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=17.0 \
  -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF \
  -DROMM_BUILD_TESTS=OFF -DROMM_BUILD_TOOLS=OFF \
  -DCMAKE_TOOLCHAIN_FILE="$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" \
  -DVCPKG_TARGET_TRIPLET="$target" -DVCPKG_INSTALLED_DIR="$deps" \
  -DVCPKG_OVERLAY_PORTS="$overlay"
cmake --build "$build" --parallel 2
stage="$build/package"
mkdir -p "$stage/Headers" "$stage/Licenses"
cp -R include/romm "$stage/Headers/"
cat > "$stage/Headers/module.modulemap" <<'MAP'
module RomMOnDemand {
  header "romm/romm.h"
  export *
  link "c++"
  link "z"
  link framework "Security"
  link framework "CoreFoundation"
  link framework "SystemConfiguration"
}
MAP
archives=("$build/libromm.a")
while IFS= read -r -d '' archive; do archives+=("$archive"); done < <(find "$deps/$target/lib" -maxdepth 1 -name '*.a' -print0)
xcrun libtool -static -o "$stage/libRomMOnDemand.a" "${archives[@]}"
xcrun lipo "$stage/libRomMOnDemand.a" -verify_arch arm64
xcrun nm -u "$stage/libRomMOnDemand.a" > "$out/native-symbols.txt"
grep -q "_SecTrustEvaluateWithError" "$out/native-symbols.txt"
# Validate all public symbols via an independent C consumer.
python3 - "$stage" <<'PY'
import pathlib,re,sys
p=pathlib.Path(sys.argv[1])
names=re.findall(r'ROMM_API\s+[^;]*?\b(romm_\w+)\s*\(', (p/'Headers/romm/romm.h').read_text())
# The Android trust API is intentionally unavailable on Apple platforms.
names = [name for name in names if name != 'romm_android_set_ca_bundle']
assert names
(p/'consumer.c').write_text('#include "romm/romm.h"\n'+'\n'.join('static __typeof__(&'+n+') volatile p_'+n+' = &'+n+';' for n in names)+'\nint main(void) {\n'+'\n'.join('if (!p_'+n+') return 1;' for n in names)+'\nreturn romm_abi_version() != ROMM_ABI_VERSION;\n}\n')
PY
sdk="$(xcrun --sdk iphoneos --show-sdk-path)"
xcrun --sdk iphoneos clang -target arm64-apple-ios17.0 -isysroot "$sdk" -I "$stage/Headers" -c "$stage/consumer.c" -o "$stage/consumer.o"
xcrun --sdk iphoneos clang++ -target arm64-apple-ios17.0 -isysroot "$sdk" "$stage/consumer.o" "$stage/libRomMOnDemand.a" -lz -framework Security -framework CoreFoundation -framework SystemConfiguration -o "$stage/consumer"
cat > "$stage/Smoke.swift" <<'SWIFT'
import RomMOnDemand
print(romm_abi_version(), String(cString: romm_version_string()))
SWIFT
xcrun --sdk iphoneos swiftc -target arm64-apple-ios17.0 -sdk "$sdk" -I "$stage/Headers" "$stage/Smoke.swift" "$stage/libRomMOnDemand.a" -o "$stage/SwiftSmoke"
xcrun vtool -show-build "$stage/SwiftSmoke" > "$out/platform.txt"
rm -rf "$out/RomM-On-Demand.xcframework"
xcodebuild -create-xcframework -library "$stage/libRomMOnDemand.a" -headers "$stage/Headers" -output "$out/RomM-On-Demand.xcframework"
for dir in "$deps/$target/share/"*; do
  if [[ -f "$dir/copyright" ]]; then cp "$dir/copyright" "$stage/Licenses/$(basename "$dir").txt"; fi
done
cp LICENSE "$stage/Licenses/RomM-On-Demand.txt"
git rev-parse HEAD > "$out/source-commit.txt"
cp -R "$stage/Licenses" "$out/"
(cd "$out" && ditto -c -k --keepParent RomM-On-Demand.xcframework RomM-On-Demand.xcframework.zip)
tar -czf "$out/RomM-On-Demand-iOS-arm64.tar.gz" -C "$stage" libRomMOnDemand.a Headers Licenses
(cd "$out" && shasum -a 256 RomM-On-Demand.xcframework.zip RomM-On-Demand-iOS-arm64.tar.gz > SHA256SUMS)
