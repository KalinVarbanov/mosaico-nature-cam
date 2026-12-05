# app_filters

Portable generative photo filters for Nature Cam. Plain C99 with `libm` only:
no ESP-IDF, FreeRTOS or GSP. The same sources are built into the firmware and
into the PC simulator backend.

## Filters

| Id | Name | Algorithm | Parameters (persisted order) |
| --- | --- | --- | --- |
| `NC_FILTER_DITHER` | 1-BIT | Threshold / Bayer 8x8 / Floyd–Steinberg / Atkinson | Method, Pixel, Contrast, Level |
| `NC_FILTER_HALFTONE` | HALFTONE | Rotated amplitude-modulated screen | Shape, Cell, Angle, Contrast |
| `NC_FILTER_STIPPLE` | STIPPLE | Tone-weighted random dots | Density, Dot, Gamma, Contrast, Motion |
| `NC_FILTER_CELLS` | CELLS | Jittered-grid Voronoi; tone, steps or veins (monochrome) | Fill, Cell, Organic, Edge |
| `NC_FILTER_GRAIN` | GRAIN | Streamlines along contours mixed with value noise | Spacing, Length, Wind, Width, Contrast |
| `NC_FILTER_RETIRED_5` | – | No filter (CORAL until 1.0.2); the id stays reserved because ids are stored in looks and photo metadata | – |
| `NC_FILTER_TOPO` | TOPO | Iso-lines / bands of the smoothed luminance | Mode, Levels, Smooth, Width, Contrast |
| `NC_FILTER_SUNFLOWER` | SUNFLOWER | Vogel phyllotaxis, dot size from tone | Seeds, Size, Angle, Contrast, Shape |
| `NC_FILTER_ASCII` | ASCII | 8x8 glyph font, tone ramps, contour strokes | Charset, Cell, Contrast, Edges |

The camera offers only the filters in `ACTIVE[]` (`nc_active_filter*()`); the
others stay buildable and covered by the host test. Every filter is
monochrome: it draws only with the palette's ink and paper (and mixes of them).

`nc_filter_desc()` describes every parameter (range, step, decimals, unit,
choice labels). Values are integers; a real value is `value / 10^decimals`.
Appending parameters is compatible with stored looks; reordering is not
(bump the stored version in `app_camera`).

## Contract

- `nc_engine_create()` allocates about 2.4 MB through the caller's allocator
  (PSRAM on the device). `nc_engine_render()` never allocates.
- Source and destination are 480x480 native little-endian RGB565;
  `nc_engine_render_src()` accepts a smaller square preview source.
- The target is slow at libm trig/floor calls and at full-frame PSRAM passes:
  use `nc_floori()`, `nc_fast_sin()`/`nc_fast_cos()`, integer inner loops and
  as few full-resolution passes as possible.
- `NC_QUALITY_PREVIEW` works at 240x240 and upscales; `NC_QUALITY_CAPTURE`
  works at 480x480. Spatial parameters are in 480-space pixels, so both look alike.
- Rendering is stateless between calls; the retired id 5 returns -1.
- `nc_look_t.mirror` is carried for the platform (it flips the source); the
  engine ignores it. It occupies former padding, so stored looks keep their size.
- One engine per task; the engine is not thread safe. Descriptor and palette
  tables are immutable and may be read from any task.

## Host check

```sh
gcc -O2 -Iinclude -I. test/host_render.c nc_*.c -lm -o host_render
python test/make_source.py source src.rgb565 [photo.jpg]
./host_render src.rgb565 out/        # timing + every parameter extreme
python test/make_source.py sheet out/ sheet.png
```
