#!/usr/bin/env bash
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"
target="${1:?Usage: build-console-engine.sh TARGET TOOLCHAIN [extra CMake options]}"
toolchain="${2:?Specify an SDK CMake toolchain file}"
shift 2
case "$target" in switch|ps3) ;; *) echo "Unsupported target: $target" >&2; exit 2;; esac
test -f "$toolchain"

platform_args=()

if [[ "$target" == "switch" ]]; then
    : "${ROMM_SWITCH_SQLITE_SOURCE:?Specify SQLite amalgamation directory}"
    : "${ROMM_SWITCH_SQLITE_LIBRARY:?Specify compatible native SQLite library}"

    platform_args=(
        -DROMM_CRYPTO_MBEDTLS=ON
        "-DSQLite3_INCLUDE_DIR=$(realpath "$ROMM_SWITCH_SQLITE_SOURCE")"
        "-DSQLite3_LIBRARY=$(realpath "$ROMM_SWITCH_SQLITE_LIBRARY")"
    )

    test -f "$ROMM_SWITCH_SQLITE_SOURCE/sqlite3.h"
    test -s "$ROMM_SWITCH_SQLITE_LIBRARY"
fi

build="$PWD/build/portable/$target"
stage="$build/sdk"
cmake -S . -B "$build" -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$toolchain" -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_SHARED_LIBS=OFF -DROMM_BUILD_TESTS=OFF -DROMM_BUILD_TOOLS=OFF \
  -DCMAKE_INSTALL_PREFIX="$stage" "${platform_args[@]}" "$@"
cmake --build "$build" --parallel 2
cmake --install "$build"
mkdir -p "$stage/Licenses" "$PWD/dist/portable/$target"
cp LICENSE "$stage/Licenses/RomM-On-Demand.txt"
git rev-parse HEAD > "$stage/source-commit.txt"
# This is an engine-only candidate: a linked executable and dependency licenses
# are required before distributing a complete SDK.
printf '%s\n' "$target" > "$stage/target.txt"
tar -czf "$PWD/dist/portable/$target/RomM-On-Demand-$target-engine.tar.gz" -C "$stage" .
(cd "dist/portable/$target" && sha256sum *.tar.gz > SHA256SUMS)
