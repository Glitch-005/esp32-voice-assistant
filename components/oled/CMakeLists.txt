idf_component_register(
    SRCS "oled.c" "clock_ui.c"
    INCLUDE_DIRS "include"
    REQUIRES driver board settings audio esp_lcd esp_lvgl_port lvgl
)
