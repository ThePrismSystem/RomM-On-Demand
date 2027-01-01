#!/usr/bin/env bash
# ci/fuzz.sh <target> <seconds> [corpus folder]
#
# Runs a libFuzzer target of the ci-fuzz build for <seconds>, starting from its seeds in
# fuzz/corpus/<target>. New inputs go to the corpus folder (a temporary one by default). An input
# that crashes the target, or takes more than 10 seconds, is written to crashes/<target>/ and
# fails the run.
set -euo pipefail
target=${1:?Usage: ci/fuzz.sh <target> <seconds> [corpus folder]}
seconds=${2:?Usage: ci/fuzz.sh <target> <seconds> [corpus folder]}
corpus=${3:-$(mktemp -d)}
mkdir -p "$corpus" "crashes/$target"
"build/ci-fuzz/fuzz/$target" -max_total_time="$seconds" -timeout=10 -rss_limit_mb=2048 \
    -print_final_stats=1 -artifact_prefix="crashes/$target/" "$corpus" "fuzz/corpus/$target"
