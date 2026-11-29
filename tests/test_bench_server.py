"""Host-side protocol checks; these do not claim ESP32 hardware validation."""
import importlib.util
from io import BytesIO
from pathlib import Path
import unittest

spec = importlib.util.spec_from_file_location(
    "bench", Path(__file__).resolve().parents[1] / "tools" / "serve_firmware.py")
bench = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bench)


class BenchProtocolTest(unittest.TestCase):
    image = b"\xe9" + bytes(range(256)) * 32

    def request(self, path):
        # Exercise BaseHTTPRequestHandler's real request parser and response
        # serialization without requiring a listening socket in the sandbox.
        class Socket:
            def __init__(self):
                self.sent = BytesIO()

            def makefile(self, *args):
                return BytesIO(f"GET {path} HTTP/1.0\r\nHost: bench\r\n\r\n".encode())

            def sendall(self, data):
                self.sent.write(data)

        sock = Socket()
        bench.make_handler(self.image)(sock, ("127.0.0.1", 1234), None)
        headers, body = sock.sent.getvalue().split(b"\r\n\r\n", 1)
        return headers, body

    def test_exact_health_body_and_length(self):
        headers, body = self.request("/health")
        self.assertIn(b"200 OK", headers)
        self.assertEqual(body, b"factory-ok")
        self.assertIn(b"Content-Length: 10\r\n", headers + b"\r\n")

    def test_exact_firmware_body_and_length(self):
        headers, body = self.request("/firmware.bin")
        self.assertEqual(body, self.image)
        self.assertIn(f"Content-Length: {len(self.image)}\r\n".encode(), headers + b"\r\n")

    def test_arbitrary_files_are_not_served(self):
        for route in ("/", "/include/factory_local.h", "/../platformio.ini"):
            headers, body = self.request(route)
            self.assertIn(b"404 Not Found", headers)
            self.assertEqual(body, b"Not found")


if __name__ == "__main__":
    unittest.main()
