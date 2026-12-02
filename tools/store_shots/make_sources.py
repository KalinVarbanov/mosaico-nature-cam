# SPDX-License-Identifier: Apache-2.0
"""Draw the still scenes the simulator photographs for the store screenshots.

Every scene is procedural (no third-party photos), 480x480, written as a PNG
for reference and as raw little-endian RGB565 for NC_SIM_SOURCE.

usage: make_sources.py <out_dir>
"""
import math
import struct
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

N = 480
SS = 2  # supersampling for the vector parts


def lerp(a, b, t):
    return a + (b - a) * t


def gradient(top, bottom, size=N):
    t = np.linspace(0.0, 1.0, size)[:, None, None]
    img = lerp(np.array(top, float), np.array(bottom, float), t)
    return np.repeat(img, size, axis=1)


def noise(seed, scale, size=N):
    """Smooth value noise in 0..1."""
    rng = np.random.default_rng(seed)
    small = rng.random((size // scale + 2, size // scale + 2))
    img = Image.fromarray((small * 255).astype(np.uint8)).resize((size, size), Image.BICUBIC)
    return np.asarray(img, float) / 255.0


def to_image(arr):
    return Image.fromarray(np.clip(arr, 0, 255).astype(np.uint8), "RGB")


def bokeh(img, seed, count, colours, rmin, rmax):
    layer = Image.new("RGBA", img.size, (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    rng = np.random.default_rng(seed)
    for _ in range(count):
        x, y = rng.random() * N, rng.random() * N
        r = lerp(rmin, rmax, rng.random())
        c = colours[int(rng.random() * len(colours))]
        d.ellipse((x - r, y - r, x + r, y + r), fill=c + (int(40 + rng.random() * 70),))
    img = img.convert("RGBA")
    img.alpha_composite(layer.filter(ImageFilter.GaussianBlur(6)))
    return img.convert("RGB")


def coneflower():
    """A coneflower in front of a blurred meadow."""
    base = gradient((70, 104, 52), (26, 48, 28)) * (0.8 + 0.4 * noise(1, 60))[..., None]
    img = bokeh(to_image(base), 2, 40, [(170, 200, 110), (230, 230, 170), (90, 140, 70)], 10, 36)
    img = img.filter(ImageFilter.GaussianBlur(3))
    big = img.resize((N * SS, N * SS), Image.BICUBIC).convert("RGBA")
    d = ImageDraw.Draw(big)
    # Stem and leaf.
    d.line([(250 * SS, 300 * SS), (270 * SS, 480 * SS)], fill=(54, 92, 40), width=14 * SS)
    d.polygon([(p[0] * SS, p[1] * SS) for p in [(266, 420), (360, 360), (420, 380), (330, 430)]],
              fill=(70, 120, 50))
    d.line([(266 * SS, 420 * SS), (410 * SS, 380 * SS)], fill=(110, 160, 80), width=2 * SS)
    cx, cy = 236, 220
    # Petals: drooping, shaded from base to tip.
    for i in range(14):
        a = i / 14 * math.tau + 0.2
        length = 150 + 18 * math.sin(i * 2.3)
        width = 30
        petal = Image.new("RGBA", big.size, (0, 0, 0, 0))
        pd = ImageDraw.Draw(petal)
        steps = 90
        for k in range(steps, 0, -1):
            t = k / steps
            r = length * t
            droop = 30 * t * t
            px = cx + math.cos(a) * r
            py = cy + math.sin(a) * r * 0.78 + droop
            w = width * math.sin(math.pi * min(0.97, t * 0.9 + 0.08)) + 3
            shade = lerp(150, 236, t) * (0.85 + 0.15 * math.cos(a - 4.0))
            col = (int(shade), int(shade * 0.48), int(shade * 0.66), 255)
            pd.ellipse(((px - w / 2) * SS, (py - w / 2) * SS, (px + w / 2) * SS, (py + w / 2) * SS), fill=col)
        big.alpha_composite(petal)
        # Centre vein.
        d.line([(cx * SS, cy * SS), ((cx + math.cos(a) * length * 0.9) * SS,
                                     (cy + math.sin(a) * length * 0.7 + 22) * SS)],
               fill=(150, 70, 100, 120), width=2 * SS)
    # Cone with Fibonacci seed spiral, lit from top-left.
    rc = 62
    for k in range(rc, 0, -1):
        t = k / rc
        c = lerp(np.array([200, 120, 40]), np.array([70, 30, 10]), t)
        d.ellipse(((cx - k - (1 - t) * 14) * SS, (cy - k - (1 - t) * 18) * SS,
                   (cx + k - (1 - t) * 14) * SS, (cy + k - (1 - t) * 18) * SS), fill=tuple(int(v) for v in c))
    golden = math.pi * (3 - math.sqrt(5))
    for i in range(420):
        r = rc * math.sqrt(i / 420) * 0.96
        a = i * golden
        x, y = cx + math.cos(a) * r, cy + math.sin(a) * r
        lum = 1 - 0.55 * ((x - cx + 25) ** 2 + (y - cy + 25) ** 2) ** 0.5 / (rc * 1.6)
        s = 2.2 + 1.4 * (r / rc)
        d.ellipse(((x - s) * SS, (y - s) * SS, (x + s) * SS, (y + s) * SS),
                  fill=(int(230 * lum), int(150 * lum), int(50 * lum)))
    return big.resize((N, N), Image.LANCZOS).convert("RGB")


def mountains():
    """Layered ridges in haze above a lake, sun and pines."""
    sky = gradient((120, 160, 205), (250, 214, 168))
    yy, xx = np.mgrid[0:N, 0:N]
    sun = np.exp(-(((xx - 330) ** 2 + (yy - 150) ** 2) / (2 * 70.0 ** 2)))
    sky += sun[..., None] * np.array([90, 60, 20])
    img = sky.copy()
    ridges = [(170, (150, 160, 190), 3, 70), (210, (110, 120, 155), 5, 55), (250, (72, 86, 110), 7, 45),
              (290, (40, 56, 70), 11, 35)]
    for base, col, seed, amp in ridges:
        rng = np.random.default_rng(seed)
        x = np.arange(N)
        h = np.zeros(N)
        for octave in range(1, 6):
            h += amp / octave * np.sin(x * 0.006 * octave * 1.7 + rng.random() * 6)
        top = base - h
        mask = yy > top[None, :]
        shade = 1 + 0.25 * np.gradient(h)[None, :].repeat(N, 0)
        img[mask] = (np.array(col, float)[None, :] * np.clip(shade[mask], 0.7, 1.3)[:, None])
    # Lake: mirrored, darkened, with ripples.
    horizon = 330
    lake = img[horizon - 1::-1][: N - horizon].copy()
    ripple = 0.85 + 0.15 * np.sin(np.arange(N - horizon)[:, None] * 0.9 + np.arange(N)[None, :] * 0.02)
    img[horizon:] = lake * 0.7 * ripple[..., None] + np.array([10, 20, 30])
    out = to_image(img)
    d = ImageDraw.Draw(out)
    for x0, h in [(40, 150), (78, 110), (420, 170), (452, 120)]:  # pines
        for k in range(9):
            t = k / 9
            w = 8 + 34 * t
            y = horizon - h + t * h
            d.polygon([(x0, y - 18), (x0 - w / 2, y + 14), (x0 + w / 2, y + 14)], fill=(18, 30, 26))
        d.rectangle((x0 - 3, horizon - 6, x0 + 3, horizon + 4), fill=(18, 30, 26))
    return out.filter(ImageFilter.GaussianBlur(0.6))


def heron():
    """A heron standing in shallow water at dusk."""
    sky = gradient((240, 180, 120), (110, 90, 120))
    yy, xx = np.mgrid[0:N, 0:N]
    sun = np.exp(-(((xx - 120) ** 2 + (yy - 300) ** 2) / (2 * 90.0 ** 2)))
    sky += sun[..., None] * np.array([15, 40, 50])
    img = sky
    water = 320
    refl = img[water - 1::-1][: N - water] * 0.75
    ripple = 0.9 + 0.1 * np.sin(np.arange(N - water)[:, None] * 1.3 + np.arange(N)[None, :] * 0.05)
    img[water:] = refl * ripple[..., None]
    out = to_image(img)
    big = out.resize((N * SS, N * SS), Image.BICUBIC)
    d = ImageDraw.Draw(big)
    ink = (34, 30, 44)

    def S(points):
        return [(x * SS, y * SS) for x, y in points]

    # Reeds.
    for k in range(18):
        x = 20 + k * 27 + (k * 37 % 11)
        h = 70 + (k * 53 % 60)
        d.line(S([(x, water + 6), (x + 8, water - h)]), fill=ink, width=3 * SS)
    # Body, neck, head, beak, legs.
    d.ellipse(S([(250, 170), (370, 235)]), fill=ink)
    d.polygon(S([(350, 190), (420, 230), (360, 228)]), fill=ink)
    d.line(S([(265, 190), (240, 150), (255, 115), (245, 92)]), fill=ink, width=12 * SS, joint="curve")
    d.ellipse(S([(232, 78), (262, 100)]), fill=ink)
    d.polygon(S([(236, 86), (178, 96), (238, 96)]), fill=ink)
    d.line(S([(240, 84), (290, 74)]), fill=ink, width=2 * SS)
    d.line(S([(300, 230), (296, 322)]), fill=ink, width=4 * SS)
    d.line(S([(318, 230), (330, 322)]), fill=ink, width=4 * SS)
    out = big.resize((N, N), Image.LANCZOS)
    # Reflection of the heron.
    arr = np.asarray(out, float)
    top = arr[:water]
    mirror = top[::-1][: N - water]
    dark = mirror.mean(axis=2) < 70
    lower = arr[water:]
    lower[dark] = lower[dark] * 0.45
    arr[water:] = lower
    return to_image(arr)


SCENES = {"coneflower": coneflower, "mountains": mountains, "heron": heron}


def to565(img: Image.Image) -> bytes:
    a = np.asarray(img.convert("RGB"), np.uint16)
    px = ((a[..., 0] & 0xF8) << 8) | ((a[..., 1] & 0xFC) << 3) | (a[..., 2] >> 3)
    return px.astype("<u2").tobytes()


def main() -> int:
    out = Path(sys.argv[1] if len(sys.argv) > 1 else "sources")
    out.mkdir(parents=True, exist_ok=True)
    for name, fn in SCENES.items():
        img = fn()
        img.save(out / f"{name}.png")
        (out / f"{name}.rgb565").write_bytes(to565(img))
        print(out / f"{name}.png")
    return 0


if __name__ == "__main__":
    sys.exit(main())
