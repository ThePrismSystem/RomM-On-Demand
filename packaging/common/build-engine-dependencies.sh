#!/usr/bin/env bash
# Build the engine's private dependencies; shared engine itself is built later.
# The static dependency triplets keep engine-only updates independent of the
# desktop's Qt and other private runtime libraries.
set -euo pipefail
arch=${1:?Architecture required}
: "${TRIPLET:?Set vcpkg target triplet}" "${RUNNER_TEMP:?}" "${GITHUB_WORKSPACE:?}"
read -r -a ports <<< "${ROMM_VCPKG_PACKAGES:-curl[openssl] sqlite3 openssl nlohmann-json zlib}"
for index in "${!ports[@]}"; do ports[$index]="${ports[$index]}:$TRIPLET"; done
revision="$(tr -d '[:space:]' < "$GITHUB_WORKSPACE/packaging/common/vcpkg-revision.txt")"
[[ "$revision" =~ ^[0-9a-f]{40}$ ]]

export VCPKG_DEFAULT_BINARY_CACHE="$RUNNER_TEMP/vcpkg-binary-cache"
export VCPKG_BINARY_SOURCES="clear;files,$VCPKG_DEFAULT_BINARY_CACHE,readwrite"

mkdir -p "$VCPKG_DEFAULT_BINARY_CACHE"

if [[ -d "$GITHUB_WORKSPACE/packaging/engine/triplets" ]]; then
    export VCPKG_OVERLAY_TRIPLETS="$GITHUB_WORKSPACE/packaging/engine/triplets"
fi

git init "$RUNNER_TEMP/vcpkg"
cd "$RUNNER_TEMP/vcpkg"
git remote add origin https://github.com/microsoft/vcpkg.git
git fetch --depth 1 origin "$revision"
git checkout --detach FETCH_HEAD

test "$(git rev-parse HEAD)" = "$revision"
if [[ "$RUNNER_OS" == Windows ]]; then
    release=$(sed -n 's/^VCPKG_TOOL_RELEASE_TAG=//p' scripts/vcpkg-tool-metadata.txt | tr -d '\r')
    [[ "$release" =~ ^[0-9]{4}-[0-9]{2}-[0-9]{2}$ ]]
    tool=vcpkg.exe
    if [[ "$arch" == arm64 ]]; then tool=vcpkg-arm64.exe; fi
    curl -fL --retry 3 --retry-all-errors "https://github.com/microsoft/vcpkg-tool/releases/download/$release/$tool?run=$GITHUB_RUN_ID-$GITHUB_RUN_ATTEMPT" -o vcpkg.exe
    ./vcpkg.exe version --disable-metrics
    export VCPKG_DOWNLOADS="$(cygpath -m "$PWD/downloads")"
    bash "$GITHUB_WORKSPACE/packaging/windows/prefetch-vcpkg-tools.sh" scripts/vcpkg-tools.json "$arch" "$VCPKG_DOWNLOADS"
    ./vcpkg.exe install "${ports[@]}"
else
    ./bootstrap-vcpkg.sh -disableMetrics
    ./vcpkg install "${ports[@]}"
fi
