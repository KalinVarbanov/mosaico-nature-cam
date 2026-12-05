// SPDX-License-Identifier: Apache-2.0
/* Portable camera UI controller core: modes, filter carousel, settings sheet,
 * capture feedback and event routing. Gallery, rename and share screens live
 * in nc_gallery.c, nc_rename.c and nc_share.c. Runs on the GSP render task;
 * frame producers use only the thread-safe functions in app_nature_cam.h. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nc_ui_priv.h"

/* Canvas APIs take the raw bind ID; GSPC has no typed Canvas helper. */
#define GSP_BUNDLE_ENABLE_RAW_IDS 1
#include "bundle_gsp.h"
#include "nc_seg_table.h"

#define TOAST_TICKS             22      /* ~1.1 s */
#define FLASH_TICKS             3
#define SAVE_DEBOUNCE_TICKS     40      /* persist 2 s after the last change */
#define SLIDER_RANGE            1000
#define SWIPE_MIN_PX            50
#define TAP_MAX_PX              10
#define CAMERA_SWIPE_TOP        96      /* below the filter pill */
#define CAMERA_SWIPE_BOTTOM     384     /* above the bottom bar */
#define SHEET_TOP               196
#define VALUE_LEN               24
#define CAMERA_WAIT_TICKS       20      /* "Starting camera..." only after ~1 s */
#define STATUS_BG               0x0841  /* near-black behind the camera message */

/* ------------------------------------------------------------------ binds */

void nc_remember(struct app_nature_cam *s, esp_gsp_err_t err)
{
    if (err != ESP_GSP_OK) {
        s->last_error = err;
    }
}

#define SWITCH5(i, fmt_call) \
    switch (i) { case 0: return fmt_call(0); case 1: return fmt_call(1); case 2: return fmt_call(2); \
    case 3: return fmt_call(3); case 4: return fmt_call(4); default: return ESP_GSP_ERR_INVALID_ARG; }

static esp_gsp_err_t row_visible(esp_gsp_handle_t ui, int i, bool v)
{
#define CALL(n) gsp_camera_row_##n##_set_visible(ui, v)
    SWITCH5(i, CALL)
#undef CALL
}
static esp_gsp_err_t row_label(esp_gsp_handle_t ui, int i, const char *t)
{
#define CALL(n) gsp_camera_row_label_##n##_set_text(ui, t)
    SWITCH5(i, CALL)
#undef CALL
}
static esp_gsp_err_t row_value(esp_gsp_handle_t ui, int i, const char *t)
{
#define CALL(n) gsp_camera_row_value_##n##_set_text(ui, t)
    SWITCH5(i, CALL)
#undef CALL
}
static esp_gsp_err_t slider_set(esp_gsp_handle_t ui, int i, int32_t v)
{
#define CALL(n) gsp_camera_slider_##n##_set_value(ui, v)
    SWITCH5(i, CALL)
#undef CALL
}

/* One dot per carousel entry; must match FILTER_COUNT in tools/gen_scene.py. */
#define CAROUSEL_DOTS 5
static esp_gsp_err_t (*const DOT_VISIBLE[CAROUSEL_DOTS])(esp_gsp_handle_t, bool) = {
    gsp_camera_dot_0_set_visible, gsp_camera_dot_1_set_visible, gsp_camera_dot_2_set_visible,
    gsp_camera_dot_3_set_visible, gsp_camera_dot_4_set_visible,
};
static esp_gsp_err_t (*const PAL_SELECTED[NC_PALETTE_COUNT])(esp_gsp_handle_t, bool) = {
    gsp_camera_pal_sel_0_set_visible, gsp_camera_pal_sel_1_set_visible,
    gsp_camera_pal_sel_2_set_visible, gsp_camera_pal_sel_3_set_visible,
    gsp_camera_pal_sel_4_set_visible, gsp_camera_pal_sel_5_set_visible,
    gsp_camera_pal_sel_6_set_visible,
};

