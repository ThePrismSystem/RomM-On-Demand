#!/usr/bin/env bash
set -euo pipefail

cd "$(git rev-parse --show-toplevel)"

sqlite="$(realpath "${1:?Specify SQLite amalgamation directory}")"
upstream="$(realpath "${2:?Specify pristine nx-vfs.c}")"
toolchain="$(realpath "${3:?Specify Switch CMake toolchain}")"
build="$(realpath -m "${4:?Specify dependency build directory}")"

shift 4

recipe="$PWD/platform/switch/sqlite"

test -f "$sqlite/sqlite3.c"
test -f "$sqlite/sqlite3.h"
test -f "$toolchain"

expected="$(awk '$2=="upstream" {print $1}' "$recipe/source.sha256")"
actual="$(sha256sum "$upstream" | cut -d' ' -f1)"

test "$expected" = "$actual"

mkdir -p "$build/source"

cp "$upstream" "$build/source/nx-vfs.c"

patch --batch --forward \
    "$build/source/nx-vfs.c" \
    "$recipe/nx-vfs-compatibility.patch"

expected="$(awk '$2=="patched" {print $1}' "$recipe/source.sha256")"
actual="$(sha256sum "$build/source/nx-vfs.c" | cut -d' ' -f1)"

test "$expected" = "$actual"

cmake -S "$recipe" -B "$build" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$toolchain" \
    -DCMAKE_BUILD_TYPE=Release \
    -DSQLITE_SOURCE="$sqlite" \
    -DNX_VFS_SOURCE="$build/source/nx-vfs.c" \
    "$@"

cmake --build "$build" \
    --parallel "${ROMM_BUILD_JOBS:-2}"

test -s "$build/libsqlite3.a"
