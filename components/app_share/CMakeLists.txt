idf_component_register(SRCS "app_share.c" "share_http.c"
    INCLUDE_DIRS "include"
    REQUIRES app_nature_cam
    PRIV_REQUIRES app_config nvs_flash app_photos app_filters esp_wifi esp_netif esp_event esp_http_server esp_timer
        log freertos mbedtls heap espressif__mdns espressif__qrcode espressif__zlib
    EMBED_TXTFILES "www/index.html")
