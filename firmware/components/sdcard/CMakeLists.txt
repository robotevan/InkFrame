idf_component_register(
    SRCS "sdcard.c"
    INCLUDE_DIRS "."
    REQUIRES esp_driver_spi sdmmc
    PRIV_REQUIRES esp_driver_sdspi fatfs vfs
)
