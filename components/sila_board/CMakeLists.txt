idf_component_register(
    SRCS "sila_p4c5.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_driver_gpio esp_driver_i2c esp_driver_i2s esp_driver_ledc
             esp_driver_sdmmc esp_lcd esp_lcd_axs15260 esp_lvgl_port
             esp_codec_dev fatfs sdmmc esp_hw_support
)
