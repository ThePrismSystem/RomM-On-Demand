#!/usr/bin/env bash
# ci/install-linux-deps.sh: the Ubuntu 24.04 packages that the Linux CI builds need.
set -euo pipefail
sudo apt-get update
sudo DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
    ninja-build clang clang-tidy-18 \
    libcurl4-openssl-dev libsqlite3-dev libssl-dev nlohmann-json3-dev libgtest-dev