/* ------------------------------------------------------------------ look */

static void look_write_begin(struct app_nature_cam *s)
{
    atomic_fetch_add_explicit(&s->look_seq, 1u, memory_order_relaxed);
    atomic_thread_fence(memory_order_release);
}

static void look_write_end(struct app_nature_cam *s)
{
    atomic_fetch_add_explicit(&s->look_seq, 1u, memory_order_release);
    s->save_ticks = SAVE_DEBOUNCE_TICKS;
}

void app_nature_cam_get_look(app_nature_cam_handle_t s, nc_look_t *out)
{
    if (!s || !out) {
        return;
    }
    for (;;) {
        const unsigned a = atomic_load_explicit(&s->look_seq, memory_order_acquire);
        if (a & 1u) {
            continue;
        }
        memcpy(out, &s->look, sizeof(*out));
        atomic_thread_fence(memory_order_acquire);
        if (atomic_load_explicit(&s->look_seq, memory_order_relaxed) == a) {
            return;
        }
    }
}

static int32_t value_to_slider(const nc_param_desc_t *d, int32_t v)
{
    const int32_t span = d->max - d->min;
    return span > 0 ? (int32_t)(((int64_t)(v - d->min) * SLIDER_RANGE + span / 2) / span) : 0;
}

static int32_t slider_to_value(const nc_param_desc_t *d, int32_t pos)
{
    pos = pos < 0 ? 0 : (pos > SLIDER_RANGE ? SLIDER_RANGE : pos);
    const int32_t span = d->max - d->min;
    int32_t v = d->min + (int32_t)(((int64_t)pos * span + SLIDER_RANGE / 2) / SLIDER_RANGE);
    v = d->min + ((v - d->min + d->step / 2) / d->step) * d->step;
    return v > d->max ? d->max : v;
}

/* ------------------------------------------------------------------ views */

void nc_toast(struct app_nature_cam *s, const char *text)
{
    nc_remember(s, gsp_camera_toast_text_set_text(s->ui, text));
    nc_remember(s, gsp_camera_toast_set_visible(s->ui, true));
    s->toast_ticks = TOAST_TICKS;
}

void nc_refresh_count(struct app_nature_cam *s)
{
    s->photo_count = s->hooks.photo_count(s->hooks.ctx);
    char text[12];
    snprintf(text, sizeof(text), "%u", (unsigned)s->photo_count);
    nc_remember(s, gsp_camera_gallery_count_set_text(s->ui, text));
}

static void refresh_filter(struct app_nature_cam *s)
{
    const nc_filter_desc_t *d = nc_filter_desc(s->look.filter);
    nc_remember(s, gsp_camera_filter_name_set_text(s->ui, d->name));
    const int active = nc_active_filter_index(s->look.filter);
    for (int i = 0; i < CAROUSEL_DOTS; ++i) {
        nc_remember(s, DOT_VISIBLE[i](s->ui, i == active));
    }
    nc_remember(s, gsp_camera_mirror_on_set_visible(s->ui, s->look.mirror));
}

static void refresh_row_value(struct app_nature_cam *s, int row)
{
    const nc_filter_desc_t *d = nc_filter_desc(s->look.filter);
    char text[VALUE_LEN];
    nc_param_format(&d->params[row], s->look.values[s->look.filter][row], text, sizeof(text));
    nc_remember(s, row_value(s->ui, row, text));
}

/* Choice row: show the segment group for its option count and mark the choice. */
static void refresh_row_choice(struct app_nature_cam *s, int row)
{
    const nc_param_desc_t *p = &nc_filter_desc(s->look.filter)->params[row];
    const int g = p->option_count - NC_SEG_MIN;
    const int32_t v = s->look.values[s->look.filter][row];
    for (int k = 0; k < p->option_count; ++k) {
        nc_remember(s, esp_gsp_component_set_visible(s->ui, NC_SEG_SEL_KEY[row][g][k], k == v));
    }
}

