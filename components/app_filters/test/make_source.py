# SPDX-License-Identifier: Apache-2.0
"""Create a 480x480 RGB565 test scene and convert filter outputs to a PNG sheet.

usage: make_source.py source <out.rgb565> [photo.jpg]
       make_source.py sheet <dir> <out.png>
"""
import math
import random
import struct
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

N = 480


def scene() -> Image.Image:
    img = Image.new("RGB", (N, N))
    d = ImageDraw.Draw(img)
    for y in range(N):
        t = min(1.0, y / (N * 0.6))
        d.line([(0, y), (N, y)], fill=tuple(int(a + (b - a) * t) for a, b in zip((143, 187, 224), (241, 226, 196))))
    d.ellipse([310, 40, 430, 160], fill=(255, 248, 224))
    d.polygon([(0, 300), (120, 250), (260, 300), (480, 250), (480, 480), (0, 480)], fill=(107, 138, 90))
    d.polygon([(0, 380), (160, 340), (300, 400), (480, 350), (480, 480), (0, 480)], fill=(61, 90, 53))
    for r in range(92, 0, -1):  # shaded sphere
        t = r / 92
        col = tuple(int(255 * (1 - t) + c * t) for c in (60, 34, 22))
        off = int((1 - t) * 30)
        d.ellipse([170 - r - off, 260 - r - off, 170 + r - off, 260 + r - off], fill=col)
    rnd = random.Random(3)
    for _ in range(46):
        a = -math.pi / 2 + (rnd.random() - 0.5) * 1.9
        ln = 60 + rnd.random() * 150
        x, y = 360 + math.cos(a) * ln, 470 + math.sin(a) * ln
        g = int(40 + rnd.random() * 100)
        d.ellipse([x - 10, y - 24, x + 10, y + 24], fill=(g // 2, g, g // 3))
    try:
        font = ImageFont.truetype("arialbd.ttf", 54)
    except OSError:
        font = ImageFont.load_default()
    d.text((240, 450), "MOSAICO", fill=(27, 27, 27), font=font, anchor="ms")
    return img


def to565(img: Image.Image) -> bytes:
    out = bytearray()
    for r, g, b in img.getdata():
        out += struct.pack("<H", ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3))
    return bytes(out)


def from565(data: bytes) -> Image.Image:
    px = struct.unpack(f"<{N * N}H", data)
    img = Image.new("RGB", (N, N))
    img.putdata([(((p >> 11) & 31) << 3, ((p >> 5) & 63) << 2, (p & 31) << 3) for p in px])
    return img


def main() -> None:
    if sys.argv[1] == "source":
        img = scene()
        if len(sys.argv) > 3:
            src = Image.open(sys.argv[3]).convert("RGB")
            side = min(src.size)
            img = src.crop(((src.width - side) // 2, (src.height - side) // 2,
                            (src.width + side) // 2, (src.height + side) // 2)).resize((N, N))
        Path(sys.argv[2]).write_bytes(to565(img))
        img.save(Path(sys.argv[2]).with_suffix(".png"))
    else:
        files = sorted(Path(sys.argv[2]).glob("*_capture.rgb565"))
        cols = 4
        rows = (len(files) + cols - 1) // cols
        sheet = Image.new("RGB", (cols * 240, rows * 240), (0, 0, 0))
        for i, f in enumerate(files):
            sheet.paste(from565(f.read_bytes()).resize((240, 240)), ((i % cols) * 240, (i // cols) * 240))
        sheet.save(sys.argv[3])


if __name__ == "__main__":
    main()
