# SPDX-License-Identifier: Apache-2.0
"""Compose the store images (1920x1080) and the icon.

Inputs:
  <set-dir>      output of render_set.py (src/, looks/, manifest.json)
  <capture-dir>  480x480 simulator canvas captures: live_1bit, live_1bit_amber,
                 settings_1bit, gallery, share (.png) and web_grid.* (a
                 phone-sized screenshot of the web gallery)
Fonts: the 1.0 images used Segoe UI (segoeui.ttf, segoeuib.ttf, segoeuil.ttf).

Usage: python make_assets.py <set-dir> <capture-dir> <out-dir> <regular.ttf> <bold.ttf> <light.ttf>
"""
import json
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

W, H = 1920, 1080
SCREEN = 480
CORNER_R = 60          # Physical panel corner radius (native pixels).
SS = 4                 # Supersampling for masks.
BG = (13, 14, 17)
TEXT = (244, 241, 232)
DIM = (168, 172, 180)
FAINT = (112, 117, 126)
PALETTES = [("Ink", (22, 22, 24), (242, 238, 228)), ("Mono", (0, 0, 0), (255, 255, 255)),
            ("Cyanotype", (18, 54, 104), (232, 240, 244)), ("Riso", (255, 72, 150), (250, 246, 234)),
            ("Moss", (34, 64, 44), (222, 228, 196)), ("Sepia", (64, 38, 22), (236, 220, 190)),
            ("Amber", (24, 14, 4), (255, 170, 30))]


class Fonts:
    def __init__(self, regular, bold, light):
        self.paths = {"r": regular, "b": bold, "l": light}

    def __call__(self, kind, size):
        return ImageFont.truetype(self.paths[kind], size)


def rounded_mask(w, h, r):
    big = Image.new("L", (w * SS, h * SS), 0)
    ImageDraw.Draw(big).rounded_rectangle((0, 0, w * SS - 1, h * SS - 1), r * SS, fill=255)
    return big.resize((w, h), Image.LANCZOS)


