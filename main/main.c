// SPDX-License-Identifier: Apache-2.0
#include "app_camera.h"
#include "app_display.h"
#include "app_nature_cam.h"
#include "app_photos.h"
#include "esp_heap_caps.h"
#include "esp_iris.h"
#include "esp_log.h"
#include "iris_ota_support.h"
#include "iris_screen_mirror.h"
#include "nvs_flash.h"
#include "ui_bundle.h"

static const char *TAG = "nature_cam";

/* Debug only: PSRAM held back at boot to reproduce a smaller board on a larger
 * one (16384 turns a 32 MB board into the 16 MB ESP32-S31NRV16). Keep 0 in
 * releases. */
#ifndef NC_PSRAM_RESERVE_KB
#define NC_PSRAM_RESERVE_KB 0
#endif

/* The composition root retains owned handles, never controller internals.
 * nc_look_t is large, so the initial look lives here rather than on the stack. */
static struct {
    esp_gsp_handle_t ui;
    app_nature_cam_handle_t controller;
    nc_look_t initial_look;
} application;

/* One line per startup stage: the PSRAM budget differs between boards
 * (16 MB on the ESP32-S31NRV16, 32 MB on some development boards). */
static void log_memory(const char *stage)
{
    ESP_LOGI(TAG, "mem %-8s PSRAM free %5u KB (largest %5u KB) of %5u KB, internal free %3u KB", stage,
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
             (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) / 1024),
             (unsigned)(heap_caps_get_total_size(MALLOC_CAP_SPIRAM) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
}

void app_main(void)
{
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_iris_boot_probe());
    ESP_ERROR_CHECK(nvs_flash_init());
    /* Recovery must remain reachable even when the UI bundle cannot be loaded. */
    iris_ota_support_start();
#if NC_PSRAM_RESERVE_KB > 0
    if (!heap_caps_malloc((size_t)NC_PSRAM_RESERVE_KB * 1024, MALLOC_CAP_SPIRAM)) {
        ESP_LOGW(TAG, "PSRAM reserve of %u KB failed", (unsigned)NC_PSRAM_RESERVE_KB);
    } else {
        ESP_LOGW(TAG, "DEBUG: %u KB of PSRAM reserved to emulate a smaller board", (unsigned)NC_PSRAM_RESERVE_KB);
    }
#endif
    log_memory("boot");

    const esp_err_t photos_err = app_photos_init();
    if (photos_err != ESP_OK) {
        /* Live preview still works; captures report "Capture failed". */
        ESP_LOGE(TAG, "Photo storage unavailable (%s)", esp_err_to_name(photos_err));
    }
    log_memory("photos");
    app_nature_cam_hooks_t hooks;
    const esp_err_t camera_err = app_camera_init(&hooks);
    if (camera_err == ESP_ERR_NO_MEM) {
        /* The UI still starts: it shows "Not enough memory" and the gallery works. */
        ESP_LOGE(TAG, "Camera pipeline buffers unavailable; continuing without the camera");
    } else if (camera_err != ESP_OK) {
        ESP_LOGE(TAG, "Camera pipeline unavailable (%s); Recovery RPC remains active",
                 esp_err_to_name(camera_err));
        return;
    }
    log_memory("pipeline");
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
    log_memory("bundle");
    ESP_ERROR_CHECK(iris_screen_mirror_init());
    ESP_ERROR_CHECK(esp_gsp_esp_lcd_start(&config, &display, &application.ui));
    ESP_ERROR_CHECK(iris_screen_mirror_attach(application.ui));
    log_memory("display");
    ESP_ERROR_CHECK(app_nature_cam_create(application.ui, &application.initial_look, &hooks,
                                          &application.controller));
    log_memory("ui");
    ESP_ERROR_CHECK(app_camera_start(application.controller));
    /* Controller and pipeline live until reboot; teardown would require
     * stopping the pipeline task and quiescing GSP first. */
    ESP_LOGI(TAG, "Nature Cam ready");
}
