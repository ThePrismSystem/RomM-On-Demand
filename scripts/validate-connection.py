#!/usr/bin/env python3

"""Test native connection management using synthetic credentials."""

import subprocess
import sys
import tempfile
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]

executable = Path(sys.argv[1]).resolve(strict=True)

fixture = ROOT / "tests/fixtures/mock_romm.py"

server = subprocess.Popen(
    [sys.executable, str(fixture)],
    stdout=subprocess.PIPE,
    text=True,
)

try:
    port = int(server.stdout.readline().strip())

    address = f"127.0.0.1:{port}"

    with tempfile.TemporaryDirectory(
        prefix="romm-connection-test-"
    ) as temporary:

        subprocess.run(
            [
                str(executable),
                address,
                str(Path(temporary) / "security"),
            ],
            check=True,
            timeout=90,
        )

    if Path(temporary).exists():
        raise RuntimeError("Temporary directory was not removed")

    print("PASS: Temporary vault removed")

finally:
    server.terminate()

    try:
        server.wait(timeout=5)
    except subprocess.TimeoutExpired:
        server.kill()
        server.wait()

print("PASS: Mock server stopped")
