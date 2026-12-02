// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "app_nature_cam.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Wi-Fi photo sharing: joins the Wi-Fi network saved in Vibe Mode, serves the
 * built-in gallery web page and API (browse, download, ZIP, rename, delete)
 * and announces naturecam.local. Runs only between start and stop.
 * Single instance; any task. Contracts: ../README.md. */

/** Begin connecting (asynchronous). No-op while already running. */
esp_err_t app_share_start(void);
/** Stop the web server and Wi-Fi. Waits for in-flight requests. */
void app_share_stop(void);
/** Copy the current state (including the QR code of the page address). */
void app_share_status(app_nc_share_status_t *out);

#ifdef __cplusplus
}
#endif
