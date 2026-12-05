// SPDX-License-Identifier: Apache-2.0
/* PC adapter: feeds an animated synthetic scene through the real filter
 * engine, keeps captured photos (with titles and look) in RAM and simulates
 * Wi-Fi sharing, so the simulator exercises the shared controller, filters,
 * capture, gallery, rename and share flows. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_nature_cam.h"
#include "gsp_sim_bridge.h"

#define FRAME_PERIOD_MS     66
#define MAX_PHOTOS          24
#define PIXELS              (NC_FRAME * NC_FRAME)
#define SHARE_CONNECT_MS    1200
#define MAX_STILLS          8

typedef struct {
    uint16_t *px;
    unsigned serial;
    nc_filter_t filter;
    uint8_t palette;
    char title[APP_NC_NAME_MAX];
} photo_t;

static struct {
    app_nature_cam_handle_t controller;
    nc_engine_t *engine;
    void *timer;
    uint16_t *source;
    uint16_t *frames[2];
    bool frame_busy[2];
    photo_t photos[MAX_PHOTOS];
    unsigned photo_count;
    unsigned next_serial;
    bool preview_on;
    bool camera_ready;          /* false: NC_SIM_CAMERA simulates a missing camera */
    bool capture_pending;
    float time_s;
    unsigned frames_shown;
    bool sharing;
    float share_since;
    uint16_t *stills[MAX_STILLS]; /* NC_SIM_SOURCE frames replacing the scene */
    unsigned still_count;
    unsigned still_index;
} backend;

static uint16_t rgb565(float r, float g, float b)
{
    const int ri = r < 0 ? 0 : (r > 255 ? 255 : (int)r);
    const int gi = g < 0 ? 0 : (g > 255 ? 255 : (int)g);
    const int bi = b < 0 ? 0 : (b > 255 ? 255 : (int)b);
    return (uint16_t)(((ri & 0xF8) << 8) | ((gi & 0xFC) << 3) | (bi >> 3));
}

/* NC_SIM_SOURCE="a.rgb565;b.rgb565" (raw little-endian RGB565, 480x480) shows
 * still frames instead of the synthetic scene; each capture moves to the next
 * one. Used to render store screenshots. */
static void load_stills(void)
{
    const char *list = getenv("NC_SIM_SOURCE");
    char path[512];
    while (list && *list && backend.still_count < MAX_STILLS) {
        const char *end = strchr(list, ';');
        const size_t n = end ? (size_t)(end - list) : strlen(list);
        snprintf(path, sizeof(path), "%.*s", (int)(n < sizeof(path) ? n : sizeof(path) - 1), list);
        list = end ? end + 1 : NULL;
        uint16_t *px = malloc(PIXELS * sizeof(uint16_t));
        FILE *f = fopen(path, "rb");
        if (px && f && fread(px, sizeof(uint16_t), PIXELS, f) == PIXELS) {
            backend.stills[backend.still_count++] = px;
        } else {
            fprintf(stderr, "nature_cam_backend: cannot read still %s\n", path);
            free(px);
        }
        if (f) {
            fclose(f);
        }
    }
}

/* "filter,palette,invert[,v0..v4]" (engine indices) into look; returns true on
 * success. Values left out keep their defaults. */
static bool parse_look(const char *s, nc_look_t *look)
{
    long v[3 + NC_MAX_PARAMS];
    int n = 0;
    char *end;
    while (n < 3 + NC_MAX_PARAMS) {
        v[n] = strtol(s, &end, 10);
        if (end == s) {
            break;
        }
        ++n;
        s = end;
        if (*s != ',') {
            break;
        }
        ++s;
    }
    if (n < 3 || v[0] < 0 || v[0] >= NC_FILTER_COUNT || v[1] < 0 || v[1] >= NC_PALETTE_COUNT) {
        return false;
    }
    nc_look_default(look);
    look->filter = (nc_filter_t)v[0];
    look->palette = (uint8_t)v[1];
    look->invert = v[2] != 0;
    for (int p = 0; p + 3 < n; ++p) {
        look->values[look->filter][p] = (int32_t)v[p + 3];
    }
    nc_look_sanitize(look);
    return true;
}

