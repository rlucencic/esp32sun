idf_component_register(SRCS "main.c" "settings.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES emu diskspace sun4c sparc term nvs_flash esp_psram esp_partition spi_flash pthread)
