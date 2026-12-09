idf_component_register(SRCS "corep4x_network.c" "corep4x_station.c" "network_settings.c" "corep4x_dma.c" INCLUDE_DIRS "include"
    LDFRAGMENTS "audio_crypto.lf"
    EMBED_FILES "web/corep4x_controls.html"
        "shortcuts/stackchan_idle.shortcut" "shortcuts/stackchan_dance.shortcut"
        "shortcuts/stackchan_night.shortcut" "shortcuts/stackchan_alert.shortcut"
        "shortcuts/stackchan_stop.shortcut"
    REQUIRES corep4x_stackchan esp_wifi esp_wifi_remote esp_hosted esp_netif esp_event esp_http_server json nvs_flash esp_hw_support esp_mm lwip mdns)
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=heap_caps_aligned_alloc")
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=hosted_mempool_create")
idf_component_get_property(hosted_dir espressif__esp_hosted COMPONENT_DIR)
target_include_directories(${COMPONENT_LIB} PRIVATE "${hosted_dir}/common/mempool/include")
