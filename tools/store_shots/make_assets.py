# SPDX-License-Identifier: Apache-2.0
"""Turn simulator captures into store images: screenshots, cover and icon.

The captures are 480x480 PNGs of the simulator canvas (run the simulator with
NC_SIM_SOURCE pointing at the scenes from make_sources.py) and, optionally,
phone-sized screenshots of the web gallery page.

Usage: python make_assets.py <capture-dir> <out-dir> <font-regular.ttf> <font-bold.ttf>
"""
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

SCREEN = 480
CORNER_R = 60          # Physical panel corner radius (native pixels).
SUPERSAMPLE = 4

# capture name -> published name
SHOTS = {
    "live_1bit_blue": "1bit_cyanotype",
    "live_1bit": "1bit_ink",
    "live_halftone": "halftone_ink",
    "live_halftone_amber": "halftone_amber",
    "live_cells_green": "cells_moss",
    "live_cells": "cells_ink",
    "live_topo_bands": "topo_bands_sepia",
    "live_topo_pink": "topo_lines_riso",
    "live_ascii": "ascii_ink",
    "settings_1bit_blue": "settings_1bit",
    "settings_halftone_amber": "settings_halftone",
    "settings_cells_green": "settings_cells",
    "settings_topo_bands": "settings_topo",
    "settings_ascii_mono": "settings_ascii",
    "gallery_grid": "gallery",
    "viewer": "viewer",
    "share_ready": "share",
}
WEB = {"web_grid": "web_gallery", "web_photo": "web_photo"}


def rounded_mask(w: int, h: int, radius: int) -> Image.Image:
    big = Image.new("L", (w * SUPERSAMPLE, h * SUPERSAMPLE), 0)
    ImageDraw.Draw(big).rounded_rectangle(
        (0, 0, w * SUPERSAMPLE - 1, h * SUPERSAMPLE - 1), radius * SUPERSAMPLE, fill=255)
    return big.resize((w, h), Image.LANCZOS)


def screenshot(path: Path) -> Image.Image:
    img = Image.open(path).convert("RGBA")
    img.putalpha(rounded_mask(SCREEN, SCREEN, CORNER_R))
    return img


def device(shot: Image.Image, scale: float) -> Image.Image:
    """The screen on a dark device face with a soft shadow."""
    pad = 36
    size = int(SCREEN * scale)
    body = size + 2 * pad
    canvas = Image.new("RGBA", (body + 80, body + 80), (0, 0, 0, 0))
    shadow = Image.new("RGBA", canvas.size, (0, 0, 0, 0))
    ImageDraw.Draw(shadow).rounded_rectangle(
        (40, 52, 40 + body, 52 + body), int((CORNER_R + pad) * scale), fill=(0, 0, 0, 170))
    canvas.alpha_composite(shadow.filter(ImageFilter.GaussianBlur(22)))
    ImageDraw.Draw(canvas).rounded_rectangle(
        (40, 40, 40 + body, 40 + body), int((CORNER_R * scale) + pad),
        fill=(30, 32, 36, 255), outline=(62, 66, 72, 255), width=3)
    canvas.alpha_composite(shot.resize((size, size), Image.LANCZOS), (40 + pad, 40 + pad))
    return canvas


def phone(page: Image.Image, height: int) -> Image.Image:
    """A browser screenshot in a simple phone frame."""
    w = int(page.width * height / page.height)
    inner = page.convert("RGBA").resize((w, height), Image.LANCZOS)
    inner.putalpha(rounded_mask(w, height, 28))
    pad = 12
    canvas = Image.new("RGBA", (w + 2 * pad + 60, height + 2 * pad + 60), (0, 0, 0, 0))
    shadow = Image.new("RGBA", canvas.size, (0, 0, 0, 0))
    ImageDraw.Draw(shadow).rounded_rectangle((30, 42, 30 + w + 2 * pad, 42 + height + 2 * pad), 40,
                                             fill=(0, 0, 0, 170))
    canvas.alpha_composite(shadow.filter(ImageFilter.GaussianBlur(18)))
    ImageDraw.Draw(canvas).rounded_rectangle((30, 30, 30 + w + 2 * pad, 30 + height + 2 * pad), 40,
                                             fill=(24, 25, 28, 255), outline=(70, 72, 78, 255), width=3)
    canvas.alpha_composite(inner, (30 + pad, 30 + pad))
    return canvas


