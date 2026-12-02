idf_component_register(SRCS "app_camera.c"
    INCLUDE_DIRS "include"
    REQUIRES app_nature_cam
    PRIV_REQUIRES esp-mosaico-bsp app_filters app_photos app_share mosaico_module_camera esp_driver_ppa esp_mm
        nvs_flash esp_timer log freertos)
