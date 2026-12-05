# SPDX-License-Identifier: Apache-2.0
"""Generate ui/main.json (and the canvas placeholder) for the camera scene.

The scene is generated so repeated rows, dots and swatches stay consistent.
Run after editing, then commit the generated files:  python tools/gen_scene.py
Palette swatch colours must match PALETTES in app_filters/nc_common.c.
"""
import json
import struct
import zlib
from pathlib import Path

UI = Path(__file__).resolve().parent.parent / "ui"
FILTER_COUNT = 5  # carousel dots; matches CAROUSEL_DOTS
MAX_PARAMS = 5
PALETTES = [  # (ink, paper)
    ("#161618", "#F2EEE4"), ("#000000", "#FFFFFF"), ("#123668", "#E8F0F4"),
    ("#FF4896", "#FAF6EA"), ("#22402C", "#DEE4C4"), ("#402616", "#ECDCBE"),
    ("#180E04", "#FFAA1E"),
]
GLASS = "#0A0A0CA6"
WHITE = "#FFFFFF"
BOLD = "fonts/DejaVuSans-Bold.ttf"
BG_LETTERS = "абвгдежзийклмнопрстуфхцчшщъьюя"
CHARSET = ("".join(chr(c) for c in range(32, 127)) + "°‹›≡✕✎·…⇧⌫●⇄" + BG_LETTERS + BG_LETTERS.upper()
           + "ѝЁё")
# Rename keyboard: 12 / 11 / 7 character keys (Bulgarian phonetic needs 30).
KEY_ROWS = (12, 11, 7)
TILE = 56
QR_BOX = 176
# Choice parameters: a segment group per option count (matches nc_seg_table.h).
SEG_COUNTS = (2, 3, 4)
SEG_X, SEG_W, SEG_GAP = 92, 296, 6
SEG_TABLE = Path(__file__).resolve().parent.parent / "nc_seg_table.h"

objects = []


def add(obj):
    objects.append(obj)
    return obj


def container(name=None, parent=None, **kw):
    o = {"type": "container"}
    if name:
        o["name"] = name
    if parent:
        o["parent_name"] = parent
    o.update(kw)
    return add(o)


def label(text, x, y, w, h, parent=None, name=None, size=14, color=WHITE, align="left", bold=False, **kw):
    o = {"type": "label", "x": x, "y": y, "w": w, "h": h, "text": text, "font_size": size,
         "fg_color": color, "text_align": align}
    if parent:
        o["parent_name"] = parent
    if name:
        o["name"] = name
        o["bind"] = name
    if bold:
        o["font"] = BOLD
    o.update(kw)
    return add(o)


def button(name, x, y, w, h, parent=None, **kw):
    o = {"type": "button", "name": name, "callback": name, "x": x, "y": y, "w": w, "h": h}
    if parent:
        o["parent_name"] = parent
    o.update(kw)
    return add(o)


def visible_bind(o, hidden):
    o.update({"bind": o["name"], "bind_target": "visible", "hidden": hidden})
    return o


def png(path, w, h, rgb=(0, 0, 0)):
    raw = b"".join(b"\x00" + bytes(rgb) * w for _ in range(h))
    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    data = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))
    path.write_bytes(data)


# --- live preview / gallery photo canvas -------------------------------------
add({"type": "image", "name": "preview", "bind": "preview", "x": 0, "y": 0, "w": 480, "h": 480,
     "image": "preview_placeholder.png", "codec": "lossless"})

# --- camera chrome -----------------------------------------------------------
visible_bind(container("cam_ui", x=0, y=0, w=480, h=480), False)
container("pill", "cam_ui", x=140, y=22, w=200, h=44, radius=22, bg_color=GLASS)
button("btn_prev", 4, 4, 36, 36, "pill", radius=18, bg_color="#00000000", text="‹",
       font_size=24, fg_color=WHITE, text_align="center")
label("1-BIT", 40, 0, 120, 44, "pill", name="filter_name", size=15, bold=True, align="center",
)
button("btn_next", 160, 4, 36, 36, "pill", radius=18, bg_color="#00000000", text="›",
       font_size=24, fg_color=WHITE, text_align="center")
