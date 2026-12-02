// SPDX-License-Identifier: Apache-2.0
/* Photo store: palette PNG photos (lossless; the filters draw with few
 * colours), JPEG thumbnails and a small catalogue of titles and look. */
#include "app_photos.h"

#include <dirent.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_jpeg_dec.h"
#include "esp_jpeg_enc.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "png.h"
#include "wear_levelling.h"

#define BASE_PATH           "/photos"
#define PARTITION_LABEL     "photos"
#define DCIM_PATH           BASE_PATH "/DCIM"
#define THUMB_PATH          BASE_PATH "/THM"
#define CATALOG_PATH        BASE_PATH "/CATALOG.BIN"
#define CATALOG_TMP         BASE_PATH "/CATALOG.TMP"
#define CATALOG_MAGIC       0x5441434Eu     /* "NCAT" */
#define CATALOG_VERSION     1u
#define MIN_FREE_BYTES      (160u * 1024u)  /* room for one more photo, thumb and FAT slack */
#define PATH_LEN            48
#define FRAME_PIXELS        (APP_PHOTOS_FRAME * APP_PHOTOS_FRAME)
#define THUMB_PIXELS        (APP_PHOTOS_THUMB * APP_PHOTOS_THUMB)
#define THUMB_JPEG_MAX      (48u * 1024u)
#define THUMB_QUALITY       80
#define PNG_COMPRESSION     5
#define LEGACY_JPEG_MAX     (320u * 1024u)

static const char *TAG = "app_photos";

typedef struct {
    uint16_t serial;
    uint8_t filter;
    uint8_t palette;
    char title[APP_PHOTOS_TITLE_MAX];
} catalog_rec_t;

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t count;
} catalog_hdr_t;

/* Module-owned state. recs[] is sorted by serial (oldest first). The encoder
 * scratch is guarded by enc_lock so a capture can encode without holding the
 * catalogue lock that the UI and web server need. */
static struct {
    SemaphoreHandle_t lock;
    SemaphoreHandle_t enc_lock;
    wl_handle_t wl;
    bool mounted;
    app_photo_meta_t *recs;         /* APP_PHOTOS_MAX entries, PSRAM */
    uint32_t count;
    uint32_t next_serial;
    catalog_rec_t *cat_io;          /* catalogue staging, APP_PHOTOS_MAX entries */
    uint32_t *color_seen;           /* 65536-bit set of RGB565 colours */
    uint8_t *color_index;           /* RGB565 -> palette index */
    uint8_t *row;                   /* encoder row, 3 * 480 bytes */
    uint16_t *thumb;                /* encoder thumbnail, 136^2 RGB565 */
    uint8_t *thumb_jpeg;            /* encoder thumbnail JPEG */
    png_color pal[256];             /* encoder palette */
} s = { .wl = WL_INVALID_HANDLE };