static void refresh_row(struct app_nature_cam *s, int row)
{
    const nc_param_desc_t *p = &nc_filter_desc(s->look.filter)->params[row];
    const bool choice = p->options && p->option_count >= NC_SEG_MIN && p->option_count <= NC_SEG_MAX;
    nc_remember(s, esp_gsp_component_set_visible(s->ui, NC_RNG_KEY[row], !choice));
    for (int g = 0; g < NC_SEG_GROUPS; ++g) {
        nc_remember(s, esp_gsp_component_set_visible(s->ui, NC_SEG_GROUP_KEY[row][g],
                                                     choice && g == p->option_count - NC_SEG_MIN));
    }
    if (choice) {
        const int g = p->option_count - NC_SEG_MIN;
        for (int k = 0; k < p->option_count; ++k) {
            nc_remember(s, esp_gsp_component_set_text(s->ui, NC_SEG_LABEL_KEY[row][g][k], p->options[k]));
        }
        refresh_row_choice(s, row);
        return;
    }
    nc_remember(s, slider_set(s->ui, row, value_to_slider(p, s->look.values[s->look.filter][row])));
    refresh_row_value(s, row);
}

static void refresh_palette(struct app_nature_cam *s)
{
    for (int i = 0; i < NC_PALETTE_COUNT; ++i) {
        nc_remember(s, PAL_SELECTED[i](s->ui, i == s->look.palette));
    }
    nc_remember(s, gsp_camera_invert_on_set_visible(s->ui, s->look.invert));
}

static void refresh_sheet(struct app_nature_cam *s)
{
    const nc_filter_desc_t *d = nc_filter_desc(s->look.filter);
    nc_remember(s, gsp_camera_sheet_title_set_text(s->ui, d->name));
    nc_remember(s, gsp_camera_sheet_sub_set_text(s->ui, d->subtitle));
    for (int i = 0; i < NC_MAX_PARAMS; ++i) {
        const bool used = i < d->param_count;
        nc_remember(s, row_visible(s->ui, i, used));
        if (!used) {
            continue;
        }
        nc_remember(s, row_label(s->ui, i, d->params[i].label));
        refresh_row(s, i);
    }
    refresh_palette(s);
}

/* Move step entries through the active-filter carousel (wraps around). */
static void step_filter(struct app_nature_cam *s, int step)
{
    const nc_filter_t next = nc_active_filter(nc_active_filter_index(s->look.filter) + step);
    look_write_begin(s);
    s->look.filter = next;
    look_write_end(s);
    refresh_filter(s);
    if (s->mode == MODE_SHEET) {
        refresh_sheet(s);
    }
}

/* Dark preview while the camera (re)starts. Setting it also drops the last
 * gallery, viewer or share frame, so their buffers can be freed; the camera's
 * first pushed frame replaces it. */
static void camera_bg_draw(const esp_gsp_canvas_surface_t *sf, void *ctx)
{
    (void)ctx;
    for (uint16_t r = 0; r < sf->height; ++r) {
        uint8_t *line = (uint8_t *)sf->pixels + (size_t)r * sf->stride_bytes;
        if (sf->pixel_format != ESP_GSP_CANVAS_PIXEL_RGB565) {
            memset(line, 0, (size_t)sf->width * 3);
            continue;
        }
        uint16_t *row = (uint16_t *)line;
        for (uint16_t x = 0; x < sf->width; ++x) {
            row[x] = STATUS_BG;
        }
    }
}

