// SPDX-License-Identifier: Apache-2.0
/* Gallery: thumbnail grid drawn straight into the preview canvas (draw
 * callback, no full-frame copies), an LRU cache of decoded thumbnails, the
 * full-screen viewer and the camera's "last photo" tile. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nc_ui_priv.h"

#define GSP_BUNDLE_ENABLE_RAW_IDS 1
#include "bundle_gsp.h"

#define GRID_BG             0x0841u     /* #0B0B0D-ish in RGB565 */
#define GRID_PLACEHOLDER    0x2124u     /* loading cell */
#define LOADS_PER_TICK      2           /* thumbnail decodes per 50 ms tick */
#define DRAG_START_PX       8
#define TAP_PX              10
#define FLING_DECAY_NUM     4           /* fling *= 4/5 per tick */
#define FLING_DECAY_DEN     5
#define THUMB_PIXELS        (APP_NC_THUMB * APP_NC_THUMB)
#define VIEWER_BG           0x0000u
#define VIEWER_TOP          100         /* swipes and taps only between the chrome bars */
#define VIEWER_BOTTOM       370
#define SWIPE_COMMIT_PX     80          /* release past this to change photo */
#define EDGE_RESIST         3           /* drag divisor at the first/last photo */

static uint8_t s_corner[NC_GRID_RADIUS];    /* inset per edge row of a rounded cell */

/* ------------------------------------------------------------------ cache */

esp_gsp_err_t nc_gallery_init(struct app_nature_cam *s)
{
    for (int i = 0; i < NC_GRID_RADIUS; ++i) {
        const float dy = (float)NC_GRID_RADIUS - (float)i - 0.5f;
        s_corner[i] = (uint8_t)lroundf((float)NC_GRID_RADIUS -
                                       sqrtf((float)(NC_GRID_RADIUS * NC_GRID_RADIUS) - dy * dy));
    }
    for (int i = 0; i < NC_THUMB_SLOTS; ++i) {
        s->slots[i].index = -1;
        s->slots[i].px = malloc(THUMB_PIXELS * sizeof(uint16_t));
        if (!s->slots[i].px) {
            return ESP_GSP_ERR_NO_MEM;
        }
    }
    for (int i = 0; i < 2; ++i) {
        s->preview_frames[i] = malloc(NC_FRAME * NC_FRAME * sizeof(uint16_t));
        atomic_store(&s->preview_busy[i], false);
        if (!s->preview_frames[i]) {
            return ESP_GSP_ERR_NO_MEM;
        }
    }
    s->viewer_photo = malloc(NC_FRAME * NC_FRAME * sizeof(uint16_t));
    s->tile = malloc(NC_TILE * NC_TILE * sizeof(uint16_t));
    return s->viewer_photo && s->tile ? ESP_GSP_OK : ESP_GSP_ERR_NO_MEM;
}

static void preview_release(void *ctx)
{
    atomic_store((atomic_bool *)ctx, false);
}

uint16_t *nc_preview_acquire(struct app_nature_cam *s, int *out_slot)
{
    for (int i = 0; i < 2; ++i) {
        if (!atomic_load(&s->preview_busy[i])) {
            *out_slot = i;
            return s->preview_frames[i];
        }
    }
    return NULL;
}

bool nc_preview_push(struct app_nature_cam *s, int slot)
{
    atomic_store(&s->preview_busy[slot], true);
    const esp_gsp_err_t err = esp_gsp_canvas_push(s->ui, GSP_CAMERA_BIND_PREVIEW, s->preview_frames[slot],
                                                  NC_FRAME * sizeof(uint16_t), preview_release,
                                                  &s->preview_busy[slot]);
    if (err != ESP_GSP_OK) {
        atomic_store(&s->preview_busy[slot], false);
        nc_remember(s, err);
        return false;
    }
    return true;
}