def tile(img, size, radius=None, sharp=False):
    """A square image scaled to size with the panel's rounded corners."""
    out = img.convert("RGBA").resize((size, size), Image.NEAREST if sharp else Image.LANCZOS)
    out.putalpha(rounded_mask(size, size, radius if radius is not None else CORNER_R * size // SCREEN))
    return out


def background(glows=()):
    img = Image.new("RGBA", (W, H), BG + (255,))
    layer = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    for box, colour in glows:
        d.ellipse(box, fill=colour)
    img.alpha_composite(layer.filter(ImageFilter.GaussianBlur(170)))
    return img


def shadow_paste(canvas, img, xy, blur=26, offset=18, alpha=150):
    sh = Image.new("RGBA", (img.width + 4 * blur, img.height + 4 * blur), (0, 0, 0, 0))
    a = img.getchannel("A").point(lambda v: v * alpha // 255)
    sh.paste((0, 0, 0, 255), (2 * blur, 2 * blur), a)
    canvas.alpha_composite(sh.filter(ImageFilter.GaussianBlur(blur)), (xy[0] - 2 * blur, xy[1] - 2 * blur + offset))
    canvas.alpha_composite(img, xy)


def device(screen_img, size):
    """The screen on a dark device face (bezel scales with size)."""
    pad = max(14, size * 36 // SCREEN)
    body = size + 2 * pad
    r_screen = CORNER_R * size // SCREEN
    out = Image.new("RGBA", (body, body), (0, 0, 0, 0))
    face = Image.new("RGBA", (body * SS, body * SS), (0, 0, 0, 0))
    ImageDraw.Draw(face).rounded_rectangle((0, 0, body * SS - 1, body * SS - 1), (r_screen + pad) * SS,
                                           fill=(30, 32, 36, 255), outline=(66, 70, 77, 255), width=3 * SS)
    out.alpha_composite(face.resize((body, body), Image.LANCZOS))
    out.alpha_composite(tile(screen_img, size), (pad, pad))
    return out


def phone(page, height):
    w = page.width * height // page.height
    inner = page.convert("RGBA").resize((w, height), Image.LANCZOS)
    inner.putalpha(rounded_mask(w, height, 34))
    pad = 14
    out = Image.new("RGBA", (w + 2 * pad, height + 2 * pad), (0, 0, 0, 0))
    ImageDraw.Draw(out).rounded_rectangle((0, 0, w + 2 * pad - 1, height + 2 * pad - 1), 46,
                                          fill=(24, 25, 28, 255), outline=(72, 74, 80, 255), width=3)
    out.alpha_composite(inner, (pad, pad))
    return out


def chip(img, xy, text, font, fg=TEXT, bg=(255, 255, 255, 34), pad=(18, 8)):
    """A pill label; returns its width. The fill is blended through an overlay."""
    x, y = xy
    layer = Image.new("RGBA", img.size, (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    l, t, r, b = d.textbbox((0, 0), text, font=font)
    w = r - l + 2 * pad[0]
    d.rounded_rectangle((x, y, x + w, y + b - t + 2 * pad[1] + 6), 999, fill=bg)
    d.text((x + pad[0] - l, y + pad[1] - t + 3), text, font=font, fill=fg)
    img.alpha_composite(layer)
    return w


def centered(d, cx, y, text, font, fill):
    l, _, r, _ = d.textbbox((0, 0), text, font=font)
    d.text((cx - (r - l) // 2 - l, y), text, font=font, fill=fill)


# --- the six store images --------------------------------------------------

def cover(s, cap, f):
    img = background([((980, 40, 1980, 1040), (36, 84, 168, 90)), ((-260, 520, 640, 1400), (60, 110, 70, 55))])
    # The original photo as a print, tucked behind the device: photo in, graphic out.
    photo = s["src"]["moth"].convert("RGBA").resize((420, 420), Image.LANCZOS)
    card = Image.new("RGBA", (452, 512), (246, 243, 236, 255))
    card.alpha_composite(photo, (16, 16))
    ImageDraw.Draw(card).text((22, 452), "the photo", font=f("r", 26), fill=(110, 106, 98))
    card = card.rotate(8, resample=Image.BICUBIC, expand=True)
    shadow_paste(img, card, (850, 500), blur=22, offset=14, alpha=170)
    dev = device(cap["live_1bit"], 700)
    shadow_paste(img, dev, (1090, 120), blur=34, offset=26, alpha=190)
    d = ImageDraw.Draw(img)
    d.text((120, 250), "Nature Cam", font=f("b", 132), fill=TEXT)
    d.text((126, 432), "Every photo, developed", font=f("l", 50), fill=DIM)
    d.text((126, 494), "into graphic art, live.", font=f("l", 50), fill=DIM)
    x = 126
    for name in ("1-BIT", "HALFTONE", "CELLS", "TOPO", "ASCII"):
        x += chip(img, (x, 610), name, f("b", 24)) + 14
    d.text((126, 700), "7 palettes  ·  on-device gallery  ·  Wi-Fi sharing", font=f("r", 30), fill=FAINT)
    d.text((126, 860), "for ESP-Mosaico", font=f("b", 34), fill=(122, 172, 236))
    return img


def before_after(s, cap, f):
    img = background([((900, 0, 1900, 1000), (90, 90, 96, 60))])
    d = ImageDraw.Draw(img)
    d.text((120, 300), "Photo in.", font=f("b", 96), fill=TEXT)
    d.text((120, 410), "Art out.", font=f("b", 96), fill=TEXT)
    d.text((124, 560), "Point it at a leaf, a beetle or a", font=f("l", 38), fill=DIM)
    d.text((124, 614), "mushroom and watch it turn into", font=f("l", 38), fill=DIM)
    d.text((124, 668), "a print on the 480×480 screen.", font=f("l", 38), fill=DIM)
    side = 900
    x0, y0 = 900, 90
    photo = s["src"]["long"].resize((side, side), Image.LANCZOS).convert("RGBA")
    art = s["look"]("long", "1-BIT").resize((side, side), Image.NEAREST).convert("RGBA")
    split = Image.new("RGBA", (side, side))
    split.alpha_composite(art)
    split.alpha_composite(photo.crop((0, 0, side * 45 // 100, side)))
    split.putalpha(rounded_mask(side, side, 70))
    shadow_paste(img, split, (x0, y0), blur=30, offset=22, alpha=190)
    sx = x0 + side * 45 // 100
    d = ImageDraw.Draw(img)
    d.line((sx, y0, sx, y0 + side), fill=(255, 255, 255, 255), width=4)
    d.ellipse((sx - 26, y0 + side // 2 - 26, sx + 26, y0 + side // 2 + 26), fill=(255, 255, 255, 255))
    d.text((sx - 15, y0 + side // 2 - 22), "‹›", font=f("b", 30), fill=(30, 30, 30))
    chip(img, (x0 + 28, y0 + 28), "Camera", f("b", 24), bg=(0, 0, 0, 150))
    chip(img, (x0 + side - 196, y0 + 28), "1-BIT · Ink", f("b", 24), fg=(20, 20, 22), bg=(255, 255, 255, 220))
    return img


def five_filters(s, cap, f):
    img = background([((300, 500, 1600, 1500), (50, 70, 110, 60))])
    d = ImageDraw.Draw(img)
    centered(d, W // 2, 96, "Five filters. Swipe to switch.", f("b", 72), TEXT)
    centered(d, W // 2, 196, "Each one draws your photo in two colours, ink and paper.", f("l", 36), DIM)
    picks = [("moth", "1-BIT", "Atkinson dither"), ("shroom", "HALFTONE", "Rotated print screen"),
             ("long", "CELLS", "Voronoi cells"), ("heart", "TOPO", "Contour bands"),
             ("katy", "ASCII", "Text-mode glyphs")]
    size, gap = 340, 24
    x = (W - 5 * size - 4 * gap) // 2
    for i, (scene, filt, sub) in enumerate(picks):
        look = s["look_meta"](scene, filt)
        y = 370 + (40 if i % 2 else 0)
        shadow_paste(img, tile(s["look"](scene, filt), size, radius=40), (x, y), blur=22, offset=16)
        d = ImageDraw.Draw(img)
        centered(d, x + size // 2, y + size + 30, filt, f("b", 34), TEXT)
        centered(d, x + size // 2, y + size + 80, f"{sub} · {look['palette']}", f("r", 24), FAINT)
        x += size + gap
    return img


def palettes(s, cap, f):
    img = background([((400, 300, 1500, 1300), (120, 70, 90, 50))])
    d = ImageDraw.Draw(img)
    centered(d, W // 2, 96, "Seven palettes. One tap to invert.", f("b", 72), TEXT)
    centered(d, W // 2, 196, "Ink, Mono, Cyanotype, Riso, Moss, Sepia, Amber.", f("l", 36), DIM)
    size, step = 300, 236
    x0 = (W - (6 * step + size)) // 2
    for k in sorted(range(7), key=lambda k: abs(k - 3), reverse=True):
        y = 360 + abs(k - 3) * 26
        t = tile(s["pal"][k], size, radius=36).rotate((3 - k) * 2.2, resample=Image.BICUBIC, expand=True)
        shadow_paste(img, t, (x0 + k * step - (t.width - size) // 2, y), blur=20, offset=14, alpha=170)
    d = ImageDraw.Draw(img)
    for k, (name, ink, paper) in enumerate(PALETTES):
        cx = x0 + k * step + size // 2
        y = 760 + abs(k - 3) * 26
        d.ellipse((cx - 22, y, cx + 22, y + 44), fill=paper, outline=paper)
        d.ellipse((cx - 12, y + 10, cx + 12, y + 34), fill=ink)
        centered(d, cx, y + 60, name, f("r", 26), DIM)
    return img


def controls(s, cap, f):
    img = background([((900, 100, 1900, 1100), (40, 80, 150, 70))])
    d = ImageDraw.Draw(img)
    d.text((120, 300), "Tune it like", font=f("b", 84), fill=TEXT)
    d.text((120, 400), "a darkroom.", font=f("b", 84), fill=TEXT)
    y = 560
    for line in ("Buttons for choices, sliders for", "values, a palette and Invert.",
                 "Everything is remembered."):
        d.text((124, y), line, font=f("l", 38), fill=DIM)
        y += 54
    shadow_paste(img, device(cap["live_1bit_amber"], 500), (760, 250), blur=30, offset=22, alpha=180)
    shadow_paste(img, device(cap["settings_1bit"], 540), (1240, 210), blur=30, offset=22, alpha=190)
    return img


def gallery_share(s, cap, f):
    img = background([((-200, 300, 900, 1400), (60, 110, 70, 55)), ((1100, 0, 2100, 1000), (40, 80, 150, 60))])
    d = ImageDraw.Draw(img)
    d.text((120, 110), "Your photos, on any phone.", font=f("b", 72), fill=TEXT)
    d.text((124, 214), "Browse and name them on the camera. Tap Wi-Fi, scan the QR code,",
           font=f("l", 34), fill=DIM)
    d.text((124, 262), "download one, a few or all of them as a ZIP.", font=f("l", 34), fill=DIM)
    shadow_paste(img, device(cap["gallery"], 440), (110, 400), blur=26, offset=20, alpha=180)
    shadow_paste(img, device(cap["share"], 440), (640, 400), blur=26, offset=20, alpha=180)
    d = ImageDraw.Draw(img)
    d.text((1160, 618), "→", font=f("l", 80), fill=FAINT)
    page = cap["web_grid"]
    page = page.crop((0, 0, page.width, page.width * 1340 // 800))  # drop the empty page bottom
    shadow_paste(img, phone(page, 700), (1330, 330), blur=30, offset=22, alpha=190)
    return img


def icon(out):
    """64x64 RGBA: a lens on a dark tile, its glass a 1-bit Bayer gradient."""
    s = 256
    t = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    d = ImageDraw.Draw(t)
    d.rounded_rectangle((0, 0, s - 1, s - 1), 56, fill=(22, 22, 24, 255))
    bayer = np.array([[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]]) / 16.0
    yy, xx = np.mgrid[0:s, 0:s]
    g = np.clip((xx + yy) / (2 * s) * 1.3 - 0.15, 0, 1)
    dots = g > bayer[(yy // 8) % 4, (xx // 8) % 4]
    glass = np.where(dots[..., None], np.array([232, 240, 244, 255]), np.array([18, 54, 104, 255]))
    mask = Image.new("L", (s, s), 0)
    ImageDraw.Draw(mask).ellipse((58, 58, s - 58, s - 58), fill=255)
    t.paste(Image.fromarray(glass.astype(np.uint8), "RGBA"), (0, 0), mask)
    d.ellipse((46, 46, s - 46, s - 46), outline=(242, 238, 228, 255), width=14)
    d.ellipse((176, 30, 206, 60), fill=(242, 238, 228, 255))
    t.resize((64, 64), Image.LANCZOS).save(out)


IMAGES = [("cover.jpg", cover), ("02_photo_to_art.png", before_after), ("03_filters.png", five_filters),
          ("04_palettes.png", palettes), ("05_controls.png", controls), ("06_gallery_share.png", gallery_share)]


def main():
    set_dir, cap_dir, out = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3])
    f = Fonts(*sys.argv[4:7])
    manifest = json.loads((set_dir / "manifest.json").read_text(encoding="utf-8"))

    def find(scene, filt):
        return next(m for m in manifest if m["scene"] == scene and m["filter"] == filt)

    s = {
        "src": {p.stem: Image.open(p).convert("RGB") for p in (set_dir / "src").glob("*.png")},
        "look": lambda scene, filt: Image.open(find(scene, filt)["png"]).convert("RGB"),
        "look_meta": find,
        "pal": [Image.open(next((set_dir / "looks").glob(f"pal_{k}_*.png"))).convert("RGB") for k in range(7)],
    }
    cap = {p.stem: Image.open(p).convert("RGB") for p in cap_dir.iterdir()
           if p.suffix.lower() in (".png", ".jpg")}
    out.mkdir(parents=True, exist_ok=True)
    for name, fn in IMAGES:
        img = fn(s, cap, f).convert("RGB")
        img.save(out / name, quality=92) if name.endswith(".jpg") else img.save(out / name, optimize=True)
        print(out / name)
    icon(out / "icon_64.png")


if __name__ == "__main__":
    main()
