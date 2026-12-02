# Store images

Builds `release/images/`: six 1920x1080 images and a 64x64 icon. Every filtered
picture comes from the real filter engine, and the camera screens come from the
real UI running in the PC simulator.

| File | Shows |
| --- | --- |
| `cover.jpg` | Title, the live 1-BIT view and the source photo |
| `02_photo_to_art.png` | One photo split into camera image and 1-BIT |
| `03_filters.png` | The five filters on five subjects |
| `04_palettes.png` | One look in all seven palettes |
| `05_controls.png` | Live view and the settings sheet |
| `06_gallery_share.png` | Gallery, share screen with QR code, web gallery on a phone |

The source photos are the author's own and are not in the repository
(`photos/` is git-ignored because camera JPEGs carry GPS EXIF). Only 480x480
re-encoded crops, without metadata, end up in the published images.
`looks.json` records the crops and every look, so the set can be rebuilt from
the same photos.

1. Build the look renderer (MSYS2 MinGW64 gcc on Windows):

   ```sh
   cd tools/store_shots
   gcc -O2 -I../../components/app_filters/include -I../../components/app_filters \
       render_look.c ../../components/app_filters/nc_*.c -lm -o <work>/render_look
   ```

2. Crop the photos and render the looks, the palette strip and the simulator
   settings:

   ```sh
   python tools/store_shots/render_set.py tools/store_shots/photos <work>/render_look <work>/set
   ```

3. Start the simulator with the values from `<work>/set/sim_env.txt` and a
   starting look, for example the 1-BIT Cyanotype inverted moth:

   ```powershell
   $env:NC_SIM_SOURCE = "<from sim_env.txt>"
   $env:NC_SIM_GALLERY = "<from sim_env.txt>"
   $env:NC_SIM_LOOK = "0,2,1,3,2,15,0"
   python mosaico.py project sim --project projects/nature_cam --interactive
   ```

   In the browser preview, save the 480x480 canvas (`canvas.toDataURL()`) into
   `<work>/cap/` as `live_1bit` (the starting look), `live_1bit_amber` (same
   filter, Amber, no invert), `settings_1bit` (≡ open), `gallery` and `share`
   (Share on a photo, after it connects).

4. Run `python tools/store_shots/web_mock.py components/app_share/www/index.html <work>/set/manifest.json`
   and screenshot `http://127.0.0.1:3298/` at a 390x780 viewport (2x) as
   `<work>/cap/web_grid.jpg`.

5. Compose:

   ```sh
   python tools/store_shots/make_assets.py <work>/set <work>/cap release/images \
       segoeui.ttf segoeuib.ttf segoeuil.ttf
   ```

   The 1.0 images used Segoe UI from `C:\Windows\Fonts`.
