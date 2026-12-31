#!/usr/bin/env bash
# ci/typos-changed.sh <base commit>: spell checks the files changed since the base commit.
set -euo pipefail
base=${1:?Usage: ci/typos-changed.sh <base commit>}
if ! git rev-parse --verify --quiet "$base^{commit}" >/dev/null; then
    echo "Unknown base commit: $base" >&2
    exit 2
fi
mapfile -t files < <(git diff --name-only --diff-filter=ACMR "$base" -- \
    ':!validators/shared/vendor/' ':!assets/' ':!tests/fixtures/' ':!*.jar' ':!ci/requirements.txt')
if [[ ${#files[@]} -eq 0 ]]; then
    echo "No changed files since $base"
    exit 0
fi
typos --config _typos.toml --force-exclude "${files[@]}"
