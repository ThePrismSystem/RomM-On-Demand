#!/usr/bin/env bash
# ci/coverage.sh [--no-floor]: coverage of src/ after `cmake --workflow --preset ci-coverage`,
# checked against ci/coverage-floor.txt. Needs gcovr (ci/python-tools.sh).
set -euo pipefail
gcovr --root . --filter 'src/' --exclude-throw-branches --exclude-unreachable-branches \
    --json-summary build/coverage.json build/ci-coverage
summary=()
if [[ -n ${GITHUB_STEP_SUMMARY:-} ]]; then
    summary=(--summary-out "$GITHUB_STEP_SUMMARY")
fi
python3 -I ci/coverage_floor.py build/coverage.json "${summary[@]}" "$@"
