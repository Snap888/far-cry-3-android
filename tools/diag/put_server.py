#!/usr/bin/env python3
"""Tiny LAN receiver for device captures: PUT /<name> stores the body in the given directory.
usage: put_server.py <dir> [port]"""
import http.server, os, sys
D = sys.argv[1]; P = int(sys.argv[2]) if len(sys.argv) > 2 else 8001
class H(http.server.BaseHTTPRequestHandler):
    def do_PUT(self):
        name = os.path.basename(self.path) or "upload.bin"
        n = int(self.headers.get("Content-Length", 0))
        with open(os.path.join(D, name), "wb") as f:
            while n > 0:
                b = self.rfile.read(min(n, 1 << 20)); f.write(b); n -= len(b)
        self.send_response(201); self.end_headers()
http.server.HTTPServer(("", P), H).serve_forever()
