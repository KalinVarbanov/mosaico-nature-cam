# app_camera

Device adapter for Nature Cam. It owns the camera pipeline and implements the
platform hooks used by `app_nature_cam`.

- Opens the OV3640 / SC101IOT subboard in the **left** slot through
  `mosaico_module_camera`, retrying every 0.5 s (plus the 1.5 s discovery
  timeout) until a module is present, so a camera plugged in later starts by
  itself. Each change is reported with `app_nature_cam_set_camera_state()`:
  no module (claim timed out), not enough memory, or a module that does not
  stream.
- The sensor runs at 1280x720. The stack needs three frames of DMA-capable
  PSRAM (two capture buffers and the DVP backup frame), 5.5 MB in all. The
  camera is opened only when the free PSRAM and its largest block allow it;
  otherwise, or on `ENOMEM` at stream start, the state is "not enough memory".
  Failures log the free PSRAM and largest block. (Free-size queries use
  `MALLOC_CAP_SPIRAM` alone: on the ESP32-S31 a query with `MALLOC_CAP_DMA`
  returns 0 for PSRAM.) A smaller fallback mode is not possible through
  esp_video: it accepts only the format the sensor driver started with.
- If the pipeline buffers themselves cannot be allocated, `app_camera_init()`
  still fills the hooks and returns `ESP_ERR_NO_MEM`; the UI starts, shows "Not
  enough memory", and the gallery and sharing keep working.
- When frames stop arriving the stream is restarted twice, then the camera is
  closed and reopened from scratch (this also covers a removed module).
- While the live view is paused (gallery, viewer, share screen) the camera is
  closed, so its 4.9 MB of frames are free for the gallery; it reopens in about
  0.3 s when the live view resumes. For the first 2 s after resuming a memory
  shortage is reported as "starting" and retried every 60 ms, because the UI
  frees its gallery buffers just after the camera screen returns. Together
  with the controller's on-demand gallery buffers this fits a 16 MB PSRAM
  board (ESP32-S31NRV16): about 2.2 MB stay free with the camera running.
- Converts each UYVY frame with the PPA: centre crop 640x640, rotate 270°,
  mirror Y, scale to 480x480 RGB565 (same geometry as the BSP
  `camera_photo_app` example). The look's `mirror` flag adds mirror X for the
  camera turned away from the user (applied from the next frame, at no cost).
- For previews the PPA scales straight to a 240x240 source (640 crop x 3/8),
  which `nc_engine_render_src()` filters at preview quality; captures use a
  480x480 source. The rendered frame is lent to GSP. Two preview buffers alternate; a buffer is reused only after
  its release callback.
- Capture: renders at capture quality, shows the still and stores it with
  `app_photos` as a lossless palette PNG (libpng and zlib run on the capture
  task, hence its 12 KB stack).
- Share hooks start and stop `app_share` (Wi-Fi gallery) and report its state.
- The AI (top) button is a physical shutter (single click).
- Looks are stored in NVS namespace `nature_cam`, key `look` (versioned blob).

Dependencies: `app_nature_cam`, `app_filters`, `app_photos`, `esp-mosaico-bsp`,
`app_share`, `mosaico_module_camera`, `esp_driver_ppa`, `nvs_flash`.

## Camera stack versions

`esp_video` is pinned to 2.4.1 (with `esp_cam_sensor` 2.4.0) in
`main/idf_component.yml`. With `esp_video` 2.6.0 / `esp_cam_sensor` 2.7.0 the
SC101IOT sensor answered on SCCB but never drove PCLK, VSYNC or data (verified
by sampling the DVP pins), so every frame timed out. The camera module itself
is the project-local copy in `components/mosaico_module_camera` (see its
`LOCAL_COPY.md`).

## Measured performance (SC101IOT, 1280x720 @ 25 fps)

Preview render per frame at default settings (one real frame through each filter):

| Filter | Render | | Filter | Render |
| --- | --- | --- | --- | --- |
| ASCII | 16 ms | | TOPO | 37 ms |
| 1-BIT | 29 ms | | CELLS | 88 ms |
| HALFTONE | 38 ms | | | |

Hidden filters: SUNFLOWER 17 ms, GRAIN 51 ms, STIPPLE 50 ms.
The display is the frame-rate ceiling: about 14-15 fps for the light filters,
with TE compose overlap enabled in `app_display`. Build with
`-DNC_BOOT_BENCHMARK=1` (target_compile_definitions on this component) to log
per-filter stage timings at boot; the 5 s preview log splits each frame into
camera grab, filter render and display wait.

## Threading and memory

Single instance. `nc_pipeline` runs on core 1 at priority 2, below the GSP
render task (4) so touch and UI updates always preempt filtering. It owns the
camera, PPA client, filter engine and all frame buffers (~4.9 MB of
filter and preview buffers, plus ~4.9 MB of camera frames while it is open). Hooks run on the GSP task; `photo_load` reuses the JPEG staging buffer,
which is safe because the controller never opens the gallery during a capture
and the pipeline is paused while the gallery is open.

Before any software restart, stop requesting frames and return borrowed camera
frames (see the camera component README); this app does not restart itself.
