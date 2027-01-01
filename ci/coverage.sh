#!/usr/bin/env bash
# ci/coverage.sh [--no-floor]: coverage of src/ after `cmake --workflow --preset ci-coverage`,
# checked against ci/coverage-floor.txt. Needs gcovr (ci/python-tools.sh).
set -euo pipefail
# --merge-lines counts a line of a template once, not once per instance: protect() in engine.cpp
# has one instance for each C API call, each with its own copy of the error handlers. Branches
# merge too: a branch counts as taken when any instance takes it.
gcovr --root . --filter 'src/' --exclude-throw-branches --exclude-unreachable-branches --merge-lines \
    --json-summary build/coverage.json build/ci-coverage
summary=()
if [[ -n ${GITHUB_STEP_SUMMARY:-} ]]; then
    summary=(--summary-out "$GITHUB_STEP_SUMMARY")
fi
python3 -I ci/coverage_floor.py build/coverage.json "${summary[@]}" "$@"