void nc_gallery_free(struct app_nature_cam *s)
{
    for (int i = 0; i < NC_THUMB_SLOTS; ++i) {
        free(s->slots[i].px);
        s->slots[i].px = NULL;
    }
    for (int i = 0; i < 2; ++i) {
        free(s->preview_frames[i]);
        s->preview_frames[i] = NULL;
    }
    free(s->viewer_photo);
    free(s->tile);
    s->viewer_photo = NULL;
    s->tile = NULL;
}

void nc_thumbs_flush(struct app_nature_cam *s)
{
    for (int i = 0; i < NC_THUMB_SLOTS; ++i) {
        s->slots[i].index = -1;
    }
    memset(s->visible, 0, sizeof(s->visible));
}

static thumb_slot_t *slot_find(struct app_nature_cam *s, int32_t index)
{
    for (int i = 0; i < NC_THUMB_SLOTS; ++i) {
        if (s->slots[i].index == index) {
            return &s->slots[i];
        }
    }
    return NULL;
}

/* ------------------------------------------------------------------ grid */

static int32_t content_height(uint32_t count)
{
    const int32_t rows = (int32_t)((count + NC_GRID_COLS - 1) / NC_GRID_COLS);
    return rows > 0 ? rows * NC_GRID_PITCH - NC_GRID_GAP + 40 : 0;
}

/* Map the rows that intersect the grid area to cached thumbnails; refreshes
 * LRU stamps of what is visible. Missing ones are loaded by the tick. */
static void grid_prepare(struct app_nature_cam *s)
{
    s->visible_first_row = s->scroll / NC_GRID_PITCH;
    ++s->stamp;
    for (int vr = 0; vr < NC_GRID_VISIBLE_ROWS; ++vr) {
        for (int c = 0; c < NC_GRID_COLS; ++c) {
            const int32_t pos = (s->visible_first_row + vr) * NC_GRID_COLS + c;
            uint16_t *px = NULL;
            if (pos < (int32_t)s->photo_count) {
                thumb_slot_t *slot = slot_find(s, (int32_t)s->photo_count - 1 - pos);
                if (slot) {
                    slot->stamp = s->stamp;
                    px = slot->px;
                }
            }
            s->visible[vr * NC_GRID_COLS + c] = px;
        }
    }
}

static void grid_invalidate(struct app_nature_cam *s)
{
    const gsp_rect_t area = { 0, NC_GRID_TOP, NC_FRAME - 1, NC_FRAME - 1 };
    nc_remember(s, esp_gsp_canvas_invalidate_dirty(s->ui, GSP_CAMERA_BIND_PREVIEW, area));
}

static inline void fill16(uint16_t *d, int n, uint16_t c)
{
    for (int i = 0; i < n; ++i) {
        d[i] = c;
    }
}

/* Draw callback (render task): background, then visible rounded cells. */
static void grid_draw(const esp_gsp_canvas_surface_t *sf, void *ctx)
{
    const struct app_nature_cam *s = ctx;
    for (uint16_t r = 0; r < sf->height; ++r) {
        uint8_t *line = (uint8_t *)sf->pixels + (size_t)r * sf->stride_bytes;
        if (sf->pixel_format != ESP_GSP_CANVAS_PIXEL_RGB565) {
            memset(line, 0, (size_t)sf->width * 3);
            continue;
        }
        uint16_t *row = (uint16_t *)line;
        fill16(row, sf->width, GRID_BG);
        const int32_t y = sf->y + r;
        if (y < NC_GRID_TOP) {
            continue;
        }
        const int32_t cy = y - NC_GRID_TOP + s->scroll;
        const int32_t grow = cy / NC_GRID_PITCH, oy = cy % NC_GRID_PITCH;
        const int32_t vr = grow - s->visible_first_row;
        if (oy >= APP_NC_THUMB || vr < 0 || vr >= NC_GRID_VISIBLE_ROWS) {
            continue;
        }
        const int edge = oy < NC_GRID_RADIUS ? oy : (oy >= APP_NC_THUMB - NC_GRID_RADIUS ? APP_NC_THUMB - 1 - oy : -1);
        const int inset = edge >= 0 ? s_corner[edge] : 0;
        for (int c = 0; c < NC_GRID_COLS; ++c) {
            if (grow * NC_GRID_COLS + c >= (int32_t)s->photo_count) {
                break;
            }
            const int32_t cx0 = NC_GRID_X0 + c * NC_GRID_PITCH;
            int32_t a = cx0 + inset, b = cx0 + APP_NC_THUMB - inset;
            if (a < sf->x) {
                a = sf->x;
            }
            if (b > sf->x + sf->width) {
                b = sf->x + sf->width;
            }
            if (a >= b) {
                continue;
            }
            const uint16_t *px = s->visible[vr * NC_GRID_COLS + c];
            if (px) {
                memcpy(row + (a - sf->x), px + oy * APP_NC_THUMB + (a - cx0), (size_t)(b - a) * 2);
            } else {
                fill16(row + (a - sf->x), b - a, GRID_PLACEHOLDER);
            }
        }
    }
}