static void *psram(size_t size)
{
    return heap_caps_calloc(1, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

static void image_path(const app_photo_meta_t *m, char *out, size_t size)
{
    snprintf(out, size, DCIM_PATH "/IMG_%04u.%s", (unsigned)m->serial, m->format == APP_PHOTO_PNG ? "PNG" : "JPG");
}

static void thumb_path(uint32_t serial, char *out, size_t size)
{
    snprintf(out, size, THUMB_PATH "/IMG_%04u.JPG", (unsigned)serial);
}

void app_photos_display_name(const app_photo_meta_t *meta, char *out, size_t size)
{
    if (!out || !size) {
        return;
    }
    if (!meta) {
        out[0] = '\0';
    } else if (meta->title[0]) {
        snprintf(out, size, "%s", meta->title);
    } else {
        snprintf(out, size, "IMG_%04u", (unsigned)meta->serial);
    }
}

/* Copy src into dst (capacity cap) without splitting a UTF-8 sequence; strips
 * control characters and path separators. */
static void copy_title(char *dst, size_t cap, const char *src)
{
    size_t o = 0;
    for (size_t i = 0; src && src[i] && o + 1 < cap;) {
        const unsigned char c = (unsigned char)src[i];
        const size_t len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
        if (o + len >= cap) {
            break;
        }
        if (c < 0x20 || c == '/' || c == '\\' || c == 0x7F) {
            ++i;
            continue;
        }
        memcpy(dst + o, src + i, len);
        o += len;
        i += len;
    }
    while (o > 0 && dst[o - 1] == ' ') {
        --o;
    }
    dst[o] = '\0';
}

/* ------------------------------------------------------------------ catalogue */

static esp_err_t catalog_save_locked(void)
{
    for (uint32_t i = 0; i < s.count; ++i) {
        s.cat_io[i] = (catalog_rec_t) {
            .serial = (uint16_t)s.recs[i].serial,
            .filter = s.recs[i].filter,
            .palette = s.recs[i].palette,
        };
        memcpy(s.cat_io[i].title, s.recs[i].title, sizeof(s.cat_io[i].title));
    }
    FILE *f = fopen(CATALOG_TMP, "wb");
    ESP_RETURN_ON_FALSE(f, ESP_FAIL, TAG, "open catalogue");
    const catalog_hdr_t hdr = { CATALOG_MAGIC, CATALOG_VERSION, s.count };
    bool ok = fwrite(&hdr, sizeof(hdr), 1, f) == 1 &&
              fwrite(s.cat_io, sizeof(catalog_rec_t), s.count, f) == s.count;
    ok = (fclose(f) == 0) && ok;
    if (!ok) {
        (void)unlink(CATALOG_TMP);
        return ESP_FAIL;
    }
    (void)unlink(CATALOG_PATH);  /* FAT rename does not replace */
    return rename(CATALOG_TMP, CATALOG_PATH) == 0 ? ESP_OK : ESP_FAIL;
}

static void catalog_merge(void)
{
    FILE *f = fopen(CATALOG_PATH, "rb");
    if (!f) {
        f = fopen(CATALOG_TMP, "rb");   /* interrupted save */
    }
    if (!f) {
        return;
    }
    catalog_hdr_t hdr;
    if (fread(&hdr, sizeof(hdr), 1, f) == 1 && hdr.magic == CATALOG_MAGIC && hdr.version == CATALOG_VERSION &&
            hdr.count <= APP_PHOTOS_MAX) {
        const size_t n = fread(s.cat_io, sizeof(catalog_rec_t), hdr.count, f);
        for (size_t c = 0; c < n; ++c) {
            for (uint32_t i = 0; i < s.count; ++i) {
                if (s.recs[i].serial == s.cat_io[c].serial) {
                    s.recs[i].filter = s.cat_io[c].filter;
                    s.recs[i].palette = s.cat_io[c].palette;
                    s.cat_io[c].title[APP_PHOTOS_TITLE_MAX - 1] = '\0';
                    copy_title(s.recs[i].title, sizeof(s.recs[i].title), s.cat_io[c].title);
                    break;
                }
            }
        }
    }
    fclose(f);
}

static int cmp_serial(const void *a, const void *b)
{
    return (int)((const app_photo_meta_t *)a)->serial - (int)((const app_photo_meta_t *)b)->serial;
}

static esp_err_t scan(void)
{
    (void)mkdir(DCIM_PATH, 0775);
    (void)mkdir(THUMB_PATH, 0775);
    DIR *dir = opendir(DCIM_PATH);
    ESP_RETURN_ON_FALSE(dir, ESP_FAIL, TAG, "open " DCIM_PATH);
    s.count = 0;
    s.next_serial = 1;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL && s.count < APP_PHOTOS_MAX) {
        unsigned serial = 0;
        char ext[4] = "";
        if (sscanf(ent->d_name, "IMG_%4u.%3s", &serial, ext) != 2 || serial == 0 || serial > 9999) {
            continue;
        }
        const bool png = strcasecmp(ext, "PNG") == 0, jpg = strcasecmp(ext, "JPG") == 0;
        if (!png && !jpg) {
            continue;
        }
        app_photo_meta_t *m = &s.recs[s.count++];
        *m = (app_photo_meta_t) {
            .serial = serial, .format = png ? APP_PHOTO_PNG : APP_PHOTO_JPEG, .filter = 0xFF, .palette = 0xFF,
        };
        char path[PATH_LEN];
        image_path(m, path, sizeof(path));
        struct stat st;
        m->size_bytes = stat(path, &st) == 0 ? (uint32_t)st.st_size : 0;
        if (serial >= s.next_serial) {
            s.next_serial = serial + 1;
        }
    }
    closedir(dir);
    qsort(s.recs, s.count, sizeof(s.recs[0]), cmp_serial);
    catalog_merge();
    return ESP_OK;
}

esp_err_t app_photos_init(void)
{
    if (s.mounted) {
        return ESP_OK;
    }
    if (!s.lock) {
        s.lock = xSemaphoreCreateMutex();
        s.enc_lock = xSemaphoreCreateMutex();
        s.recs = psram(sizeof(app_photo_meta_t) * APP_PHOTOS_MAX);
        s.cat_io = psram(sizeof(catalog_rec_t) * APP_PHOTOS_MAX);
        s.color_seen = psram(65536 / 8);
        s.color_index = psram(65536);
        s.row = psram(3 * APP_PHOTOS_FRAME);
        s.thumb = psram(THUMB_PIXELS * sizeof(uint16_t));
        s.thumb_jpeg = psram(THUMB_JPEG_MAX);
        ESP_RETURN_ON_FALSE(s.lock && s.enc_lock && s.recs && s.cat_io && s.color_seen && s.color_index && s.row &&
                            s.thumb && s.thumb_jpeg, ESP_ERR_NO_MEM, TAG, "allocate");
    }
    /* Formatting is limited to this application's own partition; the Vibe
     * Mode NAND volume is never touched by this app. */
    const esp_vfs_fat_mount_config_t cfg = {
        .format_if_mount_failed = true,
        .max_files = 4,
        .allocation_unit_size = CONFIG_WL_SECTOR_SIZE,
    };
    ESP_RETURN_ON_ERROR(esp_vfs_fat_spiflash_mount_rw_wl(BASE_PATH, PARTITION_LABEL, &cfg, &s.wl), TAG,
                        "mount " PARTITION_LABEL);
    s.mounted = true;
    const esp_err_t err = scan();
    if (err != ESP_OK) {
        (void)esp_vfs_fat_spiflash_unmount_rw_wl(BASE_PATH, s.wl);
        s.mounted = false;
        return err;
    }
    uint64_t total = 0, free_bytes = 0;
    (void)esp_vfs_fat_info(BASE_PATH, &total, &free_bytes);
    ESP_LOGI(TAG, "%u photos, %u KB free of %u KB", (unsigned)s.count, (unsigned)(free_bytes / 1024),
             (unsigned)(total / 1024));
    return ESP_OK;
}

uint32_t app_photos_count(void)
{
    if (!s.mounted) {
        return 0;
    }
    xSemaphoreTake(s.lock, portMAX_DELAY);
    const uint32_t n = s.count;
    xSemaphoreGive(s.lock);
    return n;
}

esp_err_t app_photos_get_meta(uint32_t index, app_photo_meta_t *out)
{
    ESP_RETURN_ON_FALSE(out && s.mounted, ESP_ERR_INVALID_STATE, TAG, "state");
    xSemaphoreTake(s.lock, portMAX_DELAY);
    const esp_err_t err = index < s.count ? ESP_OK : ESP_ERR_NOT_FOUND;
    if (err == ESP_OK) {
        *out = s.recs[index];
    }
    xSemaphoreGive(s.lock);
    return err;
}

static int find_locked(uint32_t serial)
{
    for (uint32_t i = 0; i < s.count; ++i) {
        if (s.recs[i].serial == serial) {
            return (int)i;
        }
    }
    return -1;
}

int app_photos_find(uint32_t serial)
{
    if (!s.mounted) {
        return -1;
    }
    xSemaphoreTake(s.lock, portMAX_DELAY);
    const int i = find_locked(serial);
    xSemaphoreGive(s.lock);
    return i;
}

esp_err_t app_photos_storage(uint64_t *out_used, uint64_t *out_total)
{
    ESP_RETURN_ON_FALSE(out_used && out_total && s.mounted, ESP_ERR_INVALID_STATE, TAG, "state");
    uint64_t total = 0, free_bytes = 0;
    ESP_RETURN_ON_ERROR(esp_vfs_fat_info(BASE_PATH, &total, &free_bytes), TAG, "fat info");
    *out_total = total;
    *out_used = total - free_bytes;
    return ESP_OK;
}

/* ------------------------------------------------------------------ PNG */

typedef struct {
    jmp_buf jmp;
} png_err_ctx_t;

static void png_error_fn(png_structp png, png_const_charp msg)
{
    ESP_LOGW(TAG, "png: %s", msg);
    png_err_ctx_t *ctx = png_get_error_ptr(png);
    longjmp(ctx->jmp, 1);
}

static void png_warn_fn(png_structp png, png_const_charp msg)
{
    (void)png;
    (void)msg;
}

static inline void rgb565_to_888(uint16_t c, uint8_t *rgb)
{
    const uint8_t r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
    rgb[0] = (uint8_t)((r << 3) | (r >> 2));
    rgb[1] = (uint8_t)((g << 2) | (g >> 4));
    rgb[2] = (uint8_t)((b << 3) | (b >> 2));
}

/* Encode with the enc_lock held: palette of the distinct colours (1/2/4/8-bit
 * by count), or RGB when the frame has more than 256 colours. */
static esp_err_t write_png(const char *path, const uint16_t *px)
{
    memset(s.color_seen, 0, 65536 / 8);
    png_color *pal = s.pal;
    volatile int colors = 0;   /* volatile: live across setjmp below */
    for (int i = 0; i < FRAME_PIXELS; ++i) {
        const uint16_t c = px[i];
        uint32_t *w = &s.color_seen[c >> 5];
        const uint32_t bit = 1u << (c & 31);
        if (!(*w & bit)) {
            *w |= bit;
            if (colors < 256) {
                uint8_t rgb[3];
                rgb565_to_888(c, rgb);
                pal[colors] = (png_color) { rgb[0], rgb[1], rgb[2] };
                s.color_index[c] = (uint8_t)colors;
            }
            ++colors;
        }
    }
    const bool indexed = colors <= 256;
    const volatile int depth = !indexed ? 8 : colors <= 2 ? 1 : colors <= 4 ? 2 : colors <= 16 ? 4 : 8;

    FILE *f = fopen(path, "wb");
    ESP_RETURN_ON_FALSE(f, ESP_FAIL, TAG, "open %s", path);
    png_err_ctx_t ectx;
    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, &ectx, png_error_fn, png_warn_fn);
    png_infop info = png ? png_create_info_struct(png) : NULL;
    if (!png || !info || setjmp(ectx.jmp)) {
        png_destroy_write_struct(&png, &info);
        fclose(f);
        (void)unlink(path);
        return ESP_FAIL;
    }
    png_init_io(png, f);
    png_set_compression_level(png, PNG_COMPRESSION);
    png_set_IHDR(png, info, APP_PHOTOS_FRAME, APP_PHOTOS_FRAME, depth,
                 indexed ? PNG_COLOR_TYPE_PALETTE : PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE,
                 PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    if (indexed) {
        png_set_PLTE(png, info, pal, colors);
        png_set_filter(png, 0, PNG_FILTER_NONE);    /* best for palette images */
    }
    png_write_info(png, info);
    if (indexed && depth < 8) {
        png_set_packing(png);   /* rows hold one index byte per pixel */
    }
    for (int y = 0; y < APP_PHOTOS_FRAME; ++y) {
        const uint16_t *src = px + y * APP_PHOTOS_FRAME;
        if (indexed) {
            for (int x = 0; x < APP_PHOTOS_FRAME; ++x) {
                s.row[x] = s.color_index[src[x]];
            }
        } else {
            for (int x = 0; x < APP_PHOTOS_FRAME; ++x) {
                rgb565_to_888(src[x], &s.row[3 * x]);
            }
        }
        png_write_row(png, s.row);
    }
    png_write_end(png, info);
    png_destroy_write_struct(&png, &info);
    return fclose(f) == 0 ? ESP_OK : ESP_FAIL;
}

static esp_err_t read_png(const char *path, uint16_t *out)
{
    FILE *f = fopen(path, "rb");
    ESP_RETURN_ON_FALSE(f, ESP_ERR_NOT_FOUND, TAG, "open %s", path);
    /* Assigned after setjmp and freed on the error path: must be volatile. */
    uint8_t *volatile row = NULL;
    uint16_t *lut = calloc(256, sizeof(uint16_t));
    if (!lut) {
        fclose(f);
        return ESP_ERR_NO_MEM;
    }
    png_err_ctx_t ectx;
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, &ectx, png_error_fn, png_warn_fn);
    png_infop info = png ? png_create_info_struct(png) : NULL;
    if (!png || !info || setjmp(ectx.jmp)) {
        png_destroy_read_struct(&png, &info, NULL);
        free(row);
        free(lut);
        fclose(f);
        return ESP_FAIL;
    }
    png_init_io(png, f);
    png_read_info(png, info);
    png_uint_32 w = 0, h = 0;
    int depth = 0, type = 0;
    png_get_IHDR(png, info, &w, &h, &depth, &type, NULL, NULL, NULL);
    if (w != APP_PHOTOS_FRAME || h != APP_PHOTOS_FRAME) {
        png_error(png, "unexpected size");
    }
    const bool indexed = type == PNG_COLOR_TYPE_PALETTE;
    if (indexed) {
        png_colorp pal = NULL;
        int n = 0;
        png_get_PLTE(png, info, &pal, &n);
        for (int i = 0; i < n && i < 256; ++i) {
            lut[i] = (uint16_t)(((pal[i].red & 0xF8) << 8) | ((pal[i].green & 0xFC) << 3) | (pal[i].blue >> 3));
        }
        png_set_packing(png);
    } else {
        png_set_strip_16(png);
        png_set_strip_alpha(png);
        png_set_gray_to_rgb(png);
        png_set_expand(png);
    }
    png_read_update_info(png, info);
    row = malloc(png_get_rowbytes(png, info));
    if (!row) {
        png_error(png, "no memory");
    }
    for (png_uint_32 y = 0; y < h; ++y) {
        png_read_row(png, row, NULL);
        uint16_t *d = out + y * APP_PHOTOS_FRAME;
        if (indexed) {
            for (png_uint_32 x = 0; x < w; ++x) {
                d[x] = lut[row[x]];
            }
        } else {
            for (png_uint_32 x = 0; x < w; ++x) {
                const uint8_t *p = &row[3 * x];
                d[x] = (uint16_t)(((p[0] & 0xF8) << 8) | ((p[1] & 0xFC) << 3) | (p[2] >> 3));
            }
        }
    }
    png_destroy_read_struct(&png, &info, NULL);
    free(row);
    free(lut);
    fclose(f);
    return ESP_OK;
}