/* NC_SIM_GALLERY="still:look;still:look" pre-fills the gallery with stills
 * rendered through the engine at capture quality (look as in parse_look), so
 * gallery, viewer and share screens show varied photos. */
static void seed_gallery(void)
{
    const char *list = getenv("NC_SIM_GALLERY");
    while (list && *list && backend.photo_count < MAX_PHOTOS) {
        char *end;
        const unsigned still = (unsigned)strtoul(list, &end, 10);
        nc_look_t look;
        uint16_t *px = NULL;
        if (*end == ':' && still < backend.still_count && parse_look(end + 1, &look) &&
                (px = malloc(PIXELS * sizeof(uint16_t))) != NULL &&
                nc_engine_render(backend.engine, &look, backend.stills[still], px, NC_QUALITY_CAPTURE) == 0) {
            backend.photos[backend.photo_count++] = (photo_t) {
                .px = px, .serial = ++backend.next_serial, .filter = look.filter, .palette = look.palette };
        } else {
            fprintf(stderr, "nature_cam_backend: bad gallery entry near '%s'\n", list);
            free(px);
        }
        list = strchr(list, ';');
        list = list ? list + 1 : NULL;
    }
}

/* Sky, sun, two hills, a lit sphere drifting sideways and swaying leaves. */
static void draw_scene(float t)
{
    if (backend.still_count > 0) {
        memcpy(backend.source, backend.stills[backend.still_index % backend.still_count], PIXELS * sizeof(uint16_t));
        return;
    }
    const float sphere_x = 170.0f + 60.0f * sinf(t * 0.6f), sphere_y = 250.0f;
    for (int y = 0; y < NC_FRAME; ++y) {
        for (int x = 0; x < NC_FRAME; ++x) {
            const float fy = (float)y / (NC_FRAME * 0.6f);
            const float k = fy > 1.0f ? 1.0f : fy;
            float r = 143 + (241 - 143) * k, g = 187 + (226 - 187) * k, b = 224 + (196 - 224) * k;
            const float sx = (float)x - 370.0f, sy = (float)y - 100.0f;
            if (sx * sx + sy * sy < 60.0f * 60.0f) {
                r = 255;
                g = 248;
                b = 224;
            }
            if ((float)y > 280.0f + 25.0f * sinf((float)x * 0.013f + 0.5f)) {
                r = 107;
                g = 138;
                b = 90;
            }
            if ((float)y > 370.0f + 20.0f * sinf((float)x * 0.019f + 2.0f)) {
                r = 61;
                g = 90;
                b = 53;
            }
            const float dx = (float)x - sphere_x, dy = (float)y - sphere_y;
            if (dx * dx + dy * dy < 90.0f * 90.0f) {
                const float lx = (float)x - (sphere_x - 30.0f), ly = (float)y - (sphere_y - 30.0f);
                const float lit = 1.0f - sqrtf(lx * lx + ly * ly) / 150.0f;
                const float l = lit < 0.0f ? 0.0f : lit;
                r = 60 + 195 * l;
                g = 34 + 180 * l;
                b = 22 + 160 * l;
            }
            backend.source[y * NC_FRAME + x] = rgb565(r, g, b);
        }
    }
}

/* The look's mirror flag, as the device camera applies it before filtering. */
static void mirror_source(const nc_look_t *look)
{
    if (!look->mirror) {
        return;
    }
    for (int y = 0; y < NC_FRAME; ++y) {
        uint16_t *row = backend.source + y * NC_FRAME;
        for (int x = 0; x < NC_FRAME / 2; ++x) {
            const uint16_t t = row[x];
            row[x] = row[NC_FRAME - 1 - x];
            row[NC_FRAME - 1 - x] = t;
        }
    }
}

