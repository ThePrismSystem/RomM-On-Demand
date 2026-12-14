#!/usr/bin/env python3

"""Validate protocol detection and credential isolation."""

import importlib.util
import ssl
import subprocess
import sys
import tempfile
import threading

from contextlib import contextmanager
from pathlib import Path
from http.server import ThreadingHTTPServer


ROOT = Path(__file__).resolve().parents[1]

spec = importlib.util.spec_from_file_location(
    "mock_romm",
    ROOT / "tests/fixtures/mock_romm.py",
)

mock = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mock)

EXECUTABLE = Path(sys.argv[1]).resolve(strict=True)


def verify(condition, description):
    if not condition:
        raise RuntimeError(f"FAIL: {description}")

    print(f"PASS: {description}")


def probe(address):
    result = subprocess.run(
        [str(EXECUTABLE)],
        input=address + "\n",
        capture_output=True,
        text=True,
        timeout=15,
        check=True,
    )

    return result.stdout.splitlines()


class RecordingHandler(mock.Handler):

    def do_GET(self):
        self.server.requests.append({
            "path": self.path,
            "authorization": self.headers.get(
                "Authorization"
            ),
        })

        super().do_GET()


class UnavailableHandler(RecordingHandler):

    def do_GET(self):
        self.server.requests.append({
            "path": self.path,
            "authorization": self.headers.get(
                "Authorization"
            ),
        })

        self.respond(
            503,
            {"detail": "Service unavailable"},
        )


class TestHTTPServer(ThreadingHTTPServer):

    def handle_error(self, request, client_address):
        if isinstance(sys.exc_info()[1], ConnectionResetError):
            return

        super().handle_error(request, client_address)


@contextmanager
def running_server(handler, tls=None):
    server = TestHTTPServer(
        ("127.0.0.1", 0),
        handler,
    )

    server.requests = []

    if tls is not None:
        server.socket = tls.wrap_socket(
            server.socket,
            server_side=True,
        )

    worker = threading.Thread(
        target=server.serve_forever,
        daemon=True,
    )

    worker.start()

    try:
        yield server
    finally:
        server.shutdown()
        server.server_close()
        worker.join(timeout=5)


with running_server(RecordingHandler) as server:

    address = (
        f"127.0.0.1:{server.server_address[1]}"
    )

    verify(
        probe(address) == [
            "HTTP_APPROVAL_REQUIRED",
            f"http://{address}",
        ],
        "HTTP-only endpoint requires approval",
    )

    verify(
        len(server.requests) > 0,
        "HTTP probe reached mock server",
    )

    verify(
        all(
            request["authorization"] is None
            for request in server.requests
        ),
        "Protocol detection sends no credentials",
    )

    server.requests.clear()

    verify(
        probe(f"https://{address}") == [
            "UNAVAILABLE",
            f"https://{address}",
        ],
        "Explicit HTTPS prevents HTTP fallback",
    )

    verify(
        not server.requests,
        "Explicit HTTPS sent no plaintext API request",
    )


with tempfile.TemporaryDirectory(
    prefix="romm-tls-test-"
) as temporary:

    directory = Path(temporary)

    certificate = directory / "certificate.pem"
    key = directory / "key.pem"

    subprocess.run(
        [
            "openssl", "req",
            "-x509",
            "-newkey", "rsa:2048",
            "-nodes",
            "-days", "1",
            "-subj", "/CN=localhost",
            "-addext",
            "subjectAltName=DNS:localhost,IP:127.0.0.1",
            "-keyout", str(key),
            "-out", str(certificate),
        ],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        check=True,
    )

    tls = ssl.SSLContext(
        ssl.PROTOCOL_TLS_SERVER
    )

    tls.load_cert_chain(
        str(certificate),
        str(key),
    )

    with running_server(
        RecordingHandler, tls
    ) as server:

        address = (
            f"127.0.0.1:{server.server_address[1]}"
        )

        verify(
            probe(address) == [
                "CERTIFICATE_FAILURE",
                f"https://{address}",
            ],
            "Untrusted HTTPS certificate rejected",
        )

        verify(
            probe(f"http://{address}") == [
                "CERTIFICATE_FAILURE",
                f"https://{address}",
            ],
            "Explicit HTTP cannot bypass certificate failure",
        )

        verify(
            probe(f"https://{address}") == [
                "CERTIFICATE_FAILURE",
                f"https://{address}",
            ],
            "Explicit HTTPS rejects untrusted certificate",
        )

        verify(
            not server.requests,
            "Certificate failure prevents API requests",
        )


verify(
    not directory.exists(),
    "Temporary TLS certificate and key removed",
)


with running_server(
    UnavailableHandler
) as server:

    address = (
        f"127.0.0.1:{server.server_address[1]}"
    )

    verify(
        probe(address) == [
            "UNAVAILABLE",
            f"https://{address}",
        ],
        "Unavailable HTTP API is not approved",
    )


print("=== PROTOCOL SECURITY VALIDATION PASSED ===")
