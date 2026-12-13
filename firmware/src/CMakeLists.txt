idf_component_register(
    SRCS "main.c" "power.c" "storage.c"
    INCLUDE_DIRS "."
    REQUIRES spectra6 sdcard
    PRIV_REQUIRES esp_timer
)