static void frame_release(void *ctx)
{
    backend.frame_busy[(intptr_t)ctx] = false;
}

static void do_capture(void)
{
    nc_look_t look;
    app_nature_cam_get_look(backend.controller, &look);
    if (backend.photo_count >= MAX_PHOTOS) {
        app_nature_cam_capture_done(backend.controller, APP_NC_CAPTURE_STORAGE_FULL, backend.photo_count);
        return;
    }
    mirror_source(&look);
    uint16_t *px = malloc(PIXELS * sizeof(uint16_t));
    if (!px || nc_engine_render(backend.engine, &look, backend.source, px, NC_QUALITY_CAPTURE) != 0) {
        free(px);
        app_nature_cam_capture_done(backend.controller, APP_NC_CAPTURE_FAILED, backend.photo_count);
        return;
    }
    photo_t *p = &backend.photos[backend.photo_count++];
    *p = (photo_t) { .px = px, .serial = ++backend.next_serial, .filter = look.filter, .palette = look.palette };
    fprintf(stderr, "nature_cam_backend: captured IMG_%04u filter=%d\n", p->serial, (int)look.filter);
    ++backend.still_index;
    app_nature_cam_capture_done(backend.controller, APP_NC_CAPTURE_OK, backend.photo_count);
}

static void frame_tick(esp_gsp_handle_t ui, void *ctx)
{
    (void)ui;
    (void)ctx;
    backend.time_s += FRAME_PERIOD_MS / 1000.0f;
    if (backend.capture_pending) {
        backend.capture_pending = false;
        draw_scene(backend.time_s);
        do_capture();
        return;
    }
    if (!backend.preview_on || !backend.camera_ready) {
        return;
    }
    draw_scene(backend.time_s);
    const int slot = !backend.frame_busy[0] ? 0 : (!backend.frame_busy[1] ? 1 : -1);
    if (slot < 0) {
        return;
    }
    nc_look_t look;
    app_nature_cam_get_look(backend.controller, &look);
    mirror_source(&look);
    if (nc_engine_render(backend.engine, &look, backend.source, backend.frames[slot], NC_QUALITY_PREVIEW) != 0) {
        return;
    }
    backend.frame_busy[slot] = true;
    if (app_nature_cam_present(backend.controller, backend.frames[slot], frame_release,
                               (void *)(intptr_t)slot) != ESP_GSP_OK) {
        backend.frame_busy[slot] = false;
    } else {
        ++backend.frames_shown;
    }
}

/* ------------------------------------------------------------------ hooks */

static void hook_capture(void *ctx)
{
    (void)ctx;
    backend.capture_pending = true;
}

static void hook_preview(void *ctx, bool enabled)
{
    (void)ctx;
    backend.preview_on = enabled;
}

static uint32_t hook_count(void *ctx)
{
    (void)ctx;
    return backend.photo_count;
}

static void name_of(const photo_t *p, char *out, size_t size)
{
    if (p->title[0]) {
        snprintf(out, size, "%s", p->title);
    } else {
        snprintf(out, size, "IMG_%04u", p->serial);
    }
}

static bool hook_info(void *ctx, uint32_t index, app_nc_photo_info_t *out)
{
    (void)ctx;
    if (index >= backend.photo_count) {
        return false;
    }
    const photo_t *p = &backend.photos[index];
    name_of(p, out->name, sizeof(out->name));
    snprintf(out->detail, sizeof(out->detail), "%s \xC2\xB7 %s", nc_filter_desc(p->filter)->name,
             nc_palette(p->palette)->name);
    return true;
}

static bool hook_load(void *ctx, uint32_t index, uint16_t *rgb565_out, char *name, size_t name_size)
{
    (void)ctx;
    if (index >= backend.photo_count) {
        return false;
    }
    memcpy(rgb565_out, backend.photos[index].px, PIXELS * sizeof(uint16_t));
    name_of(&backend.photos[index], name, name_size);
    return true;
}