/* ------------------------------------------------------------------ JPEG */

static esp_err_t decode_jpeg(const uint8_t *data, size_t size, uint16_t *out, int want_side)
{
    jpeg_dec_config_t cfg = DEFAULT_JPEG_DEC_CONFIG();
    cfg.output_type = JPEG_PIXEL_FORMAT_RGB565_LE;
    jpeg_dec_handle_t dec = NULL;
    ESP_RETURN_ON_FALSE(jpeg_dec_open(&cfg, &dec) == JPEG_ERR_OK, ESP_FAIL, TAG, "jpeg_dec_open");
    jpeg_dec_io_t io = { .inbuf = (uint8_t *)data, .inbuf_len = (int)size, .outbuf = (uint8_t *)out };
    jpeg_dec_header_info_t hdr = { 0 };
    int out_len = 0;
    bool ok = jpeg_dec_parse_header(dec, &io, &hdr) == JPEG_ERR_OK && hdr.width == want_side &&
              hdr.height == want_side && jpeg_dec_get_outbuf_len(dec, &out_len) == JPEG_ERR_OK &&
              out_len <= want_side * want_side * 2;
    if (ok) {
        ok = jpeg_dec_process(dec, &io) == JPEG_ERR_OK;
    }
    jpeg_dec_close(dec);
    return ok ? ESP_OK : ESP_FAIL;
}

