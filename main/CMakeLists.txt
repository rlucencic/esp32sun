idf_component_register(SRCS "main.c" "settings.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES emu sun4c sparc nvs_flash esp_psram esp_partition spi_flash pthread)