static bool hook_thumb(void *ctx, uint32_t index, uint16_t *out)
{
    (void)ctx;
    if (index >= backend.photo_count) {
        return false;
    }
    const uint16_t *src = backend.photos[index].px;
    for (int y = 0; y < APP_NC_THUMB; ++y) {
        for (int x = 0; x < APP_NC_THUMB; ++x) {
            out[y * APP_NC_THUMB + x] = src[(y * NC_FRAME / APP_NC_THUMB) * NC_FRAME + x * NC_FRAME / APP_NC_THUMB];
        }
    }
    return true;
}

static bool hook_delete(void *ctx, uint32_t index)
{
    (void)ctx;
    if (index >= backend.photo_count) {
        return false;
    }
    free(backend.photos[index].px);
    memmove(&backend.photos[index], &backend.photos[index + 1],
            (backend.photo_count - index - 1) * sizeof(backend.photos[0]));
    --backend.photo_count;
    return true;
}

static bool hook_rename(void *ctx, uint32_t index, const char *title)
{
    (void)ctx;
    if (index >= backend.photo_count) {
        return false;
    }
    snprintf(backend.photos[index].title, sizeof(backend.photos[index].title), "%s", title);
    fprintf(stderr, "nature_cam_backend: rename %u -> '%s'\n", (unsigned)index, title);
    return true;
}

static void hook_storage(void *ctx, uint32_t *used_kb, uint32_t *total_kb)
{
    (void)ctx;
    *used_kb = 40 + backend.photo_count * 28;
    *total_kb = 8092;
}

static void hook_share_start(void *ctx)
{
    (void)ctx;
    backend.sharing = true;
    backend.share_since = backend.time_s;
    fprintf(stderr, "nature_cam_backend: share start\n");
}

static void hook_share_stop(void *ctx)
{
    (void)ctx;
    backend.sharing = false;
    fprintf(stderr, "nature_cam_backend: share stop\n");
}

/* Pretend to join Wi-Fi, then report an address and a sample 25x25 code. */
static void hook_share_poll(void *ctx, app_nc_share_status_t *out)
{
    (void)ctx;
    memset(out, 0, sizeof(*out));
    if (!backend.sharing) {
        return;
    }
    if ((backend.time_s - backend.share_since) * 1000.0f < SHARE_CONNECT_MS) {
        out->state = APP_NC_SHARE_CONNECTING;
        snprintf(out->message, sizeof(out->message), "Home-Net");
        return;
    }
    out->state = APP_NC_SHARE_READY;
    snprintf(out->host, sizeof(out->host), "naturecam.local");
    snprintf(out->address, sizeof(out->address), "http://192.168.1.12");
    snprintf(out->message, sizeof(out->message), "Home-Net");
    const int n = 25;
    out->qr_size = (uint8_t)n;
    unsigned seed = 7;
    for (int y = 0; y < n; ++y) {
        for (int x = 0; x < n; ++x) {
            seed = seed * 1103515245u + 12345u;
            bool dark = (seed >> 16) & 1;
            const int fx = x < 7 ? x : (x >= n - 7 ? x - (n - 7) : -1);
            const int fy = y < 7 ? y : (y >= n - 7 ? y - (n - 7) : -1);
            if (fx >= 0 && fy >= 0 && !(x >= n - 7 && y >= n - 7)) {
                const int d = fx < fy ? (fx < 6 - fy ? fx : 6 - fy) : (fy < 6 - fx ? fy : 6 - fx);
                dark = d != 1;  /* finder pattern rings */
            }
            if (dark) {
                const int bit = y * n + x;
                out->qr[bit >> 3] |= (uint8_t)(0x80 >> (bit & 7));
            }
        }
    }
}

