// SPDX-License-Identifier: Apache-2.0
/* Camera pipeline and platform hooks. The PPA conversion follows the BSP
 * camera_photo_app example (center crop 640 -> 480, rotate 270, mirror Y). */
#include "app_camera.h"

#include <errno.h>
#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "app_photos.h"
#include "app_share.h"
#include "bsp/esp_mosaico.h"
#include "driver/ppa.h"
#include "esp_cache.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "iot_button.h"
#include "linux/videodev2.h"
#include "mosaico_module_camera.h"
#include "nc_filters.h"
#include "nvs.h"

#define FRAME_BYTES             (NC_FRAME * NC_FRAME * sizeof(uint16_t))
/* Preview source side: the PPA scales straight to it (640 -> 240 = 3/8). */
#define PREVIEW_SRC             240
#define PREVIEW_SRC_BYTES       (PREVIEW_SRC * PREVIEW_SRC * sizeof(uint16_t))
#define BUF_ALIGN               128
#define CROP_LARGE              640         /* 640 -> 480 is an exact 3/4 PPA step */
#define TASK_STACK              12288   /* libpng + zlib run here on capture */
/* Below the GSP render task (4): touch and UI updates always preempt filtering. */
#define TASK_PRIORITY           2
#define TASK_CORE               1
#define CAMERA_RETRY_MS         500
#define CAMERA_GRACE_US         (2 * 1000 * 1000)   /* low memory is expected briefly after the gallery */
#define CAMERA_GRACE_RETRY_MS   60
#define GET_FRAME_FAILURES      3
#define CAMERA_RESTARTS         2           /* stream restarts before a full reopen */
#define CAPTURE_HOLD_MS         450         /* keep the captured frame on screen */
#define STATS_PERIOD_US         5000000
#define NVS_NAMESPACE           "nature_cam"
#define NVS_KEY_LOOK            "look"
/* Bump when nc_look_t or any filter's parameter meaning changes. */
#define LOOK_VERSION            2u

static const char *TAG = "app_camera";

typedef struct {
    uint32_t version;
    nc_look_t look;
} stored_look_t;

/* Module-owned state. The pipeline task owns camera, engine and frame
 * buffers; busy flags are cleared by GSP release callbacks (render task). */
static struct {
    app_nature_cam_handle_t controller;
    mosaico_camera_handle_t camera;
    ppa_client_handle_t ppa;
    nc_engine_t *engine;
    uint16_t *source;           /* PPA output for captures: 480x480 */
    uint16_t *preview_src;      /* PPA output for previews: 240x240 */
    uint16_t *frames[2];        /* preview frames lent to GSP */
    uint16_t *still;            /* captured frame lent to GSP */
    atomic_bool busy[3];        /* frames[0], frames[1], still */
    atomic_bool capture_request;
    atomic_bool preview_enabled;
    nc_look_t look;             /* pipeline-task copy */
    stored_look_t stored;       /* NVS staging (UI task) */
    TaskHandle_t task;
    app_nc_camera_state_t state;        /* last state reported to the UI */
    bool low_memory;                    /* init could not allocate the pipeline */
    uint32_t stat_frames;
    int64_t stat_render_us;
    int64_t stat_grab_us;       /* waiting for a camera frame + PPA */
    int64_t stat_slot_us;       /* waiting for GSP to release a frame */
    int64_t stat_since_us;
} s_cam;

