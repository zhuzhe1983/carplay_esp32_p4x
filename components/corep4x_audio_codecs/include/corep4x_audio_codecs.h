/* Project-owned bounded adapter; vendor codec code remains in its managed component. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define COREP4X_AUDIO_MAX_PACKET_BYTES 8192U
#define COREP4X_AUDIO_MAX_PCM_BYTES 11520U /* 48 kHz mono, 120 ms, S16 */
#define COREP4X_AUDIO_AAC_PCM_BYTES 4096U /* stereo, 1024 samples, S16 */

typedef enum {
    COREP4X_AUDIO_CODEC_AAC_LC = 1,
    COREP4X_AUDIO_CODEC_OPUS = 2,
} corep4x_audio_codec_t;

typedef struct {
    corep4x_audio_codec_t codec;
    uint32_t sample_rate;
    uint8_t channels;
    const uint8_t *aac_asc;
    size_t aac_asc_len;
    /* Set only when the negotiated profile was independently established as
     * AAC-LC, 1024 samples/AU, stereo, and the rate above. Never infer from bytes.
     * If ASC is supplied, it is always validated, regardless of this flag. */
    bool aac_lc_profile_verified;
    /* 0: packet ToC determines duration, with a preallocated 120 ms maximum;
     * nonzero: strictly require this duration (2500, 5000, ... 120000 us). */
    uint32_t opus_frame_duration_us;
} corep4x_audio_decoder_config_t;

typedef struct corep4x_audio_decoder *corep4x_audio_decoder_handle_t;
typedef struct corep4x_audio_opus_encoder *corep4x_audio_opus_encoder_handle_t;

typedef struct {
    size_t input_consumed;
    size_t output_bytes;
    uint32_t samples_per_channel;
    uint32_t sample_rate;
    uint8_t channels;
} corep4x_audio_frame_result_t;

/* These describe adapter support only, and MUST NOT be used to advertise a
 * wireless capability until the corresponding device fixture has passed. */
bool corep4x_audio_decoder_supports(corep4x_audio_codec_t codec, uint32_t rate, uint8_t channels);
esp_err_t corep4x_audio_aac_validate_asc(const uint8_t *asc, size_t len, uint32_t rate, uint8_t channels);
esp_err_t corep4x_audio_decoder_open(const corep4x_audio_decoder_config_t *config,
                                    corep4x_audio_decoder_handle_t *out);
/* Required caller capacity; Opus duration=0 returns rate * 120ms * sizeof(S16),
 * while result.output_bytes describes only the actual ToC-validated packet. */
size_t corep4x_audio_decoder_pcm_bytes(corep4x_audio_decoder_handle_t decoder);

/* One complete raw AAC access unit or RFC 6716 Opus packet per call. No RTP,
 * ADTS, Ogg, length prefixes, PLC, resampling or transport parsing. Output is
 * interleaved S16 PCM. Caller serializes process/reset/close on one handle.
 * Input/output buffers must not overlap or alias the handle/result. Inputs are
 * copied to private aligned scratch before calling the vendor. Valid capacities are
 * 0..MAX_PCM_BYTES. On every failure with a valid capacity, output and result
 * are zeroed. Larger capacities are rejected without touching output.
 * No adapter allocation takes place in decode/encode/reset. Call open/close
 * outside callbacks. Vendor state allocation follows the IDF malloc policy;
 * adapter state/scratch require PSRAM on ESP targets. Use an internal HP-SRAM
 * worker stack of >=20 KiB for decode (encoder may require more; see README). */
esp_err_t corep4x_audio_decoder_decode(corep4x_audio_decoder_handle_t decoder,
                                      const uint8_t *packet, size_t packet_len,
                                      int16_t *pcm, size_t pcm_capacity_bytes,
                                      corep4x_audio_frame_result_t *result);
esp_err_t corep4x_audio_decoder_reset(corep4x_audio_decoder_handle_t decoder);
void corep4x_audio_decoder_close(corep4x_audio_decoder_handle_t *decoder);

typedef struct {
    uint32_t sample_rate; /* mono only: 8000, 16000, 24000, 48000 */
    uint32_t frame_duration_us;
    uint32_t bitrate; /* explicit natural-rate Opus bitrate, 6000..510000 */
    uint8_t complexity; /* 0..10 */
    bool voice_application;
    bool enable_fec;
    bool enable_dtx; /* only VOIP 8/16 kHz and durations >5 ms */
    bool enable_vbr;
} corep4x_audio_opus_encoder_config_t;

esp_err_t corep4x_audio_opus_encoder_open(const corep4x_audio_opus_encoder_config_t *config,
                                         corep4x_audio_opus_encoder_handle_t *out);
size_t corep4x_audio_opus_encoder_pcm_bytes(corep4x_audio_opus_encoder_handle_t encoder);
size_t corep4x_audio_opus_encoder_packet_bytes(corep4x_audio_opus_encoder_handle_t encoder);
esp_err_t corep4x_audio_opus_encoder_encode(corep4x_audio_opus_encoder_handle_t encoder,
                                          const int16_t *pcm, size_t pcm_bytes,
                                          uint8_t *packet, size_t packet_capacity,
                                          corep4x_audio_frame_result_t *result);
esp_err_t corep4x_audio_opus_encoder_reset(corep4x_audio_opus_encoder_handle_t encoder);
void corep4x_audio_opus_encoder_close(corep4x_audio_opus_encoder_handle_t *encoder);

typedef struct {
    uint32_t aac_rates_passed;  /* bit 0=44100, bit 1=48000 */
    uint32_t opus_decode_rates_passed; /* bits 0..3=8/16/24/48 kHz; strict + variable modes both passed */
    uint32_t opus_encode_rates_passed;
    uint32_t cases_passed;
    uint32_t cases_failed;
    esp_err_t first_error;
    uint32_t minimum_stack_free_bytes; /* ESP-IDF measured high-water mark; 0 on host */
} corep4x_audio_selftest_report_t;

/* Explicit boot-test hook, never invoked automatically and never handles user
 * audio. Requires PSRAM and codec heap headroom. Vendor documentation suggests
 * 20 KiB for all decoders / 40 KiB for all encoders; measure the reported stack
 * high-water mark before reducing a test worker's internal stack allocation.
 * Runs independent synthetic 1 kHz fixtures, then synthetic encoder checks.
 * No speaker/I2S writes. A successful report is evidence for these fixture
 * profiles only; it is not evidence of a working wireless audio route. */
esp_err_t corep4x_audio_codecs_selftest(corep4x_audio_selftest_report_t *report);

#ifdef __cplusplus
}
#endif
