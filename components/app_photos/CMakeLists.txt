idf_component_register(SRCS "app_photos.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES fatfs wear_levelling vfs log freertos esp_hw_support heap
        espressif__libpng espressif__esp_new_jpeg)
