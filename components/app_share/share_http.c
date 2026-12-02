// SPDX-License-Identifier: Apache-2.0
/* Gallery web server: page, JSON list, file streaming, rename, delete and a
 * streamed (stored, data-descriptor) ZIP of selected photos. */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_photos.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "nc_filters.h"
#include "share_priv.h"
#include "zlib.h"

#define CHUNK           8192
#define BODY_MAX        1024
#define ZIP_MAX_FILES   APP_PHOTOS_MAX
#define ZNAME_MAX       96

static const char *TAG = "share_http";

extern const char index_html_start[] asm("_binary_index_html_start");
extern const char index_html_end[] asm("_binary_index_html_end");

/* ------------------------------------------------------------------ helpers */

static esp_err_t send_err(httpd_req_t *req, const char *status, const char *msg)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, msg);
}

static int path_id(httpd_req_t *req, const char *prefix)
{
    const char *p = req->uri + strlen(prefix);
    return atoi(p);
}

/* Name used for downloaded files: display name with characters that are
 * invalid in Windows/macOS file names replaced. */
static void file_name(const app_photo_meta_t *m, char *out, size_t size)
{
    char name[APP_PHOTOS_TITLE_MAX];
    app_photos_display_name(m, name, sizeof(name));
    size_t o = 0;
    for (size_t i = 0; name[i] && o + 5 < size; ++i) {
        const char c = name[i];
        out[o++] = strchr("/\\:*?\"<>|", c) ? '_' : c;
    }
    snprintf(out + o, size - o, ".%s", m->format == APP_PHOTO_PNG ? "png" : "jpg");
}

static void json_escape(const char *in, char *out, size_t size)
{
    size_t o = 0;
    for (size_t i = 0; in[i] && o + 7 < size; ++i) {
        const unsigned char c = (unsigned char)in[i];
        if (c == '"' || c == '\\') {
            out[o++] = '\\';
            out[o++] = (char)c;
        } else if (c < 0x20) {
            o += (size_t)snprintf(out + o, size - o, "\\u%04x", c);
        } else {
            out[o++] = (char)c;
        }
    }
    out[o] = '\0';
}

static void url_decode(char *s)
{
    char *w = s;
    for (char *r = s; *r; ++r) {
        if (*r == '+') {
            *w++ = ' ';
        } else if (*r == '%' && isxdigit((unsigned char)r[1]) && isxdigit((unsigned char)r[2])) {
            const char hex[3] = { r[1], r[2], 0 };
            *w++ = (char)strtol(hex, NULL, 16);
            r += 2;
        } else {
            *w++ = *r;
        }
    }
    *w = '\0';
}

static esp_err_t read_body(httpd_req_t *req, char *buf, size_t cap)
{
    if (req->content_len >= cap) {
        return ESP_ERR_INVALID_SIZE;
    }
    size_t got = 0;
    while (got < req->content_len) {
        const int r = httpd_req_recv(req, buf + got, req->content_len - got);
        if (r <= 0) {
            return ESP_FAIL;
        }
        got += (size_t)r;
    }
    buf[got] = '\0';
    return ESP_OK;
}

/* ------------------------------------------------------------------ handlers */

static esp_err_t h_index(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
    return httpd_resp_send(req, index_html_start, index_html_end - index_html_start);
}

static esp_err_t h_list(httpd_req_t *req)
{
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    char *buf = malloc(512);
    char *esc = malloc(2 * APP_PHOTOS_TITLE_MAX + 8);
    if (!buf || !esc) {
        free(buf);
        free(esc);
        return send_err(req, "500 Internal Server Error", "no memory");
    }
    uint64_t used = 0, total = 0;
    (void)app_photos_storage(&used, &total);
    snprintf(buf, 512, "{\"used\":%llu,\"total\":%llu,\"photos\":[", (unsigned long long)used,
             (unsigned long long)total);
    esp_err_t err = httpd_resp_sendstr_chunk(req, buf);
    const uint32_t n = app_photos_count();
    bool first = true;
    for (uint32_t i = n; i-- > 0 && err == ESP_OK;) {     /* newest first */
        app_photo_meta_t m;
        if (app_photos_get_meta(i, &m) != ESP_OK) {
            continue;
        }
        char name[APP_PHOTOS_TITLE_MAX];
        app_photos_display_name(&m, name, sizeof(name));
        json_escape(name, esc, 2 * APP_PHOTOS_TITLE_MAX + 8);
        const nc_filter_desc_t *fd = m.filter != 0xFF ? nc_filter_desc((nc_filter_t)m.filter) : NULL;
        const nc_palette_t *pd = m.palette != 0xFF ? nc_palette(m.palette) : NULL;
        snprintf(buf, 512,
                 "%s{\"id\":%u,\"name\":\"%s\",\"titled\":%s,\"filter\":\"%s\",\"palette\":\"%s\","
                 "\"size\":%u,\"format\":\"%s\"}",
                 first ? "" : ",", (unsigned)m.serial, esc, m.title[0] ? "true" : "false",
                 fd ? fd->name : "", pd ? pd->name : "", (unsigned)m.size_bytes,
                 m.format == APP_PHOTO_PNG ? "png" : "jpg");
        first = false;
        err = httpd_resp_sendstr_chunk(req, buf);
    }
    if (err == ESP_OK) {
        err = httpd_resp_sendstr_chunk(req, "]}");
    }
    if (err == ESP_OK) {
        err = httpd_resp_sendstr_chunk(req, NULL);
    }
    free(buf);
    free(esc);
    return err;
}