static void hook_look(void *ctx, const nc_look_t *look)
{
    (void)ctx;
    fprintf(stderr, "nature_cam_backend: persist look filter=%d palette=%u invert=%d\n",
            (int)look->filter, (unsigned)look->palette, (int)look->invert);
}

esp_gsp_err_t gsp_bridge_app_init(esp_gsp_handle_t ui)
{
    backend.source = malloc(PIXELS * sizeof(uint16_t));
    backend.frames[0] = malloc(PIXELS * sizeof(uint16_t));
    backend.frames[1] = malloc(PIXELS * sizeof(uint16_t));
    if (!backend.source || !backend.frames[0] || !backend.frames[1] ||
            nc_engine_create(malloc, free, &backend.engine) != 0) {
        return ESP_GSP_ERR_NO_MEM;
    }
    load_stills();
    backend.preview_on = true;
    const app_nature_cam_hooks_t hooks = {
        .capture = hook_capture, .preview_enable = hook_preview, .photo_count = hook_count,
        .photo_info = hook_info, .photo_load = hook_load, .photo_thumb = hook_thumb,
        .photo_delete = hook_delete, .photo_rename = hook_rename, .storage = hook_storage,
        .share_start = hook_share_start, .share_stop = hook_share_stop, .share_poll = hook_share_poll,
        .look_changed = hook_look,
    };
    seed_gallery();
    /* NC_SIM_LOOK stands in for the look the device restores from NVS. */
    nc_look_t initial;
    const char *look_env = getenv("NC_SIM_LOOK");
    const bool has_look = look_env && parse_look(look_env, &initial);
    esp_gsp_err_t err = app_nature_cam_create(ui, has_look ? &initial : NULL, &hooks, &backend.controller);
    if (err != ESP_GSP_OK) {
        return err;
    }
    /* NC_SIM_CAMERA=starting|none|memory|failed shows the camera messages. */
    const char *cam_env = getenv("NC_SIM_CAMERA");
    app_nc_camera_state_t cam_state = APP_NC_CAMERA_READY;
    if (cam_env) {
        cam_state = !strcmp(cam_env, "starting") ? APP_NC_CAMERA_STARTING
                    : !strcmp(cam_env, "none") ? APP_NC_CAMERA_NO_MODULE
                    : !strcmp(cam_env, "memory") ? APP_NC_CAMERA_LOW_MEMORY
                    : !strcmp(cam_env, "failed") ? APP_NC_CAMERA_FAILED : APP_NC_CAMERA_READY;
    }
    backend.camera_ready = cam_state == APP_NC_CAMERA_READY;
    app_nature_cam_set_camera_state(backend.controller, cam_state);
    backend.timer = esp_gsp_timer_create(ui, FRAME_PERIOD_MS, frame_tick, NULL);
    if (!backend.timer) {
        (void)app_nature_cam_destroy(&backend.controller);
        return ESP_GSP_ERR_NO_MEM;
    }
    return ESP_GSP_OK;
}

void gsp_bridge_app_deinit(esp_gsp_handle_t ui)
{
    if (backend.timer) {
        (void)esp_gsp_timer_delete(ui, backend.timer);
        backend.timer = NULL;
    }
    fprintf(stderr, "nature_cam_backend: t=%.1fs frames=%u photos=%u\n", (double)backend.time_s,
            backend.frames_shown, backend.photo_count);
    const esp_gsp_err_t err = app_nature_cam_destroy(&backend.controller);
    if (err != ESP_GSP_OK) {
        fprintf(stderr, "nature_cam_backend: cleanup failed (%d)\n", err);
    }
    for (unsigned i = 0; i < backend.photo_count; ++i) {
        free(backend.photos[i].px);
    }
    nc_engine_destroy(backend.engine);
    free(backend.frames[0]);
    free(backend.frames[1]);
    free(backend.source);
    for (unsigned i = 0; i < backend.still_count; ++i) {
        free(backend.stills[i]);
    }
}
