if(CONFIG_BOARD_M5STACK_COREP4X)
    set(board_source "corep4x.c")
    set(board_requires esp_driver_spi)
else()
    set(board_source "sila_p4c5.c")
    set(board_requires esp_driver_ledc esp_driver_sdmmc esp_lcd_axs15260)
endif()

idf_component_register(
    SRCS "${board_source}"
    INCLUDE_DIRS "include"
    REQUIRES esp_driver_gpio esp_driver_i2c esp_driver_i2s esp_lcd esp_lvgl_port
             esp_codec_dev fatfs sdmmc esp_hw_support ${board_requires}
    PRIV_REQUIRES nvs_flash
)