static void grid_labels(struct app_nature_cam *s)
{
    uint32_t used = 0, total = 0;
    s->hooks.storage(s->hooks.ctx, &used, &total);
    char text[64];
    snprintf(text, sizeof(text), "%u photo%s \xC2\xB7 %u.%u of %u.%u MB", (unsigned)s->photo_count,
             s->photo_count == 1 ? "" : "s", (unsigned)(used / 1024), (unsigned)(used % 1024 * 10 / 1024),
             (unsigned)(total / 1024), (unsigned)(total % 1024 * 10 / 1024));
    nc_remember(s, gsp_camera_grid_storage_set_text(s->ui, text));
    nc_remember(s, gsp_camera_grid_empty_set_visible(s->ui, s->photo_count == 0));
}

void nc_grid_open(struct app_nature_cam *s)
{
    nc_set_mode(s, MODE_GRID);
    nc_refresh_count(s);
    s->max_scroll = content_height(s->photo_count) - (NC_FRAME - NC_GRID_TOP);
    if (s->max_scroll < 0) {
        s->max_scroll = 0;
    }
    if (s->scroll > s->max_scroll) {
        s->scroll = s->max_scroll;
    }
    s->fling = 0;
    s->dragging = false;
    s->pointer_down = false;
    grid_labels(s);
    grid_prepare(s);
    /* Replaces the camera / viewer frame and requests a full repaint. */
    nc_remember(s, esp_gsp_canvas_set_draw_cb(s->ui, GSP_CAMERA_BIND_PREVIEW, grid_draw, s));
}

/* Load up to LOADS_PER_TICK missing visible thumbnails into LRU slots. */
static bool grid_load(struct app_nature_cam *s)
{
    int loads = 0;
    for (int i = 0; i < NC_GRID_VISIBLE_ROWS * NC_GRID_COLS && loads < LOADS_PER_TICK; ++i) {
        const int32_t pos = s->visible_first_row * NC_GRID_COLS + i;
        if (s->visible[i] || pos >= (int32_t)s->photo_count) {
            continue;
        }
        const int32_t index = (int32_t)s->photo_count - 1 - pos;
        thumb_slot_t *victim = &s->slots[0];
        for (int k = 1; k < NC_THUMB_SLOTS; ++k) {
            if (s->slots[k].index < 0 || s->slots[k].stamp < victim->stamp) {
                victim = &s->slots[k];
                if (victim->index < 0) {
                    break;
                }
            }
        }
        if (!s->hooks.photo_thumb(s->hooks.ctx, (uint32_t)index, victim->px)) {
            fill16(victim->px, THUMB_PIXELS, GRID_PLACEHOLDER);    /* do not retry every tick */
        }
        victim->index = index;
        victim->stamp = s->stamp;
        s->visible[i] = victim->px;
        ++loads;
    }
    return loads > 0;
}

