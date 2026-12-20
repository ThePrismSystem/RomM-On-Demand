#!/usr/bin/env bash
# Builds RomM-On-Demand as libromm.so for Android and stages it in an SDK folder a host app's
# Gradle build packs into its APK (lib/<abi>/libromm.so) and its native build links against.
#
# Usage: build-libromm.sh <arm64-v8a|x86_64> <sdk output dir>
#
# Requirements: git, cmake, ninja, perl, make, an Android NDK.
#   ANDROID_NDK_HOME  NDK to build with (defaults to the newest NDK under $ANDROID_HOME/ndk)
#   VCPKG_ROOT        vcpkg checkout to use/create (defaults to ~/.cache/romm-kit/vcpkg)
#   ROMM_KIT_BUILD    build directory (defaults to ~/.cache/romm-kit/build)
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
engine="$(cd "$here/.." && pwd)"
abi="${1:?Usage: build-libromm.sh <abi> <sdk output dir>}"
sdk="${2:?Usage: build-libromm.sh <abi> <sdk output dir>}"
case "$abi" in
  arm64-v8a) triplet=arm64-android ;;
  x86_64) triplet=x64-android ;;
  *) echo "Unsupported ABI: $abi" >&2; exit 1 ;;
esac
work="${ROMM_KIT_BUILD:-$HOME/.cache/romm-kit/build}/$abi"
api_level=26

if [[ ! -f "$engine/include/romm/romm.h" ]]; then
  echo "RomM-On-Demand sources missing next to $here" >&2
  exit 1
fi

if [[ -z "${ANDROID_NDK_HOME:-}" ]]; then
  : "${ANDROID_HOME:?Set ANDROID_HOME or ANDROID_NDK_HOME}"
  ANDROID_NDK_HOME="$(ls -d "$ANDROID_HOME"/ndk/* | sort -V | tail -1)"
fi
export ANDROID_NDK_HOME

VCPKG_ROOT="${VCPKG_ROOT:-$HOME/.cache/romm-kit/vcpkg}"
revision="$(tr -d '[:space:]' < "$engine/packaging/common/vcpkg-revision.txt")"
if [[ ! -x "$VCPKG_ROOT/vcpkg" ]]; then
  mkdir -p "$VCPKG_ROOT"
  git -C "$VCPKG_ROOT" init -q
  git -C "$VCPKG_ROOT" fetch -q --depth 1 https://github.com/microsoft/vcpkg.git "$revision"
  git -C "$VCPKG_ROOT" checkout -q FETCH_HEAD
  "$VCPKG_ROOT/bootstrap-vcpkg.sh" -disableMetrics
fi
export VCPKG_ROOT

mkdir -p "$work"
deps="$work/vcpkg-installed"

# Android apps hand their trusted CA bundle to the engine at runtime
# (romm_android_set_ca_bundle), so curl is built without any CA path or fallback.
overlay="$work/overlays"
rm -rf "$overlay/curl"
mkdir -p "$overlay"
cp -R "$VCPKG_ROOT/ports/curl" "$overlay/curl"
python3 -I - "$overlay/curl/portfile.cmake" <<'PY'
import pathlib, sys
f = pathlib.Path(sys.argv[1])
s = f.read_text()
needle = '        ${FEATURE_OPTIONS}\n        ${OPTIONS}'
assert s.count(needle) == 1, "curl portfile layout changed"
f.write_text(s.replace(needle, needle + '\n        -DCURL_CA_BUNDLE=none\n        -DCURL_CA_PATH=none\n        -DCURL_CA_FALLBACK=OFF'))
PY

# Not in manifest mode, which a vcpkg.json of the host app would turn on.
"$VCPKG_ROOT/vcpkg" install --classic \
  "curl[core,openssl]:$triplet" "openssl:$triplet" "sqlite3:$triplet" "nlohmann-json:$triplet" \
  --overlay-ports="$overlay" --x-install-root="$deps"

# --exclude-libs keeps the statically linked libc++, curl, OpenSSL and SQLite private to the
# engine: exported, they would satisfy libmain's own references to those libraries at link time.
cmake -S "$engine" -B "$work/engine" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=ON \
  -DROMM_BUILD_TESTS=OFF -DROMM_BUILD_TOOLS=OFF \
  -DCMAKE_TOOLCHAIN_FILE="$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" \
  -DVCPKG_MANIFEST_MODE=OFF \
  -DVCPKG_CHAINLOAD_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
  -DVCPKG_TARGET_TRIPLET="$triplet" -DVCPKG_INSTALLED_DIR="$deps" \
  -DVCPKG_OVERLAY_PORTS="$overlay" -DANDROID_ABI="$abi" \
  -DANDROID_PLATFORM="android-$api_level" -DANDROID_STL=c++_static \
  -DANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES=ON \
  -DCMAKE_SHARED_LINKER_FLAGS="-Wl,--exclude-libs,ALL"
cmake --build "$work/engine" --parallel

rm -rf "$sdk/lib/$abi" "$sdk/include"
mkdir -p "$sdk/include" "$sdk/lib/$abi" "$sdk/licenses"
cp -R "$engine/include/romm" "$sdk/include/"
cp -L "$work/engine/libromm.so" "$sdk/lib/$abi/libromm.so"
# Any non-system shared dependency vcpkg produced must ship alongside the engine.
find "$deps/$triplet/lib" -maxdepth 1 -name '*.so' -exec cp -L '{}' "$sdk/lib/$abi/" ';'
for dir in "$deps/$triplet/share/"*; do
  if [[ -f "$dir/copyright" ]]; then cp "$dir/copyright" "$sdk/licenses/$(basename "$dir").txt"; fi
done
cp "$engine/LICENSE" "$sdk/licenses/RomM-On-Demand.txt"
git -C "$engine" rev-parse HEAD > "$sdk/source-commit.txt"

readelf -d "$sdk/lib/$abi/libromm.so" | grep -E 'SONAME.*\[libromm.so\]' > /dev/null
readelf --dyn-syms --wide "$sdk/lib/$abi/libromm.so" | grep romm_android_set_ca_bundle > /dev/null
if readelf --dyn-syms --wide "$sdk/lib/$abi/libromm.so" | grep ' FUNC ' | grep -E ' (curl_|SSL_|sqlite3_)|__ndk1' > /dev/null; then
  echo "libromm.so exports bundled library symbols" >&2
  exit 1
fi
echo "libromm ($abi) staged in $sdk"
