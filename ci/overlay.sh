#!/usr/bin/env bash
# ci/overlay.sh <ref>: checks out <ref> and lays this checkout's CI files over it, so that a branch
# cut from upstream main, which has no CI files yet, can run the engine checks.
set -euo pipefail
ref=${1:?Usage: ci/overlay.sh <branch or commit>}
files=(CMakePresets.json .clang-tidy ci)
keep=$(mktemp -d)
tar -cf "$keep/ci.tar" "${files[@]}"
depth=()
if [[ -f "$(git rev-parse --git-dir)/shallow" ]]; then
    depth=(--depth=1)
fi
git fetch --no-tags "${depth[@]}" origin "$ref"
git checkout --quiet --detach FETCH_HEAD
tar -xf "$keep/ci.tar"
echo "Checking $(git rev-parse HEAD) ($ref) with the CI files of main"