static esp_err_t read_whole(const char *path, size_t max, uint8_t **out, size_t *out_size)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return ESP_ERR_NOT_FOUND;
    }
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size <= 0 || (size_t)size > max) {
        fclose(f);
        return ESP_ERR_INVALID_SIZE;
    }
    uint8_t *buf = heap_caps_malloc((size_t)size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    const bool ok = buf && fread(buf, 1, (size_t)size, f) == (size_t)size;
    fclose(f);
    if (!ok) {
        free(buf);
        return ESP_FAIL;
    }
    *out = buf;
    *out_size = (size_t)size;
    return ESP_OK;
}

/* Box-filter 480 -> 136 into dst. */
static void make_thumb(const uint16_t *src, uint16_t *dst)
{
    for (int y = 0; y < APP_PHOTOS_THUMB; ++y) {
        const int y0 = y * APP_PHOTOS_FRAME / APP_PHOTOS_THUMB, y1 = (y + 1) * APP_PHOTOS_FRAME / APP_PHOTOS_THUMB;
        for (int x = 0; x < APP_PHOTOS_THUMB; ++x) {
            const int x0 = x * APP_PHOTOS_FRAME / APP_PHOTOS_THUMB, x1 = (x + 1) * APP_PHOTOS_FRAME / APP_PHOTOS_THUMB;
            uint32_t r = 0, g = 0, b = 0, n = 0;
            for (int yy = y0; yy < y1; ++yy) {
                const uint16_t *row = src + yy * APP_PHOTOS_FRAME;
                for (int xx = x0; xx < x1; ++xx) {
                    const uint16_t c = row[xx];
                    r += c >> 11;
                    g += (c >> 5) & 63;
                    b += c & 31;
                    ++n;
                }
            }
            dst[y * APP_PHOTOS_THUMB + x] = (uint16_t)(((r / n) << 11) | ((g / n) << 5) | (b / n));
        }
    }
}

