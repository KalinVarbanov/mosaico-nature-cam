// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Photo store on the application-owned "photos" FAT partition: lossless
 * palette PNG photos, JPEG thumbnails and a catalogue of titles and look.
 * Single instance; every function is thread safe (internal mutex). Index 0 is
 * the oldest photo; serials are stable identifiers. Contracts: ../README.md. */

#define APP_PHOTOS_MAX          999
#define APP_PHOTOS_FRAME        480     /* stored photo side */
#define APP_PHOTOS_THUMB        136     /* thumbnail side */
#define APP_PHOTOS_TITLE_MAX    64      /* UTF-8 bytes incl. NUL (24+ characters) */

typedef enum {
    APP_PHOTO_PNG = 0,
    APP_PHOTO_JPEG,                     /* photos taken before PNG storage */
} app_photo_format_t;

typedef enum {
    APP_PHOTO_FILE_IMAGE = 0,
    APP_PHOTO_FILE_THUMB,
} app_photo_file_t;

typedef struct {
    uint32_t serial;                    /* IMG_<serial> */
    app_photo_format_t format;
    uint8_t filter;                     /* nc_filter_t at capture, 0xFF unknown */
    uint8_t palette;                    /* palette index at capture, 0xFF unknown */
    uint32_t size_bytes;                /* image file size */
    char title[APP_PHOTOS_TITLE_MAX];   /* user title, "" when unnamed */
} app_photo_meta_t;

/** Mount (formatting an unreadable volume of this partition only) and scan. */
esp_err_t app_photos_init(void);
uint32_t app_photos_count(void);
esp_err_t app_photos_get_meta(uint32_t index, app_photo_meta_t *out);
/** Index of the photo with serial, or -1. */
int app_photos_find(uint32_t serial);
/** Title if set, else "IMG_0001". */
void app_photos_display_name(const app_photo_meta_t *meta, char *out, size_t size);

/** Store a 480x480 RGB565 frame as palette PNG plus thumbnail. ESP_ERR_NO_MEM
 *  when the volume or catalogue is full. Encodes outside the lock. */
esp_err_t app_photos_save_frame(const uint16_t *rgb565, uint8_t filter, uint8_t palette,
                                uint32_t *out_serial);
/** Decode a photo into a 480x480 RGB565 buffer. */
esp_err_t app_photos_load_frame(uint32_t index, uint16_t *rgb565);
/** Decode the thumbnail into a 136x136 RGB565 buffer (creates it if missing). */
esp_err_t app_photos_load_thumb(uint32_t index, uint16_t *rgb565);
/** Set or clear (title "" or NULL) the title. Trims to APP_PHOTOS_TITLE_MAX-1 bytes on a UTF-8 boundary. */
esp_err_t app_photos_rename(uint32_t index, const char *title);
esp_err_t app_photos_delete(uint32_t index);

/** Read part of a stored file (for streaming it elsewhere). Opens and closes
 *  the file per call so a concurrent delete is safe; returns ESP_ERR_NOT_FOUND
 *  when the photo is gone. *out_total receives the file size. */
esp_err_t app_photos_read_file(uint32_t serial, app_photo_file_t kind, size_t offset, void *buf,
                               size_t len, size_t *out_read, size_t *out_total);

esp_err_t app_photos_storage(uint64_t *out_used, uint64_t *out_total);

#ifdef __cplusplus
}
#endif
