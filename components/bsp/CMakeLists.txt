idf_component_register(
    SRCS "src/th_bsp.c" "src/th_bsp_input.c" "src/th_bsp_periph.c"
    INCLUDE_DIRS "include"
    REQUIRES sys_utils esp32_p4_function_ev_board esp_lvgl_adapter lvgl
    PRIV_REQUIRES esp_codec_dev esp_lcd_touch esp_lcd_touch_gt911 driver sdmmc fatfs
)
