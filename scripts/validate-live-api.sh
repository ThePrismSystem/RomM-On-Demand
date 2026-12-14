#!/usr/bin/env bash

set -euo pipefail
umask 077

cd "$(dirname "$(realpath "$0")")/.."

BUILD="build/live-api"

cmake \
    -S . \
    -B "$BUILD" \
    -G Ninja \
    -DCMAKE_BUILD_TYPE=Debug \
    -DBUILD_SHARED_LIBS=ON \
    -DBUILD_TESTING=OFF \
    -DROMM_BUILD_TOOLS=ON

cmake --build "$BUILD" --parallel 6

read -r -p "RomM server address: " SERVER
read -r -p "RomM username: " USERNAME
read -r -s -p "RomM password: " PASSWORD
printf '\n'

trap 'unset SERVER USERNAME PASSWORD' EXIT

printf '%s\n' "$SERVER" "$USERNAME" "$PASSWORD" |
    "$BUILD/romm_live_api" 2>&1 |
    tee "$HOME/romm-native-live-api-report.txt"
