# IDEA Center listing: Nature Cam 1.0.3

Copy each field into the "Software" publishing form on mosaico.ai.

## Title

Nature Cam

## Summary (500 characters max)

A camera for ESP-Mosaico that develops every photo through a graphic filter, live on screen: 1-BIT dithering, HALFTONE print screens, Voronoi CELLS, TOPO contour lines and ASCII art. Each filter draws in two colours from seven palettes, with easy buttons and sliders. Photos go to an on-device gallery where you swipe through them, rename and delete; Wi-Fi sharing shows an address and QR code so you can download them in any browser.

## Software Category

Choose the closest match in the drop-down, for example "Camera", "Media",
"Art" or "Tools", depending on what the site offers.

## GitHub Link

https://github.com/KalinVarbanov/mosaico-nature-cam

## Images (first image is the cover)

Upload in this order (all 1920×1080):

1. `images/cover.jpg` (cover)
2. `images/02_photo_to_art.png`
3. `images/03_filters.png`
4. `images/04_palettes.png`
5. `images/05_controls.png`
6. `images/06_gallery_share.png`

Also available: `images/icon_64.png` (64×64 icon).

The filtered pictures are rendered by the real filter engine from the author's
own photos, and the camera screens by the real UI in the PC simulator; see
`tools/store_shots/`.

## Software Files

`nature-cam-1.0.3.irisfw` (Vibe Mode 0.2 System Update bundle, 1,612,001 bytes,
SHA-256 `956696cc81a78ff7dd01438bf163cd8e9e9fa3327e09edb47bd9f5fc84adc3e9`)

## Content (Markdown)

```markdown
## Nature Cam

A camera for the ESP-Mosaico board that develops every photo through a monochrome graphic filter, live on the 480×480 display. Point it at leaves, flowers, birds or a landscape and watch them turn into a print, a map or a page of text.

> Needs the camera subboard (OV3640 or SC101IOT) in the left slot.

### Five filters

- **1-BIT:** two-colour dithering with Threshold, Bayer, Floyd–Steinberg or Atkinson.
- **HALFTONE:** a rotated print screen of dots, lines, squares or diamonds.
- **CELLS:** Voronoi cells in continuous tone, tonal steps or dragonfly-wing veins.
- **TOPO:** contour lines or bands of the image "terrain", like a topographic map.
- **ASCII:** text-mode glyph art whose strokes follow the contours.

Every filter draws in two colours (ink and paper) from seven palettes: Ink, Mono, Cyanotype, Riso, Moss, Sepia and Amber, each with Invert. Choices such as the dithering method are buttons, values such as cell size are sliders, and everything is remembered across restarts.

### Gallery

- Tap the counter tile to see all photos, newest first.
- Open a photo and swipe left or right to browse; the photo follows your finger, and browsing wraps around from the last photo to the first.
- Give a photo a title with the on-screen keyboard, or delete it (the camera asks first).
- Photos are lossless PNGs in the app's own flash partition (about 7.9 MB, up to 999 photos). Your Vibe Mode files are never touched.

### Wi-Fi sharing

Tap **Wi-Fi** in the gallery or **Share** on a photo. The camera joins the Wi-Fi network saved in Vibe Mode and shows its address, for example `http://192.168.1.12`, with a QR code. Scan the code with your phone camera or type the address in any browser on the same network. The web gallery shows every photo and lets you download one, a selection or all of them as a ZIP, rename and delete. The Wi-Fi password stays on the device: it is kept in memory only and never shown or logged.

### How to use

1. Insert the camera subboard in the left slot and start Nature Cam.
2. Swipe left or right on the preview (or tap ‹ ›) to change the filter.
3. Tap ≡ to adjust the filter, pick a palette or invert the colours. Turned the camera away from you? Tap ⇄ to mirror the image.
4. Press the shutter or the top (AI) button to take a photo.
5. Tap the counter tile to open the gallery.

### Compatibility

- ESP-Mosaico (ESP32-S31) with 16 MB PSRAM or more, Vibe Mode 0.2 or later.
- Camera subboard OV3640 or SC101IOT (tested with SC101IOT) in the left slot.
- Wi-Fi sharing needs a Wi-Fi network saved in Vibe Mode.
- Install with System Update the first time: it adds the photos partition.
- Built with ESP-IDF commit 7b9cc1ac and ESP-GSP 1.5.1.

### Source code

Full source, simulator support and build instructions are on GitHub (link above). Licensed under Apache 2.0.
```
