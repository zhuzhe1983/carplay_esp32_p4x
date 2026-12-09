/* Tests the project adapter contract with explicit vendor mocks. Does NOT
 * execute, emulate, or claim validation of the Espressif codec binary. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "corep4x_audio_codecs.h"
#include "esp_aac_dec.h"
#include "esp_opus_dec.h"
#include "esp_opus_enc.h"

enum { NORMAL, SHORT_INPUT, BAD_SIZE, BAD_RATE, BAD_CHANNEL, BAD_BITS, VENDOR_FAIL, BAD_PACKET };
static int behavior, reset_fails, resets, decode_calls, encode_calls, opens, closes;
static uint32_t decoded_samples_override; /* Independent mock output for variable-duration calls. */
typedef struct { uint32_t rate; uint8_t channels; uint32_t samples; } mock_codec_t;
static const uint32_t durations[] = {2500,5000,10000,20000,40000,60000,80000,100000,120000};

esp_audio_err_t esp_aac_dec_open(void *p, uint32_t size, void **out)
{
    assert(size == sizeof(esp_aac_dec_cfg_t));
    esp_aac_dec_cfg_t *cfg = p;
    assert(cfg->no_adts_header && !cfg->aac_plus_enable && cfg->channel == 2 && cfg->bits_per_sample == 16);
    mock_codec_t *m = malloc(sizeof(*m)); assert(m);
    *m = (mock_codec_t){cfg->sample_rate, cfg->channel, 1024}; *out = m; ++opens;
    return ESP_AUDIO_ERR_OK;
}
esp_audio_err_t esp_opus_dec_open(void *p, uint32_t size, void **out)
{
    assert(size == sizeof(esp_opus_dec_cfg_t));
    esp_opus_dec_cfg_t *cfg = p;
    assert(cfg->channel == 1 && !cfg->self_delimited);
    mock_codec_t *m = malloc(sizeof(*m)); assert(m);
    *m = (mock_codec_t){cfg->sample_rate, cfg->channel,
        (uint32_t)((uint64_t)cfg->sample_rate * durations[cfg->frame_duration] / 1000000U)};
    *out = m; ++opens; return ESP_AUDIO_ERR_OK;
}
static esp_audio_err_t mock_decode(void *h, esp_audio_dec_in_raw_t *raw,
                                  esp_audio_dec_out_frame_t *frame, esp_audio_dec_info_t *info)
{
    ++decode_calls;
    mock_codec_t *m = h;
    assert(frame->len == m->samples * m->channels * 2U);
    raw->buffer[0] ^= 0x80; /* Vendor's mutable API must not alter caller input. */
    memset(frame->buffer, 0x5a, frame->len);
    raw->consumed = raw->len - (behavior == SHORT_INPUT);
    frame->decoded_size = (decoded_samples_override ? decoded_samples_override * m->channels * 2U : frame->len) -
                          (behavior == BAD_SIZE ? 2U : 0U);
    *info = (esp_audio_dec_info_t){.sample_rate = m->rate + (behavior == BAD_RATE),
        .channel = m->channels + (behavior == BAD_CHANNEL), .bits_per_sample = behavior == BAD_BITS ? 8 : 16};
    return behavior == VENDOR_FAIL ? ESP_AUDIO_ERR_FAIL : ESP_AUDIO_ERR_OK;
}
esp_audio_err_t esp_aac_dec_decode(void *h, esp_audio_dec_in_raw_t *r, esp_audio_dec_out_frame_t *f,
                                  esp_audio_dec_info_t *i) { return mock_decode(h,r,f,i); }
esp_audio_err_t esp_opus_dec_decode(void *h, esp_audio_dec_in_raw_t *r, esp_audio_dec_out_frame_t *f,
                                   esp_audio_dec_info_t *i) { return mock_decode(h,r,f,i); }
