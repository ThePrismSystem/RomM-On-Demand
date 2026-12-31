#!/usr/bin/env bash
# ci/lint-changed.sh <base commit> [build directory with compile_commands.json]
#
# Runs clang-format and clang-tidy on the C and C++ lines changed since the base commit. The whole
# code doesn't follow .clang-format yet, so only changed lines are checked. A renamed file is
# compared with its old name, so moving a file checks nothing.
#
# Exit status: 0 when the changed lines are clean, 1 when a tool finds problems, 2 when a tool
# can't run. CLANG_FORMAT, CLANG_FORMAT_DIFF and CLANG_TIDY_DIFF choose the tools;
# LINT_SKIP_TIDY=1 checks formatting only.
#
# Limits of the diff tools: a file name with a space in it isn't checked, and clang-tidy checks a
# header only through a changed .c or .cpp file (clang-format checks headers directly).
set -euo pipefail

base=${1:?Usage: ci/lint-changed.sh <base commit> [build directory]}
build=${2:-build/ci-clang-shared}
clang_format=${CLANG_FORMAT:-clang-format}
clang_format_diff=${CLANG_FORMAT_DIFF:-clang-format-diff.py}
clang_tidy_diff=${CLANG_TIDY_DIFF:-clang-tidy-diff-18.py}

if ! git rev-parse --verify --quiet "$base^{commit}" >/dev/null; then
    echo "Unknown base commit: $base" >&2
    exit 2
fi

diff=$(git diff -U0 -M --no-color --diff-filter=ACMR "$base" -- \
    '*.c' '*.h' '*.cpp' '*.hpp' ':!validators/shared/vendor/')
if ! grep -q '^@@' <<<"$diff"; then
    echo "No C or C++ lines changed since $base"
    exit 0
fi

if ! command -v "$clang_format" >/dev/null || ! command -v "$clang_format_diff" >/dev/null; then
    echo "$clang_format or $clang_format_diff is not installed" >&2
    exit 2
fi

status=0
# clang-format-diff.py prints a diff and exits 1 when it has changes to show. Any other failure
# (a bad .clang-format, a tool that doesn't start) is an error.
set +e
format=$("$clang_format_diff" -p1 -binary "$(command -v "$clang_format")" <<<"$diff" 2>&1)
format_status=$?
set -e
if [[ $format_status -eq 0 ]]; then
    echo "Formatting: OK"
elif [[ $format_status -eq 1 ]] && grep -q '(after formatting)' <<<"$format"; then
    echo "These changed lines don't follow .clang-format:"
    echo "$format"
    status=1
else
    echo "clang-format could not check the changes:" >&2
    echo "$format" >&2
    exit 2
fi

if [[ ${LINT_SKIP_TIDY:-0} != 1 ]]; then
    if [[ ! -f $build/compile_commands.json ]]; then
        echo "$build/compile_commands.json is missing; configure the build first" >&2
        exit 2
    fi
    if "$clang_tidy_diff" -p1 -path "$build" -iregex '.*\.(c|cpp)' -quiet <<<"$diff"; then
        echo "clang-tidy: OK"
    else
        echo "clang-tidy found problems in the changed lines, or could not run"
        status=1
    fi
fi
exit "$status"
