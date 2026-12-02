# app_photos

Photo storage for Nature Cam on the application-owned `photos` partition
(FAT + wear levelling, mounted at `/photos`):

- `DCIM/IMG_0001.PNG`: lossless palette PNG (the filters draw with a handful
  of colours, so a photo is a few KB to a few tens of KB). Older `IMG_0001.JPG` photos
  remain readable.
- `THM/IMG_0001.JPG`: 160x160 JPEG thumbnail, rebuilt on demand when missing.
- `CATALOG.BIN`: titles and the filter/palette of each photo, written through
  `CATALOG.TMP` and renamed, so a power cut keeps the previous catalogue.

The ESP-Mosaico NAND holds the Vibe Mode LittleFS volume (downloaded Ideas and
system updates). This app never mounts or writes the NAND. The `photos`
partition lies after the retained 2 MB prefix, so it is part of the
application layout; installing the app with `iris system-update` creates it.
An unreadable `photos` volume is formatted; no other partition is touched.

- Single instance; every function takes an internal mutex.
- Index 0 is the oldest photo; serial numbers keep increasing after deletes.
- `app_photos_save()` returns `ESP_ERR_NO_MEM` when fewer than 160 KB would
  remain free or 999 photos are stored.
- `app_photos_rename()` sets a UTF-8 title (up to 63 bytes); an empty title
  restores the `IMG_0001` name. Files keep their serial names on disk.

Dependencies: `fatfs`, `wear_levelling`, `vfs`, `espressif/libpng`,
`espressif/esp_new_jpeg` (thumbnails and legacy JPEG photos).
