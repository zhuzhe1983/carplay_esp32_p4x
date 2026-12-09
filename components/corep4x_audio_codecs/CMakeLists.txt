idf_component_register(
    SRCS "corep4x_audio_codecs.c" "corep4x_audio_codecs_selftest.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES esp_audio_codec heap
)
