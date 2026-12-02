# app_share

Wi-Fi photo sharing for Nature Cam. While the share screen is open it joins
the Wi-Fi network saved in Vibe Mode (`app_config`, read only, kept in RAM),
serves a gallery web page and announces `naturecam.local` (mDNS delegate host,
so ESP-Iris keeps its own hostname). The QR code on the device carries the
numeric address (`http://<ip>/`), which phones open without mDNS.

| Endpoint | Purpose |
| --- | --- |
| `GET /` | Embedded page (`www/index.html`) |
| `GET /api/photos` | JSON: storage use and photos (newest first: id = serial, name, filter, palette, size, format) |
| `GET /thumb/<id>` | Thumbnail JPEG (rebuilt on demand for old photos) |
| `GET /photo/<id>[?dl=1]` | Photo; `dl=1` adds a download name (title, UTF-8) |
| `GET /zip[?ids=1,2]` | Stored ZIP streamed in one pass (data descriptors), all photos without `ids` |
| `POST /api/rename` | `id=<n>&name=<urlencoded>`; empty name restores `IMG_` |
| `POST /api/delete` | `ids=1,2,3` |

Dependencies: `app_photos`, `app_config`, `app_filters` (names), `esp_wifi`,
`esp_http_server`, `espressif/mdns`, `espressif/qrcode`, `zlib` (CRC-32).

## Lifetime and threading

Single instance. `app_share_start()` is asynchronous: the default event loop
drives connect, retries (8) and a 20 s timeout; on an address it starts the
HTTP server, registers mDNS and builds the QR code. `app_share_stop()` stops
the server (waiting for in-flight requests), removes the mDNS host and stops
Wi-Fi. `app_share_status()` copies the state under a mutex from any task.
Files are streamed in 8 KB chunks through `app_photos_read_file()`, which
reopens the file per chunk, so a delete from the device or another browser is
safe. The camera preview is paused while sharing (the controller does this).

Credentials are never logged, are zeroised after use and are set with
`WIFI_STORAGE_RAM`, so the shared Vibe Mode configuration is not copied.
