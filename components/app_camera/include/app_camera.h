// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "app_nature_cam.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Device adapter: camera capture pipeline (OV3640/SC101IOT in the left slot,
 * PPA crop/rotate, filter engine, JPEG) and the platform hooks the portable
 * controller needs. Single instance. Contracts: ../README.md. */

/** Allocate buffers and the filter engine; fill out_hooks for the controller.
 *  Call once before app_nature_cam_create(). */
esp_err_t app_camera_init(app_nature_cam_hooks_t *out_hooks);

/** Load the persisted look (NVS); fills defaults when none is stored. */
void app_camera_load_look(nc_look_t *out_look);

/** Start the pipeline task for controller (must outlive the task). The task
 *  retries until a camera module is present. */
esp_err_t app_camera_start(app_nature_cam_handle_t controller);

#ifdef __cplusplus
}
#endif
