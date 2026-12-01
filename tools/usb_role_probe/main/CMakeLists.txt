idf_component_register(SRCS "role_probe.c" INCLUDE_DIRS ".")
target_link_libraries(${COMPONENT_LIB} INTERFACE
    "-Wl,--wrap=tud_descriptor_device_cb"
    "-Wl,--wrap=tud_descriptor_configuration_cb"
    "-Wl,--wrap=tud_descriptor_string_cb")
