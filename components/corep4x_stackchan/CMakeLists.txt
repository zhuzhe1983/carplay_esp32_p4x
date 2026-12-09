if(CONFIG_BOARD_M5STACK_COREP4X)
    set(stackchan_sources "stackchan_motion.c" "corep4x_stackchan.c")
endif()
idf_component_register(SRCS ${stackchan_sources} INCLUDE_DIRS "include"
    REQUIRES sila_board esp_driver_uart esp_driver_i2c esp_driver_gpio esp_driver_pcnt esp_timer nvs_flash)