/* Stream a stored file in chunks (the store reopens it per chunk). */
static esp_err_t stream_file(httpd_req_t *req, uint32_t serial, app_photo_file_t kind, uLong *crc,
                             size_t *out_total)
{
    uint8_t *buf = heap_caps_malloc(CHUNK, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    ESP_RETURN_ON_FALSE(buf, ESP_ERR_NO_MEM, TAG, "chunk");
    size_t off = 0, total = 0;
    esp_err_t err = ESP_OK;
    do {
        size_t got = 0;
        err = app_photos_read_file(serial, kind, off, buf, CHUNK, &got, &total);
        if (err != ESP_OK || got == 0) {
            break;
        }
        if (crc) {
            *crc = crc32(*crc, buf, (uInt)got);
        }
        err = httpd_resp_send_chunk(req, (const char *)buf, (ssize_t)got);
        off += got;
    } while (err == ESP_OK && off < total);
    free(buf);
    if (out_total) {
        *out_total = off;
    }
    return err;
}

static esp_err_t h_thumb(httpd_req_t *req)
{
    const int id = path_id(req, "/thumb/");
    const int index = app_photos_find((uint32_t)id);
    if (index < 0) {
        return send_err(req, "404 Not Found", "no such photo");
    }
    size_t got = 0, total = 0;
    uint8_t probe;
    if (app_photos_read_file((uint32_t)id, APP_PHOTO_FILE_THUMB, 0, &probe, 1, &got, &total) != ESP_OK) {
        /* Missing thumbnail (legacy photo): decoding rebuilds and stores it. */
        uint16_t *tmp = heap_caps_malloc(APP_PHOTOS_THUMB * APP_PHOTOS_THUMB * 2, MALLOC_CAP_SPIRAM);
        if (tmp) {
            (void)app_photos_load_thumb((uint32_t)index, tmp);
            free(tmp);
        }
    }
    httpd_resp_set_type(req, "image/jpeg");
    httpd_resp_set_hdr(req, "Cache-Control", "max-age=86400");
    esp_err_t err = stream_file(req, (uint32_t)id, APP_PHOTO_FILE_THUMB, NULL, NULL);
    return err == ESP_OK ? httpd_resp_send_chunk(req, NULL, 0) : err;
}

static esp_err_t h_photo(httpd_req_t *req)
{
    const int id = path_id(req, "/photo/");
    const int index = app_photos_find((uint32_t)id);
    app_photo_meta_t m;
    if (index < 0 || app_photos_get_meta((uint32_t)index, &m) != ESP_OK) {
        return send_err(req, "404 Not Found", "no such photo");
    }
    httpd_resp_set_type(req, m.format == APP_PHOTO_PNG ? "image/png" : "image/jpeg");
    char *disp = NULL;
    if (strstr(req->uri, "dl=1") && (disp = malloc(ZNAME_MAX * 3 + 96)) != NULL) {
        const size_t dcap = ZNAME_MAX * 3 + 96;
        /* ASCII fallback plus RFC 5987 UTF-8 name. */
        char name[ZNAME_MAX];
        file_name(&m, name, sizeof(name));
        int o = snprintf(disp, dcap, "attachment; filename=\"IMG_%04u.%s\"; filename*=UTF-8''",
                         (unsigned)m.serial, m.format == APP_PHOTO_PNG ? "png" : "jpg");
        for (size_t i = 0; name[i] && o + 4 < (int)dcap; ++i) {
            const unsigned char c = (unsigned char)name[i];
            o += isalnum(c) || strchr("-._~", c) ? snprintf(disp + o, dcap - o, "%c", c)
                 : snprintf(disp + o, dcap - o, "%%%02X", c);
        }
        httpd_resp_set_hdr(req, "Content-Disposition", disp);
    }
    esp_err_t err = stream_file(req, m.serial, APP_PHOTO_FILE_IMAGE, NULL, NULL);
    free(disp);     /* httpd copies header pointers only until the first send completes */
    return err == ESP_OK ? httpd_resp_send_chunk(req, NULL, 0) : err;
}

static esp_err_t h_rename(httpd_req_t *req)
{
    char *body = malloc(BODY_MAX);
    if (!body || read_body(req, body, BODY_MAX) != ESP_OK) {
        free(body);
        return send_err(req, "400 Bad Request", "bad body");
    }
    char id_s[12] = "";
    char *name = calloc(1, APP_PHOTOS_TITLE_MAX * 3);
    (void)httpd_query_key_value(body, "id", id_s, sizeof(id_s));
    if (name) {
        (void)httpd_query_key_value(body, "name", name, APP_PHOTOS_TITLE_MAX * 3);
        url_decode(name);
    }
    free(body);
    const int index = app_photos_find((uint32_t)atoi(id_s));
    const bool ok = name && index >= 0 && app_photos_rename((uint32_t)index, name) == ESP_OK;
    free(name);
    return ok ? httpd_resp_sendstr(req, "ok") : send_err(req, "404 Not Found", "rename failed");
}

static esp_err_t h_delete(httpd_req_t *req)
{
    char *body = malloc(BODY_MAX * 4);
    if (!body || read_body(req, body, BODY_MAX * 4) != ESP_OK) {
        free(body);
        return send_err(req, "400 Bad Request", "bad body");
    }
    int deleted = 0;
    char *ids = strstr(body, "ids=");
    for (char *p = ids ? ids + 4 : NULL; p && *p;) {
        const int id = atoi(p);
        const int index = app_photos_find((uint32_t)id);
        if (index >= 0 && app_photos_delete((uint32_t)index) == ESP_OK) {
            ++deleted;
        }
        p = strpbrk(p, ",");
        p = p ? p + 1 : NULL;
    }
    free(body);
    char out[24];
    snprintf(out, sizeof(out), "%d", deleted);
    return httpd_resp_sendstr(req, out);
}

/* ------------------------------------------------------------------ ZIP */

typedef struct {
    uint32_t crc;
    uint32_t size;
    uint32_t offset;
    char name[ZNAME_MAX];
} zip_entry_t;

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    put16(p, (uint16_t)v);
    put16(p + 2, (uint16_t)(v >> 16));
}