static void *psram_alloc(size_t size)
{
    return heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

static void *dma_frame_alloc(void)
{
    return heap_caps_aligned_calloc(BUF_ALIGN, 1, FRAME_BYTES,
                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
}

/* ------------------------------------------------------------------ camera */

/* Sensor modes, preferred first. esp_video accepts only the format the sensor
 * driver was started with (another mode needs its private register table via
 * VIDIOC_S_SENSOR_FMT), so the list holds the one SC101IOT/OV3640 mode. */
static const struct {
    uint16_t width;
    uint16_t height;
} CAMERA_MODES[] = { { 1280, 720 } };
#define CAMERA_MODE_COUNT       (sizeof(CAMERA_MODES) / sizeof(CAMERA_MODES[0]))
/* esp_video holds two capture buffers plus the DVP driver's backup frame. */
#define CAMERA_FRAME_SETS       3
#define CAMERA_PSRAM_MARGIN     (512 * 1024)
/* Free-size queries use SPIRAM alone: on the ESP32-S31 heap regions do not
 * report MALLOC_CAP_DMA for PSRAM (the query returns 0) although DMA-capable
 * PSRAM allocations succeed. */
#define CAMERA_CAPS             MALLOC_CAP_SPIRAM

static void set_state(app_nc_camera_state_t state)
{
    if (state != s_cam.state) {
        s_cam.state = state;
        if (s_cam.controller) {
            app_nature_cam_set_camera_state(s_cam.controller, state);
        }
    }
}

static void log_memory(const char *what, esp_err_t err)
{
    ESP_LOGW(TAG, "%s: %s (PSRAM free %u KB, largest block %u KB)", what, esp_err_to_name(err),
             (unsigned)(heap_caps_get_free_size(CAMERA_CAPS) / 1024),
             (unsigned)(heap_caps_get_largest_free_block(CAMERA_CAPS) / 1024));
}

/* Enough DMA-capable PSRAM for this mode's frames, checked before the camera
 * stack tries (and fails half way through) to allocate them. */
static bool mode_fits(size_t mode)
{
    const size_t frame = (size_t)CAMERA_MODES[mode].width * CAMERA_MODES[mode].height * 2U;
    return heap_caps_get_largest_free_block(CAMERA_CAPS) >= frame &&
           heap_caps_get_free_size(CAMERA_CAPS) >= CAMERA_FRAME_SETS * frame + CAMERA_PSRAM_MARGIN;
}

static esp_err_t camera_open_mode(size_t mode)
{
    mosaico_camera_config_t config = MOSAICO_CAMERA_DEFAULT_CONFIG();
    config.width = CAMERA_MODES[mode].width;
    config.height = CAMERA_MODES[mode].height;
    esp_err_t err = mosaico_camera_new(&config, &s_cam.camera);
    if (err == ESP_OK) {
        err = mosaico_camera_open(s_cam.camera);
    }
    if (err == ESP_OK) {
        errno = 0;
        err = mosaico_camera_start_stream(s_cam.camera);
        if (err != ESP_OK && errno == ENOMEM) {
            err = ESP_ERR_NO_MEM;   /* VIDIOC_STREAMON reports ENOMEM as ESP_FAIL */
        }
    }
    if (err != ESP_OK && s_cam.camera) {
        if (mosaico_camera_del(s_cam.camera) == ESP_OK) {
            s_cam.camera = NULL;
        }
    }
    return err;
}

/* One attempt over the modes; sets the state the UI shows. */
/* quiet_low_memory: report a memory shortage as still starting (the UI is
 * freeing its gallery buffers right after the live view resumes). */
static esp_err_t camera_open(bool quiet_low_memory)
{
    esp_err_t err = ESP_ERR_NO_MEM;
    for (size_t mode = 0; mode < CAMERA_MODE_COUNT; ++mode) {
        if (!mode_fits(mode)) {
            continue;
        }
        err = camera_open_mode(mode);
        if (err == ESP_OK) {
            set_state(APP_NC_CAMERA_READY);
            return ESP_OK;
        }
        if (err == ESP_ERR_TIMEOUT || err == ESP_ERR_NOT_FOUND) {
            break;                  /* no camera module answered: other modes cannot help */
        }
        if (err != ESP_ERR_NO_MEM && mode_fits(mode)) {
            break;                  /* a real camera fault, not memory */
        }
        err = ESP_ERR_NO_MEM;
    }
    if (err == ESP_ERR_NO_MEM && quiet_low_memory) {
        set_state(APP_NC_CAMERA_STARTING);
        return err;
    }
    const app_nc_camera_state_t state = err == ESP_ERR_NO_MEM ? APP_NC_CAMERA_LOW_MEMORY
                                        : ((err == ESP_ERR_TIMEOUT || err == ESP_ERR_NOT_FOUND)
                                           ? APP_NC_CAMERA_NO_MODULE : APP_NC_CAMERA_FAILED);
    if (state != s_cam.state) {
        log_memory(state == APP_NC_CAMERA_NO_MODULE ? "no camera module in the LEFT slot" : "camera start failed", err);
    }
    set_state(state);
    return err;
}

static esp_err_t camera_close(void)
{
    if (!s_cam.camera) {
        return ESP_OK;
    }
    const esp_err_t err = mosaico_camera_del(s_cam.camera);
    if (err == ESP_OK) {
        s_cam.camera = NULL;
    }
    return err;
}

static esp_err_t convert_frame(const mosaico_camera_frame_t *frame, uint16_t *out, uint32_t side)
{
    const size_t out_bytes = (size_t)side * side * sizeof(uint16_t);
    ESP_RETURN_ON_FALSE(frame->pixel_format == V4L2_PIX_FMT_UYVY, ESP_ERR_NOT_SUPPORTED, TAG,
                        "unsupported format 0x%08" PRIx32, frame->pixel_format);
    /* Center square: 640 scaled 3/4, or 480 copied 1:1 for smaller sensor modes. */
    const uint32_t crop = (frame->width >= CROP_LARGE && frame->height >= CROP_LARGE) ? CROP_LARGE : NC_FRAME;
    ESP_RETURN_ON_FALSE(frame->width >= crop && frame->height >= crop, ESP_ERR_INVALID_SIZE,
                        TAG, "frame %" PRIu32 "x%" PRIu32 " smaller than crop", frame->width, frame->height);
    const uint32_t stride = frame->bytes_per_line ? frame->bytes_per_line : frame->width * 2U;
    ESP_RETURN_ON_ERROR(esp_cache_msync((void *)frame->data, frame->size,
                                        ESP_CACHE_MSYNC_FLAG_DIR_M2C | ESP_CACHE_MSYNC_FLAG_INVALIDATE),
                        TAG, "invalidate camera frame");
    ESP_RETURN_ON_ERROR(esp_cache_msync(out, out_bytes, ESP_CACHE_MSYNC_FLAG_DIR_C2M),
                        TAG, "clean PPA output");
    const ppa_srm_oper_config_t op = {
        .in = {
            .buffer = frame->data,
            .pic_w = stride / 2U,
            .pic_h = frame->height,
            .block_w = crop,
            .block_h = crop,
            .block_offset_x = ((frame->width - crop) / 2U) & ~1U,
            .block_offset_y = ((frame->height - crop) / 2U) & ~1U,
            .srm_cm = PPA_SRM_COLOR_MODE_YUV422_UYVY,
            .yuv_range = PPA_COLOR_RANGE_LIMIT,
            .yuv_std = PPA_COLOR_CONV_STD_RGB_YUV_BT601,
        },
        .out = {
            .buffer = out,
            .buffer_size = out_bytes,
            .pic_w = side,
            .pic_h = side,
            .srm_cm = PPA_SRM_COLOR_MODE_RGB565,
        },
        .rotation_angle = PPA_SRM_ROTATION_ANGLE_270,
        .scale_x = (float)side / (float)crop,
        .scale_y = (float)side / (float)crop,
        /* mirror_y makes the selfie view; mirror_x undoes it for the
         * camera turned away (the look's mirror toggle, one frame late). */
        .mirror_x = s_cam.look.mirror,
        .mirror_y = true,
        .mode = PPA_TRANS_MODE_BLOCKING,
    };
    ESP_RETURN_ON_ERROR(ppa_do_scale_rotate_mirror(s_cam.ppa, &op), TAG, "PPA convert");
    return esp_cache_msync(out, out_bytes,
                           ESP_CACHE_MSYNC_FLAG_DIR_M2C | ESP_CACHE_MSYNC_FLAG_INVALIDATE);
}

/* Grab one frame (480 for captures, 240 for previews); the camera frame is
 * always returned. */
static esp_err_t grab_source(bool preview)
{
    mosaico_camera_frame_t frame = { 0 };
    ESP_RETURN_ON_ERROR(mosaico_camera_get_frame(s_cam.camera, &frame), TAG, "get frame");
    const esp_err_t err = preview ? convert_frame(&frame, s_cam.preview_src, PREVIEW_SRC)
                          : convert_frame(&frame, s_cam.source, NC_FRAME);
    const esp_err_t ret = mosaico_camera_return_frame(s_cam.camera, &frame);
    return err != ESP_OK ? err : ret;
}

/* ------------------------------------------------------------------ frames */

static void release_cb(void *ctx)
{
    atomic_store(&s_cam.busy[(intptr_t)ctx], false);
}

static bool present(uint16_t *frame, int slot)
{
    atomic_store(&s_cam.busy[slot], true);
    if (app_nature_cam_present(s_cam.controller, frame, release_cb, (void *)(intptr_t)slot) != ESP_GSP_OK) {
        atomic_store(&s_cam.busy[slot], false);
        return false;
    }
    return true;
}

static void do_capture(void)
{
    const int64_t t0 = esp_timer_get_time();
    app_nc_capture_result_t result = APP_NC_CAPTURE_FAILED;
    esp_err_t err = ESP_ERR_INVALID_STATE;
    /* The still buffer may still be on screen from the previous capture. */
    for (int i = 0; i < 50 && atomic_load(&s_cam.busy[2]); ++i) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (!atomic_load(&s_cam.busy[2])) {
        err = grab_source(false);
    }
    if (err == ESP_OK) {
        app_nature_cam_get_look(s_cam.controller, &s_cam.look);
        err = nc_engine_render(s_cam.engine, &s_cam.look, s_cam.source, s_cam.still,
                               NC_QUALITY_CAPTURE) == 0 ? ESP_OK : ESP_FAIL;
    }
    uint32_t serial = 0;
    if (err == ESP_OK) {
        (void)present(s_cam.still, 2);
        /* Lossless palette PNG: the filters draw with a handful of colours. */
        err = app_photos_save_frame(s_cam.still, (uint8_t)s_cam.look.filter, s_cam.look.palette, &serial);
        result = err == ESP_OK ? APP_NC_CAPTURE_OK
                 : (err == ESP_ERR_NO_MEM ? APP_NC_CAPTURE_STORAGE_FULL : APP_NC_CAPTURE_FAILED);
    }
    const int64_t elapsed_ms = (esp_timer_get_time() - t0) / 1000;
    if (result == APP_NC_CAPTURE_OK) {
        ESP_LOGI(TAG, "captured IMG_%04u (filter %d) in %lld ms", (unsigned)serial, (int)s_cam.look.filter,
                 (long long)elapsed_ms);
    } else {
        ESP_LOGW(TAG, "capture failed: %s", esp_err_to_name(err));
    }
    app_nature_cam_capture_done(s_cam.controller, result, app_photos_count());
    if (elapsed_ms < CAPTURE_HOLD_MS) {
        vTaskDelay(pdMS_TO_TICKS(CAPTURE_HOLD_MS - elapsed_ms));
    }
}

static void log_stats(int64_t now)
{
    if (s_cam.stat_since_us == 0) {
        s_cam.stat_since_us = now;
        return;
    }
    const int64_t span = now - s_cam.stat_since_us;
    if (span < STATS_PERIOD_US) {
        return;
    }
    const uint32_t n = s_cam.stat_frames ? s_cam.stat_frames : 1;
    nc_render_timing_t timing;
    nc_engine_last_timing(s_cam.engine, &timing);
    ESP_LOGD(TAG, "last render: luma %lld us, filter %lld us, upscale %lld us", (long long)timing.luma_us,
             (long long)timing.filter_us, (long long)timing.upscale_us);
    ESP_LOGI(TAG, "preview %.1f fps, filter %d: grab %.1f + render %.1f + display wait %.1f ms/frame",
             (double)s_cam.stat_frames * 1e6 / (double)span, (int)s_cam.look.filter,
             (double)s_cam.stat_grab_us / 1000.0 / n, (double)s_cam.stat_render_us / 1000.0 / n,
             (double)s_cam.stat_slot_us / 1000.0 / n);
    s_cam.stat_frames = 0;
    s_cam.stat_render_us = 0;
    s_cam.stat_grab_us = 0;
    s_cam.stat_slot_us = 0;
    s_cam.stat_since_us = now;
}

static void log_camera_info(void)
{
    mosaico_camera_info_t info = { 0 };
    if (s_cam.camera && mosaico_camera_get_info(s_cam.camera, &info) == ESP_OK) {
        ESP_LOGI(TAG, "camera %" PRIu32 "x%" PRIu32 " fmt 0x%08" PRIx32 " %" PRIu32 " fps", info.width,
                 info.height, info.pixel_format, info.frame_rate);
    }
}

/* Answer a capture requested while no camera streams. */
static void refuse_capture(void)
{
    if (atomic_exchange(&s_cam.capture_request, false)) {
        app_nature_cam_capture_done(s_cam.controller, APP_NC_CAPTURE_NO_CAMERA, app_photos_count());
    }
}

/* Wait for a working camera (a module plugged in later is picked up).
 * Returns false when the live view was paused meanwhile: the camera is then
 * left closed so the gallery has its memory. Captures requested meanwhile
 * fail at once so the UI never waits on a camera that is not streaming. */
static bool wait_for_camera(void)
{
    const int64_t t0 = esp_timer_get_time();
    while (atomic_load(&s_cam.preview_enabled)) {
        const bool grace = esp_timer_get_time() - t0 < CAMERA_GRACE_US;
        const esp_err_t err = camera_open(grace);
        if (err == ESP_OK) {
            log_camera_info();
            return true;
        }
        if (s_cam.camera) {
            /* Cleanup failed: the context cannot be reopened safely. */
            ESP_LOGE(TAG, "camera cleanup incomplete; not retrying");
            set_state(APP_NC_CAMERA_FAILED);
            while (true) {
                refuse_capture();
                vTaskDelay(pdMS_TO_TICKS(20));
            }
        }
        const int retry_ms = grace && err == ESP_ERR_NO_MEM ? CAMERA_GRACE_RETRY_MS : CAMERA_RETRY_MS;
        for (int t = 0; t < retry_ms / 20 && atomic_load(&s_cam.preview_enabled); ++t) {
            refuse_capture();
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
    return false;
}

#ifndef NC_BOOT_BENCHMARK
#define NC_BOOT_BENCHMARK 0     /* 1: log per-filter stage timings once at boot */
#endif

#if NC_BOOT_BENCHMARK
/* One real camera frame through every filter (active or hidden). */
static void boot_benchmark(void)
{
    if (grab_source(true) != ESP_OK) {
        return;
    }
    nc_look_default(&s_cam.look);
    for (int f = 0; f < NC_FILTER_COUNT; ++f) {
        if (f == NC_FILTER_RETIRED_5) {
            continue;
        }
        s_cam.look.filter = (nc_filter_t)f;
        const int64_t t0 = esp_timer_get_time();
        (void)nc_engine_render_src(s_cam.engine, &s_cam.look, s_cam.preview_src, PREVIEW_SRC,
                                   s_cam.frames[0], NC_QUALITY_PREVIEW);
        const int64_t total = esp_timer_get_time() - t0;
        nc_render_timing_t t;
        nc_engine_last_timing(s_cam.engine, &t);
        ESP_LOGI(TAG, "bench %-9s total %6lld us: luma %6lld filter %6lld upscale %6lld",
                 nc_filter_desc((nc_filter_t)f)->name, (long long)total, (long long)t.luma_us,
                 (long long)t.filter_us, (long long)t.upscale_us);
    }
}
#endif

static void pipeline_task(void *arg)
{
    (void)arg;
#if NC_BOOT_BENCHMARK
    if (wait_for_camera()) {
        boot_benchmark();
    }
#endif
    int failures = 0, restarts = 0;
    while (true) {
        if (!atomic_load(&s_cam.preview_enabled)) {
            /* Gallery or share screen: close the camera so its 5 MB of frames
             * are free for the gallery; it reopens in ~0.3 s on return. */
            if (s_cam.camera && !atomic_load(&s_cam.capture_request)) {
                if (camera_close() == ESP_OK) {
                    ESP_LOGI(TAG, "camera closed while the live view is paused");
                    set_state(APP_NC_CAMERA_STARTING);
                } else {
                    ESP_LOGE(TAG, "camera close failed");
                }
            }
            refuse_capture();
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        if (!s_cam.camera) {
            failures = restarts = 0;
            (void)wait_for_camera();
            continue;
        }
        if (atomic_exchange(&s_cam.capture_request, false)) {
            do_capture();
            continue;
        }
        const int slot = !atomic_load(&s_cam.busy[0]) ? 0 : (!atomic_load(&s_cam.busy[1]) ? 1 : -1);
        if (slot < 0) {
            const int64_t w0 = esp_timer_get_time();
            vTaskDelay(pdMS_TO_TICKS(2));
            s_cam.stat_slot_us += esp_timer_get_time() - w0;
            continue;
        }
        const int64_t g0 = esp_timer_get_time();
        if (grab_source(true) != ESP_OK) {
            if (++failures >= GET_FRAME_FAILURES) {
                failures = 0;
                if (++restarts <= CAMERA_RESTARTS) {
                    ESP_LOGW(TAG, "restarting camera stream");
                    if (mosaico_camera_restart(s_cam.camera) == ESP_OK) {
                        continue;
                    }
                }
                /* Stream restarts did not help (module removed, memory gone):
                 * reopen from scratch, which also reports the state on screen. */
                ESP_LOGW(TAG, "reopening camera");
                restarts = 0;
                if (camera_close() != ESP_OK) {
                    ESP_LOGE(TAG, "camera close failed");
                    set_state(APP_NC_CAMERA_FAILED);
                    vTaskDelay(pdMS_TO_TICKS(CAMERA_RETRY_MS));
                    continue;
                }
                set_state(APP_NC_CAMERA_STARTING);
            }
            continue;
        }
        failures = 0;
        restarts = 0;
        app_nature_cam_get_look(s_cam.controller, &s_cam.look);
        const int64_t t0 = esp_timer_get_time();
        s_cam.stat_grab_us += t0 - g0;
        if (nc_engine_render_src(s_cam.engine, &s_cam.look, s_cam.preview_src, PREVIEW_SRC,
                                 s_cam.frames[slot], NC_QUALITY_PREVIEW) != 0) {
            continue;
        }
        const int64_t t1 = esp_timer_get_time();
        if (present(s_cam.frames[slot], slot)) {
            ++s_cam.stat_frames;
            s_cam.stat_render_us += t1 - t0;
        }
        log_stats(t1);
    }
}

/* ------------------------------------------------------------------ hooks */

static void hook_capture(void *ctx)
{
    (void)ctx;
    if (!s_cam.task) {
        /* No pipeline (not enough memory at start): answer at once. */
        app_nature_cam_capture_done(s_cam.controller, APP_NC_CAPTURE_NO_CAMERA, app_photos_count());
        return;
    }
    atomic_store(&s_cam.capture_request, true);
}

static void hook_preview(void *ctx, bool enabled)
{
    (void)ctx;
    atomic_store(&s_cam.preview_enabled, enabled);
}

static uint32_t hook_count(void *ctx)
{
    (void)ctx;
    return app_photos_count();
}

static bool hook_info(void *ctx, uint32_t index, app_nc_photo_info_t *out)
{
    (void)ctx;
    app_photo_meta_t m;
    if (app_photos_get_meta(index, &m) != ESP_OK) {
        return false;
    }
    app_photos_display_name(&m, out->name, sizeof(out->name));
    const nc_filter_desc_t *fd = m.filter != 0xFF ? nc_filter_desc((nc_filter_t)m.filter) : NULL;
    const nc_palette_t *pd = m.palette != 0xFF ? nc_palette(m.palette) : NULL;
    if (fd && pd) {
        snprintf(out->detail, sizeof(out->detail), "%s \xC2\xB7 %s", fd->name, pd->name);
    } else {
        snprintf(out->detail, sizeof(out->detail), "%s", m.format == APP_PHOTO_PNG ? "PNG" : "JPEG");
    }
    return true;
}

static bool hook_load(void *ctx, uint32_t index, uint16_t *rgb565, char *name, size_t name_size)
{
    (void)ctx;
    app_photo_meta_t m;
    if (app_photos_get_meta(index, &m) != ESP_OK || app_photos_load_frame(index, rgb565) != ESP_OK) {
        return false;
    }
    app_photos_display_name(&m, name, name_size);
    return true;
}

static bool hook_thumb(void *ctx, uint32_t index, uint16_t *rgb565)
{
    (void)ctx;
    return app_photos_load_thumb(index, rgb565) == ESP_OK;
}

static bool hook_rename(void *ctx, uint32_t index, const char *title)
{
    (void)ctx;
    return app_photos_rename(index, title) == ESP_OK;
}

static void hook_storage(void *ctx, uint32_t *used_kb, uint32_t *total_kb)
{
    (void)ctx;
    uint64_t used = 0, total = 0;
    (void)app_photos_storage(&used, &total);
    *used_kb = (uint32_t)(used / 1024);
    *total_kb = (uint32_t)(total / 1024);
}

static void hook_share_start(void *ctx)
{
    (void)ctx;
    (void)app_share_start();
}

static void hook_share_stop(void *ctx)
{
    (void)ctx;
    app_share_stop();
}

static void hook_share_poll(void *ctx, app_nc_share_status_t *out)
{
    (void)ctx;
    app_share_status(out);
}

static bool hook_delete(void *ctx, uint32_t index)
{
    (void)ctx;
    return app_photos_delete(index) == ESP_OK;
}

static void hook_look(void *ctx, const nc_look_t *look)
{
    (void)ctx;
    s_cam.stored.version = LOOK_VERSION;
    s_cam.stored.look = *look;
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        err = nvs_set_blob(nvs, NVS_KEY_LOOK, &s_cam.stored, sizeof(s_cam.stored));
        if (err == ESP_OK) {
            err = nvs_commit(nvs);
        }
        nvs_close(nvs);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "save look failed: %s", esp_err_to_name(err));
    }
}

void app_camera_load_look(nc_look_t *out_look)
{
    nc_look_default(out_look);
    nvs_handle_t nvs;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs) != ESP_OK) {
        return;
    }
    size_t size = sizeof(s_cam.stored);
    if (nvs_get_blob(nvs, NVS_KEY_LOOK, &s_cam.stored, &size) == ESP_OK && size == sizeof(s_cam.stored) &&
            s_cam.stored.version == LOOK_VERSION) {
        *out_look = s_cam.stored.look;
        (void)nc_look_sanitize(out_look);
    }
    nvs_close(nvs);
}

/* ------------------------------------------------------------------ init */

static void free_pipeline_buffers(void)
{
    heap_caps_free(s_cam.source);
    heap_caps_free(s_cam.preview_src);
    heap_caps_free(s_cam.frames[0]);
    heap_caps_free(s_cam.frames[1]);
    heap_caps_free(s_cam.still);
    s_cam.source = s_cam.preview_src = s_cam.frames[0] = s_cam.frames[1] = s_cam.still = NULL;
}

esp_err_t app_camera_init(app_nature_cam_hooks_t *out_hooks)
{
    ESP_RETURN_ON_FALSE(out_hooks, ESP_ERR_INVALID_ARG, TAG, "hooks");
    *out_hooks = (app_nature_cam_hooks_t) {
        .capture = hook_capture,
        .preview_enable = hook_preview,
        .photo_count = hook_count,
        .photo_info = hook_info,
        .photo_load = hook_load,
        .photo_thumb = hook_thumb,
        .photo_delete = hook_delete,
        .photo_rename = hook_rename,
        .storage = hook_storage,
        .share_start = hook_share_start,
        .share_stop = hook_share_stop,
        .share_poll = hook_share_poll,
        .look_changed = hook_look,
        .ctx = NULL,
    };
    s_cam.state = APP_NC_CAMERA_STARTING;
    atomic_store(&s_cam.preview_enabled, true);
    s_cam.source = dma_frame_alloc();
    s_cam.preview_src = heap_caps_aligned_calloc(BUF_ALIGN, 1, PREVIEW_SRC_BYTES,
                                                 MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    s_cam.frames[0] = dma_frame_alloc();
    s_cam.frames[1] = dma_frame_alloc();
    s_cam.still = dma_frame_alloc();
    if (!(s_cam.source && s_cam.preview_src && s_cam.frames[0] && s_cam.frames[1] && s_cam.still) ||
            nc_engine_create(psram_alloc, heap_caps_free, &s_cam.engine) != 0) {
        /* The gallery still works; app_camera_start() shows "not enough memory". */
        log_memory("camera pipeline buffers", ESP_ERR_NO_MEM);
        free_pipeline_buffers();
        s_cam.low_memory = true;
        return ESP_ERR_NO_MEM;
    }
    nc_engine_set_clock(s_cam.engine, esp_timer_get_time);
    const ppa_client_config_t ppa_cfg = { .oper_type = PPA_OPERATION_SRM, .max_pending_trans_num = 1 };
    ESP_RETURN_ON_ERROR(ppa_register_client(&ppa_cfg, &s_cam.ppa), TAG, "PPA client");
    return ESP_OK;
}

static void on_ai_click(void *button, void *ctx)
{
    (void)button;
    (void)ctx;
    app_nature_cam_request_capture(s_cam.controller);
}

esp_err_t app_camera_start(app_nature_cam_handle_t controller)
{
    ESP_RETURN_ON_FALSE(controller && !s_cam.task, ESP_ERR_INVALID_STATE, TAG, "start");
    s_cam.controller = controller;
    /* The AI (top) button is an optional physical shutter. */
    button_handle_t buttons[BSP_BUTTON_NUM] = { 0 };
    int count = 0;
    if (bsp_iot_button_create(buttons, &count, BSP_BUTTON_NUM) != ESP_OK || count <= BSP_BUTTON_AI ||
            iot_button_register_cb(buttons[BSP_BUTTON_AI], BUTTON_SINGLE_CLICK, NULL, on_ai_click,
                                   NULL) != ESP_OK) {
        ESP_LOGW(TAG, "AI button shutter unavailable");
    }
    app_nature_cam_set_camera_state(controller, s_cam.state);
    if (s_cam.low_memory) {
        set_state(APP_NC_CAMERA_LOW_MEMORY);
        return ESP_OK;              /* gallery and sharing keep working */
    }
    const BaseType_t ok = xTaskCreatePinnedToCore(pipeline_task, "nc_pipeline", TASK_STACK, NULL,
                          TASK_PRIORITY, &s_cam.task, TASK_CORE);
    return ok == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}