/* With enc_lock held: encode s.thumb as JPEG and write it. */
static esp_err_t write_thumb(uint32_t serial)
{
    jpeg_enc_config_t cfg = DEFAULT_JPEG_ENC_CONFIG();
    cfg.width = APP_PHOTOS_THUMB;
    cfg.height = APP_PHOTOS_THUMB;
    cfg.src_type = JPEG_PIXEL_FORMAT_RGB565_LE;
    cfg.subsampling = JPEG_SUBSAMPLE_444;   /* 8x8 MCUs: 136 needs no padding */
    cfg.quality = THUMB_QUALITY;
    jpeg_enc_handle_t enc = NULL;
    ESP_RETURN_ON_FALSE(jpeg_enc_open(&cfg, &enc) == JPEG_ERR_OK, ESP_FAIL, TAG, "jpeg_enc_open");
    int size = 0;
    const jpeg_error_t jerr = jpeg_enc_process(enc, (const uint8_t *)s.thumb, THUMB_PIXELS * 2, s.thumb_jpeg,
                                               THUMB_JPEG_MAX, &size);
    jpeg_enc_close(enc);
    ESP_RETURN_ON_FALSE(jerr == JPEG_ERR_OK && size > 0, ESP_FAIL, TAG, "thumb encode %d", jerr);
    char path[PATH_LEN];
    thumb_path(serial, path, sizeof(path));
    FILE *f = fopen(path, "wb");
    ESP_RETURN_ON_FALSE(f, ESP_FAIL, TAG, "open thumb");
    const bool ok = fwrite(s.thumb_jpeg, 1, (size_t)size, f) == (size_t)size;
    return (fclose(f) == 0 && ok) ? ESP_OK : ESP_FAIL;
}

