#!/usr/bin/env bash
set -euo pipefail
target="$1"
sdk="$PWD/candidate-sdk"
case "$target" in
 switch) toolchain=/opt/devkitpro/cmake/Switch.cmake; prefix=/opt/devkitpro/portlibs/switch;;
 *) exit 2;;
esac
test -f "$sdk/lib/libromm.a"
export PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig:$prefix/share/pkgconfig"
export PKG_CONFIG_PATH=
: "${ROMM_SWITCH_SQLITE_SOURCE:?Specify SQLite amalgamation directory}"
: "${ROMM_SWITCH_SQLITE_LIBRARY:?Specify compatible native SQLite library}"
: "${ROMM_SWITCH_JSON_DIR:?Specify nlohmann_json CMake package directory}"

sqlite="$(realpath "$ROMM_SWITCH_SQLITE_SOURCE")"
lib="$(realpath "$ROMM_SWITCH_SQLITE_LIBRARY")"

test -f "$sqlite/sqlite3.h"
test -s "$lib"

python3 validators/branding/render-console.py
cmake -S validators/console -B build/console-app -G Ninja -DCMAKE_TOOLCHAIN_FILE="$toolchain" -DROMM_TARGET="$target" -DRomM_DIR="$sdk/lib/cmake/RomM" -DSQLite3_INCLUDE_DIR="$sqlite" -DSQLite3_LIBRARY="$lib" -Dnlohmann_json_DIR="$ROMM_SWITCH_JSON_DIR" -DCMAKE_PREFIX_PATH="$prefix" -DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=BOTH -DCMAKE_BUILD_TYPE=Release
cmake --build build/console-app --parallel 2
mkdir -p dist/validator
name=romm-validator.nro
file="$(find build/console-app -name "$name" -print -quit)"
test -n "$file"
cp "$file" dist/validator/
cp validators/branding/ATTRIBUTION.md dist/validator/Artwork-Attribution.txt
cp validators/branding/fonts/OFL.txt dist/validator/Noto-OFL.txt
cp validators/branding/fonts/ATTRIBUTION.md dist/validator/Font-Attribution.txt
cp validators/shared/hash/LICENSE dist/validator/Hash-Library-License.txt
cp validators/shared/vendor/nlohmann/LICENSE.MIT dist/validator/JSON-License.txt
cp validators/console/FreeType-LICENSE.txt dist/validator/FreeType-LICENSE.txt
cp "$sdk/source-commit.txt" dist/validator/engine-source-commit.txt
git rev-parse HEAD > dist/validator/validator-source-commit.txt
(
    cd dist/validator
    find . -maxdepth 1 -type f ! -name SHA256SUMS \
        -exec sha256sum {} \; > SHA256SUMS
)
