#!/usr/bin/env bash
# ci/overlay.sh <ref>: checks out <ref> and lays this checkout's CI files over it, so that a branch
# cut from upstream main, which has no CI files yet, can run the engine checks.
set -euo pipefail
ref=${1:?Usage: ci/overlay.sh <branch or commit>}
# The shared end-to-end tests come along; the fork's own ones (ci/fork-only.txt) don't.
files=(CMakePresets.json .clang-tidy ci tests/e2e/CMakeLists.txt tests/e2e/e2e_env.hpp tests/e2e/test_e2e.cpp)
keep=$(mktemp -d)
tar -cf "$keep/ci.tar" "${files[@]}"
depth=()
if [[ -f "$(git rev-parse --git-dir)/shallow" ]]; then
    depth=(--depth=1)
fi
git fetch --no-tags "${depth[@]}" origin "$ref"
git checkout --quiet --detach FETCH_HEAD
tar -xf "$keep/ci.tar"
# A branch without the end-to-end tests doesn't build them yet; this copy (never committed) does.
if ! grep -q 'add_subdirectory(tests/e2e)' CMakeLists.txt; then
    printf '\nif(ROMM_BUILD_TESTS)\n    add_subdirectory(tests/e2e)\nendif()\n' >> CMakeLists.txt
fi
echo "Checking $(git rev-parse HEAD) ($ref) with the CI files of main"