void nc_set_mode(struct app_nature_cam *s, ui_mode_t mode)
{
    const bool camera = mode == MODE_CAMERA || mode == MODE_SHEET;
    const bool was_camera = s->mode == MODE_CAMERA || s->mode == MODE_SHEET;
    s->mode = mode;
    /* A gesture that began on the previous screen (e.g. the press that opened
     * this one) must not be finished here as a tap or swipe. */
    s->pointer_wait_release = s->pointer_down;
    s->pointer_down = false;
    s->dragging = false;
    nc_remember(s, gsp_camera_cam_ui_set_visible(s->ui, mode == MODE_CAMERA));
    nc_remember(s, gsp_camera_sheet_set_visible(s->ui, mode == MODE_SHEET));
    nc_remember(s, gsp_camera_grid_ui_set_visible(s->ui, mode == MODE_GRID));
    nc_remember(s, gsp_camera_viewer_set_visible(s->ui, mode == MODE_VIEWER));
    nc_remember(s, gsp_camera_rename_ui_set_visible(s->ui, mode == MODE_RENAME));
    nc_remember(s, gsp_camera_share_ui_set_visible(s->ui, mode == MODE_SHARE));
    if (camera != was_camera) {
        /* The UI owns the preview canvas outside the camera screens; the
         * camera's next pushed frame takes it back. */
        atomic_store(&s->ui_canvas, !camera);
        if (camera) {
            nc_remember(s, esp_gsp_canvas_set_draw_cb(s->ui, GSP_CAMERA_BIND_PREVIEW, camera_bg_draw, s));
            nc_gallery_release_later(s);
        }
        s->hooks.preview_enable(s->hooks.ctx, camera);
    }
    if (mode == MODE_SHEET) {
        refresh_sheet(s);
    }
    if (mode == MODE_CAMERA) {
        nc_tile_refresh(s);
    }
}

/* ------------------------------------------------------------------ camera status */

static const struct {
    const char *title, *line1, *line2;
} CAMERA_TEXT[] = {
    [APP_NC_CAMERA_STARTING] = { "Starting camera...", "", "" },
    [APP_NC_CAMERA_READY] = { "", "", "" },
    [APP_NC_CAMERA_NO_MODULE] = { "No camera module", "Plug the camera into the LEFT slot.",
                                  "It starts by itself. Gallery still works." },
    [APP_NC_CAMERA_LOW_MEMORY] = { "Not enough memory", "The camera could not get the memory",
                                   "it needs. Please restart the device." },
    [APP_NC_CAMERA_FAILED] = { "Camera not responding", "Re-seat the camera in the LEFT slot",
                               "and restart the device." },
};

static app_nc_camera_state_t camera_state(const struct app_nature_cam *s)
{
    const int v = atomic_load(&s->camera_state);
    return v >= APP_NC_CAMERA_STARTING && v <= APP_NC_CAMERA_FAILED ? (app_nc_camera_state_t)v
           : APP_NC_CAMERA_FAILED;
}

/* Show or hide the message over the live view (dark camera_bg_draw behind it). */
static void camera_status_tick(struct app_nature_cam *s)
{
    const app_nc_camera_state_t state = camera_state(s);
    if (state != s->status_state) {
        s->status_state = state;
        s->status_wait = 0;
        s->status_shown = -1;
    }
    if (state == APP_NC_CAMERA_STARTING && s->status_wait < CAMERA_WAIT_TICKS) {
        ++s->status_wait;
    }
    const bool show = state != APP_NC_CAMERA_READY &&
                      (state != APP_NC_CAMERA_STARTING || s->status_wait >= CAMERA_WAIT_TICKS);
    if (show && s->status_shown != (int)state + 1) {
        nc_remember(s, gsp_camera_cam_status_title_set_text(s->ui, CAMERA_TEXT[state].title));
        nc_remember(s, gsp_camera_cam_status_line1_set_text(s->ui, CAMERA_TEXT[state].line1));
        nc_remember(s, gsp_camera_cam_status_line2_set_text(s->ui, CAMERA_TEXT[state].line2));
        nc_remember(s, gsp_camera_cam_status_set_visible(s->ui, true));
        s->status_shown = (int)state + 1;
    } else if (!show && s->status_shown != 0) {
        nc_remember(s, gsp_camera_cam_status_set_visible(s->ui, false));
        s->status_shown = 0;
    }
}

