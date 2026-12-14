#!/usr/bin/env bash
set -euo pipefail

if [[ $# -lt 1 ]]; then
    echo "Usage: $0 BUILD_DIRECTORY [CMake configuration options]" >&2
    exit 2
fi

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build="$1"
shift

config="${ROMM_BUILD_CONFIG:-Release}"
jobs="${ROMM_BUILD_JOBS:-2}"

cmake -S "$root" -B "$build" \
    -DCMAKE_BUILD_TYPE="$config" \
    -DROMM_BUILD_TESTS=OFF \
    -DROMM_BUILD_TOOLS=OFF \
    "$@"

cmake --build "$build" \
    --config "$config" \
    --parallel "$jobs"
