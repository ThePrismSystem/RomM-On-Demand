#!/usr/bin/env bash
# ci/lint-changed.sh <base commit> [build directory with compile_commands.json]
#
# Runs clang-format and clang-tidy on the C and C++ lines changed since the base commit. The whole
# code doesn't follow .clang-format yet, so only changed lines are checked.
# CLANG_FORMAT and CLANG_TIDY_DIFF choose the tools; LINT_SKIP_TIDY=1 checks formatting only.
set -euo pipefail

base=${1:?Usage: ci/lint-changed.sh <base commit> [build directory]}
build=${2:-build/ci-clang-shared}
clang_format=${CLANG_FORMAT:-clang-format}
clang_tidy_diff=${CLANG_TIDY_DIFF:-clang-tidy-diff-18.py}

mapfile -t files < <(git diff --name-only --diff-filter=ACMR "$base" -- \
    '*.c' '*.h' '*.cpp' '*.hpp' ':!validators/shared/vendor/')
if [[ ${#files[@]} -eq 0 ]]; then
    echo "No C or C++ changes since $base"
    exit 0
fi

status=0
# git clang-format exits 1 when it has changes to show.
format=$(git clang-format --binary "$(command -v "$clang_format")" --diff "$base" -- "${files[@]}" || true)
if grep -q '^diff ' <<<"$format"; then
    echo "These changed lines don't follow .clang-format:"
    echo "$format"
    status=1
else
    echo "Formatting: OK"
fi

if [[ ${LINT_SKIP_TIDY:-0} != 1 ]]; then
    if ! git diff -U0 "$base" -- "${files[@]}" |
        "$clang_tidy_diff" -p1 -path "$build" -iregex '.*\.(c|cpp)' -quiet; then
        echo "clang-tidy found problems in the changed lines"
        status=1
    else
        echo "clang-tidy: OK"
    fi
fi
exit "$status"
