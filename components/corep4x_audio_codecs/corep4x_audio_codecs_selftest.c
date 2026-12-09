#include "corep4x_audio_codecs.h"
#include <stdlib.h>
#include <string.h>
#include "tests/fixtures/codec_tone_fixtures.h"
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <inttypes.h>
#include <stdatomic.h>
#endif

#ifdef ESP_PLATFORM
static atomic_uint fixture_diagnostic_count;
#endif

static void log_fixture_failure(const char *mode, int codec, uint32_t rate,
                                const char *stage, size_t frame_index, esp_err_t err,
                                const corep4x_audio_frame_result_t *result,
                                uint32_t expected_samples, size_t expected_bytes,
                                uint64_t energy, uint32_t crossings)
{
#ifdef ESP_PLATFORM
    unsigned count = atomic_load_explicit(&fixture_diagnostic_count, memory_order_relaxed);
    while (count < 24U) {
        if (atomic_compare_exchange_weak_explicit(&fixture_diagnostic_count, &count, count + 1U,
                                                 memory_order_relaxed, memory_order_relaxed)) {
            ESP_LOGW("COREP4X_CODEC",
                     "SYNTHETIC_FIXTURE_FAIL mode=%s codec=%d rate=%u stage=%s frame=%u "
                     "err=%d consumed=%u output=%u samples=%u result_rate=%u channels=%u "
                     "expected_samples=%u expected_bytes=%u tone_energy=%" PRIu64 " crossings=%u",
                     mode, codec, (unsigned)rate, stage, (unsigned)frame_index, (int)err,
                     (unsigned)result->input_consumed, (unsigned)result->output_bytes,
                     (unsigned)result->samples_per_channel, (unsigned)result->sample_rate,
                     (unsigned)result->channels, (unsigned)expected_samples, (unsigned)expected_bytes,
                     energy, (unsigned)crossings);
            break;
        }
    }
#else
    (void)mode; (void)codec; (void)rate; (void)stage; (void)frame_index; (void)err;
    (void)result; (void)expected_samples; (void)expected_bytes; (void)energy; (void)crossings;
#endif
}