void nc_grid_tick(struct app_nature_cam *s)
{
    bool dirty = false;
    if (!s->pointer_down && s->fling) {
        int32_t next = s->scroll + s->fling;
        next = next < 0 ? 0 : (next > s->max_scroll ? s->max_scroll : next);
        s->fling = (next == 0 || next == s->max_scroll) ? 0 : s->fling * FLING_DECAY_NUM / FLING_DECAY_DEN;
        if (next != s->scroll) {
            s->scroll = next;
            grid_prepare(s);
            dirty = true;
        }
    }
    if (grid_load(s)) {
        grid_prepare(s);
        dirty = true;
    }
    if (dirty) {
        grid_invalidate(s);
    }
}

void nc_grid_pointer(struct app_nature_cam *s, int32_t x, int32_t y, bool pressed)
{
    if (pressed) {
        if (!s->pointer_down) {
            s->pointer_down = true;
            s->down_x = x;
            s->down_y = y;
            s->drag_start_scroll = s->scroll;
            s->last_drag_y = y;
            s->dragging = false;
            s->fling = 0;
        }
        s->last_x = x;
        s->last_y = y;
        if (!s->dragging && s->down_y >= NC_GRID_TOP && abs(y - s->down_y) > DRAG_START_PX) {
            s->dragging = true;
        }
        if (s->dragging) {
            int32_t next = s->drag_start_scroll - (y - s->down_y);
            next = next < 0 ? 0 : (next > s->max_scroll ? s->max_scroll : next);
            /* Samples arrive about every 10 ms; a tick is 50 ms. */
            s->fling = (s->last_drag_y - y) * (TICK_MS / 10);
            s->last_drag_y = y;
            if (next != s->scroll) {
                s->scroll = next;
                grid_prepare(s);
                grid_invalidate(s);
            }
        }
        return;
    }
    if (!s->pointer_down) {
        return;
    }
    s->pointer_down = false;
    if (s->dragging) {
        s->dragging = false;
        return;     /* the tick continues the fling */
    }
    s->fling = 0;
    if (abs(s->last_x - s->down_x) > TAP_PX || abs(s->last_y - s->down_y) > TAP_PX || s->down_y < NC_GRID_TOP) {
        return;
    }
    const int32_t cy = s->down_y - NC_GRID_TOP + s->scroll, cx = s->down_x - NC_GRID_X0;
    if (cx < 0) {
        return;
    }
    const int32_t row = cy / NC_GRID_PITCH, col = cx / NC_GRID_PITCH;
    if (cy % NC_GRID_PITCH >= APP_NC_THUMB || cx % NC_GRID_PITCH >= APP_NC_THUMB || col >= NC_GRID_COLS) {
        return;
    }
    const int32_t pos = row * NC_GRID_COLS + col;
    if (pos < (int32_t)s->photo_count) {
        nc_viewer_open(s, s->photo_count - 1 - (uint32_t)pos);
    }
}

/* ------------------------------------------------------------------ viewer */

/* Push viewer_photo shifted by viewer_dx (the gap shows the background).
 * While GSP still holds both preview frames, defer to the tick. */
static void viewer_compose(struct app_nature_cam *s)
{
    int slot;
    uint16_t *frame = nc_preview_acquire(s, &slot);
    if (!frame) {
        s->viewer_redraw = true;
        return;
    }
    s->viewer_redraw = false;
    const int32_t dx = s->viewer_dx > NC_FRAME ? NC_FRAME : (s->viewer_dx < -NC_FRAME ? -NC_FRAME : s->viewer_dx);
    const int32_t ad = dx < 0 ? -dx : dx, keep = NC_FRAME - ad;
    for (int y = 0; y < NC_FRAME; ++y) {
        uint16_t *dst = frame + y * NC_FRAME;
        const uint16_t *src = s->viewer_photo + y * NC_FRAME;
        if (dx >= 0) {
            fill16(dst, ad, VIEWER_BG);
            memcpy(dst + ad, src, keep * sizeof(uint16_t));
        } else {
            memcpy(dst, src + ad, keep * sizeof(uint16_t));
            fill16(dst + keep, ad, VIEWER_BG);
        }
    }
    (void)nc_preview_push(s, slot);
}

