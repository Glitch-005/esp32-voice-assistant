idf_component_register(
    SRCS "audio.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES esp_pm esp_timer board dsp esp_driver_i2s
)
