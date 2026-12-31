#!/usr/bin/env bash
set -euo pipefail

cd "$(git rev-parse --show-toplevel)"

deps="$(realpath -m "${1:?Specify dependency workspace}")"
recipe="$PWD/platform/switch/sqlite"
toolchain=/opt/devkitpro/cmake/Switch.cmake
prefix=/opt/devkitpro/portlibs/switch

mkdir -p "$deps"

export PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig:$prefix/share/pkgconfig"
export PKG_CONFIG_PATH=

sqlite_version="$(cat "$recipe/SQLITE-VERSION")"
test "$sqlite_version" = "3.52.0"

echo "===== DOWNLOAD PINNED DEPENDENCIES ====="

curl --fail --location --retry 3 \
    https://www.sqlite.org/2026/sqlite-autoconf-3520000.tar.gz \
    -o "$deps/sqlite.tar.gz"

curl --fail --location --retry 3 \
    https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz \
    -o "$deps/json.tar.xz"

curl --fail --location --retry 3 \
    https://raw.githubusercontent.com/curl/curl/curl-7_69_1/COPYING \
    -o "$deps/curl-COPYING"

mkdir -p "$deps/sqlite" "$deps/json"

tar -xzf "$deps/sqlite.tar.gz" \
    --strip-components=1 -C "$deps/sqlite"

tar -xJf "$deps/json.tar.xz" \
    -C "$deps/json"

echo "===== PREPARE NATIVE SQLITE VFS ====="

revision="$(cat "$recipe/source-commit.txt")"
repository="$(cat "$recipe/source-repository.txt")"

git init "$deps/sqlite-nx"
git -C "$deps/sqlite-nx" fetch --depth 1 \
    "$repository" "$revision"
git -C "$deps/sqlite-nx" checkout --detach FETCH_HEAD

test "$(git -C "$deps/sqlite-nx" rev-parse HEAD)" = "$revision"

bash scripts/prepare-switch-sqlite.sh \
    "$deps/sqlite" \
    "$deps/sqlite-nx/source/nx-vfs.c" \
    "$toolchain" \
    "$deps/sqlite-build"

echo "===== CONFIGURE JSON DEPENDENCY ====="

json_cmake="$(find "$deps/json" -name CMakeLists.txt \
    -type f -print -quit)"

test -n "$json_cmake"

json_source="$(dirname "$json_cmake")"

cmake -S "$json_source" \
    -B "$deps/json-build" \
    -G Ninja \
    -DJSON_BuildTests=OFF \
    -DJSON_Install=ON \
    -DCMAKE_INSTALL_PREFIX="$deps/json-install"

cmake --install "$deps/json-build"

echo "===== EXPORT DEPENDENCY CONFIGURATION ====="

{
    printf 'export ROMM_SWITCH_SQLITE_SOURCE=%q\n' \
        "$deps/sqlite"
    printf 'export ROMM_SWITCH_SQLITE_LIBRARY=%q\n' \
        "$deps/sqlite-build/libsqlite3.a"
    printf 'export ROMM_SWITCH_JSON_SOURCE=%q\n' \
        "$json_source"
    printf 'export ROMM_SWITCH_JSON_DIR=%q\n' \
        "$deps/json-install/share/cmake/nlohmann_json"
    printf 'export ROMM_SWITCH_CURL_LICENSE=%q\n' \
        "$deps/curl-COPYING"
} > "$deps/environment.sh"

echo "PASS: Switch dependency environment prepared"
