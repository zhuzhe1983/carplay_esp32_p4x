idf_component_register(
    SRCS "airplay_software_provider.c"
    INCLUDE_DIRS "include"
    REQUIRES airplay_identity_port airplay_pairing_store airplay_control
             sila_board ed25519 esp_common esp_hw_support log mbedtls nvs_flash
)

if(CONFIG_BOARD_M5STACK_COREP4X)
    set(info_directory "assets/corep4x")
    set(info_heights 320 400 480)
else()
    set(info_directory "assets")
    set(info_heights 192 240 288 360 384 480 576)
endif()
foreach(height ${info_heights})
    target_add_binary_data(${COMPONENT_LIB} "${CMAKE_CURRENT_SOURCE_DIR}/${info_directory}/info_${height}.plist" BINARY)
    if(CONFIG_BOARD_M5STACK_COREP4X)
        if(CONFIG_COREP4X_WIRELESS_CARPLAY)
            target_add_binary_data(${COMPONENT_LIB} "${CMAKE_CURRENT_SOURCE_DIR}/${info_directory}/info_${height}_wireless.plist" BINARY)
            foreach(wireless_scale large xlarge)
                target_add_binary_data(${COMPONENT_LIB} "${CMAKE_CURRENT_SOURCE_DIR}/${info_directory}/info_${height}_${wireless_scale}_wireless.plist" BINARY)
            endforeach()
        endif()
        foreach(scale large xlarge)
            target_add_binary_data(${COMPONENT_LIB} "${CMAKE_CURRENT_SOURCE_DIR}/${info_directory}/info_${height}_${scale}.plist" BINARY)
        endforeach()
    endif()
endforeach()