def cover(shots: dict, web: dict, out: Path, regular: str, bold: str) -> None:
    w, h = 1920, 1080
    img = Image.new("RGBA", (w, h), (14, 14, 16, 255))
    glow = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    gd = ImageDraw.Draw(glow)
    gd.ellipse((900, 60, 1900, 1060), fill=(40, 90, 170, 70))
    gd.ellipse((-200, 380, 760, 1340), fill=(70, 120, 70, 50))
    img.alpha_composite(glow.filter(ImageFilter.GaussianBlur(160)))
    # Three filters fanned out, the phone with the web gallery in front.
    img.alpha_composite(device(shots["topo_bands_sepia"], 0.70), (1420, 40))
    img.alpha_composite(device(shots["halftone_ink"], 0.76), (1270, 470))
    img.alpha_composite(device(shots["1bit_cyanotype"], 0.92), (850, 170))
    if "web_gallery" in web:
        img.alpha_composite(phone(web["web_gallery"], 520), (1540, 490))

    d = ImageDraw.Draw(img)
    d.text((120, 300), "Nature Cam", font=ImageFont.truetype(bold, 124), fill=(244, 241, 230))
    d.text((124, 470), "A camera that develops every photo", font=ImageFont.truetype(regular, 42),
           fill=(200, 204, 210))
    d.text((124, 524), "through a graphic filter", font=ImageFont.truetype(regular, 42), fill=(200, 204, 210))
    small = ImageFont.truetype(regular, 30)
    d.text((124, 624), "1-BIT · HALFTONE · CELLS · TOPO · ASCII", font=small, fill=(150, 156, 164))
    d.text((124, 668), "7 palettes · on-device gallery", font=small, fill=(150, 156, 164))
    d.text((124, 712), "Wi-Fi sharing to any browser", font=small, fill=(150, 156, 164))
    d.text((124, 820), "for ESP-Mosaico", font=ImageFont.truetype(bold, 34), fill=(120, 170, 230))
    img.convert("RGB").save(out, quality=92)


def icon(out: Path) -> None:
    """64x64 RGBA: a lens on a dark tile, its glass a 1-bit Bayer gradient."""
    s = 256
    tile = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    d = ImageDraw.Draw(tile)
    d.rounded_rectangle((0, 0, s - 1, s - 1), 56, fill=(22, 22, 24, 255))
    bayer = np.array([[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]]) / 16.0
    yy, xx = np.mgrid[0:s, 0:s]
    t = np.clip((xx + yy) / (2 * s) * 1.3 - 0.15, 0, 1)
    cell = 8
    dots = t > bayer[(yy // cell) % 4, (xx // cell) % 4]
    glass = np.where(dots[..., None], np.array([232, 240, 244, 255]), np.array([18, 54, 104, 255]))
    glass_img = Image.fromarray(glass.astype(np.uint8), "RGBA")
    mask = Image.new("L", (s, s), 0)
    ImageDraw.Draw(mask).ellipse((58, 58, s - 58, s - 58), fill=255)
    tile.paste(glass_img, (0, 0), mask)
    d.ellipse((46, 46, s - 46, s - 46), outline=(242, 238, 228, 255), width=14)
    d.ellipse((176, 30, 206, 60), fill=(242, 238, 228, 255))
    tile.resize((64, 64), Image.LANCZOS).save(out)


def main() -> None:
    cap_dir, out_dir = Path(sys.argv[1]), Path(sys.argv[2])
    regular, bold = sys.argv[3], sys.argv[4]
    out_dir.mkdir(parents=True, exist_ok=True)
    shots = {}
    for src, name in SHOTS.items():
        shots[name] = screenshot(cap_dir / f"{src}.png")
        shots[name].save(out_dir / f"{name}.png")
    web = {}
    for src, name in WEB.items():
        path = next(cap_dir.glob(f"{src}.*"), None)
        if path:
            web[name] = Image.open(path).convert("RGB")
            web[name].save(out_dir / f"{name}.png")
    cover(shots, web, out_dir / "cover.jpg", regular, bold)
    icon(out_dir / "icon_64.png")
    for path in sorted(out_dir.iterdir()):
        print(path)


if __name__ == "__main__":
    main()
