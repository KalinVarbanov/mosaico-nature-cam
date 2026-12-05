# Nature Cam for ESP-Mosaico

A camera for the [ESP-Mosaico](https://mosaico.ai) board that develops every
photo through a monochrome graphic filter, live on the 480×480 display. Every
filter draws in two colours (ink and paper) from one of seven palettes,
optionally inverted. Photos are kept in an on-device gallery and can be
downloaded to a phone or computer over Wi-Fi.

![Cover](release/images/cover.jpg)

![Photo in, art out](release/images/02_photo_to_art.png)
![Five filters](release/images/03_filters.png)
![Seven palettes](release/images/04_palettes.png)

## Filters

| Filter | Look | Settings |
| --- | --- | --- |
| **1-BIT** | Two-colour dithering | Method (Threshold, Bayer, Floyd–Steinberg, Atkinson), Pixel, Contrast, Level |
| **HALFTONE** | Rotated print screen | Shape (Dot, Line, Square, Diamond), Cell, Angle, Contrast |
| **CELLS** | Voronoi cells like giraffe skin or dragonfly wings | Fill (Tone, Steps, Wing), Cell, Organic, Edge |
| **TOPO** | Contour lines or bands of the image "terrain" | Mode (Lines, Bands, Both), Levels, Smooth, Width, Contrast |
| **ASCII** | Text-mode glyph art; strokes follow contours | Charset (Classic, Soft, Binary, Blocks), Cell, Contrast, Edges |

Palettes: Ink, Mono, Cyanotype, Riso, Moss, Sepia and Amber, each with Invert.
The filter, its settings and the palette are remembered across restarts.
STIPPLE, GRAIN and SUNFLOWER remain in the filter engine but are not
offered by the camera; re-enable them in `ACTIVE[]` in
`components/app_filters/nc_common.c`.

## Hardware

- ESP-Mosaico (ESP32-S31) with Vibe Mode 0.2 or later.
- Camera subboard (OV3640 or SC101IOT) in the **left** slot. Tested with
  SC101IOT; the live preview runs at about 6–13 fps depending on the filter.
- Wi-Fi sharing uses the network saved in Vibe Mode.
- Runs on boards with 16 MB PSRAM: the camera is closed while the gallery is
  open, and the gallery's buffers exist only then.

## Using it

![Settings](release/images/05_controls.png)

| Input | Action |
| --- | --- |
| Swipe left/right on the preview, or ‹ › | Change filter |
| ⇄ (top right) | Mirror the image when the camera faces away from you |
| Shutter, or the top (AI) button | Take a photo |
| ≡ | Filter settings: buttons for choices, sliders for values, palette, Invert |
| Counter tile (bottom left) | Gallery |
| Tap a photo in the gallery | Open it; swipe left/right for the other photos (wraps around), tap to hide the bars |
| Name | Give the photo a title with the on-screen keyboard |
| ✕ Delete | Delete the photo (asks first) |
| Wi-Fi (gallery) or Share (viewer) | Start sharing: the screen shows the address and a QR code |

## Wi-Fi gallery

Sharing joins the Wi-Fi network saved in Vibe Mode and shows an address such
as `http://192.168.1.12` with its QR code. Scan the code with a phone camera,
or type the address in a browser on the same network (`http://naturecam.local`
also works where mDNS is supported). The page lists every photo and can
download one photo, a selection or all of them as a ZIP, rename and delete.
The camera preview pauses while sharing; **Stop** ends it.

The device cannot open a browser on another device by itself, so the QR code is
the quickest way in. The Wi-Fi password is read from Vibe Mode, kept in RAM only,
never logged and never shown.

![Gallery and Wi-Fi sharing](release/images/06_gallery_share.png)

## Storage

Photos are stored as lossless palette PNGs (480×480) with JPEG thumbnails in
the app's own `photos` flash partition (about 7.9 MB, up to 999 photos). The
Vibe Mode NAND volume is never touched.

## Install a release

Clone this repository into the `projects/` folder of an
[esp-mosaico-vibe](https://github.com/esp-mosaico/esp-mosaico-vibe) workspace
(see "Build from source" below) and run the install **from the project folder**,
with the board connected:

```sh
cd projects/nature_cam
python ../../mosaico.py iris system-update --bundle release/nature-cam-1.0.3.irisfw
```

With `--bundle`, `mosaico.py` takes the project from the current folder and does
not accept `--project`, so the same command fails from the workspace root when
the workspace holds more than one project.

Use `system-update` (not `app-update`) for the first install: the partition
table adds the `photos` partition.

## Build from source

This project lives in the `projects/` folder of an
[esp-mosaico-vibe](https://github.com/esp-mosaico/esp-mosaico-vibe) workspace
(it references the workspace's pinned submodules through relative paths).

```sh
git clone https://github.com/esp-mosaico/esp-mosaico-vibe
cd esp-mosaico-vibe
git submodule update --init submodule/esp-mosaico-utils submodule/esp-mosaico-bsp
git clone https://github.com/KalinVarbanov/mosaico-nature-cam projects/nature_cam
# Activate ESP-IDF at commit 7b9cc1ac79f865983f59bb8ff3ff43eb74ff1dbe (target esp32s31)
python mosaico.py project sim --project projects/nature_cam --interactive   # PC simulator
python mosaico.py iris system-update --project projects/nature_cam          # install on the board
```

On Windows the simulator needs a host C compiler (MSYS2 MinGW64 gcc) and
`CMAKE_GENERATOR=Ninja`, `CC=gcc` in the environment. The simulator runs the
real UI controller and filters on an animated test scene and simulates storage
and sharing.

## Project layout

| Path | Purpose |
| --- | --- |
| `main/` | Composition root |
| `components/app_filters/` | Portable filter engine (+ host test) |
| `components/app_nature_cam/` | Portable GSP UI controller, scene generator and PC adapter |
| `components/app_camera/` | Camera pipeline, NVS settings, AI-button shutter, platform hooks |
| `components/app_photos/` | PNG storage, thumbnails and titles on the `photos` partition |
| `components/app_share/` | Wi-Fi sharing: web gallery, ZIP download, mDNS, QR code |
| `components/app_config/` | Read-only access to Vibe Mode shared settings (Wi-Fi) |
| `components/app_display/` | BSP display and touch policy |
| `components/mosaico_module_camera/` | Temporary local copy of the BSP camera module (see `LOCAL_COPY.md`) |
| `tools/store_shots/` | Store images: filter renders, simulator screens, cover and icon |
| `release/` | Released firmware bundle and images |

## License

Apache License 2.0. See [LICENSE](LICENSE).
