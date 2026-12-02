"""Serve the real web gallery page with a mock photo API for screenshots."""
import io
import json
import struct
import sys
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path

from PIL import Image

INDEX = Path(sys.argv[1])
WEB = Path(sys.argv[2])
ORDER = [("heron", "1-BIT", "Cyanotype"), ("mountains", "HALFTONE", "Ink"), ("coneflower", "CELLS", "Moss"),
         ("heron", "TOPO", "Riso"), ("mountains", "ASCII", "Ink"), ("coneflower", "1-BIT", "Ink"),
         ("mountains", "CELLS", "Ink"), ("heron", "HALFTONE", "Ink"), ("coneflower", "TOPO", "Ink"),
         ("heron", "ASCII", "Ink"), ("mountains", "1-BIT", "Ink"), ("coneflower", "HALFTONE", "Ink")]
TINT = {"Cyanotype": ((16, 48, 102), (244, 241, 230)), "Moss": ((40, 62, 40), (214, 226, 196)),
        "Riso": ((232, 64, 140), (252, 246, 238))}
PHOTOS = []
for i, (scene, filt, pal) in enumerate(ORDER):
    raw = (WEB / scene / f"{filt}_capture.rgb565").read_bytes()
    px = struct.unpack(f"<{480 * 480}H", raw)
    img = Image.new("RGB", (480, 480))
    img.putdata([(((p >> 11) & 31) << 3, ((p >> 5) & 63) << 2, (p & 31) << 3) for p in px])
    if pal in TINT:  # recolour the two-tone output as that palette would
        ink, paper = TINT[pal]
        g = img.convert("L")
        img = Image.merge("RGB", [g.point(lambda v, a=a, b=b: a + (b - a) * v // 255) for a, b in zip(ink, paper)])
    buf = io.BytesIO()
    img.save(buf, "PNG")
    thumb = io.BytesIO()
    img.resize((160, 160), Image.LANCZOS).save(thumb, "JPEG", quality=90)
    PHOTOS.append({"id": 40 - i, "name": f"IMG_{40 - i:04d}", "titled": False, "filter": filt, "palette": pal,
                   "size": len(buf.getvalue()), "format": "png", "_png": buf.getvalue(), "_thumb": thumb.getvalue()})
PHOTOS[0].update(name="Grey heron at dusk", titled=True)
PHOTOS[1].update(name="Morning ridge", titled=True)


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
            return self.send(json.dumps({"used": 2_310_000, "total": 8_280_000, "photos": pub}).encode(),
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
