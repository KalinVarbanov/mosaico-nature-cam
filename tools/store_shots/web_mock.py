"""Serve the real web gallery page with a mock photo API for screenshots.

Usage: python web_mock.py <app_share/www/index.html> <work>/manifest.json
"""
import io
import json
import sys
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path

from PIL import Image

INDEX = Path(sys.argv[1])
MANIFEST = json.loads(Path(sys.argv[2]).read_text(encoding="utf-8"))  # from render_set.py
PHOTOS = []
for i, look in enumerate(MANIFEST):
    png = Path(look["png"]).read_bytes()
    thumb = io.BytesIO()
    Image.open(io.BytesIO(png)).resize((160, 160), Image.LANCZOS).save(thumb, "JPEG", quality=90)
    pid = len(MANIFEST) - i
    title = look.get("title")
    PHOTOS.append({"id": pid, "name": title or f"IMG_{pid:04d}", "titled": bool(title),
                   "filter": look["filter"], "palette": look["palette"], "size": len(png), "format": "png",
                   "_png": png, "_thumb": thumb.getvalue()})


class H(BaseHTTPRequestHandler):
    def send(self, body, ctype):
        self.send_response(200)
        self.send_header("Content-Type", ctype)
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        if self.path == "/":
            return self.send(INDEX.read_bytes(), "text/html; charset=utf-8")
        if self.path.startswith("/api/photos"):
            pub = [{k: v for k, v in p.items() if not k.startswith("_")} for p in PHOTOS]
            return self.send(json.dumps({"used": sum(p["size"] for p in PHOTOS), "total": 8_280_000, "photos": pub}).encode(),
                             "application/json")
        for prefix, key, ctype in (("/thumb/", "_thumb", "image/jpeg"), ("/photo/", "_png", "image/png")):
            if self.path.startswith(prefix):
                pid = int(self.path[len(prefix):].split("?")[0])
                p = next(p for p in PHOTOS if p["id"] == pid)
                return self.send(p[key], ctype)
        self.send_response(404)
        self.end_headers()

    def log_message(self, *a):
        pass


HTTPServer(("127.0.0.1", 3298), H).serve_forever()