esp_audio_err_t esp_aac_dec_reset(void *h) { assert(h); ++resets; return reset_fails ? ESP_AUDIO_ERR_FAIL : ESP_AUDIO_ERR_OK; }
esp_audio_err_t esp_opus_dec_reset(void *h) { return esp_aac_dec_reset(h); }
esp_audio_err_t esp_aac_dec_close(void *h) { assert(h); free(h); ++closes; return ESP_AUDIO_ERR_OK; }
esp_audio_err_t esp_opus_dec_close(void *h) { return esp_aac_dec_close(h); }
esp_audio_err_t esp_opus_enc_get_frame_info_by_cfg(void *p, esp_audio_enc_frame_info_t *info)
{
    esp_opus_enc_config_t *cfg = p;
    *info = (esp_audio_enc_frame_info_t){.in_frame_size = (int)((uint64_t)cfg->sample_rate * durations[cfg->frame_duration] / 1000000U * 2U),
        .in_frame_align = 4, .out_frame_size = 256, .out_frame_align = 4}; return ESP_AUDIO_ERR_OK;
}
esp_audio_err_t esp_opus_enc_open(void *p, uint32_t size, void **out)
{
    assert(size == sizeof(esp_opus_enc_config_t));
    esp_opus_enc_config_t *cfg = p;
    assert(cfg->channel == 1 && cfg->bits_per_sample == 16);
    mock_codec_t *m = malloc(sizeof(*m)); assert(m);
    *m = (mock_codec_t){cfg->sample_rate,1,
        (uint32_t)((uint64_t)cfg->sample_rate * durations[cfg->frame_duration] / 1000000U)};
    *out = m; ++opens; return ESP_AUDIO_ERR_OK;
}
esp_audio_err_t esp_opus_enc_process(void *h, esp_audio_enc_in_frame_t *in, esp_audio_enc_out_frame_t *out)
{
    ++encode_calls; mock_codec_t *m = h;
    assert(in->len == m->samples * 2);
    in->buffer[0] ^= 0x80;
    memset(out->buffer, 0x55, out->len); out->buffer[0] = behavior == BAD_PACKET ? 0 : 0xf8;
    out->encoded_bytes = behavior == BAD_SIZE ? out->len + 1 : 4;
    return behavior == VENDOR_FAIL ? ESP_AUDIO_ERR_FAIL : ESP_AUDIO_ERR_OK;
}
esp_audio_err_t esp_opus_enc_reset(void *h) { return esp_aac_dec_reset(h); }
void esp_opus_enc_close(void *h) { (void)esp_aac_dec_close(h); }

static void assert_zero(const void *p, size_t len)
{
    const uint8_t *bytes = p;
    for (size_t i = 0; i < len; ++i) assert(bytes[i] == 0);
}

