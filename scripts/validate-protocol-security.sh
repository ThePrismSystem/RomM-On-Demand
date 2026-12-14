#!/usr/bin/env bash

set -euo pipefail
umask 077

cd "$(dirname "$(realpath "$0")")/.."

REPORT="$HOME/romm-native-protocol-security-report.txt"

validate() {
    for compiler in gcc clang; do
        case "$compiler" in
            gcc)   cxx=g++ ;;
            clang) cxx=clang++ ;;
        esac

        for shared in ON OFF; do
            printf '\n=== %s / SHARED=%s ===\n' \
                "$compiler" "$shared"

            BUILD="build/${compiler}-${shared}"

            cmake -S . -B "$BUILD" -G Ninja \
                -DCMAKE_C_COMPILER="$compiler" \
                -DCMAKE_CXX_COMPILER="$cxx" \
                -DCMAKE_BUILD_TYPE=Debug \
                -DBUILD_SHARED_LIBS="$shared" \
                -DBUILD_TESTING=ON \
                -DROMM_BUILD_TOOLS=ON

            cmake --build "$BUILD" \
                --parallel 6 \
                --target romm_protocol_probe

            python3 scripts/validate-protocol.py \
                "$BUILD/romm_protocol_probe"

            python3 scripts/validate-protocol-security.py \
                "$BUILD/romm_protocol_probe"
        done
    done

    printf '\n=== GIT VALIDATION ===\n'

    git diff --check
    git status --short

    printf '\n=== ALL PROTOCOL SECURITY CHECKS PASSED ===\n'
}

validate 2>&1 | tee "$REPORT"