/* ------------------------------------------------------------------ capture */

static void start_capture(struct app_nature_cam *s)
{
    if (s->capturing || (s->mode != MODE_CAMERA && s->mode != MODE_SHEET)) {
        return;
    }
    if (camera_state(s) != APP_NC_CAMERA_READY) {
        nc_toast(s, camera_state(s) == APP_NC_CAMERA_STARTING ? "Camera starting..." : "No camera");
        return;
    }
    if (s->mode == MODE_SHEET) {
        nc_set_mode(s, MODE_CAMERA);
    }
    s->capturing = true;
    nc_remember(s, gsp_camera_flash_set_visible(s->ui, true));
    s->flash_ticks = FLASH_TICKS;
    nc_toast(s, "Developing...");
    s->toast_ticks = 0;     /* stays until the capture reports back */
    s->hooks.capture(s->hooks.ctx);
}

static void finish_capture(struct app_nature_cam *s)
{
    s->capturing = false;
    const int result = atomic_load(&s->capture_result);
    nc_refresh_count(s);
    s->tile_count = -1;
    nc_tile_refresh(s);
    nc_thumbs_flush(s);
    if (result == APP_NC_CAPTURE_OK) {
        char text[32];
        snprintf(text, sizeof(text), "Saved  #%u", (unsigned)s->photo_count);
        nc_toast(s, text);
    } else {
        nc_toast(s, result == APP_NC_CAPTURE_STORAGE_FULL ? "Storage full"
                 : (result == APP_NC_CAPTURE_NO_CAMERA ? "Camera not ready" : "Capture failed"));
    }
}

/* ------------------------------------------------------------------ input */

static bool sheet_event(struct app_nature_cam *s, const esp_gsp_event_t *ev)
{
    static bool (*const PAL_EVENT[NC_PALETTE_COUNT])(const esp_gsp_event_t *) = {
        gsp_camera_event_is_pal_0, gsp_camera_event_is_pal_1, gsp_camera_event_is_pal_2,
        gsp_camera_event_is_pal_3, gsp_camera_event_is_pal_4, gsp_camera_event_is_pal_5,
        gsp_camera_event_is_pal_6,
    };
    static bool (*const SLIDER_EVENT[NC_MAX_PARAMS])(const esp_gsp_event_t *) = {
        gsp_camera_event_is_slider_0, gsp_camera_event_is_slider_1, gsp_camera_event_is_slider_2,
        gsp_camera_event_is_slider_3, gsp_camera_event_is_slider_4,
    };
    if (gsp_camera_event_is_btn_invert(ev)) {
        look_write_begin(s);
        s->look.invert = !s->look.invert;
        look_write_end(s);
        refresh_palette(s);
        return true;
    }
    for (int i = 0; i < NC_PALETTE_COUNT; ++i) {
        if (PAL_EVENT[i](ev)) {
            look_write_begin(s);
            s->look.palette = (uint8_t)i;
            look_write_end(s);
            refresh_palette(s);
            return true;
        }
    }
    const nc_filter_desc_t *d = nc_filter_desc(s->look.filter);
    for (int i = 0; i < d->param_count; ++i) {
        const nc_param_desc_t *p = &d->params[i];
        if (p->options && p->option_count >= NC_SEG_MIN && p->option_count <= NC_SEG_MAX) {
            const int g = p->option_count - NC_SEG_MIN;
            for (int k = 0; k < p->option_count; ++k) {
                if (ev->action_id == NC_SEG_ACT[i][g][k]) {
                    if (k != s->look.values[s->look.filter][i]) {
                        look_write_begin(s);
                        s->look.values[s->look.filter][i] = k;
                        look_write_end(s);
                        refresh_row_choice(s, i);
                    }
                    return true;
                }
            }
            continue;
        }
        if (SLIDER_EVENT[i](ev)) {
            const int32_t v = slider_to_value(&d->params[i], (int32_t)ev->arg);
            if (v != s->look.values[s->look.filter][i]) {
                look_write_begin(s);
                s->look.values[s->look.filter][i] = v;
                look_write_end(s);
                refresh_row_value(s, i);
            }
            return true;
        }
    }
    return false;
}

