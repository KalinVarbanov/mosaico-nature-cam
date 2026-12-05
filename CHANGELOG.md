# Changelog

## 1.0.3

- Fixed: "Not enough memory" on boards with 16 MB PSRAM (IDEA Center review:
  `camera start failed: ESP_ERR_NO_MEM (PSRAM free 4400 KB)`). The camera is
  closed while the gallery, viewer or share screen is open and reopens in
  about 0.3 s; the gallery's 2.7 MB of buffers are allocated only while it is
  open. With 16 MB, 2.2 MB stay free with the camera running.
- New: ⇄ button on the camera screen mirrors the image for the camera turned
  away from you (live view and photos; remembered).
- The gallery viewer wraps around: after the oldest photo comes the newest and
  back.
- Fixed: the gallery tile on the camera screen did not update after the first
  picture it showed (blank after starting with no photos).
- Removed the hidden CORAL filter (its filter id stays reserved, so saved
  looks and photo metadata are unaffected).
- Startup logs the free PSRAM after each stage.

## 1.0.2

- Fixed: swiping between photos in the gallery viewer changed the title and
  counter but not the picture (the viewer had a single frame that GSP never
  released).
- Camera messages on the live view: no camera module in the LEFT slot (a module
  plugged in later starts by itself), not enough memory, camera not responding.
  The gallery and sharing keep working without a camera.
- Memory: the camera checks for its 5.5 MB of PSRAM before starting and shows
  "Not enough memory" instead of a black live view; failures log the free
  memory and largest block. Reported by the IDEA Center review ("no mem for
  DVP backup buffer").
- A stalled camera is reopened from scratch after two stream restarts.
- Simulator: `NC_SIM_CAMERA` shows the camera messages.

## 1.0.1

- Fixed: the Invert button lost its label when switched on (white text on a
  white fill). The on state now matches the selected option buttons.
- New store images made from real photos.
- Simulator: `NC_SIM_LOOK` sets the starting look and `NC_SIM_GALLERY`
  pre-fills the gallery.

## 1.0.0

First release: five filters (1-BIT, HALFTONE, CELLS, TOPO, ASCII), seven
palettes, on-device PNG gallery with rename and delete, Wi-Fi sharing to a web
gallery.
