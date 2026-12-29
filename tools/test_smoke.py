#!/usr/bin/env python3
"""smoke.py 的测试：用进程内假站点覆盖通过与各类失败。"""

import json
import threading
import unittest
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import smoke as subject


class Site(BaseHTTPRequestHandler):
    results = True
    link_status = 200

    def do_GET(self):
        port = self.server.server_address[1]
        if self.path == "/":
            self.reply(200, "text/html", b"<p>")
        elif self.path == "/api/info":
            self.reply(200, "application/json", b'{"snapshot_version":"7"}')
        elif self.path.startswith("/api/search"):
            hits = [{"url": f"http://127.0.0.1:{port}/docs/a.txt"}] if self.results else []
            self.reply(200, "application/json", json.dumps({"results": hits}).encode())
        else:
            self.reply(self.link_status, "text/plain", b"x")

    def reply(self, status, content_type, body):
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        pass


class SmokeTest(unittest.TestCase):
    def setUp(self):
        Site.results, Site.link_status = True, 200
        self.server = ThreadingHTTPServer(("127.0.0.1", 0), Site)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.url = f"http://127.0.0.1:{self.server.server_address[1]}"

    def tearDown(self):
        self.server.shutdown()
        self.server.server_close()

    def test_passes(self):
        self.assertEqual(len(subject.check(self.url, "x", expect_version="7")), 4)
        self.assertEqual(len(subject.check(self.url, "x", api_only=True)), 2)

    def test_failures(self):
        with self.assertRaises(RuntimeError):
            subject.check(self.url, "x", expect_version="8")
        Site.link_status = 404
        with self.assertRaises(RuntimeError):
            subject.check(self.url, "x")
        Site.results = False
        with self.assertRaises(RuntimeError):
            subject.check(self.url, "x", api_only=True)


if __name__ == "__main__":
    unittest.main()