static void on_event(esp_gsp_handle_t ui, const esp_gsp_event_t *ev, void *ctx)
{
    (void)ui;
    struct app_nature_cam *s = ctx;
    if (ev->type != ESP_GSP_EVENT_CALL) {
        return;
    }
    if (s->mode == MODE_RENAME && nc_rename_event(s, ev)) {
        return;
    }
    if (gsp_camera_event_is_btn_mirror(ev)) {
        look_write_begin(s);
        s->look.mirror = !s->look.mirror;
        look_write_end(s);
        refresh_filter(s);
        nc_toast(s, s->look.mirror ? "Mirror on" : "Mirror off");
    } else if (gsp_camera_event_is_btn_prev(ev)) {
        step_filter(s, -1);
    } else if (gsp_camera_event_is_btn_next(ev)) {
        step_filter(s, 1);
    } else if (gsp_camera_event_is_btn_shutter(ev)) {
        start_capture(s);
    } else if (gsp_camera_event_is_btn_tune(ev)) {
        nc_set_mode(s, MODE_SHEET);
    } else if (gsp_camera_event_is_btn_done(ev)) {
        nc_set_mode(s, MODE_CAMERA);
    } else if (gsp_camera_event_is_btn_gallery(ev)) {
        if (!s->capturing) {
            nc_grid_open(s);
        }
    } else if (gsp_camera_event_is_btn_grid_back(ev)) {
        nc_set_mode(s, MODE_CAMERA);
    } else if (gsp_camera_event_is_btn_share(ev) || gsp_camera_event_is_btn_vshare(ev)) {
        nc_share_open(s);
    } else if (gsp_camera_event_is_btn_share_stop(ev)) {
        nc_share_close(s);
    } else if (gsp_camera_event_is_btn_back(ev)) {
        nc_grid_open(s);
    } else if (gsp_camera_event_is_btn_rename(ev)) {
        nc_rename_open(s);
    } else if (gsp_camera_event_is_btn_delete(ev)) {
        nc_viewer_delete_ask(s);
    } else if (gsp_camera_event_is_btn_cancel(ev)) {
        s->confirm_open = false;
        nc_remember(s, gsp_camera_confirm_set_visible(s->ui, false));
    } else if (gsp_camera_event_is_btn_confirm_delete(ev)) {
        nc_viewer_delete(s);
    } else if (s->mode == MODE_SHEET) {
        (void)sheet_event(s, ev);
    }
}

static void on_pointer(esp_gsp_handle_t ui, int32_t x, int32_t y, bool pressed, void *ctx)
{
    (void)ui;
    struct app_nature_cam *s = ctx;
    if (s->pointer_wait_release) {
        s->pointer_wait_release = pressed;  /* ignore the rest of the old gesture */
        return;
    }
    if (s->mode == MODE_GRID) {
        nc_grid_pointer(s, x, y, pressed);
        return;
    }
    if (s->mode == MODE_VIEWER) {
        nc_viewer_pointer(s, x, y, pressed);
        return;
    }
    if (pressed) {
        if (!s->pointer_down) {
            s->pointer_down = true;
            s->down_x = x;
            s->down_y = y;
        }
        s->last_x = x;
        s->last_y = y;
        return;
    }
    if (!s->pointer_down) {
        return;
    }
    s->pointer_down = false;
    const int32_t dx = s->last_x - s->down_x, dy = s->last_y - s->down_y;
    const int32_t adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
    const bool swipe = adx > SWIPE_MIN_PX && adx > ady;
    const bool tap = adx < TAP_MAX_PX && ady < TAP_MAX_PX;
    const int step = dx < 0 ? 1 : -1;
    if (s->mode == MODE_CAMERA && swipe && s->down_y > CAMERA_SWIPE_TOP && s->down_y < CAMERA_SWIPE_BOTTOM) {
        step_filter(s, step);
    } else if (s->mode == MODE_SHEET && tap && s->down_y < SHEET_TOP) {
        nc_set_mode(s, MODE_CAMERA);
    }
}

