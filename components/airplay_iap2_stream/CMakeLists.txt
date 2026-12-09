idf_component_register(
    SRCS "airplay_iap2_codec.c" "airplay_iap2_stream.c"
    INCLUDE_DIRS "include"
    REQUIRES airplay_rtsp esp_common
    PRIV_REQUIRES freertos heap log lwip mbedtls net_port
)