dot_x0 = 240 - (FILTER_COUNT * 6 + (FILTER_COUNT - 1) * 6) // 2
# Dark backing keeps the white dots readable over light (paper) images.
container(None, "cam_ui", x=dot_x0 - 8, y=69, w=FILTER_COUNT * 12 + 10, h=16, radius=8, bg_color=GLASS)
for i in range(FILTER_COUNT):
    container(None, "cam_ui", x=dot_x0 + i * 12, y=74, w=6, h=6, radius=3, bg_color="#FFFFFF66")
for i in range(FILTER_COUNT):
    visible_bind(container(f"dot_{i}", "cam_ui", x=dot_x0 + i * 12 - 1, y=73, w=8, h=8, radius=4,
                           bg_color=WHITE), i != 0)
# Mirror toggle (camera turned away from the user): highlighted while on.
button("btn_mirror", 414, 22, 44, 44, "cam_ui", radius=22, bg_color=GLASS)
visible_bind(container("mirror_on", "btn_mirror", x=0, y=0, w=44, h=44, radius=22, bg_color="#FFFFFF59"), True)
label("⇄", 0, 0, 44, 44, "btn_mirror", size=22, bold=True, align="center")
visible_bind(container("toast", "cam_ui", x=130, y=96, w=220, h=28, radius=14, bg_color="#0A0A0CC8"), True)
label("", 0, 0, 220, 28, "toast", name="toast_text", size=12, align="center")
# Camera status: no module, not enough memory, not streaming (hidden when live).
visible_bind(container("cam_status", "cam_ui", x=60, y=150, w=360, h=130, radius=24, bg_color="#0A0A0CE6",
                       border_color="#FFFFFF33", border_width=1), True)
label("", 0, 24, 360, 26, "cam_status", name="cam_status_title", size=17, bold=True, align="center")
label("", 0, 62, 360, 20, "cam_status", name="cam_status_line1", size=13, color="#BDBDBD", align="center")
label("", 0, 84, 360, 20, "cam_status", name="cam_status_line2", size=13, color="#BDBDBD", align="center")
container(None, "cam_ui", x=80, y=398, w=60, h=60, radius=18, bg_color=GLASS)
add({"type": "image", "name": "tile", "bind": "tile", "parent_name": "cam_ui", "x": 82, "y": 400,
     "w": TILE, "h": TILE, "image": "tile_placeholder.png", "codec": "lossless"})
button("btn_gallery", 80, 398, 60, 60, "cam_ui", radius=18, bg_color="#00000000", border_color=WHITE,
       border_width=2)
container(None, "cam_ui", x=114, y=438, w=26, h=18, radius=9, bg_color="#000000B3")
label("0", 114, 438, 26, 18, "cam_ui", name="gallery_count", size=11, bold=True, align="center")
button("btn_shutter", 208, 396, 64, 64, "cam_ui", radius=32, bg_color=WHITE, outline_color=WHITE,
       outline_width=5, outline_pad=5)
button("btn_tune", 340, 398, 60, 60, "cam_ui", radius=18, bg_color=GLASS, border_color=WHITE,
       border_width=2, text="≡", font_size=34, fg_color=WHITE, text_align="center")

# --- settings sheet ----------------------------------------------------------
visible_bind(container("sheet", x=0, y=196, w=480, h=284, radius=28, bg_color="#0E0E10EB"), True)
container(None, "sheet", x=218, y=8, w=44, h=5, radius=3, bg_color="#FFFFFF59")
label("", 46, 16, 200, 22, "sheet", name="sheet_title", size=14, bold=True)
label("", 46, 38, 300, 18, "sheet", name="sheet_sub", size=12, color="#A8A8A8")
button("btn_done", 354, 14, 80, 32, "sheet", radius=16, bg_color="#FFFFFF26", text="Done",
       font_size=13, fg_color=WHITE, text_align="center")
