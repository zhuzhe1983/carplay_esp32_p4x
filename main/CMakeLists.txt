idf_component_register(
    SRCS
        "core/session.c"
        "core/video_decoder.cpp"
        "core/pixel_convert.c"
        "core/pixel_pie.S"
        "core/pcm_buffer.c"
        "core/audio_resample.c"
        "core/video_queue.c"
        "core/touch.c"
        "core/rtsp_stream.c"
        "app_main.c"
        "sd_log.c"
        "power_status.c"
        "app_session.c"
        "entropy_source.c"
        "airplay_service.c"
        "hid_output.cpp"
        "media_routes.cpp"
        "ncm_host.cpp"
        "core/ncm_descriptor.c"
        "app_ui.c"
        "pairing_reset.c"
        "video_output.cpp"
        "audio_output.c"
        "audio_routes.c"
        "usb_probe.c"
        "usb_hal_fix.c"
        "usb_descriptors.c"
        "usb_config_scan.c"
        "usbmux.cpp"
        "mux_channels.cpp"
        "lockdown_client.cpp"
        "iap2_client.cpp"
        "vendor/iap2_core.c"
    INCLUDE_DIRS
        "."
    REQUIRES
        bt
        airplay_iap2_stream
        "esp_driver_i2c"
        "esp_driver_usb_serial_jtag"
        "esp_app_format"
        "auth_software_provider"
        "airplay_software_provider"
        "airplay_session"
        "esp_netif"
        "esp_event"
        "openh264_sw"
        "sila_board"
        "corep4x_stackchan"
        "corep4x_network"
        "esp_timer"
        "usb"
        "mbedtls"
        "nvs_flash"
        "bootloader_support"
        "esp_driver_ppa"
        "esp_lcd"
        "esp_lvgl_port"
        "esp_mm"
)

# Runs on every video frame; the project default is -Og.
set_source_files_properties(core/pixel_convert.c PROPERTIES COMPILE_OPTIONS "-O2")

if(CONFIG_SILA_BOARD_DIAGNOSTICS)
    target_sources(${COMPONENT_LIB} PRIVATE "board_diagnostics.c")
    target_add_binary_data(${COMPONENT_LIB} "${CMAKE_CURRENT_LIST_DIR}/../tests/assets/high_fixture.bin" BINARY)
endif()

# app_ui.c takes the panel handle that the BSP does not expose.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=lvgl_port_add_disp_dsi")
# usb_hal_fix.c: ESP-IDF v5.5.3 asserts on a channel error without halt (esp-idf#19111).
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=usb_dwc_hal_chan_decode_intr"
    "-Wl,--wrap=usb_dwc_hal_chan_activate"
    "-Wl,--undefined=__wrap_usb_dwc_hal_chan_decode_intr")
# sd_log.c records the panic reason before ESP-IDF prints it and reboots.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_panic_handler"
    "-Wl,--undefined=__wrap_esp_panic_handler")

if(CONFIG_BOARD_M5STACK_COREP4X)
    target_sources(${COMPONENT_LIB} PRIVATE "stackchan_ui.c" "stackchan_console.c")
    if(CARPLAY_C6_ADDON)
        target_compile_definitions(${COMPONENT_LIB} PRIVATE COREP4X_C6_NETWORK=1)
    endif()
endif()

if(CONFIG_COREP4X_USB_BT_PROBE)
    target_sources(${COMPONENT_LIB} PRIVATE "usb_bt_host.c" "core/usb_bt_hci.c")
endif()

if(CONFIG_COREP4X_WIRELESS_CARPLAY)
    target_sources(${COMPONENT_LIB} PRIVATE "usb_bt_transport.c" "core/usb_bt_packets.c" "corep4x_wireless.cpp" "corep4x_bt.c" "corep4x_bt_sdp.c")
    target_include_directories(${COMPONENT_LIB} PRIVATE
        "$ENV{IDF_PATH}/components/bt/common/include"
        "$ENV{IDF_PATH}/components/bt/host/bluedroid/common/include"
        "$ENV{IDF_PATH}/components/bt/host/bluedroid/stack/include"
        "$ENV{IDF_PATH}/components/bt/host/bluedroid/bta/include")
endif()

if(CONFIG_COREP4X_WIRELESS_CARPLAY)
    # IDF 5.5.3 Bluedroid contains fixed-width Bluetooth name copies. GCC's
    # -O2 diagnostic remains visible, without blocking this SDK-only target.
    idf_component_get_property(corep4x_bt_library bt COMPONENT_LIB)
    target_compile_options(${corep4x_bt_library} PRIVATE "-Wno-error=stringop-truncation")
endif()
