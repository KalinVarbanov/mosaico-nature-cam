// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_gsp.h"
#include "nc_filters.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Opaque camera UI controller; ownership and threading in ../README.md. */
typedef struct app_nature_cam *app_nature_cam_handle_t;

typedef enum {
    APP_NC_CAPTURE_OK = 0,
    APP_NC_CAPTURE_FAILED,
    APP_NC_CAPTURE_STORAGE_FULL,
    APP_NC_CAPTURE_NO_CAMERA,
} app_nc_capture_result_t;

/** What the live view can show; anything but READY puts a message on screen. */
typedef enum {
    APP_NC_CAMERA_STARTING = 0,         /* message only if it takes over a second */
    APP_NC_CAMERA_READY,
    APP_NC_CAMERA_NO_MODULE,            /* no camera in the LEFT slot (still looking) */
    APP_NC_CAMERA_LOW_MEMORY,           /* not enough PSRAM for any camera mode */
    APP_NC_CAMERA_FAILED,               /* module found but it does not stream */
} app_nc_camera_state_t;

#define APP_NC_THUMB            136     /* gallery thumbnail side, RGB565 */
#define APP_NC_NAME_MAX         64      /* UTF-8 photo name incl. NUL */
#define APP_NC_QR_MAX           57      /* largest QR side the share screen draws */

typedef struct {
    char name[APP_NC_NAME_MAX];         /* title, or IMG_0001 when unnamed */
    char detail[40];                    /* e.g. "ASCII · Moss" */
} app_nc_photo_info_t;

typedef enum {
    APP_NC_SHARE_OFF = 0,
    APP_NC_SHARE_CONNECTING,
    APP_NC_SHARE_READY,
    APP_NC_SHARE_NO_WIFI,               /* no Wi-Fi saved in Vibe Mode */
    APP_NC_SHARE_FAILED,
} app_nc_share_state_t;

typedef struct {
    app_nc_share_state_t state;
    char host[40];                      /* "naturecam.local" */
    char address[48];                   /* "http://192.168.1.12" */
    char message[64];                   /* network name or failure text */
    uint8_t qr_size;                    /* modules per side, 0 = none */
    uint8_t qr[(APP_NC_QR_MAX * APP_NC_QR_MAX + 7) / 8]; /* row-major bits, 1 = dark */
} app_nc_share_status_t;

/** Platform services. Called on the UI (render) task; must not block for
 *  long. photo_load/photo_thumb may take tens of milliseconds (file + decode). */
typedef struct {
    /** Start an asynchronous capture; finish with app_nature_cam_capture_done(). */
    void (*capture)(void *ctx);
    /** Pause (false) or resume (true) live preview frames. */
    void (*preview_enable)(void *ctx, bool enabled);
    uint32_t (*photo_count)(void *ctx);
    bool (*photo_info)(void *ctx, uint32_t index, app_nc_photo_info_t *out);
    /** Decode photo index (0 = oldest) into a NC_FRAME^2 RGB565 buffer. */
    bool (*photo_load)(void *ctx, uint32_t index, uint16_t *rgb565, char *name, size_t name_size);
    /** Decode the APP_NC_THUMB^2 RGB565 thumbnail of photo index. */
    bool (*photo_thumb)(void *ctx, uint32_t index, uint16_t *rgb565);
    bool (*photo_delete)(void *ctx, uint32_t index);
    /** Set the photo title (UTF-8); "" restores the IMG_ name. */
    bool (*photo_rename)(void *ctx, uint32_t index, const char *title);
    /** Photo storage use, in kilobytes. */
    void (*storage)(void *ctx, uint32_t *used_kb, uint32_t *total_kb);
    /** Start / stop Wi-Fi sharing; poll its state every UI tick while shown. */
    void (*share_start)(void *ctx);
    void (*share_stop)(void *ctx);
    void (*share_poll)(void *ctx, app_nc_share_status_t *out);
    /** Persist the look; called after the user stops adjusting (debounced). */
    void (*look_changed)(void *ctx, const nc_look_t *look);
    void *ctx;
} app_nature_cam_hooks_t;

/** Create the controller for ui (must outlive it). initial may be NULL for
 *  defaults; it is sanitized and copied. hooks are copied; all are required. */
esp_gsp_err_t app_nature_cam_create(esp_gsp_handle_t ui, const nc_look_t *initial,
                                    const app_nature_cam_hooks_t *hooks,
                                    app_nature_cam_handle_t *out_handle);

/** Copy the current look. Any task; never blocks (retries a seqlock). */
void app_nature_cam_get_look(app_nature_cam_handle_t handle, nc_look_t *out_look);

/** Show a borrowed NC_FRAME^2 RGB565 frame. Any task. Returns
 *  ESP_GSP_ERR_INVALID_STATE (frame still owned by the caller, no release
 *  callback) while the gallery is open; otherwise as esp_gsp_canvas_try_push(). */
esp_gsp_err_t app_nature_cam_present(app_nature_cam_handle_t handle, const uint16_t *frame,
                                     esp_gsp_canvas_release_cb_t on_release, void *release_ctx);

/** Report a finished capture. Any task; applied on the next UI tick. */
void app_nature_cam_capture_done(app_nature_cam_handle_t handle, app_nc_capture_result_t result,
                                 uint32_t photo_count);

/** Report the camera state. Any task; applied on the next UI tick. */
void app_nature_cam_set_camera_state(app_nature_cam_handle_t handle, app_nc_camera_state_t state);

/** Request a capture as if the shutter was tapped (e.g. physical button). Any task. */
void app_nature_cam_request_capture(app_nature_cam_handle_t handle);

/** Detach callbacks and free. Quiesce frame producers and GSP dispatch first. */
esp_gsp_err_t app_nature_cam_destroy(app_nature_cam_handle_t *handle);

#ifdef __cplusplus
}
#endif