for i in range(MAX_PARAMS):
    row = f"row_{i}"
    visible_bind(container(row, "sheet", x=46, y=62 + i * 34, w=388, h=34), False)
    label("", 0, 8, 86, 20, row, name=f"row_label_{i}", size=13, color="#CCCCCC",
)
    # Range parameter: slider + value. Choice parameter: one segment button per option.
    rng = f"rng_{i}"
    visible_bind(container(rng, row, x=0, y=0, w=388, h=34), False)
    add({"type": "slider", "name": f"slider_{i}", "parent_name": rng, "x": 92, "y": 4, "w": 240,
         "h": 26, "min": 0, "max": 1000, "value": 500, "track_size": 4, "radius": 13,
         "bg_color": "#FFFFFF40", "fg_color": WHITE, "knob_color": WHITE,
         "events": [{"event": "value", "action": "call", "target_name": f"slider_{i}"}]})
    label("", 334, 8, 54, 20, rng, name=f"row_value_{i}", size=13, align="right",
)
    for n in SEG_COUNTS:
        group = f"seg_{i}_{n}"
        visible_bind(container(group, row, x=SEG_X, y=3, w=SEG_W, h=28), True)
        w = (SEG_W - (n - 1) * SEG_GAP) // n
        for k in range(n):
            name = f"opt_{i}_{n}_{k}"
            button(name, k * (w + SEG_GAP), 0, w, 28, group, radius=14, bg_color="#FFFFFF1A")
            visible_bind(container(f"opt_sel_{i}_{n}_{k}", name, x=0, y=0, w=w, h=28, radius=14,
                                   bg_color="#FFFFFF47", border_color=WHITE, border_width=2), True)
            label("", 0, 0, w, 28, name, name=f"opt_l_{i}_{n}_{k}", size=12, align="center")
for i, (ink, paper) in enumerate(PALETTES):
    x = 46 + i * 38
    visible_bind(container(f"pal_sel_{i}", "sheet", x=x - 3, y=233, w=34, h=34, radius=17,
                           border_color=WHITE, border_width=2), i != 0)
    button(f"pal_{i}", x, 236, 28, 28, "sheet", radius=14, bg_color=ink, border_color=paper,
           border_width=7)
button("btn_invert", 46 + 7 * 38 + 4, 236, 80, 28, "sheet", radius=14, bg_color="#00000000",
       border_color="#FFFFFF66", border_width=1)
# Same "selected" look as the segment buttons, so the white label stays readable.
visible_bind(container("invert_on", "btn_invert", x=0, y=0, w=80, h=28, radius=14, bg_color="#FFFFFF47",
                       border_color=WHITE, border_width=2), True)
label("Invert", 0, 0, 80, 28, "btn_invert", name="invert_text", size=12, align="center",
)

# --- gallery grid (thumbnails are drawn into the preview canvas) -------------
visible_bind(container("grid_ui", x=0, y=0, w=480, h=480), True)
button("btn_grid_back", 70, 22, 48, 48, "grid_ui", radius=24, bg_color=GLASS, text="‹", font_size=28,
       fg_color=WHITE, text_align="center")
container(None, "grid_ui", x=150, y=24, w=180, h=44, radius=22, bg_color=GLASS)
label("Gallery", 150, 24, 180, 44, "grid_ui", name="grid_title", size=15, bold=True, align="center")
button("btn_share", 362, 22, 48, 48, "grid_ui", radius=24, bg_color=GLASS, text="Wi-Fi", font_size=11,
       fg_color=WHITE, text_align="center")
label("", 90, 70, 300, 18, "grid_ui", name="grid_storage", size=11, color="#AAAAAA", align="center")
visible_bind(label("No photos yet", 90, 220, 300, 30, "grid_ui", name="grid_empty", size=15, color="#AAAAAA",
                   align="center"), True)

# --- photo viewer --------------------------------------------------------------
visible_bind(container("viewer", x=0, y=0, w=480, h=480), True)
visible_bind(container("viewer_chrome", "viewer", x=0, y=0, w=480, h=480), False)
button("btn_back", 70, 24, 48, 48, "viewer_chrome", radius=24, bg_color=GLASS, text="‹", font_size=28,
       fg_color=WHITE, text_align="center")