#define ZIP_FLAGS   0x0808u     /* bit 3: data descriptor; bit 11: UTF-8 names */
#define ZIP_DATE    0x0021u     /* 1980-01-01 */

static esp_err_t h_zip(httpd_req_t *req)
{
    /* Selection: ?ids=1,2,3 or everything. */
    char *q = malloc(BODY_MAX * 4);
    char *ids = malloc(BODY_MAX * 4);
    zip_entry_t *ent = heap_caps_calloc(ZIP_MAX_FILES, sizeof(zip_entry_t), MALLOC_CAP_SPIRAM);
    uint32_t *serials = heap_caps_calloc(ZIP_MAX_FILES, sizeof(uint32_t), MALLOC_CAP_SPIRAM);
    if (!q || !ids || !ent || !serials) {
        free(q);
        free(ids);
        free(ent);
        free(serials);
        return send_err(req, "500 Internal Server Error", "no memory");
    }
    int count = 0;
    ids[0] = '\0';
    if (httpd_req_get_url_query_str(req, q, BODY_MAX * 4) == ESP_OK &&
            httpd_query_key_value(q, "ids", ids, BODY_MAX * 4) == ESP_OK && ids[0]) {
        url_decode(ids);
        for (char *p = ids; *p && count < ZIP_MAX_FILES;) {
            serials[count++] = (uint32_t)atoi(p);
            p = strchr(p, ',');
            if (!p) {
                break;
            }
            ++p;
        }
    } else {
        const uint32_t n = app_photos_count();
        for (uint32_t i = 0; i < n && count < ZIP_MAX_FILES; ++i) {
            app_photo_meta_t m;
            if (app_photos_get_meta(i, &m) == ESP_OK) {
                serials[count++] = m.serial;
            }
        }
    }
    free(q);
    free(ids);
    httpd_resp_set_type(req, "application/zip");
    httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=\"nature-cam.zip\"");
    uint8_t hdr[46];
    uint32_t offset = 0;
    int files = 0;
    esp_err_t err = ESP_OK;
    for (int k = 0; k < count && err == ESP_OK; ++k) {
        const int index = app_photos_find(serials[k]);
        app_photo_meta_t m;
        if (index < 0 || app_photos_get_meta((uint32_t)index, &m) != ESP_OK) {
            continue;
        }
        zip_entry_t *e = &ent[files];
        file_name(&m, e->name, sizeof(e->name));
        for (int j = 0; j < files; ++j) {   /* keep names unique inside the archive */
            if (strcmp(ent[j].name, e->name) == 0) {
                char base[ZNAME_MAX];
                snprintf(base, sizeof(base), "%s", e->name);
                char *dot = strrchr(base, '.');
                if (dot) {
                    *dot = '\0';
                }
                snprintf(e->name, sizeof(e->name), "%.70s_%04u.%s", base, (unsigned)m.serial,
                         m.format == APP_PHOTO_PNG ? "png" : "jpg");
                break;
            }
        }
        const uint16_t nlen = (uint16_t)strlen(e->name);
        memset(hdr, 0, 30);
        put32(hdr, 0x04034b50u);
        put16(hdr + 4, 20);
        put16(hdr + 6, ZIP_FLAGS);
        put16(hdr + 12, ZIP_DATE);
        put16(hdr + 26, nlen);
        e->offset = offset;
        err = httpd_resp_send_chunk(req, (const char *)hdr, 30);
        if (err == ESP_OK) {
            err = httpd_resp_send_chunk(req, e->name, nlen);
        }
        uLong crc = crc32(0L, Z_NULL, 0);
        size_t size = 0;
        if (err == ESP_OK) {
            err = stream_file(req, m.serial, APP_PHOTO_FILE_IMAGE, &crc, &size);
        }
        e->crc = (uint32_t)crc;
        e->size = (uint32_t)size;
        put32(hdr, 0x08074b50u);
        put32(hdr + 4, e->crc);
        put32(hdr + 8, e->size);
        put32(hdr + 12, e->size);
        if (err == ESP_OK) {
            err = httpd_resp_send_chunk(req, (const char *)hdr, 16);
        }
        offset += 30 + nlen + e->size + 16;
        ++files;
    }
    const uint32_t cd_start = offset;
    for (int k = 0; k < files && err == ESP_OK; ++k) {
        const zip_entry_t *e = &ent[k];
        const uint16_t nlen = (uint16_t)strlen(e->name);
        memset(hdr, 0, 46);
        put32(hdr, 0x02014b50u);
        put16(hdr + 4, 20);
        put16(hdr + 6, 20);
        put16(hdr + 8, ZIP_FLAGS);
        put16(hdr + 14, ZIP_DATE);
        put32(hdr + 16, e->crc);
        put32(hdr + 20, e->size);
        put32(hdr + 24, e->size);
        put16(hdr + 28, nlen);
        put32(hdr + 42, e->offset);
        err = httpd_resp_send_chunk(req, (const char *)hdr, 46);
        if (err == ESP_OK) {
            err = httpd_resp_send_chunk(req, e->name, nlen);
        }
        offset += 46 + nlen;
    }
    if (err == ESP_OK) {
        memset(hdr, 0, 22);
        put32(hdr, 0x06054b50u);
        put16(hdr + 8, (uint16_t)files);
        put16(hdr + 10, (uint16_t)files);
        put32(hdr + 12, offset - cd_start);
        put32(hdr + 16, cd_start);
        err = httpd_resp_send_chunk(req, (const char *)hdr, 22);
    }
    if (err == ESP_OK) {
        err = httpd_resp_send_chunk(req, NULL, 0);
    }
    free(ent);
    free(serials);
    ESP_LOGI(TAG, "zip: %d files, %u bytes", files, (unsigned)offset);
    return err;
}

