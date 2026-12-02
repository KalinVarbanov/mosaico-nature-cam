// SPDX-License-Identifier: Apache-2.0
#include "app_camera.h"
#include "app_display.h"
#include "app_nature_cam.h"
#include "app_photos.h"
#include "esp_iris.h"
#include "esp_log.h"
#include "iris_ota_support.h"
#include "iris_screen_mirror.h"
#include "nvs_flash.h"
#include "ui_bundle.h"

static const char *TAG = "nature_cam";

/* The composition root retains owned handles, never controller internals.
 * nc_look_t is large, so the initial look lives here rather than on the stack. */
static struct {
    esp_gsp_handle_t ui;
    app_nature_cam_handle_t controller;
    nc_look_t initial_look;
} application;

void app_main(void)
{
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_iris_boot_probe());
    ESP_ERROR_CHECK(nvs_flash_init());
    /* Recovery must remain reachable even when the UI bundle cannot be loaded. */
    iris_ota_support_start();

    const esp_err_t photos_err = app_photos_init();
    if (photos_err != ESP_OK) {
        /* Live preview still works; captures report "Capture failed". */
        ESP_LOGE(TAG, "Photo storage unavailable (%s)", esp_err_to_name(photos_err));
    }
    app_nature_cam_hooks_t hooks;
    const esp_err_t camera_err = app_camera_init(&hooks);
    if (camera_err != ESP_OK) {
        ESP_LOGE(TAG, "Camera pipeline unavailable (%s); Recovery RPC remains active",
                 esp_err_to_name(camera_err));
        return;
    }
    app_camera_load_look(&application.initial_look);

    esp_gsp_config_t config;
    const esp_err_t err = ui_bundle_open(&config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "GSP UI unavailable (0x%x); Recovery RPC remains active", err);
        return;
    }
    esp_gsp_esp_lcd_config_t display;
    const esp_err_t display_err = app_display_init(&display);
    if (display_err != ESP_OK) {
        ESP_LOGE(TAG, "Display unavailable (0x%x); Recovery RPC remains active", display_err);
        return;
    }
    ESP_ERROR_CHECK(iris_screen_mirror_init());
    ESP_ERROR_CHECK(esp_gsp_esp_lcd_start(&config, &display, &application.ui));
    ESP_ERROR_CHECK(iris_screen_mirror_attach(application.ui));
    ESP_ERROR_CHECK(app_nature_cam_create(application.ui, &application.initial_look, &hooks,
                                          &application.controller));
    ESP_ERROR_CHECK(app_camera_start(application.controller));
    /* Controller and pipeline live until reboot; teardown would require
     * stopping the pipeline task and quiescing GSP first. */
    ESP_LOGI(TAG, "Nature Cam ready");
}