container(None, "viewer_chrome", x=128, y=24, w=224, h=48, radius=24, bg_color=GLASS)
label("", 136, 26, 208, 24, "viewer_chrome", name="viewer_title", size=14, bold=True, align="center")
label("", 136, 48, 208, 18, "viewer_chrome", name="viewer_detail", size=11, color="#BBBBBB", align="center")
container(None, "viewer_chrome", x=200, y=78, w=80, h=20, radius=10, bg_color=GLASS)
label("", 200, 78, 80, 20, "viewer_chrome", name="viewer_counter", size=11, align="center")
container(None, "viewer_chrome", x=128, y=372, w=224, h=80, radius=40, bg_color=GLASS)
for i, (name, glyph, caption, bg) in enumerate((("btn_rename", "✎", "Name", "#FFFFFF1F"),
                                                ("btn_vshare", "Wi-Fi", "Share", "#FFFFFF1F"),
                                                ("btn_delete", "✕", "Delete", "#FF4D4D40"))):
    x = 140 + i * 68
    button(name, x, 382, 60, 60, "viewer_chrome", radius=30, bg_color=bg)
    label(glyph, 0, 8, 60, 26, name, size=13 if len(glyph) > 1 else 20, align="center")
    label(caption, 0, 36, 60, 16, name, size=10, align="center")
visible_bind(container("confirm", "viewer", x=90, y=170, w=300, h=140, radius=22, bg_color="#1B1B1E"), True)
label("", 0, 18, 300, 26, "confirm", name="confirm_title", size=16, align="center")
label("This cannot be undone.", 0, 44, 300, 20, "confirm", size=12, color="#999999", align="center")
button("btn_cancel", 24, 78, 120, 42, "confirm", radius=21, bg_color="#3A3A3E", text="Cancel",
       font_size=14, fg_color=WHITE, text_align="center")
button("btn_confirm_delete", 156, 78, 120, 42, "confirm", radius=21, bg_color="#FF4D4D", text="Delete",
       font_size=14, fg_color=WHITE, text_align="center")

# --- rename keyboard -------------------------------------------------------------
visible_bind(container("rename_ui", x=0, y=0, w=480, h=480, bg_color="#0E0E10"), True)
container(None, "rename_ui", x=60, y=58, w=360, h=52, radius=14, bg_color="#1D1D21", border_color=WHITE,
          border_width=2)
label("", 76, 58, 280, 52, "rename_ui", name="rename_text", size=18)
label("", 356, 58, 54, 52, "rename_ui", name="rename_len", size=11, color="#888888", align="right")
label("", 60, 114, 360, 20, "rename_ui", name="rename_hint", size=11, color="#888888", align="center")
KEY_W, KEY_H, GAP = 34, 44, 4
key = 0
for r, count in enumerate(KEY_ROWS):
    y = 140 + r * 48
    if r < 2:
        x0 = 240 - (count * KEY_W + (count - 1) * GAP) // 2
    else:
        x0 = 240 - (2 * 56 + count * KEY_W + (count + 1) * GAP) // 2
        button("key_shift", x0, y, 56, KEY_H, "rename_ui", radius=9, bg_color="#2C2C31")
        visible_bind(container("shift_on", "key_shift", x=0, y=0, w=56, h=KEY_H, radius=9, bg_color="#5A5A62"), True)
        label("⇧", 0, 0, 56, KEY_H, "key_shift", size=18, align="center")
        x0 += 56 + GAP
    for c in range(count):
        name = f"key_{key}"
        button(name, x0 + c * (KEY_W + GAP), y, KEY_W, KEY_H, "rename_ui", radius=9, bg_color="#2C2C31")
        label("", 0, 0, KEY_W, KEY_H, name, name=f"key_l_{key}", size=17, align="center")
        key += 1
    if r == 2:
        button("key_back", x0 + count * (KEY_W + GAP), y, 56, KEY_H, "rename_ui", radius=9, bg_color="#2C2C31",
               text="⌫", font_size=18, fg_color=WHITE, text_align="center")
y = 140 + 3 * 48
row4 = (("key_cancel", 64, "Cancel"), ("key_num", 56, None), ("key_lang", 56, None),
        ("key_space", 140, ""), ("key_done", 80, "Done"))
x = 240 - (sum(w for _, w, _ in row4) + GAP * (len(row4) - 1)) // 2
for name, w, text in row4:
    done = name == "key_done"
    button(name, x, y, w, KEY_H, "rename_ui", radius=9, bg_color=WHITE if done else "#2C2C31")
    if text is None:
        label("", 0, 0, w, KEY_H, name, name=f"{name}_l", size=13, align="center")
    else:
        label(text, 0, 0, w, KEY_H, name, size=13, bold=done, color="#111111" if done else WHITE, align="center")
    x += w + GAP

