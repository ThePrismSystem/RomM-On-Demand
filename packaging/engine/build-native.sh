#!/usr/bin/env bash
set -euo pipefail

: "${ENGINE_TAG:?Engine release tag required}"
: "${ENGINE_COMMIT:?Engine source commit required}"
: "${PLATFORM:?Platform required}"
: "${TRIPLET:?vcpkg triplet required}"
: "${RUNNER_TEMP:?Runner temporary directory required}"
: "${GITHUB_WORKSPACE:?Workspace required}"

[[ "$ENGINE_TAG" =~ ^v[0-9]+\.[0-9]+\.[0-9]+$ ]]
[[ "$ENGINE_COMMIT" =~ ^[a-f0-9]{40}$ ]]

VERSION="${ENGINE_TAG#v}"
SOURCE="$GITHUB_WORKSPACE/engine-source"
BUILD="$GITHUB_WORKSPACE/engine-build"
SDK="$GITHUB_WORKSPACE/engine-sdk"
RUNTIME="$GITHUB_WORKSPACE/engine-runtime"
VCPKG="$RUNNER_TEMP/vcpkg"

echo "===== VERIFY ENGINE SOURCE ====="

test "$(git -C "$SOURCE" rev-parse HEAD)" = "$ENGINE_COMMIT"

ARGS=(
    -DCMAKE_BUILD_TYPE=Release
    -DBUILD_SHARED_LIBS=ON
    -DROMM_BUILD_TESTS=OFF
    -DBUILD_TESTING=OFF
    -DCMAKE_INSTALL_LIBDIR=lib
    -DCMAKE_INSTALL_BINDIR=bin
    -DROMM_BUILD_TOOLS=OFF
    "-DCMAKE_INSTALL_PREFIX=$SDK"
    "-DCMAKE_TOOLCHAIN_FILE=$VCPKG/scripts/buildsystems/vcpkg.cmake"
    "-DVCPKG_TARGET_TRIPLET=$TRIPLET"
    "-DVCPKG_OVERLAY_TRIPLETS=$GITHUB_WORKSPACE/packaging/engine/triplets"
    -DVCPKG_MANIFEST_MODE=OFF
    -DVCPKG_MANIFEST_INSTALL=OFF
)

GENERATOR=(-G Ninja)

case "$PLATFORM" in
    linux-amd64|linux-arm64)
        ARGS+=('-DCMAKE_INSTALL_RPATH=$ORIGIN')
        LIBRARY=libromm.so.1
        ;;
    windows-amd64)
        GENERATOR=(-G "Visual Studio 17 2022" -A x64)
        LIBRARY=romm.dll
        ;;
    windows-arm64)
        GENERATOR=(-G "Visual Studio 18 2026" -A ARM64)
        LIBRARY=romm.dll
        ;;
    macos-amd64)
        ARGS+=(
            -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0
            -DCMAKE_OSX_ARCHITECTURES=x86_64
        )
        LIBRARY=libromm.1.dylib
        ;;
    macos-arm64)
        ARGS+=(
            -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0
            -DCMAKE_OSX_ARCHITECTURES=arm64
        )
        LIBRARY=libromm.1.dylib
        ;;
    *)
        echo "Unsupported platform: $PLATFORM" >&2
        exit 1
        ;;
esac

echo "===== CONFIGURE ENGINE ====="

cmake -S "$SOURCE" -B "$BUILD" \
    "${GENERATOR[@]}" "${ARGS[@]}"

echo "===== COMPILE ENGINE ====="

cmake --build "$BUILD" --config Release --parallel 2

cmake --install "$BUILD" --config Release

echo "===== STAGE ENGINE RUNTIME ====="

mkdir -p "$RUNTIME/licenses"

case "$PLATFORM" in
    windows-*)
        cp -L "$SDK/bin/$LIBRARY" "$RUNTIME/$LIBRARY"
        ;;
    *)
        cp -L "$SDK/lib/$LIBRARY" "$RUNTIME/$LIBRARY"
        ;;
esac

cp "$SOURCE/LICENSE" \
    "$RUNTIME/licenses/RomM-Engine.txt"

for PORT in "$VCPKG/installed/$TRIPLET/share/"*
do
    if test -f "$PORT/copyright"
    then
        cp "$PORT/copyright" \
            "$RUNTIME/licenses/vcpkg-${PORT##*/}.txt"
    fi
done

echo "===== RECORD SOURCE REVISION ====="

printf 'engine_tag=%s\nengine_commit=%s\nplatform=%s\n' \
    "$ENGINE_TAG" "$ENGINE_COMMIT" "$PLATFORM" \
    > "$RUNTIME/source-revisions.txt"

echo "===== VERIFY RUNTIME LIBRARY ====="

test -s "$RUNTIME/$LIBRARY"

if command -v file >/dev/null 2>&1; then
    file "$RUNTIME/$LIBRARY"
fi

echo "===== RUNTIME DEPENDENCIES ====="

case "$PLATFORM" in
    linux-*)
        readelf -d "$RUNTIME/$LIBRARY"
        ;;
    macos-*)
        otool -L "$RUNTIME/$LIBRARY"
        ;;
esac

echo "===== VERIFY ENGINE VERSION AND BASELINE API ====="

git -C "$SOURCE" show     v1.0.0:include/romm/romm.h     > "$BUILD/baseline-romm.h"

"${ROMM_PYTHON:-python3}" "$GITHUB_WORKSPACE/packaging/engine/verify-runtime.py"     "$RUNTIME/$LIBRARY"     "$VERSION"     "$BUILD/baseline-romm.h"

echo "===== GENERATE CHECKSUMS ====="

(
    cd "$RUNTIME"

    "${ROMM_PYTHON:-python3}" - <<'PY'
import hashlib
from pathlib import Path

files = sorted(
    p for p in Path(".").rglob("*")
    if p.is_file() and p.name != "SHA256SUMS"
)

Path("SHA256SUMS").write_text("".join(
    f"{hashlib.sha256(p.read_bytes()).hexdigest()}  {p.as_posix()}\n"
    for p in files
))
PY
)

echo "===== ENGINE RUNTIME STAGED ====="

ls -lh "$RUNTIME"