static void tick(esp_gsp_handle_t ui, void *ctx)
{
    (void)ui;
    struct app_nature_cam *s = ctx;
    ++s->tick_count;
    if (atomic_exchange(&s->capture_request, false)) {
        start_capture(s);
    }
    if (atomic_exchange(&s->capture_done, false)) {
        finish_capture(s);
    }
    if (s->flash_ticks && --s->flash_ticks == 0) {
        nc_remember(s, gsp_camera_flash_set_visible(s->ui, false));
    }
    if (s->toast_ticks && --s->toast_ticks == 0) {
        nc_remember(s, gsp_camera_toast_set_visible(s->ui, false));
    }
    switch (s->mode) {
    case MODE_GRID:
        nc_grid_tick(s);
        break;
    case MODE_VIEWER:
        nc_viewer_tick(s);
        break;
    case MODE_SHARE:
        nc_share_tick(s);
        break;
    case MODE_CAMERA:
        nc_tile_refresh(s);     /* retries while the previous tile frame is in flight */
        nc_gallery_wait_tick(s);
        nc_gallery_release_tick(s);
        break;
    case MODE_SHEET:
        nc_gallery_wait_tick(s);
        nc_gallery_release_tick(s);
        break;
    default:
        break;
    }
    camera_status_tick(s);
    if (s->save_ticks && --s->save_ticks == 0) {
        nc_look_t copy;
        memcpy(&copy, &s->look, sizeof(copy));  /* UI task is the only writer */
        s->hooks.look_changed(s->hooks.ctx, &copy);
    }
}

/* ------------------------------------------------------------------ API */

esp_gsp_err_t app_nature_cam_present(app_nature_cam_handle_t s, const uint16_t *frame,
                                     esp_gsp_canvas_release_cb_t on_release, void *release_ctx)
{
    if (!s || !frame) {
        return ESP_GSP_ERR_INVALID_ARG;
    }
    if (atomic_load(&s->ui_canvas)) {
        return ESP_GSP_ERR_INVALID_STATE;
    }
    return esp_gsp_canvas_try_push(s->ui, GSP_CAMERA_BIND_PREVIEW, frame, NC_FRAME * sizeof(uint16_t),
                                   on_release, release_ctx);
}

void app_nature_cam_capture_done(app_nature_cam_handle_t s, app_nc_capture_result_t result,
                                 uint32_t photo_count)
{
    if (!s) {
        return;
    }
    atomic_store(&s->capture_result, (int)result);
    atomic_store(&s->capture_count, photo_count);
    atomic_store(&s->capture_done, true);
}

void app_nature_cam_set_camera_state(app_nature_cam_handle_t s, app_nc_camera_state_t state)
{
    if (s) {
        atomic_store(&s->camera_state, (int)state);
    }
}

void app_nature_cam_request_capture(app_nature_cam_handle_t s)
{
    if (s) {
        atomic_store(&s->capture_request, true);
    }
}

static void free_state(struct app_nature_cam *s)
{
    nc_gallery_free(s);
    nc_share_free(s);
    free(s);
}