# --- Wi-Fi share screen ------------------------------------------------------------
visible_bind(container("share_ui", x=0, y=0, w=480, h=480), True)
# The QR code is drawn into the preview canvas behind this transparent layer.
label("", 20, 244, 440, 30, "share_ui", name="share_title", size=22, bold=True, align="center")
label("", 40, 276, 400, 20, "share_ui", name="share_sub", size=12, color="#AAAAAA", align="center")
label("", 40, 306, 400, 20, "share_ui", name="share_status", size=12, color="#7FD18B", align="center")
button("btn_share_stop", 150, 360, 180, 46, "share_ui", radius=23, bg_color=WHITE)
label("Stop", 0, 0, 180, 46, "btn_share_stop", name="share_stop_text", size=14, bold=True, color="#111111",
      align="center")

# --- capture flash -----------------------------------------------------------
visible_bind(container("flash", x=0, y=0, w=480, h=480, bg_color=WHITE, opacity=210), True)

scene = {
    "screen": "camera", "w": 480, "h": 480, "screen_bg": "#000000",
    "font": "fonts/DejaVuSans.ttf", "default_font_size": 14, "font_charset": CHARSET,
    "swipe": False, "objects": objects,
}
(UI / "main.json").write_text(json.dumps(scene, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")


def seg_table():
    """C tables of the segment object keys / action ids, indexed [row][group][option]."""
    def key(name):
        return f"GSP_CAMERA_OBJ_KEY_{name.upper()}"
    def grid(fmt):
        rows = []
        for i in range(MAX_PARAMS):
            groups = []
            for n in SEG_COUNTS:
                cells = [fmt(f"{i}_{n}_{k}") for k in range(n)] + ["0"] * (max(SEG_COUNTS) - n)
                groups.append("{ " + ", ".join(cells) + " }")
            rows.append("    {\n        " + ",\n        ".join(groups) + ",\n    },")
        return "\n".join(rows)
    groups = ",\n".join("    { " + ", ".join(key(f"seg_{i}_{n}") for n in SEG_COUNTS) + " }"
                        for i in range(MAX_PARAMS))
    rng = ", ".join(key(f"rng_{i}") for i in range(MAX_PARAMS))
    return f"""// SPDX-License-Identifier: Apache-2.0
/* Generated by tools/gen_scene.py - do not edit. Segment buttons for choice
 * parameters: one group per option count, indexed [row][count - NC_SEG_MIN][option].
 * Include after bundle_gsp.h. */
#pragma once

#define NC_SEG_MIN      {min(SEG_COUNTS)}
#define NC_SEG_MAX      {max(SEG_COUNTS)}
#define NC_SEG_GROUPS   {len(SEG_COUNTS)}

static const gsp_component_key_t NC_RNG_KEY[{MAX_PARAMS}] = {{ {rng} }};
static const gsp_component_key_t NC_SEG_GROUP_KEY[{MAX_PARAMS}][NC_SEG_GROUPS] = {{
{groups}
}};
static const gsp_component_key_t NC_SEG_SEL_KEY[{MAX_PARAMS}][NC_SEG_GROUPS][NC_SEG_MAX] = {{
{grid(lambda s: key("opt_sel_" + s))}
}};
static const gsp_component_key_t NC_SEG_LABEL_KEY[{MAX_PARAMS}][NC_SEG_GROUPS][NC_SEG_MAX] = {{
{grid(lambda s: key("opt_l_" + s))}
}};
static const uint32_t NC_SEG_ACT[{MAX_PARAMS}][NC_SEG_GROUPS][NC_SEG_MAX] = {{
{grid(lambda s: "GSP_CAMERA_ACT_ID_OPT_" + s)}
}};
"""


SEG_TABLE.write_text(seg_table(), encoding="utf-8", newline="\n")
png(UI / "preview_placeholder.png", 480, 480)
png(UI / "tile_placeholder.png", TILE, TILE, (20, 20, 22))
print(f"wrote {len(objects)} objects")
