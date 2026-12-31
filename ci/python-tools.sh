#!/usr/bin/env bash
# ci/python-tools.sh <directory>: installs the pinned Python tools of ci/requirements.txt into a
# virtual environment in <directory> and prints its bin directory.
set -euo pipefail
venv=${1:?Usage: ci/python-tools.sh <directory>}
python3 -m venv "$venv"
"$venv/bin/pip" install --quiet --require-hashes -r "$(dirname "$0")/requirements.txt"
echo "$venv/bin"
