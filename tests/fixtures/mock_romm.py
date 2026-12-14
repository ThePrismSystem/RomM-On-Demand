#!/usr/bin/env python3

"""Local RomM API fixture using synthetic credentials."""

import base64
import hmac
import json
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlsplit


USERNAME = "synthetic-user"
PASSWORD = "synthetic-password"

AUTHORIZATION = "Basic " + base64.b64encode(
    f"{USERNAME}:{PASSWORD}".encode()
).decode()


class Handler(BaseHTTPRequestHandler):

    def log_message(self, format, *args):
        pass

    def respond(self, status, payload, headers=None):
        body = json.dumps(payload).encode("utf-8")

        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))

        for key, value in (headers or {}).items():
            self.send_header(key, value)

        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        path = urlsplit(self.path).path

        if path not in (
            "/api/platforms",
            "/api/roms",
        ):
            self.respond(404, {"detail": "Not found"})
            return

        authorization = self.headers.get(
            "Authorization", ""
        )

        if not hmac.compare_digest(
            authorization, AUTHORIZATION
        ):
            self.respond(
                401,
                {"detail": "Unauthorized"},
                {"WWW-Authenticate": 'Basic realm="RomM"'},
            )
            return

        if path == "/api/platforms":
            self.respond(200, [])
        else:
            self.respond(
                200,
                {"items": [], "total": 0},
            )


def main():
    with ThreadingHTTPServer(
        ("127.0.0.1", 0), Handler
    ) as server:
        print(server.server_address[1], flush=True)
        server.serve_forever()


if __name__ == "__main__":
    main()
