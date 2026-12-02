# SPDX-License-Identifier: Apache-2.0
"""Crop the source photos and render the store looks through the real filter engine.

Writes into <work>:
  src/<scene>.png and .rgb565   480x480 crops (camera input for the simulator)
  looks/<nn>.png                each look of looks.json at capture quality
  looks/pal_<k>_<name>.png      the palette strip look in every palette
  manifest.json                 the looks with their PNG paths (read by web_mock.py)
  sim_env.txt                   NC_SIM_SOURCE / NC_SIM_GALLERY values for the simulator

Usage: python render_set.py <photos-dir> <render_look-exe> <work>
"""
import json
import subprocess
import sys
from pathlib import Path

import numpy as np
from PIL import Image

HERE = Path(__file__).resolve().parent
FILTERS = {"1-BIT": 0, "HALFTONE": 1, "CELLS": 3, "TOPO": 6, "ASCII": 8}
PALETTES = ["Ink", "Mono", "Cyanotype", "Riso", "Moss", "Sepia", "Amber"]


def to565(img: Image.Image) -> bytes:
    a = np.asarray(img.convert("RGB")).astype(np.uint16)
    v = ((a[..., 0] >> 3) << 11) | ((a[..., 1] >> 2) << 5) | (a[..., 2] >> 3)
    return v.astype("<u2").tobytes()


def from565(raw: bytes) -> Image.Image:
    v = np.frombuffer(raw, "<u2").reshape(480, 480).astype(np.uint32)
    rgb = [((v >> 11) & 31) * 255 // 31, ((v >> 5) & 63) * 255 // 63, (v & 31) * 255 // 31]
    return Image.fromarray(np.stack(rgb, -1).astype(np.uint8))


def main() -> None:
    photos, exe, work = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3])
    spec = json.loads((HERE / "looks.json").read_text(encoding="utf-8"))
    (work / "src").mkdir(parents=True, exist_ok=True)
    (work / "looks").mkdir(exist_ok=True)
    scenes = list(spec["crops"])
    for name, (file, cx, cy, side) in spec["crops"].items():
        img = Image.open(photos / file).convert("RGB")
        img = img.crop((cx - side // 2, cy - side // 2, cx + side // 2, cy + side // 2))
        img = img.resize((480, 480), Image.LANCZOS)  # Re-encoding also drops EXIF/GPS.
        img.save(work / "src" / f"{name}.png")
        (work / "src" / f"{name}.rgb565").write_bytes(to565(img))
    manifest, gallery = [], []
    for i, look in enumerate(spec["looks"]):
        args = [str(FILTERS[look["filter"]]), str(PALETTES.index(look["palette"])), str(look["invert"])]
        args += [str(v) for v in look["values"]]
        raw = work / "looks" / f"{i:02d}.rgb565"
        subprocess.run([str(exe), str(work / "src" / f"{look['scene']}.rgb565"), str(raw), *args], check=True)
        png = work / "looks" / f"{i:02d}.png"
        from565(raw.read_bytes()).save(png)
        manifest.append({**look, "png": str(png)})
        gallery.append(f"{scenes.index(look['scene'])}:" + ",".join(args))
    strip = spec["palette_strip"]
    for k, pal in enumerate(PALETTES):
        raw = work / "looks" / f"pal_{k}.rgb565"
        args = [str(FILTERS[strip["filter"]]), str(k), str(strip["invert"])] + [str(v) for v in strip["values"]]
        subprocess.run([str(exe), str(work / "src" / f"{strip['scene']}.rgb565"), str(raw), *args], check=True)
        from565(raw.read_bytes()).save(work / "looks" / f"pal_{k}_{pal.lower()}.png")
    (work / "manifest.json").write_text(json.dumps(manifest, indent=1), encoding="utf-8")
    source = ";".join(str(work / "src" / f"{s}.rgb565") for s in scenes)
    # The simulator lists the last seeded photo first, so seed oldest first.
    (work / "sim_env.txt").write_text(f"NC_SIM_SOURCE={source}\nNC_SIM_GALLERY={';'.join(reversed(gallery))}\n",
                                      encoding="utf-8")
    print(f"{len(manifest)} looks, {len(scenes)} scenes -> {work}")


if __name__ == "__main__":
    main()
