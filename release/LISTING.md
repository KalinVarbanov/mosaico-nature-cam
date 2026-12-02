# IDEA Center listing: Nature Cam 1.0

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

1. `images/cover.jpg` (1920×1080, cover)
2. `images/1bit_cyanotype.png`
3. `images/halftone_ink.png`
4. `images/cells_moss.png`
5. `images/topo_bands_sepia.png`
6. `images/ascii_ink.png`
7. `images/settings_1bit.png`
8. `images/gallery.png`
9. `images/viewer.png`
10. `images/share.png`
11. `images/web_gallery.png`

Also available: `1bit_ink.png`, `halftone_amber.png`, `cells_ink.png`,
`topo_lines_riso.png`, `settings_halftone.png`, `settings_cells.png`,
`settings_topo.png`, `settings_ascii.png`, `web_photo.png`, `icon_64.png`.

The screenshots are rendered by the real UI in the PC simulator on procedural
scenes; see `tools/store_shots/`.

## Software Files

`nature-cam-1.0.0.irisfw` (Vibe Mode 0.2 System Update bundle, 1,599,433 bytes,
SHA-256 `681f9082013152100c0f0b92c597994189ec1eae2cf1336ed3d687e156c60461`)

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
- Open a photo and swipe left or right to browse; the photo follows your finger.
- Give a photo a title with the on-screen keyboard, or delete it (the camera asks first).
- Photos are lossless PNGs in the app's own flash partition (about 7.9 MB, up to 999 photos). Your Vibe Mode files are never touched.

### Wi-Fi sharing

Tap **Wi-Fi** in the gallery or **Share** on a photo. The camera joins the Wi-Fi network saved in Vibe Mode and shows its address, for example `http://192.168.1.12`, with a QR code. Scan the code with your phone camera or type the address in any browser on the same network. The web gallery shows every photo and lets you download one, a selection or all of them as a ZIP, rename and delete. The Wi-Fi password stays on the device: it is kept in memory only and never shown or logged.

### How to use

1. Insert the camera subboard in the left slot and start Nature Cam.
2. Swipe left or right on the preview (or tap ‹ ›) to change the filter.
3. Tap ≡ to adjust the filter, pick a palette or invert the colours.
4. Press the shutter or the top (AI) button to take a photo.
5. Tap the counter tile to open the gallery.

### Compatibility

- ESP-Mosaico (ESP32-S31), Vibe Mode 0.2 or later.
- Camera subboard OV3640 or SC101IOT (tested with SC101IOT) in the left slot.
- Wi-Fi sharing needs a Wi-Fi network saved in Vibe Mode.
- Install with System Update the first time: it adds the photos partition.
- Built with ESP-IDF commit 7b9cc1ac and ESP-GSP 1.5.1.

### Source code

Full source, simulator support and build instructions are on GitHub (link above). Licensed under Apache 2.0.
```
