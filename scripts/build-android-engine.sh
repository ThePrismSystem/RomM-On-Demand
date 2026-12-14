#!/usr/bin/env bash
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"
: "${VCPKG_ROOT:?Set VCPKG_ROOT}"
: "${ANDROID_NDK_HOME:?Set ANDROID_NDK_HOME}"
target=arm64-android
build="$PWD/build/android-arm64"
deps="$build/vcpkg-installed"
out="$PWD/dist/android"
mkdir -p "$build" "$out"
# Android applications supply their trusted PEM bundle through the native API.
# No build-time CA directory or fallback.
overlay="$build/overlays"
mkdir -p "$overlay"
rm -rf "$overlay/curl"
cp -R "$VCPKG_ROOT/ports/curl" "$overlay/curl"
python3 - "$overlay/curl" <<'PY'
import pathlib,sys
f=pathlib.Path(sys.argv[1])/'portfile.cmake'
s=f.read_text()
needle='        ${FEATURE_OPTIONS}\n        ${OPTIONS}'
assert s.count(needle)==1
f.write_text(s.replace(needle,needle+'\n        -DCURL_CA_BUNDLE=none\n        -DCURL_CA_PATH=none\n        -DCURL_CA_FALLBACK=OFF'))
PY
"$VCPKG_ROOT/vcpkg" install 'curl[core,openssl]:arm64-android' openssl:arm64-android sqlite3:arm64-android nlohmann-json:arm64-android --overlay-ports="$overlay" --x-install-root="$deps"
cmake -S . -B "$build" -G Ninja \
 -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=ON \
 -DROMM_BUILD_TESTS=OFF -DROMM_BUILD_TOOLS=OFF \
 -DCMAKE_TOOLCHAIN_FILE="$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" \
 -DVCPKG_CHAINLOAD_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
 -DVCPKG_TARGET_TRIPLET="$target" -DVCPKG_INSTALLED_DIR="$deps" \
 -DVCPKG_OVERLAY_PORTS="$overlay" -DANDROID_ABI=arm64-v8a \
 -DANDROID_PLATFORM=android-26 -DANDROID_STL=c++_static
cmake --build "$build" --parallel 2
stage="$build/package"
mkdir -p "$stage/include" "$stage/lib" "$stage/Licenses"
cp -R include/romm "$stage/include/"
cp -L "$build/libromm.so" "$stage/lib/libromm.so"
readelf -h "$stage/lib/libromm.so" | grep -q AArch64
readelf -d "$stage/lib/libromm.so" > "$stage/elf-dependencies.txt"
# Android APKs need an unversioned SONAME; fail if the engine does not have one.
grep -E 'SONAME.*\[libromm.so\]' "$stage/elf-dependencies.txt"
readelf --dyn-syms --wide "$stage/lib/libromm.so" > "$stage/exports.txt"
grep -q 'romm_engine_read_at' "$stage/exports.txt"
grep -q 'romm_android_set_ca_bundle' "$stage/exports.txt"
# Package any non-system shared dependencies provided by vcpkg.
find "$deps/$target/lib" -maxdepth 1 -name '*.so' -exec cp -L '{}' "$stage/lib/" ';'
for dir in "$deps/$target/share/"*; do
 if [[ -f "$dir/copyright" ]]; then cp "$dir/copyright" "$stage/Licenses/$(basename "$dir").txt"; fi
done
cp LICENSE "$stage/Licenses/RomM-On-Demand.txt"
git rev-parse HEAD > "$stage/source-commit.txt"
tar -czf "$out/RomM-On-Demand-Android-arm64.tar.gz" -C "$stage" .
(cd "$out" && sha256sum *.tar.gz > SHA256SUMS)
