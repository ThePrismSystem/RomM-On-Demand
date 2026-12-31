#!/usr/bin/env bash
set -euo pipefail

cd "$(git rev-parse --show-toplevel)"

: "${ROMM_SWITCH_SQLITE_SOURCE:?Specify SQLite source directory}"
: "${ROMM_SWITCH_SQLITE_LIBRARY:?Specify native SQLite library}"
: "${ROMM_SWITCH_JSON_DIR:?Specify nlohmann JSON CMake directory}"
: "${ROMM_SWITCH_JSON_SOURCE:?Specify nlohmann JSON source directory}"
: "${ROMM_SWITCH_CURL_LICENSE:?Specify upstream curl license file}"
: "${ROMM_ENGINE_VERSION:?Specify engine version}"

sdk="$PWD/build/portable/switch/sdk"
out="$PWD/dist/portable/switch"
prefix=/opt/devkitpro/portlibs/switch
toolchain=/opt/devkitpro/cmake/Switch.cmake

test -s "$sdk/lib/libromm.a"
test -s "$ROMM_SWITCH_SQLITE_LIBRARY"
test -s "$ROMM_SWITCH_CURL_LICENSE"

mkdir -p "$sdk/Licenses" "$sdk/dependencies/sqlite/include"
mkdir -p "$sdk/dependencies/sqlite/lib" "$sdk/examples/basic"

echo "===== PACKAGE NATIVE SQLITE DEPENDENCY ====="

cp "$ROMM_SWITCH_SQLITE_SOURCE/sqlite3.h" \
    "$sdk/dependencies/sqlite/include/"

cp "$ROMM_SWITCH_SQLITE_LIBRARY" \
    "$sdk/dependencies/sqlite/lib/libsqlite3.a"

cp platform/switch/sqlite/LICENSE.md \
    "$sdk/Licenses/SQLite-Native-VFS.md"

cp -R platform/switch/sqlite \
    "$sdk/dependencies/sqlite/recipe"

echo "===== PACKAGE DEPENDENCY LICENSES ====="

cp "$ROMM_SWITCH_CURL_LICENSE" "$sdk/Licenses/curl.txt"

cp "$prefix/licenses/switch-mbedtls/LICENSE" \
    "$sdk/Licenses/MbedTLS.txt"

cp "$prefix/licenses/switch-zlib/LICENSE" \
    "$sdk/Licenses/zlib.txt"

cp "$ROMM_SWITCH_JSON_SOURCE/LICENSE.MIT" \
    "$sdk/Licenses/nlohmann-json.txt"

echo "===== RECORD DEPENDENCY PROVENANCE ====="

dkp-pacman -Q \
    devkitA64 \
    devkita64-gcc \
    libnx \
    switch-curl \
    switch-mbedtls \
    switch-zlib \
    > "$sdk/dependency-versions.txt"

printf 'SQLite 3.52.0\nnlohmann-json 3.12.0\n' \
    >> "$sdk/dependency-versions.txt"

cp examples/basic/CMakeLists.txt examples/basic/main.c \
    "$sdk/examples/basic/"

echo "===== VALIDATE RELOCATED SDK CONSUMER ====="

work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

cp -R "$sdk" "$work/sdk"

export PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig:$prefix/share/pkgconfig"
export PKG_CONFIG_PATH=

cmake -S "$work/sdk/examples/basic" \
    -B "$work/consumer" \
    -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$toolchain" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_PREFIX_PATH="$prefix" \
    -DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=BOTH \
    -DRomM_DIR="$work/sdk/lib/cmake/RomM" \
    -DSQLite3_INCLUDE_DIR="$work/sdk/dependencies/sqlite/include" \
    -DSQLite3_LIBRARY="$work/sdk/dependencies/sqlite/lib/libsqlite3.a" \
    -Dnlohmann_json_DIR="$ROMM_SWITCH_JSON_DIR" \
    -DCMAKE_C_STANDARD_LIBRARIES="-lnx -lz -lnx" \
    -DCMAKE_CXX_STANDARD_LIBRARIES="-lnx -lz -lnx"

cmake --build "$work/consumer" --parallel 2

test -s "$work/consumer/romm_example.elf"

echo "PASS: Relocated SDK consumer linked"

echo "===== PACKAGE FINALIZED SDK ====="

mkdir -p "$out"

archive="RomM-On-Demand-Engine-${ROMM_ENGINE_VERSION}-Switch-SDK.tar.gz"

tar -czf "$out/$archive" -C "$sdk" .

(
    cd "$out"
    sha256sum "$archive" > "$archive.sha256"
)

echo "PASS: Switch SDK packaged"
