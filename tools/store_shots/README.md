# Store images

Renders the screenshots, cover and icon in `release/images/` from the real UI
running in the PC simulator. The scenes are procedural (no third-party photos).

1. Draw the scenes (PNG for reference, raw RGB565 for the simulator):

   ```sh
   python tools/store_shots/make_sources.py <work>/src
   ```

2. Start the simulator with the scenes as the camera source. Each capture moves
   to the next scene, so the gallery fills with different photos:

   ```powershell
   $env:NC_SIM_SOURCE = "<work>\src\coneflower.rgb565;<work>\src\mountains.rgb565;<work>\src\heron.rgb565"
   python mosaico.py project sim --project projects/nature_cam --interactive
   ```

3. In the browser preview, set up each screen and save the 480x480 canvas as
   `<work>/raw/<name>.png` (for example with `canvas.toDataURL()`). The names
   `make_assets.py` expects are listed in its `SHOTS` table.

4. Optional web gallery shots: build `components/app_filters/test/host_render.c`,
   render each scene into `<work>/web/<scene>/`, then run
   `python tools/store_shots/web_mock.py components/app_share/www/index.html <work>/web`
   and capture `http://127.0.0.1:3298/` at a 390x780 phone viewport as
   `<work>/raw/web_grid.*` and, with a photo open, `web_photo.*`.

5. Compose the published images:

   ```sh
   python tools/store_shots/make_assets.py <work>/raw release/images <regular.ttf> <bold.ttf>
   ```

   The 1.0.0 images used Segoe UI (`segoeui.ttf`, `segoeuib.ttf`).
