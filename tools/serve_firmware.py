#!/usr/bin/env python3
"""Serve only a known health response and one immutable firmware image."""
import argparse
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path


def make_handler(firmware: bytes):
    class Handler(BaseHTTPRequestHandler):
        def do_GET(self):
            if self.path == "/health":
                body, content_type, status = b"factory-ok", "text/plain", 200
            elif self.path == "/firmware.bin":
                body, content_type, status = firmware, "application/octet-stream", 200
            else:
                body, content_type, status = b"Not found", "text/plain", 404
            self.send_response(status)
            self.send_header("Content-Type", content_type)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(body)

    return Handler


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("firmware", type=Path)
    parser.add_argument("--bind", default="0.0.0.0")
    parser.add_argument("--port", type=int, default=8000)
    args = parser.parse_args()
    firmware = args.firmware.read_bytes()
    if not firmware or firmware[0] != 0xE9:
        parser.error("expected an ESP application firmware.bin (not a ZIP or merged flash image)")
    print(f"SHA256: {hashlib.sha256(firmware).hexdigest()}", flush=True)
    print(f"Bytes: {len(firmware)}", flush=True)
    server = ThreadingHTTPServer((args.bind, args.port), make_handler(firmware))
    print(f"Serving /health and /firmware.bin on {args.bind}:{server.server_port}", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()


if __name__ == "__main__":
    main()