static void *test_alloc(size_t bytes)
{
#ifdef ESP_PLATFORM
    return heap_caps_calloc(1, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    return calloc(1, bytes);
#endif
}

static bool has_tone(const int16_t *pcm, uint32_t samples, uint8_t channels, uint32_t rate,
                     uint64_t *energy_out, uint32_t *crossings_out)
{
    uint64_t energy = 0;
    uint32_t crossings = 0;
    for (uint32_t i = 0; i < samples; ++i) {
        int32_t value = pcm[i * channels];
        energy += (uint64_t)((int64_t)value * value);
        if (i && pcm[(i - 1) * channels] <= 0 && value > 0) ++crossings;
    }
    if (energy_out) *energy_out = energy;
    if (crossings_out) *crossings_out = crossings;
    /* Broad lossy-codec tolerance around an independently generated 1 kHz tone.
     * A decoder returning silence, noise, wrong duration or wrong rate fails. */
    return energy > (uint64_t)samples * 10000U &&
           crossings >= (uint64_t)samples * 600U / rate &&
           crossings <= (uint64_t)samples * 1400U / rate + 1;
}

static void record_case(corep4x_audio_selftest_report_t *report, esp_err_t err)
{
    if (err == ESP_OK) ++report->cases_passed;
    else {
        ++report->cases_failed;
        if (report->first_error == ESP_OK) report->first_error = err;
    }
#ifdef ESP_PLATFORM
    uint32_t available = (uint32_t)uxTaskGetStackHighWaterMark(NULL);
    if (!report->minimum_stack_free_bytes || available < report->minimum_stack_free_bytes)
        report->minimum_stack_free_bytes = available;
#endif
}

static esp_err_t decode_fixture_mode(const codec_fixture_case_t *fixture, int16_t *pcm, bool variable_duration)
{
    const uint8_t asc_44[] = {0x12, 0x10};
    const uint8_t asc_48[] = {0x11, 0x90};
    corep4x_audio_decoder_config_t cfg = {
        .codec = (corep4x_audio_codec_t)fixture->codec, .sample_rate = fixture->rate,
        .channels = fixture->channels, .opus_frame_duration_us = variable_duration ? 0 : 20000,
    };
    if (cfg.codec == COREP4X_AUDIO_CODEC_AAC_LC) {
        cfg.aac_asc = fixture->rate == 44100 ? asc_44 : asc_48;
        cfg.aac_asc_len = 2;
    }
    corep4x_audio_decoder_handle_t decoder = NULL;
    corep4x_audio_frame_result_t result = {0};
    const char *stage = "open";
    size_t failed_frame = 0;
    size_t expected_bytes = (size_t)fixture->samples * fixture->channels * 2U;
    uint64_t tone_energy = 0;
    uint32_t tone_crossings = 0;
    esp_err_t err = corep4x_audio_decoder_open(&cfg, &decoder);
    if (err != ESP_OK) goto done;
    size_t bytes = corep4x_audio_decoder_pcm_bytes(decoder);
    /* Reset promises usable prediction/buffer state, not bit-identical lossy
     * output (for example AAC noise substitution can keep a different seed).
     * Replay the entire fixture after reset and require correct timing,
     * metadata and a non-silent 1 kHz tone on both passes. Checking only the
     * first frame would also test codec priming rather than steady output. */
    for (unsigned pass = 0; pass < 2; ++pass) {
        if (pass) {
            stage = "reset";
            err = corep4x_audio_decoder_reset(decoder);
            if (err != ESP_OK) goto done;
        }
        for (size_t i = 0; i < fixture->frame_count; ++i) {
            stage = pass ? "reset-decode" : "decode";
            failed_frame = i;
            err = corep4x_audio_decoder_decode(decoder, fixture->frames[i].bytes, fixture->frames[i].len,
                                              pcm, bytes, &result);
            if (err != ESP_OK) goto done;
            stage = pass ? "reset-result" : "result";
            if (result.samples_per_channel != fixture->samples ||
                result.input_consumed != fixture->frames[i].len ||
                result.output_bytes != expected_bytes ||
                result.sample_rate != fixture->rate || result.channels != fixture->channels) {
                err = ESP_ERR_INVALID_RESPONSE;
                goto done;
            }
        }
        stage = pass ? "reset-tone" : "tone";
        if (!has_tone(pcm, fixture->samples, fixture->channels, fixture->rate, &tone_energy, &tone_crossings)) {
            err = ESP_ERR_INVALID_RESPONSE;
            goto done;
        }
    }
done:
    if (err != ESP_OK) log_fixture_failure(variable_duration ? "variable" : "strict", fixture->codec,
        fixture->rate, stage, failed_frame, err, &result, fixture->samples, expected_bytes, tone_energy, tone_crossings);
    corep4x_audio_decoder_close(&decoder);
    return err;
}

static esp_err_t decode_fixture(const codec_fixture_case_t *fixture, int16_t *pcm)
{
    esp_err_t err = decode_fixture_mode(fixture, pcm, false);
    if (err == ESP_OK && fixture->codec == COREP4X_AUDIO_CODEC_OPUS) {
        /* The rate capability is gated on real vendor decoding of 20 ms
         * packets with a 120 ms configuration, not just adapter mocks. */
        err = decode_fixture_mode(fixture, pcm, true);
    }
    return err;
}

static esp_err_t encode_fixture(uint32_t rate, int16_t *pcm, int16_t *decoded, uint8_t *packet)
{
    corep4x_audio_opus_encoder_config_t cfg = {
        .sample_rate = rate, .frame_duration_us = 20000, .bitrate = 48000,
        .complexity = 0, .voice_application = true,
    };
    corep4x_audio_decoder_config_t dec_cfg = {
        .codec = COREP4X_AUDIO_CODEC_OPUS, .sample_rate = rate, .channels = 1,
        .opus_frame_duration_us = 20000,
    };
    corep4x_audio_opus_encoder_handle_t encoder = NULL;
    corep4x_audio_decoder_handle_t decoder = NULL;
    corep4x_audio_frame_result_t encoded_result = {0}, decoded_result = {0};
    const char *stage = "encoder-open";
    size_t failed_frame = 0;
    uint64_t tone_energy = 0;
    uint32_t tone_crossings = 0;
    esp_err_t err = corep4x_audio_opus_encoder_open(&cfg, &encoder);
    if (err != ESP_OK) goto done;
    stage = "decoder-open";
    err = corep4x_audio_decoder_open(&dec_cfg, &decoder);
    if (err != ESP_OK) goto done;
    size_t bytes = corep4x_audio_opus_encoder_pcm_bytes(encoder);
    uint32_t samples = (uint32_t)(bytes / 2);
    uint32_t period = rate / 1000;
    for (uint32_t i = 0; i < samples; ++i) pcm[i] = (i % period) < period / 2 ? 4000 : -4000;
    for (unsigned i = 0; i < 3; ++i) {
        failed_frame = i;
        stage = "encode";
        err = corep4x_audio_opus_encoder_encode(encoder, pcm, bytes, packet,
                                               COREP4X_AUDIO_MAX_PACKET_BYTES, &encoded_result);
        if (err != ESP_OK) goto done;
        stage = "decode";
        err = corep4x_audio_decoder_decode(decoder, packet, encoded_result.output_bytes,
                                          decoded, bytes, &decoded_result);
        if (err != ESP_OK) goto done;
        stage = "result";
        if (decoded_result.samples_per_channel != samples) {
            if (err == ESP_OK) err = ESP_ERR_INVALID_RESPONSE;
            goto done;
        }
    }
    stage = "tone";
    if (!has_tone(decoded, samples, 1, rate, &tone_energy, &tone_crossings)) err = ESP_ERR_INVALID_RESPONSE;
    if (err == ESP_OK) {
        stage = "encoder-reset";
        err = corep4x_audio_opus_encoder_reset(encoder);
    }
done:
    if (err != ESP_OK) log_fixture_failure("encoder", COREP4X_AUDIO_CODEC_OPUS,
        rate, stage, failed_frame, err, stage[0] == 'e' ? &encoded_result : &decoded_result,
        rate / 50U, rate / 50U * 2U, tone_energy, tone_crossings);
    corep4x_audio_decoder_close(&decoder);
    corep4x_audio_opus_encoder_close(&encoder);
    return err;
}

esp_err_t corep4x_audio_codecs_selftest(corep4x_audio_selftest_report_t *report)
{
    if (!report) return ESP_ERR_INVALID_ARG;
    memset(report, 0, sizeof(*report));
    int16_t *pcm = test_alloc(COREP4X_AUDIO_MAX_PCM_BYTES);
    int16_t *decoded = test_alloc(COREP4X_AUDIO_MAX_PCM_BYTES);
    uint8_t *packet = test_alloc(COREP4X_AUDIO_MAX_PACKET_BYTES);
    if (!pcm || !decoded || !packet) {
        free(pcm); free(decoded); free(packet);
        report->first_error = ESP_ERR_NO_MEM;
        return ESP_ERR_NO_MEM;
    }
    for (size_t i = 0; i < sizeof(codec_fixture_cases) / sizeof(codec_fixture_cases[0]); ++i) {
        const codec_fixture_case_t *fixture = &codec_fixture_cases[i];
        esp_err_t err = decode_fixture(fixture, pcm);
        record_case(report, err);
        if (err == ESP_OK) {
            if (fixture->codec == COREP4X_AUDIO_CODEC_AAC_LC) report->aac_rates_passed |= 1U << i;
            else report->opus_decode_rates_passed |= 1U << (i - 2);
        }
    }
    static const uint32_t opus_rates[] = {8000, 16000, 24000, 48000};
    for (size_t i = 0; i < sizeof(opus_rates) / sizeof(opus_rates[0]); ++i) {
        esp_err_t err = encode_fixture(opus_rates[i], pcm, decoded, packet);
        record_case(report, err);
        if (err == ESP_OK) report->opus_encode_rates_passed |= 1U << i;
    }
    memset(pcm, 0, COREP4X_AUDIO_MAX_PCM_BYTES);
    memset(decoded, 0, COREP4X_AUDIO_MAX_PCM_BYTES);
    memset(packet, 0, COREP4X_AUDIO_MAX_PACKET_BYTES);
    free(pcm); free(decoded); free(packet);
    return report->first_error;
}
