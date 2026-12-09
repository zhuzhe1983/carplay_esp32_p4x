idf_component_register(
    SRCS "airplay_rtsp_session.c" "airplay_rtsp_server.c" "airplay_audio.c" "airplay_media_keys.c" "airplay_audio_packet.c" "airplay_audio_format.c"
    INCLUDE_DIRS "include"
    REQUIRES corep4x_audio_codecs airplay_compressed_audio airplay_iap2_stream airplay_control airplay_media_bridge airplay_pairing airplay_rtsp airplay_timing
            auth_port
            esp_common freertos heap log lwip mbedtls net_port
)
