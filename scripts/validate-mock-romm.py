#!/usr/bin/env python3

import base64
import json
import subprocess
import sys
from pathlib import Path
from urllib.error import HTTPError
from urllib.request import Request, urlopen


ROOT = Path(__file__).resolve().parents[1]

fixture = ROOT / "tests/fixtures/mock_romm.py"

server = subprocess.Popen(
    [sys.executable, str(fixture)],
    stdout=subprocess.PIPE,
    text=True,
)

try:
    port = int(server.stdout.readline().strip())
    address = f"http://127.0.0.1:{port}"

    def request(path, credentials=None):
        headers = {}

        if credentials is not None:
            headers["Authorization"] = (
                "Basic " + base64.b64encode(
                    credentials.encode()
                ).decode()
            )

        try:
            with urlopen(
                Request(address + path, headers=headers),
                timeout=5,
            ) as response:
                return response.status, json.load(response)
        except HTTPError as error:
            return error.code, json.load(error)

    checks = [
        (
            request("/api/platforms")[0] == 401,
            "Unauthenticated API request rejected",
        ),
        (
            request(
                "/api/platforms",
                "synthetic-user:incorrect",
            )[0] == 401,
            "Incorrect credentials rejected",
        ),
        (
            request(
                "/api/platforms",
                "synthetic-user:synthetic-password",
            ) == (200, []),
            "Valid credentials accepted",
        ),
        (
            request(
                "/api/roms",
                "synthetic-user:synthetic-password",
            ) == (200, {"items": [], "total": 0}),
            "Catalog endpoint available",
        ),
        (
            request("/invalid")[0] == 404,
            "Unknown endpoint rejected",
        ),
    ]

    for passed, description in checks:
        if not passed:
            raise RuntimeError(f"FAIL: {description}")

        print(f"PASS: {description}")

finally:
    server.terminate()

    try:
        server.wait(timeout=5)
    except subprocess.TimeoutExpired:
        server.kill()
        server.wait()

print("PASS: Test server stopped")
print("=== MOCK ROMM VALIDATION PASSED ===")