int main(void)
{
    const uint8_t asc[] = {0x11,0x90}, raw[] = {0x20,0x11,0x12}, opus[] = {0xf8,0x01};
    assert(corep4x_audio_aac_validate_asc(asc,2,48000,2) == ESP_OK);
    assert(corep4x_audio_aac_validate_asc(asc,2,44100,2) != ESP_OK);
    assert(corep4x_audio_aac_validate_asc(asc,1,48000,2) != ESP_OK);
    uint8_t bad_asc[] = {0x11,0x94}; /* 960 samples/frame unsupported */
    assert(corep4x_audio_aac_validate_asc(bad_asc,2,48000,2) != ESP_OK);
    bad_asc[0] = 0x29; /* SBR object type */
    assert(corep4x_audio_aac_validate_asc(bad_asc,2,48000,2) != ESP_OK);
    assert(!corep4x_audio_decoder_supports(COREP4X_AUDIO_CODEC_OPUS,12000,1));
    assert(!corep4x_audio_decoder_supports(COREP4X_AUDIO_CODEC_OPUS,32000,1));
    assert(!corep4x_audio_decoder_supports(COREP4X_AUDIO_CODEC_AAC_LC,48000,1));
    corep4x_audio_decoder_config_t cfg = {.codec=COREP4X_AUDIO_CODEC_AAC_LC,.sample_rate=48000,.channels=2};
    corep4x_audio_decoder_handle_t decoder = NULL;
    assert(corep4x_audio_decoder_open(&cfg,&decoder) != ESP_OK && !decoder && !opens);
    cfg.aac_asc = asc; cfg.aac_asc_len = 2;
    assert(corep4x_audio_decoder_open(&cfg,&decoder) == ESP_OK && decoder);
    int16_t pcm[COREP4X_AUDIO_MAX_PCM_BYTES / 2];
    corep4x_audio_frame_result_t result;
    assert(corep4x_audio_decoder_decode(decoder,raw,sizeof(raw),pcm,4096,&result) == ESP_OK);
    assert(raw[0] == 0x20);
    assert(result.input_consumed == sizeof(raw) && result.output_bytes == 4096 && result.samples_per_channel == 1024);
    for (int error = SHORT_INPUT; error <= VENDOR_FAIL; ++error) {
        behavior = error; memset(pcm,0xff,sizeof(pcm)); memset(&result,0xff,sizeof(result));
        int old_resets = resets;
        assert(corep4x_audio_decoder_decode(decoder,raw,sizeof(raw),pcm,4096,&result) != ESP_OK);
        assert_zero(pcm,4096); assert_zero(&result,sizeof(result)); assert(resets == old_resets + 1);
    }
    behavior = NORMAL;
    int calls = decode_calls;
    assert(corep4x_audio_decoder_decode(decoder,raw,sizeof(raw),pcm,4094,&result) == ESP_ERR_INVALID_SIZE);
    assert(decode_calls == calls); assert_zero(pcm,4094);
    const uint8_t adts[] = {0xff,0xf1};
    assert(corep4x_audio_decoder_decode(decoder,adts,2,pcm,4096,&result) == ESP_ERR_NOT_SUPPORTED);
    behavior = VENDOR_FAIL; reset_fails = 1;
    assert(corep4x_audio_decoder_decode(decoder,raw,sizeof(raw),pcm,4096,&result) != ESP_OK);
    calls = decode_calls; behavior = NORMAL;
    assert(corep4x_audio_decoder_decode(decoder,raw,sizeof(raw),pcm,4096,&result) == ESP_ERR_INVALID_STATE);
    assert(decode_calls == calls); reset_fails = 0;
    assert(corep4x_audio_decoder_reset(decoder) == ESP_OK);
    assert(corep4x_audio_decoder_decode(decoder,raw,sizeof(raw),pcm,4096,&result) == ESP_OK);
    corep4x_audio_decoder_close(&decoder); assert(!decoder);
    corep4x_audio_decoder_close(&decoder);
    cfg = (corep4x_audio_decoder_config_t){.codec=COREP4X_AUDIO_CODEC_OPUS,.sample_rate=16000,.channels=1,.opus_frame_duration_us=20000};
    assert(corep4x_audio_decoder_open(&cfg,&decoder) == ESP_OK);
    assert(corep4x_audio_decoder_pcm_bytes(decoder) == 640);
    assert(corep4x_audio_decoder_decode(decoder,opus,sizeof(opus),pcm,640,&result) == ESP_OK);
    assert(result.samples_per_channel == 320 && result.sample_rate == 16000);
    uint8_t wrong_duration[] = {0xe0,0};
    calls = decode_calls;
    assert(corep4x_audio_decoder_decode(decoder,wrong_duration,2,pcm,640,&result) != ESP_OK);
    assert(decode_calls == calls); assert_zero(pcm,640);
    const uint8_t stereo_opus[] = {0xfc,0};
    assert(corep4x_audio_decoder_decode(decoder,stereo_opus,2,pcm,640,&result) == ESP_ERR_NOT_SUPPORTED);
    assert(decode_calls == calls);
    uint8_t untouched = 0xa5;
    assert(corep4x_audio_decoder_decode(decoder,opus,2,(int16_t *)&untouched,
        COREP4X_AUDIO_MAX_PCM_BYTES + 1,&result) == ESP_ERR_INVALID_SIZE);
    assert(untouched == 0xa5 && decode_calls == calls);
    corep4x_audio_decoder_close(&decoder);
    cfg.opus_frame_duration_us = 0;
    assert(corep4x_audio_decoder_open(&cfg,&decoder) == ESP_OK);
    assert(corep4x_audio_decoder_pcm_bytes(decoder) == 3840); /* 16k * 120ms * S16 */
    int variable_opens = opens, variable_resets = resets;
    const uint8_t variable_packets[][8] = {
        {0x80,0}, {0x88,0}, {0x90,0}, {0x98,0}, /* 2.5,5,10,20 ms CELT */
        {0x99,0,0}, {0x9b,3,0,0,0}, /* 40,60 ms aggregated */
        {0x9b,4,0,0,0,0}, {0x9b,5,0,0,0,0,0}, {0x9b,6,0,0,0,0,0,0}, /* 80,100,120 ms */
        {0x18,0}, {0x60,0}, {0x68,0}, /* SILK 60ms; hybrid 10,20ms */
    };
    const uint32_t variable_samples[] = {40,80,160,320,640,960,1280,1600,1920,960,160,320};
    const size_t variable_lengths[] = {2,2,2,2,3,5,6,7,8,2,2,2};
    for (size_t i=0;i<sizeof(variable_samples)/sizeof(variable_samples[0]);++i) {
        decoded_samples_override = variable_samples[i];
        assert(corep4x_audio_decoder_decode(decoder,variable_packets[i],variable_lengths[i],pcm,3840,&result) == ESP_OK);
        assert(result.samples_per_channel == variable_samples[i] && result.output_bytes == variable_samples[i] * 2U);
        assert(result.input_consumed == variable_lengths[i] && result.sample_rate == 16000 && result.channels == 1);
        assert_zero((const uint8_t *)pcm + result.output_bytes,3840-result.output_bytes);
    }
    assert(opens == variable_opens && resets == variable_resets); /* Preserve the predictive decoder state. */
    calls = decode_calls;
    const uint8_t too_long[] = {0x9b,7,0,0,0,0,0,0,0}; /* 7 * 20ms >120ms */
    const uint8_t zero_count[] = {0x9b,0};
    assert(corep4x_audio_decoder_decode(decoder,too_long,sizeof(too_long),pcm,3840,&result) == ESP_ERR_INVALID_SIZE);
    assert(corep4x_audio_decoder_decode(decoder,zero_count,sizeof(zero_count),pcm,3840,&result) == ESP_ERR_INVALID_SIZE);
    assert(corep4x_audio_decoder_decode(decoder,opus,2,pcm,640,&result) == ESP_ERR_INVALID_SIZE); /* Must reserve max output. */
    assert(decode_calls == calls && resets == variable_resets);
    decoded_samples_override = 160; /* 20ms ToC, but mock decoder returns 10ms: reject. */
    assert(corep4x_audio_decoder_decode(decoder,opus,2,pcm,3840,&result) == ESP_ERR_INVALID_RESPONSE);
    assert_zero(pcm,3840); assert_zero(&result,sizeof(result));
    assert(resets == variable_resets + 1);
    corep4x_audio_decoder_close(&decoder);
    const uint32_t variable_rates[] = {24000,48000};
    for (size_t i=0;i<sizeof(variable_rates)/sizeof(variable_rates[0]);++i) {
        cfg.sample_rate = variable_rates[i];
        assert(corep4x_audio_decoder_open(&cfg,&decoder) == ESP_OK);
        size_t max_bytes = (size_t)cfg.sample_rate * 120U / 1000U * 2U;
        assert(corep4x_audio_decoder_pcm_bytes(decoder) == max_bytes);
        decoded_samples_override = cfg.sample_rate / 50U;
        assert(corep4x_audio_decoder_decode(decoder,opus,2,pcm,max_bytes,&result) == ESP_OK);
        assert(result.samples_per_channel == cfg.sample_rate / 50U && result.sample_rate == cfg.sample_rate);
        corep4x_audio_decoder_close(&decoder);
    }
    decoded_samples_override = 0;
    corep4x_audio_opus_encoder_config_t enc_cfg = {.sample_rate=24000,.frame_duration_us=20000,.bitrate=48000};
    corep4x_audio_opus_encoder_handle_t encoder = NULL;
    assert(corep4x_audio_opus_encoder_open(&enc_cfg,&encoder) == ESP_OK);
    assert(corep4x_audio_opus_encoder_pcm_bytes(encoder) == 960);
    uint8_t packet[256];
    int16_t original_pcm = pcm[0];
    assert(corep4x_audio_opus_encoder_encode(encoder,pcm,960,packet,sizeof(packet),&result) == ESP_OK);
    assert(pcm[0] == original_pcm);
    assert(result.input_consumed == 960 && result.output_bytes == 4 && result.samples_per_channel == 480);
    calls = encode_calls;
    assert(corep4x_audio_opus_encoder_encode(encoder,pcm,958,packet,sizeof(packet),&result) == ESP_ERR_INVALID_SIZE);
    assert(encode_calls == calls); assert_zero(packet,sizeof(packet)); assert_zero(&result,sizeof(result));
    const int errors[] = {BAD_SIZE,VENDOR_FAIL,BAD_PACKET};
    for (size_t i=0;i<sizeof(errors)/sizeof(errors[0]);++i) {
        behavior = errors[i];
        assert(corep4x_audio_opus_encoder_encode(encoder,pcm,960,packet,sizeof(packet),&result) != ESP_OK);
        assert_zero(packet,sizeof(packet)); assert_zero(&result,sizeof(result));
    }
    corep4x_audio_opus_encoder_close(&encoder); assert(!encoder);
    assert(opens == closes);
    puts("PASS adapter contracts (mock vendor): ASC, bounds, exact consumption, metadata, failure clearing, reset poisoning, natural-rate Opus, variable ToC duration without reopen/reset");
    return 0;
}