/* index is chronological (0 = oldest); the grid and the counter run newest first. */
void nc_viewer_show(struct app_nature_cam *s, uint32_t index)
{
    if (s->photo_count == 0) {
        return;
    }
    if (index >= s->photo_count) {
        index = s->photo_count - 1;
    }
    s->viewer_index = index;
    s->viewer_dx = 0;
    s->viewer_settle = false;
    char name[APP_NC_NAME_MAX] = "";
    /* viewer_photo is never handed to GSP, so it can be refilled at any time. */
    if (!s->hooks.photo_load(s->hooks.ctx, index, s->viewer_photo, name, sizeof(name))) {
        fill16(s->viewer_photo, NC_FRAME * NC_FRAME, VIEWER_BG);
        nc_toast(s, "Cannot open photo");
    }
    app_nc_photo_info_t info = { 0 };
    (void)s->hooks.photo_info(s->hooks.ctx, index, &info);
    nc_remember(s, gsp_camera_viewer_title_set_text(s->ui, info.name[0] ? info.name : name));
    nc_remember(s, gsp_camera_viewer_detail_set_text(s->ui, info.detail));
    char counter[24];
    snprintf(counter, sizeof(counter), "%u / %u", (unsigned)(s->photo_count - index), (unsigned)s->photo_count);
    nc_remember(s, gsp_camera_viewer_counter_set_text(s->ui, counter));
    viewer_compose(s);
}

void nc_viewer_open(struct app_nature_cam *s, uint32_t index)
{
    nc_set_mode(s, MODE_VIEWER);
    s->chrome = true;
    s->confirm_open = false;
    s->viewer_drag = false;
    nc_remember(s, gsp_camera_viewer_chrome_set_visible(s->ui, true));
    nc_remember(s, gsp_camera_confirm_set_visible(s->ui, false));
    nc_viewer_show(s, index);
}

void nc_viewer_tick(struct app_nature_cam *s)
{
    if (s->viewer_settle) {
        s->viewer_dx /= 2;
        if (s->viewer_dx > -4 && s->viewer_dx < 4) {
            s->viewer_dx = 0;
            s->viewer_settle = false;
        }
        viewer_compose(s);
    } else if (s->viewer_redraw) {
        viewer_compose(s);
    }
}

/* Dragging right (dx > 0) reveals the newer photo, left the older one, as in the grid. */
static bool viewer_has_neighbour(const struct app_nature_cam *s, int32_t dx)
{
    return dx > 0 ? s->viewer_index + 1 < s->photo_count : s->viewer_index > 0;
}

void nc_viewer_pointer(struct app_nature_cam *s, int32_t x, int32_t y, bool pressed)
{
    if (s->confirm_open) {
        s->pointer_down = false;
        return;
    }
    if (pressed) {
        if (!s->pointer_down) {
            s->pointer_down = true;
            s->down_x = x;
            s->down_y = y;
            s->viewer_drag = false;
        }
        s->last_x = x;
        s->last_y = y;
        const int32_t dx = x - s->down_x, dy = y - s->down_y;
        if (!s->viewer_drag && s->down_y > VIEWER_TOP && s->down_y < VIEWER_BOTTOM && abs(dx) > DRAG_START_PX &&
                abs(dx) > abs(dy)) {
            s->viewer_drag = true;
            s->viewer_settle = false;
        }
        if (s->viewer_drag) {
            s->viewer_dx = viewer_has_neighbour(s, dx) ? dx : dx / EDGE_RESIST;
            viewer_compose(s);
        }
        return;
    }
    if (!s->pointer_down) {
        return;
    }
    s->pointer_down = false;
    if (s->viewer_drag) {
        s->viewer_drag = false;
        const int32_t dx = s->last_x - s->down_x;
        if (abs(dx) > SWIPE_COMMIT_PX && viewer_has_neighbour(s, dx)) {
            nc_viewer_show(s, dx > 0 ? s->viewer_index + 1 : s->viewer_index - 1);
        } else {
            s->viewer_settle = true;
        }
        return;
    }
    if (abs(s->last_x - s->down_x) < TAP_PX && abs(s->last_y - s->down_y) < TAP_PX && s->down_y > VIEWER_TOP &&
            s->down_y < VIEWER_BOTTOM) {
        s->chrome = !s->chrome;
        nc_remember(s, gsp_camera_viewer_chrome_set_visible(s->ui, s->chrome));
    }
}

