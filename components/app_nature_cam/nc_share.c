// SPDX-License-Identifier: Apache-2.0
/* Share screen: starts/stops the platform's Wi-Fi sharing, mirrors its state
 * and draws the QR code of the page address into the QR canvas. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nc_ui_priv.h"

#define GSP_BUNDLE_ENABLE_RAW_IDS 1
#include "bundle_gsp.h"

#define QR_QUIET        2       /* modules of white border around the code */
#define QR_SCREEN_BG    0x0861u /* #0E0E10, the share screen background */
#define QR_TOP          58      /* code box position in the preview frame */

esp_gsp_err_t nc_share_init(struct app_nature_cam *s)
{
    s->share = calloc(1, sizeof(*s->share));
    s->share_now = calloc(1, sizeof(*s->share_now));
    return s->share && s->share_now ? ESP_GSP_OK : ESP_GSP_ERR_NO_MEM;
}

void nc_share_free(struct app_nature_cam *s)
{
    free(s->share);
    free(s->share_now);
    s->share = s->share_now = NULL;
}

static void frame_release(void *ctx)
{
    struct app_nature_cam *s = ctx;
    atomic_store(&s->viewer_frame_busy, false);
}

/* Compose the share screen background into the preview frame: the screen
 * colour, plus the code (whole-pixel scale, white quiet zone) when ready.
 * Returns false while the previous preview frame is in flight (tick retries). */
static bool draw_qr(struct app_nature_cam *s, const app_nc_share_status_t *st)
{
    if (atomic_load(&s->viewer_frame_busy)) {
        return false;
    }
    uint16_t *f = s->viewer_frame;
    for (int i = 0; i < NC_FRAME * NC_FRAME; ++i) {
        f[i] = QR_SCREEN_BG;
    }
    const int n = st->state == APP_NC_SHARE_READY ? st->qr_size : 0;
    if (n > 0) {
        const int fit = NC_QR_BOX / (n + 2 * QR_QUIET), scale = fit > 0 ? fit : 1;
        const int box_x = (NC_FRAME - NC_QR_BOX) / 2, off = (NC_QR_BOX - n * scale) / 2;
        for (int y = 0; y < NC_QR_BOX; ++y) {
            uint16_t *row = f + (QR_TOP + y) * NC_FRAME + box_x;
            const int my = (y - off) / scale;
            for (int x = 0; x < NC_QR_BOX; ++x) {
                const int mx = (x - off) / scale;
                bool dark = false;
                if (y >= off && x >= off && mx < n && my < n) {
                    const int bit = my * n + mx;
                    dark = (st->qr[bit >> 3] >> (7 - (bit & 7))) & 1;
                }
                row[x] = dark ? 0x0000 : 0xFFFF;
            }
        }
    }
    atomic_store(&s->viewer_frame_busy, true);
    const esp_gsp_err_t err = esp_gsp_canvas_push(s->ui, GSP_CAMERA_BIND_PREVIEW, f, NC_FRAME * sizeof(uint16_t),
                                                  frame_release, s);
    if (err != ESP_GSP_OK) {
        atomic_store(&s->viewer_frame_busy, false);
        nc_remember(s, err);
        return false;
    }
    return true;
}

static void show_state(struct app_nature_cam *s, const app_nc_share_status_t *st)
{
    char line[96];
    switch (st->state) {
    case APP_NC_SHARE_READY:
        /* The numeric address works in every browser; .local needs mDNS support. */
        nc_remember(s, gsp_camera_share_title_set_text(s->ui, st->address));
        snprintf(line, sizeof(line), "Open on the same Wi-Fi \xC2\xB7 or %s", st->host);
        nc_remember(s, gsp_camera_share_sub_set_text(s->ui, line));
        nc_remember(s, gsp_camera_share_status_set_text(s->ui, "\xE2\x97\x8F Sharing \xC2\xB7 camera paused"));
        nc_remember(s, gsp_camera_share_stop_text_set_text(s->ui, "Stop"));
        break;
    case APP_NC_SHARE_NO_WIFI:
        nc_remember(s, gsp_camera_share_title_set_text(s->ui, "No Wi-Fi saved"));
        nc_remember(s, gsp_camera_share_sub_set_text(s->ui, "Set it up in Vibe Mode, then try again."));
        nc_remember(s, gsp_camera_share_status_set_text(s->ui, ""));
        nc_remember(s, gsp_camera_share_stop_text_set_text(s->ui, "Back"));
        break;
    case APP_NC_SHARE_FAILED:
        nc_remember(s, gsp_camera_share_title_set_text(s->ui, "Sharing failed"));
        nc_remember(s, gsp_camera_share_sub_set_text(s->ui, st->message));
        nc_remember(s, gsp_camera_share_status_set_text(s->ui, ""));
        nc_remember(s, gsp_camera_share_stop_text_set_text(s->ui, "Back"));
        break;
    default:
        nc_remember(s, gsp_camera_share_title_set_text(s->ui, "Connecting to Wi-Fi"));
        nc_remember(s, gsp_camera_share_sub_set_text(s->ui, st->message));
        nc_remember(s, gsp_camera_share_stop_text_set_text(s->ui, "Cancel"));
        break;
    }
    s->qr_dirty = !draw_qr(s, st);
}

void nc_share_open(struct app_nature_cam *s)
{
    if (s->mode == MODE_SHARE) {
        return;
    }
    s->share_return = s->mode == MODE_VIEWER ? MODE_VIEWER : MODE_GRID;
    memset(s->share, 0, sizeof(*s->share));
    s->share->state = APP_NC_SHARE_CONNECTING;
    s->hooks.share_start(s->hooks.ctx);
    s->hooks.share_poll(s->hooks.ctx, s->share);
    nc_set_mode(s, MODE_SHARE);
    show_state(s, s->share);
}

void nc_share_close(struct app_nature_cam *s)
{
    s->hooks.share_stop(s->hooks.ctx);
    s->qr_dirty = false;
    /* The web page may have renamed or deleted photos. */
    nc_thumbs_flush(s);
    s->tile_count = -1;
    nc_refresh_count(s);
    if (s->share_return == MODE_VIEWER && s->photo_count > 0) {
        nc_viewer_open(s, s->viewer_index < s->photo_count ? s->viewer_index : s->photo_count - 1);
    } else {
        nc_grid_open(s);
    }
}

void nc_share_tick(struct app_nature_cam *s)
{
    s->hooks.share_poll(s->hooks.ctx, s->share_now);
    const app_nc_share_status_t *a = s->share, *b = s->share_now;
    const bool changed = a->state != b->state || a->qr_size != b->qr_size || strcmp(a->address, b->address) != 0 ||
                         strcmp(a->message, b->message) != 0;
    if (changed) {
        *s->share = *s->share_now;
        show_state(s, s->share);
    } else if (s->qr_dirty) {
        s->qr_dirty = !draw_qr(s, s->share);
    }
    if (s->share->state == APP_NC_SHARE_CONNECTING) {
        /* Animated ellipsis while joining. */
        static const char *const DOTS[] = { "", ".", "..", "..." };
        char line[24];
        snprintf(line, sizeof(line), "%s", DOTS[(s->tick_count / 6) % 4]);
        nc_remember(s, gsp_camera_share_status_set_text(s->ui, line));
    }
}