esp_gsp_err_t app_nature_cam_create(esp_gsp_handle_t ui, const nc_look_t *initial,
                                    const app_nature_cam_hooks_t *hooks,
                                    app_nature_cam_handle_t *out_handle)
{
    if (!out_handle) {
        return ESP_GSP_ERR_INVALID_ARG;
    }
    *out_handle = NULL;
    if (!ui || !hooks || !hooks->capture || !hooks->preview_enable || !hooks->photo_count ||
            !hooks->photo_info || !hooks->photo_load || !hooks->photo_thumb || !hooks->photo_delete ||
            !hooks->photo_rename || !hooks->storage || !hooks->share_start || !hooks->share_stop ||
            !hooks->share_poll || !hooks->look_changed) {
        return ESP_GSP_ERR_INVALID_ARG;
    }
    struct app_nature_cam *s = calloc(1, sizeof(*s));
    if (!s) {
        return ESP_GSP_ERR_NO_MEM;
    }
    s->ui = ui;
    s->hooks = *hooks;
    s->tile_count = -1;
    atomic_store(&s->camera_state, APP_NC_CAMERA_STARTING);
    s->status_state = APP_NC_CAMERA_STARTING;
    if (nc_gallery_init(s) != ESP_GSP_OK || nc_share_init(s) != ESP_GSP_OK) {
        free_state(s);
        return ESP_GSP_ERR_NO_MEM;
    }
    if (initial) {
        s->look = *initial;
    } else {
        nc_look_default(&s->look);
    }
    (void)nc_look_sanitize(&s->look);

    refresh_filter(s);
    nc_refresh_count(s);
    s->mode = MODE_CAMERA;
    nc_set_mode(s, MODE_CAMERA);
    s->save_ticks = 0;
    esp_gsp_err_t err = s->last_error;
    if (err == ESP_GSP_OK) {
        s->timer = esp_gsp_timer_create(ui, TICK_MS, tick, s);
        err = s->timer ? ESP_GSP_OK : ESP_GSP_ERR_NO_MEM;
    }
    if (err == ESP_GSP_OK) {
        err = esp_gsp_set_pointer_observer(ui, on_pointer, s);
    }
    if (err == ESP_GSP_OK) {
        /* Publish a fully initialised context last; dispatch may start now. */
        err = esp_gsp_on_event(ui, on_event, s);
    }
    if (err != ESP_GSP_OK) {
        (void)esp_gsp_set_pointer_observer(ui, NULL, NULL);
        if (s->timer) {
            (void)esp_gsp_timer_delete(ui, s->timer);
        }
        free_state(s);
        return err;
    }
    *out_handle = s;
    return ESP_GSP_OK;
}

esp_gsp_err_t app_nature_cam_destroy(app_nature_cam_handle_t *handle)
{
    if (!handle) {
        return ESP_GSP_ERR_INVALID_ARG;
    }
    struct app_nature_cam *s = *handle;
    if (!s) {
        return ESP_GSP_OK;
    }
    esp_gsp_err_t err = esp_gsp_on_event(s->ui, NULL, NULL);
    if (err == ESP_GSP_OK) {
        err = esp_gsp_set_pointer_observer(s->ui, NULL, NULL);
    }
    if (err == ESP_GSP_OK && s->timer) {
        err = esp_gsp_timer_delete(s->ui, s->timer);
        if (err == ESP_GSP_OK) {
            s->timer = NULL;
        }
    }
    if (s->mode == MODE_SHARE) {
        s->hooks.share_stop(s->hooks.ctx);
    }
    if (err == ESP_GSP_OK) {
        err = esp_gsp_canvas_stop(s->ui, GSP_CAMERA_BIND_PREVIEW);
    }
    if (err == ESP_GSP_OK) {
        (void)esp_gsp_canvas_stop(s->ui, GSP_CAMERA_BIND_TILE);
    }
    if (err != ESP_GSP_OK) {
        return err;
    }
    /* Borrowed frames and draw-callback context stay referenced until the stops render. */
    (void)esp_gsp_flush(s->ui, 250);
    free_state(s);
    *handle = NULL;
    return ESP_GSP_OK;
}
