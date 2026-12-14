#!/usr/bin/env bash

set -euo pipefail

cd "$(dirname "$(realpath "$0")")/.."

JOBS="${JOBS:-6}"

validate() {
    for COMPILER in gcc clang; do
        case "$COMPILER" in
            gcc)
                CC_COMPILER=gcc
                CXX_COMPILER=g++
                ;;
            clang)
                CC_COMPILER=clang
                CXX_COMPILER=clang++
                ;;
        esac

        for SHARED in ON OFF; do
            BUILD="build/${COMPILER}-${SHARED}"

            printf '\n=== %s / SHARED=%s ===\n' \
                "$COMPILER" "$SHARED"

            cmake \
                -S . \
                -B "$BUILD" \
                -G Ninja \
                -DCMAKE_C_COMPILER="$CC_COMPILER" \
                -DCMAKE_CXX_COMPILER="$CXX_COMPILER" \
                -DCMAKE_BUILD_TYPE=Debug \
                -DBUILD_SHARED_LIBS="$SHARED" \
                -DBUILD_TESTING=ON

            cmake --build "$BUILD" --parallel "$JOBS"

            ctest \
                --test-dir "$BUILD" \
                --output-on-failure \
                --no-tests=error \
                --timeout 120

            printf 'PASS: %s / SHARED=%s\n' \
                "$COMPILER" "$SHARED"
        done
    done

    printf '\n=== EXPORTED PUBLIC SYMBOLS ===\n'
    nm -D --defined-only build/gcc-ON/libromm.so

    printf '\n=== SHARED LIBRARY DEPENDENCIES ===\n'
    ldd build/gcc-ON/libromm.so

    printf '\n=== GIT VALIDATION ===\n'
    git diff --check
    git diff --cached --check
    git status --short

    printf '\n=== NATIVE VALIDATION PASSED ===\n'
}

validate 2>&1 | tee "$HOME/romm-native-validation-report.txt"