/* ------------------------------------------------------------------ API */

esp_err_t app_photos_save_frame(const uint16_t *rgb565, uint8_t filter, uint8_t palette, uint32_t *out_serial)
{
    ESP_RETURN_ON_FALSE(rgb565, ESP_ERR_INVALID_ARG, TAG, "frame");
    ESP_RETURN_ON_FALSE(s.mounted, ESP_ERR_INVALID_STATE, TAG, "not mounted");
    /* Reserve a serial under the catalogue lock, encode outside it. */
    xSemaphoreTake(s.lock, portMAX_DELAY);
    uint64_t total = 0, free_bytes = 0;
    esp_err_t err = (s.count >= APP_PHOTOS_MAX || s.next_serial > 9999 ||
                     esp_vfs_fat_info(BASE_PATH, &total, &free_bytes) != ESP_OK || free_bytes < MIN_FREE_BYTES)
                    ? ESP_ERR_NO_MEM : ESP_OK;
    const uint32_t serial = s.next_serial;
    if (err == ESP_OK) {
        ++s.next_serial;
    }
    xSemaphoreGive(s.lock);
    if (err != ESP_OK) {
        return err;
    }
    app_photo_meta_t m = { .serial = serial, .format = APP_PHOTO_PNG, .filter = filter, .palette = palette };
    char path[PATH_LEN];
    image_path(&m, path, sizeof(path));
    xSemaphoreTake(s.enc_lock, portMAX_DELAY);
    err = write_png(path, rgb565);
    if (err == ESP_OK) {
        make_thumb(rgb565, s.thumb);
        if (write_thumb(serial) != ESP_OK) {
            ESP_LOGW(TAG, "thumbnail for IMG_%04u failed; it is rebuilt on demand", (unsigned)serial);
        }
    }
    xSemaphoreGive(s.enc_lock);
    if (err != ESP_OK) {
        return err;
    }
    struct stat st;
    m.size_bytes = stat(path, &st) == 0 ? (uint32_t)st.st_size : 0;
    xSemaphoreTake(s.lock, portMAX_DELAY);
    s.recs[s.count++] = m;  /* serials only grow, so the order is kept */
    if (catalog_save_locked() != ESP_OK) {
        ESP_LOGW(TAG, "catalogue save failed");
    }
    xSemaphoreGive(s.lock);
    if (out_serial) {
        *out_serial = serial;
    }
    ESP_LOGI(TAG, "saved IMG_%04u.PNG (%u bytes)", (unsigned)serial, (unsigned)m.size_bytes);
    return ESP_OK;
}

