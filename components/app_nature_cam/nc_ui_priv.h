// SPDX-License-Identifier: Apache-2.0
#pragma once

/* Controller state shared by the UI sources. Everything here runs on the GSP
 * render task unless marked atomic. */

#include <stdatomic.h>

#include "app_nature_cam.h"

#define TICK_MS                 50
#define NC_GRID_TOP             92      /* thumbnails start below the header */
#define NC_GRID_X0              28
#define NC_GRID_COLS            3
#define NC_GRID_GAP             8
#define NC_GRID_PITCH           (APP_NC_THUMB + NC_GRID_GAP)
#define NC_GRID_RADIUS          12
#define NC_GRID_VISIBLE_ROWS    5       /* rows that can intersect the grid area */
#define NC_THUMB_SLOTS          36      /* decoded thumbnail cache (~1.3 MB) */
#define NC_TILE                 56
#define NC_QR_BOX               176
#define NC_KEYS                 30
#define NC_RENAME_MAX_CHARS     24

typedef enum {
    MODE_CAMERA = 0,
    MODE_SHEET,
    MODE_GRID,
    MODE_VIEWER,
    MODE_RENAME,
    MODE_SHARE,
} ui_mode_t;

typedef enum {
    KB_EN = 0,
    KB_BG,
    KB_NUM,
} kb_layout_t;

typedef struct {
    int32_t index;              /* photo index, -1 = free */
    uint32_t stamp;             /* LRU */
    uint16_t *px;               /* APP_NC_THUMB^2 RGB565 */
} thumb_slot_t;

struct app_nature_cam {
    esp_gsp_handle_t ui;
    app_nature_cam_hooks_t hooks;

    /* Look shared with the frame producer through a seqlock (UI task writes). */
    atomic_uint look_seq;
    nc_look_t look;

    /* Cross-task requests, consumed on the UI tick. */
    atomic_bool capture_request;
    atomic_bool capture_done;
    atomic_int capture_result;
    atomic_uint capture_count;
    atomic_bool ui_canvas;      /* preview canvas owned by the UI (not the camera) */
    atomic_int camera_state;    /* app_nc_camera_state_t from the platform */

    /* UI task only. */
    void *timer;
    ui_mode_t mode;
    ui_mode_t share_return;     /* mode to restore after the share screen */
    bool capturing;
    uint32_t photo_count;
    unsigned tick_count;
    unsigned toast_ticks;
    unsigned flash_ticks;
    unsigned save_ticks;
    app_nc_camera_state_t status_state; /* last camera state seen by the tick */
    unsigned status_wait;       /* ticks spent in STARTING */
    int status_shown;           /* state + 1 on screen, 0 = hidden, -1 = refresh */
    bool gallery_ready;         /* gallery buffers allocated */
    unsigned gallery_free_ticks;    /* countdown to freeing them, 0 = none */
    unsigned gallery_wait_ticks;    /* gallery requested, waiting for the camera's memory */
    bool pointer_down;
    bool pointer_wait_release;  /* after a screen change, until the finger lifts */
    int32_t down_x, down_y, last_x, last_y;
    esp_gsp_err_t last_error;

    /* Gallery grid. */
    int32_t scroll;
    int32_t max_scroll;
    bool dragging;
    int32_t drag_start_scroll;
    int32_t fling;              /* px per tick, decays */
    int32_t last_drag_y;
    thumb_slot_t slots[NC_THUMB_SLOTS];
    uint32_t stamp;
    uint16_t *visible[NC_GRID_VISIBLE_ROWS * NC_GRID_COLS];  /* thumbnails for the draw callback */
    int32_t visible_first_row;

    /* Viewer. */
    uint32_t viewer_index;
    bool viewer_redraw;         /* compose again once the frame is released */
    bool viewer_drag;           /* horizontal swipe in progress */
    bool viewer_settle;         /* animating viewer_dx back to 0 */
    int32_t viewer_dx;          /* photo offset while swiping, px */
    uint16_t *viewer_photo;     /* decoded photo; a preview frame holds the shifted copy GSP reads */
    bool chrome;
    bool confirm_open;
    /* Two NC_FRAME^2 RGB565 frames for the preview bind (viewer, share screen).
     * GSP keeps the shown frame until the next one has rendered, so one frame
     * alone would stay busy forever after the first push. */
    uint16_t *preview_frames[2];
    atomic_bool preview_busy[2];

    /* Camera tile. */
    /* Two NC_TILE^2 frames: GSP keeps the shown one until the next has rendered. */
    uint16_t *tile[2];
    uint16_t *tile_thumb;       /* APP_NC_THUMB^2 decode scratch while the gallery cache is freed */
    atomic_bool tile_busy[2];
    int32_t tile_count;         /* photo count the tile shows, -1 = stale */

    /* Rename. */
    char text[APP_NC_NAME_MAX];
    kb_layout_t layout;
    bool shift;

    /* Share. */
    app_nc_share_status_t *share;   /* last shown state */
    app_nc_share_status_t *share_now;
    bool qr_dirty;              /* share frame still to push (preview frame in flight) */
};

/* app_nature_cam.c */
void nc_remember(struct app_nature_cam *s, esp_gsp_err_t err);
void nc_toast(struct app_nature_cam *s, const char *text);
/* A free preview frame (NULL while GSP holds both) and its push to the preview bind. */
uint16_t *nc_preview_acquire(struct app_nature_cam *s, int *out_slot);
/* Gallery buffers (thumbnails, viewer and preview frames, ~2.7 MB) exist only
 * while a gallery screen is open, so the camera has the memory otherwise.
 * acquire: false when they cannot be allocated. release_later: free them a
 * few ticks after returning to the camera, once GSP released every frame. */
bool nc_gallery_acquire(struct app_nature_cam *s);
void nc_gallery_release_later(struct app_nature_cam *s);
void nc_gallery_release_tick(struct app_nature_cam *s);
void nc_gallery_wait_tick(struct app_nature_cam *s);
bool nc_preview_push(struct app_nature_cam *s, int slot);
void nc_set_mode(struct app_nature_cam *s, ui_mode_t mode);
void nc_refresh_count(struct app_nature_cam *s);

/* nc_gallery.c */
esp_gsp_err_t nc_gallery_init(struct app_nature_cam *s);
void nc_gallery_free(struct app_nature_cam *s);
void nc_grid_open(struct app_nature_cam *s);
void nc_grid_tick(struct app_nature_cam *s);
void nc_grid_pointer(struct app_nature_cam *s, int32_t x, int32_t y, bool pressed);
void nc_thumbs_flush(struct app_nature_cam *s);
void nc_viewer_open(struct app_nature_cam *s, uint32_t index);
void nc_viewer_show(struct app_nature_cam *s, uint32_t index);
void nc_viewer_tick(struct app_nature_cam *s);
void nc_viewer_delete_ask(struct app_nature_cam *s);
void nc_viewer_delete(struct app_nature_cam *s);
void nc_viewer_pointer(struct app_nature_cam *s, int32_t x, int32_t y, bool pressed);
void nc_tile_refresh(struct app_nature_cam *s);

/* nc_rename.c */
void nc_rename_open(struct app_nature_cam *s);
bool nc_rename_event(struct app_nature_cam *s, const esp_gsp_event_t *ev);

/* nc_share.c */
esp_gsp_err_t nc_share_init(struct app_nature_cam *s);
void nc_share_free(struct app_nature_cam *s);
void nc_share_open(struct app_nature_cam *s);
void nc_share_close(struct app_nature_cam *s);
void nc_share_tick(struct app_nature_cam *s);
