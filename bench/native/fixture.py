#!/usr/bin/env python3
"""Deterministic fixture server for the native-engine RAM/compat workload (stdlib only).

  python3 bench/native/fixture.py [PORT]      (default 8680, 127.0.0.1)

Serves bench/native/www and a few dynamic endpoints:
  GET  /api/data        JSON {"items": [...]}            (fetch)
  GET  /api/xhr         text "xhr-ok"                     (XMLHttpRequest)
  POST /api/echo        echoes the body as JSON           (fetch POST / form submit)
  GET  /api/slow?ms=N   answers after N ms
  GET  /ws              WebSocket echo (text frames, prefixes "echo:")
Every HTML response sets cookie srv=1 (Path=/).
"""
import base64, hashlib, json, os, socket, struct, sys, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse, parse_qs

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "www")
TYPES = {".html": "text/html; charset=utf-8", ".js": "text/javascript", ".css": "text/css",
         ".json": "application/json", ".txt": "text/plain"}


class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def send(self, code, body, ctype="text/plain", extra=None):
        if isinstance(body, str):
            body = body.encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        for k, v in (extra or {}).items():
            self.send_header(k, v)
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    def do_GET(self):
        u = urlparse(self.path)
        if u.path == "/ws" and self.headers.get("Upgrade", "").lower() == "websocket":
            return self.websocket()
        if u.path == "/api/data":
            return self.send(200, json.dumps({"items": ["alpha", "beta", "gamma"], "n": 3}), "application/json")
        if u.path == "/api/xhr":
            return self.send(200, "xhr-ok")
        if u.path == "/api/slow":
            ms = int(parse_qs(u.query).get("ms", ["200"])[0])
            time.sleep(ms / 1000)
            return self.send(200, "slow-ok")
        p = os.path.normpath(os.path.join(ROOT, u.path.lstrip("/") or "index.html"))
        if os.path.isdir(p):
            p = os.path.join(p, "index.html")
        if not p.startswith(ROOT) or not os.path.isfile(p):
            return self.send(404, "not found")
        ext = os.path.splitext(p)[1]
        extra = {"Set-Cookie": "srv=1; Path=/"} if ext == ".html" else None
        with open(p, "rb") as f:
            self.send(200, f.read(), TYPES.get(ext, "application/octet-stream"), extra)

    do_HEAD = do_GET

    def do_POST(self):
        n = int(self.headers.get("Content-Length", "0") or 0)
        body = self.rfile.read(n).decode("utf-8", "replace")
        u = urlparse(self.path)
        if u.path in ("/api/echo", "/submit"):
            return self.send(200, json.dumps({"method": "POST", "body": body,
                                              "ctype": self.headers.get("Content-Type", ""),
                                              "cookie": self.headers.get("Cookie", "")}), "application/json")
        self.send(404, "not found")

    def websocket(self):
        key = self.headers["Sec-WebSocket-Key"]
        acc = base64.b64encode(hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
        self.send_response(101)
        self.send_header("Upgrade", "websocket")
        self.send_header("Connection", "Upgrade")
        self.send_header("Sec-WebSocket-Accept", acc)
        self.end_headers()
        self.wfile.flush()
        s = self.connection
        f = s.makefile("rb")

        def frame(op, data):
            h = bytes([0x80 | op])
            n = len(data)
            if n < 126:
                h += bytes([n])
            elif n < 65536:
                h += bytes([126]) + struct.pack(">H", n)
            else:
                h += bytes([127]) + struct.pack(">Q", n)
            s.sendall(h + data)

        frame(1, b"hello")
        try:
            while True:
                b = f.read(2)
                if len(b) < 2:
                    break
                op, ln = b[0] & 15, b[1] & 127
                if ln == 126:
                    ln = struct.unpack(">H", f.read(2))[0]
                elif ln == 127:
                    ln = struct.unpack(">Q", f.read(8))[0]
                mask = f.read(4) if b[1] & 128 else b"\0\0\0\0"
                data = bytes(c ^ mask[i % 4] for i, c in enumerate(f.read(ln)))
                if op == 8:
                    frame(8, data[:2])
                    break
                if op == 9:
                    frame(10, data)
                elif op == 1:
                    frame(1, b"echo:" + data)
        except OSError:
            pass
        self.close_connection = True


if __name__ == "__main__":
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 8680
    srv = ThreadingHTTPServer(("127.0.0.1", port), H)
    srv.daemon_threads = True
    print(f"fixture on http://127.0.0.1:{port}/", flush=True)
    srv.serve_forever()
