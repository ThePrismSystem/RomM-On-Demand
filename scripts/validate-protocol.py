#!/usr/bin/env python3

import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

fixture = ROOT / "tests/fixtures/mock_romm.py"
executable = Path(sys.argv[1]).resolve(strict=True)

server = subprocess.Popen(
    [sys.executable, str(fixture)],
    stdout=subprocess.PIPE,
    text=True,
)


def probe(address):
    result = subprocess.run(
        [str(executable)],
        input=address + "\n",
        capture_output=True,
        text=True,
        timeout=15,
        check=True,
    )

    return result.stdout.splitlines()


def verify(actual, expected, description):
    if actual != expected:
        raise RuntimeError(
            f"FAIL: {description}: {actual!r}"
        )

    print(f"PASS: {description}")


try:
    port = int(server.stdout.readline().strip())

    bare = f"127.0.0.1:{port}"
    http = f"http://{bare}"
    https = f"https://{bare}"

    verify(
        probe(bare),
        ["HTTP_APPROVAL_REQUIRED", http],
        "Bare address detects HTTP-only server",
    )

    verify(
        probe(http),
        ["HTTP_APPROVAL_REQUIRED", http],
        "Explicit HTTP address detects HTTP-only server",
    )

    verify(
        probe(https),
        ["UNAVAILABLE", https],
        "Explicit HTTPS address does not downgrade",
    )

finally:
    server.terminate()

    try:
        server.wait(timeout=5)
    except subprocess.TimeoutExpired:
        server.kill()
        server.wait()

print("PASS: Test server stopped")

verify(
    probe(bare),
    ["UNAVAILABLE", https],
    "Stopped server reported unavailable",
)

print("=== PROTOCOL DETECTION PASSED ===")