void nc_viewer_delete_ask(struct app_nature_cam *s)
{
    app_nc_photo_info_t info = { 0 };
    (void)s->hooks.photo_info(s->hooks.ctx, s->viewer_index, &info);
    char title[APP_NC_NAME_MAX + 16];
    snprintf(title, sizeof(title), "Delete %s?", info.name);
    nc_remember(s, gsp_camera_confirm_title_set_text(s->ui, title));
    nc_remember(s, gsp_camera_confirm_set_visible(s->ui, true));
    s->confirm_open = true;
}

void nc_viewer_delete(struct app_nature_cam *s)
{
    s->confirm_open = false;
    nc_remember(s, gsp_camera_confirm_set_visible(s->ui, false));
    const uint32_t index = s->viewer_index;
    if (!s->hooks.photo_delete(s->hooks.ctx, index)) {
        nc_toast(s, "Delete failed");
        return;
    }
    nc_thumbs_flush(s);
    s->tile_count = -1;
    nc_refresh_count(s);
    if (s->photo_count == 0) {
        nc_grid_open(s);
        return;
    }
    /* Continue with the next photo in grid order (the older one) when there is one. */
    nc_viewer_show(s, index > 0 ? index - 1 : 0);
}

/* ------------------------------------------------------------------ tile */

static void tile_release(void *ctx)
{
    struct app_nature_cam *s = ctx;
    atomic_store(&s->tile_busy, false);
}

void nc_tile_refresh(struct app_nature_cam *s)
{
    if (s->tile_count == (int32_t)s->photo_count || atomic_load(&s->tile_busy)) {
        return;
    }
    bool have = false;
    if (s->photo_count > 0) {
        /* Borrow the LRU-oldest cache slot as decode scratch for the newest thumbnail. */
        thumb_slot_t *slot = slot_find(s, (int32_t)s->photo_count - 1);
        if (!slot) {
            slot = &s->slots[0];
            for (int k = 1; k < NC_THUMB_SLOTS; ++k) {
                if (s->slots[k].stamp < slot->stamp) {
                    slot = &s->slots[k];
                }
            }
            slot->index = -1;
            if (s->hooks.photo_thumb(s->hooks.ctx, s->photo_count - 1, slot->px)) {
                slot->index = (int32_t)s->photo_count - 1;
            }
        }
        if (slot->index >= 0) {
            for (int y = 0; y < NC_TILE; ++y) {
                const int sy = y * APP_NC_THUMB / NC_TILE;
                for (int x = 0; x < NC_TILE; ++x) {
                    s->tile[y * NC_TILE + x] = slot->px[sy * APP_NC_THUMB + x * APP_NC_THUMB / NC_TILE];
                }
            }
            have = true;
        }
    }
    if (!have) {
        fill16(s->tile, NC_TILE * NC_TILE, 0x10A2u);
    }
    atomic_store(&s->tile_busy, true);
    const esp_gsp_err_t err = esp_gsp_canvas_push(s->ui, GSP_CAMERA_BIND_TILE, s->tile, NC_TILE * sizeof(uint16_t),
                                                  tile_release, s);
    if (err != ESP_GSP_OK) {
        atomic_store(&s->tile_busy, false);
        nc_remember(s, err);
        return;
    }
    s->tile_count = (int32_t)s->photo_count;
}