/* ------------------------------------------------------------------ server */

esp_err_t share_http_start(httpd_handle_t *out)
{
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 6144;
    cfg.max_uri_handlers = 10;
    cfg.uri_match_fn = httpd_uri_match_wildcard;
    cfg.lru_purge_enable = true;
    cfg.max_open_sockets = 5;
    httpd_handle_t server = NULL;
    ESP_RETURN_ON_ERROR(httpd_start(&server, &cfg), TAG, "httpd_start");
    static const httpd_uri_t URIS[] = {
        { .uri = "/", .method = HTTP_GET, .handler = h_index },
        { .uri = "/api/photos", .method = HTTP_GET, .handler = h_list },
        { .uri = "/api/rename", .method = HTTP_POST, .handler = h_rename },
        { .uri = "/api/delete", .method = HTTP_POST, .handler = h_delete },
        { .uri = "/thumb/*", .method = HTTP_GET, .handler = h_thumb },
        { .uri = "/photo/*", .method = HTTP_GET, .handler = h_photo },
        { .uri = "/zip", .method = HTTP_GET, .handler = h_zip },
    };
    for (size_t i = 0; i < sizeof(URIS) / sizeof(URIS[0]); ++i) {
        httpd_register_uri_handler(server, &URIS[i]);
    }
    *out = server;
    return ESP_OK;
}

void share_http_stop(httpd_handle_t server)
{
    if (server) {
        httpd_stop(server);
    }
}