esp_err_t app_photos_load_frame(uint32_t index, uint16_t *rgb565)
{
    ESP_RETURN_ON_FALSE(rgb565 && s.mounted, ESP_ERR_INVALID_STATE, TAG, "state");
    xSemaphoreTake(s.lock, portMAX_DELAY);
    esp_err_t err = index < s.count ? ESP_OK : ESP_ERR_NOT_FOUND;
    app_photo_meta_t m = { 0 };
    if (err == ESP_OK) {
        m = s.recs[index];
        char path[PATH_LEN];
        image_path(&m, path, sizeof(path));
        if (m.format == APP_PHOTO_PNG) {
            err = read_png(path, rgb565);
        } else {
            uint8_t *data = NULL;
            size_t size = 0;
            err = read_whole(path, LEGACY_JPEG_MAX, &data, &size);
            if (err == ESP_OK) {
                err = decode_jpeg(data, size, rgb565, APP_PHOTOS_FRAME);
                free(data);
            }
        }
    }
    xSemaphoreGive(s.lock);
    return err;
}

esp_err_t app_photos_load_thumb(uint32_t index, uint16_t *rgb565)
{
    ESP_RETURN_ON_FALSE(rgb565 && s.mounted, ESP_ERR_INVALID_STATE, TAG, "state");
    xSemaphoreTake(s.lock, portMAX_DELAY);
    esp_err_t err = index < s.count ? ESP_OK : ESP_ERR_NOT_FOUND;
    uint32_t serial = 0;
    if (err == ESP_OK) {
        serial = s.recs[index].serial;
        char path[PATH_LEN];
        thumb_path(serial, path, sizeof(path));
        uint8_t *data = NULL;
        size_t size = 0;
        err = read_whole(path, THUMB_JPEG_MAX, &data, &size);
        if (err == ESP_OK) {
            err = decode_jpeg(data, size, rgb565, APP_PHOTOS_THUMB);
            free(data);
        }
    }
    xSemaphoreGive(s.lock);
    if (err == ESP_OK || serial == 0) {
        return err;
    }
    /* Missing or unreadable thumbnail (e.g. a legacy photo): rebuild it. */
    uint16_t *frame = heap_caps_malloc(FRAME_PIXELS * sizeof(uint16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    ESP_RETURN_ON_FALSE(frame, ESP_ERR_NO_MEM, TAG, "thumb rebuild buffer");
    err = app_photos_load_frame(index, frame);
    if (err == ESP_OK) {
        xSemaphoreTake(s.enc_lock, portMAX_DELAY);
        make_thumb(frame, s.thumb);
        memcpy(rgb565, s.thumb, THUMB_PIXELS * sizeof(uint16_t));
        xSemaphoreTake(s.lock, portMAX_DELAY);
        if (find_locked(serial) >= 0) {
            (void)write_thumb(serial);
        }
        xSemaphoreGive(s.lock);
        xSemaphoreGive(s.enc_lock);
    }
    free(frame);
    return err;
}

esp_err_t app_photos_rename(uint32_t index, const char *title)
{
    ESP_RETURN_ON_FALSE(s.mounted, ESP_ERR_INVALID_STATE, TAG, "not mounted");
    xSemaphoreTake(s.lock, portMAX_DELAY);
    esp_err_t err = index < s.count ? ESP_OK : ESP_ERR_NOT_FOUND;
    if (err == ESP_OK) {
        copy_title(s.recs[index].title, sizeof(s.recs[index].title), title ? title : "");
        err = catalog_save_locked();
    }
    xSemaphoreGive(s.lock);
    return err;
}

esp_err_t app_photos_delete(uint32_t index)
{
    ESP_RETURN_ON_FALSE(s.mounted, ESP_ERR_INVALID_STATE, TAG, "not mounted");
    xSemaphoreTake(s.lock, portMAX_DELAY);
    esp_err_t err = index < s.count ? ESP_OK : ESP_ERR_NOT_FOUND;
    if (err == ESP_OK) {
        char path[PATH_LEN];
        image_path(&s.recs[index], path, sizeof(path));
        if (unlink(path) != 0) {
            err = ESP_FAIL;
        } else {
            thumb_path(s.recs[index].serial, path, sizeof(path));
            (void)unlink(path);
            memmove(&s.recs[index], &s.recs[index + 1], (s.count - index - 1) * sizeof(s.recs[0]));
            --s.count;
            (void)catalog_save_locked();
        }
    }
    xSemaphoreGive(s.lock);
    return err;
}

esp_err_t app_photos_read_file(uint32_t serial, app_photo_file_t kind, size_t offset, void *buf, size_t len,
                               size_t *out_read, size_t *out_total)
{
    ESP_RETURN_ON_FALSE(buf && out_read && s.mounted, ESP_ERR_INVALID_STATE, TAG, "state");
    xSemaphoreTake(s.lock, portMAX_DELAY);
    const int i = find_locked(serial);
    esp_err_t err = i >= 0 ? ESP_OK : ESP_ERR_NOT_FOUND;
    if (err == ESP_OK) {
        char path[PATH_LEN];
        if (kind == APP_PHOTO_FILE_THUMB) {
            thumb_path(serial, path, sizeof(path));
        } else {
            image_path(&s.recs[i], path, sizeof(path));
        }
        FILE *f = fopen(path, "rb");
        if (!f) {
            err = ESP_ERR_NOT_FOUND;
        } else {
            fseek(f, 0, SEEK_END);
            const long total = ftell(f);
            if (out_total) {
                *out_total = total > 0 ? (size_t)total : 0;
            }
            *out_read = 0;
            if (total > 0 && offset < (size_t)total && fseek(f, (long)offset, SEEK_SET) == 0) {
                *out_read = fread(buf, 1, len, f);
            }
            fclose(f);
        }
    }
    xSemaphoreGive(s.lock);
    return err;
}
