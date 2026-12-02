# Application development

Read the owning component and its README before editing. Keep `main` as the
device composition root, and keep `app_filters` and `app_nature_cam` portable
between device and PC (no ESP-IDF, FreeRTOS or board APIs in them).

- `app_filters` is plain C with libm only. Check filter changes with the host
  test in `components/app_filters/test/` before building firmware.
- `app_nature_cam/ui/main.json` is generated: edit `tools/gen_scene.py`, re-run
  it and commit both outputs.
- Device behaviour lives in `app_camera` (camera, PPA, JPEG, NVS, AI button)
  and `app_photos` (the app-owned `photos` partition). Never mount or write the
  Vibe Mode NAND volume from this app.
- `components/mosaico_module_camera` is a temporary project-local copy of the
  BSP camera module with an upstream fix; see its `LOCAL_COPY.md` before
  editing or removing it. `esp_video` is pinned in `main/idf_component.yml`
  because newer camera stacks delivered no SC101IOT frames.

Wi-Fi sharing (`app_share`) reads the Vibe Mode Wi-Fi settings through
`app_config` (the public `mosaico_shared_get()` API), read only. Keep
credentials out of source, logs and UI, hold them in RAM only, and never write
back shared settings.

Store images come from `tools/store_shots/` (see its README); regenerate them
after visible UI changes and keep `release/` in step with the version in
`CMakeLists.txt`.

Declare CMake dependencies explicitly and run focused behaviour checks. Device
operations use the consuming workspace's `mosaico.py`; preserve credentials,
identity and user data.
