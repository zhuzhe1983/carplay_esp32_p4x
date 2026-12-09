#include "corep4x_audio_codecs.h"
#include <stdlib.h>
#include <string.h>
#include "esp_aac_dec.h"
#include "esp_opus_dec.h"
#include "esp_opus_enc.h"
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "esp_log.h"
#include <stdatomic.h>
#endif

struct corep4x_audio_decoder {
    corep4x_audio_decoder_config_t config;
    void *vendor;
    uint8_t *input;
    uint8_t *scratch;
    size_t pcm_bytes;
    bool poisoned;
};

struct corep4x_audio_opus_encoder {
    corep4x_audio_opus_encoder_config_t config;
    void *vendor;
    uint8_t *input;
    uint8_t *scratch;
    size_t pcm_bytes;
    size_t packet_bytes;
    bool poisoned;
};

#ifdef ESP_PLATFORM
/* A boot-wide budget also bounds repeated failed selftest retries. No packet,
 * PCM, key, pointer or certificate bytes are ever logged. */
static atomic_uint aac_diagnostic_count;

static void log_aac_failure(esp_audio_err_t err, size_t input_bytes,
                            const esp_audio_dec_in_raw_t *raw,
                            const esp_audio_dec_out_frame_t *frame,
                            const esp_audio_dec_info_t *info,
                            uint32_t expected_rate, size_t expected_bytes)
{
    unsigned count = atomic_load_explicit(&aac_diagnostic_count, memory_order_relaxed);
    while (count < 12U) {
        if (atomic_compare_exchange_weak_explicit(&aac_diagnostic_count, &count, count + 1U,
                                                 memory_order_relaxed, memory_order_relaxed)) {
            ESP_LOGW("COREP4X_CODEC",
                     "AAC_DECODE_REJECT vendor=%d input=%u raw_len=%u consumed=%u "
                     "out_cap=%u decoded=%u needed=%u info_rate=%u channels=%u bits=%u "
                     "bitrate=%u frame_size=%u expected_rate=%u expected_bytes=%u",
                     (int)err, (unsigned)input_bytes, (unsigned)raw->len, (unsigned)raw->consumed,
                     (unsigned)frame->len, (unsigned)frame->decoded_size, (unsigned)frame->needed_size,
                     (unsigned)info->sample_rate, (unsigned)info->channel, (unsigned)info->bits_per_sample,
                     (unsigned)info->bitrate, (unsigned)info->frame_size,
                     (unsigned)expected_rate, (unsigned)expected_bytes);
            break;
        }
    }
}
#endif

static void *adapter_alloc(size_t bytes)
{
#ifdef ESP_PLATFORM
    return heap_caps_calloc(1, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    return calloc(1, bytes); /* Host tests mock codec operations, not the binary. */
#endif
}

static esp_err_t vendor_error(esp_audio_err_t err)
{
    switch (err) {
    case ESP_AUDIO_ERR_OK: return ESP_OK;
    case ESP_AUDIO_ERR_MEM_LACK: return ESP_ERR_NO_MEM;
    case ESP_AUDIO_ERR_INVALID_PARAMETER: return ESP_ERR_INVALID_ARG;
    case ESP_AUDIO_ERR_NOT_SUPPORT: return ESP_ERR_NOT_SUPPORTED;
    case ESP_AUDIO_ERR_BUFF_NOT_ENOUGH: return ESP_ERR_INVALID_SIZE;
    default: return ESP_FAIL;
    }
}

static bool buffers_overlap(const void *a, size_t a_size, const void *b, size_t b_size)
{
    if (!a || !b || !a_size || !b_size) return false;
    uintptr_t x = (uintptr_t)a, y = (uintptr_t)b;
    return x <= y ? y - x < a_size : x - y < b_size;
}

static int duration_index(uint32_t us)
{
    static const uint32_t durations[] = {2500, 5000, 10000, 20000, 40000, 60000, 80000, 100000, 120000};
    for (size_t i = 0; i < sizeof(durations) / sizeof(durations[0]); ++i) {
        if (durations[i] == us) return (int)i;
    }
    return -1;
}

bool corep4x_audio_decoder_supports(corep4x_audio_codec_t codec, uint32_t rate, uint8_t channels)
{
    if (codec == COREP4X_AUDIO_CODEC_AAC_LC) {
        return channels == 2 && (rate == 44100 || rate == 48000);
    }
    return codec == COREP4X_AUDIO_CODEC_OPUS && channels == 1 &&
           (rate == 8000 || rate == 16000 || rate == 24000 || rate == 48000);
}

static bool bits_read(const uint8_t *bytes, size_t bits, size_t *cursor, unsigned count, uint32_t *value)
{
    if (count > 24 || *cursor > bits || count > bits - *cursor) return false;
    uint32_t out = 0;
    for (unsigned i = 0; i < count; ++i) {
        out = (out << 1) | ((bytes[*cursor / 8] >> (7 - (*cursor % 8))) & 1U);
        ++*cursor;
    }
    *value = out;
    return true;
}

esp_err_t corep4x_audio_aac_validate_asc(const uint8_t *asc, size_t len, uint32_t rate, uint8_t channels)
{
    static const uint32_t rates[] = {96000, 88200, 64000, 48000, 44100, 32000,
                                      24000, 22050, 16000, 12000, 11025, 8000, 7350};
    if (!asc || len < 2 || len > 16 ||
        !corep4x_audio_decoder_supports(COREP4X_AUDIO_CODEC_AAC_LC, rate, channels)) return ESP_ERR_INVALID_ARG;
    size_t cursor = 0;
    uint32_t object_type, index, asc_rate, channel, ga;
    if (!bits_read(asc, len * 8, &cursor, 5, &object_type) || object_type != 2 ||
        !bits_read(asc, len * 8, &cursor, 4, &index)) return ESP_ERR_NOT_SUPPORTED;
    if (index == 15) {
        if (!bits_read(asc, len * 8, &cursor, 24, &asc_rate)) return ESP_ERR_INVALID_SIZE;
    } else {
        if (index >= sizeof(rates) / sizeof(rates[0])) return ESP_ERR_NOT_SUPPORTED;
        asc_rate = rates[index];
    }
    if (!bits_read(asc, len * 8, &cursor, 4, &channel) ||
        !bits_read(asc, len * 8, &cursor, 3, &ga)) return ESP_ERR_INVALID_SIZE;
    if (asc_rate != rate || channel != channels || ga != 0) return ESP_ERR_NOT_SUPPORTED;
    /* Only the verified LC GA profile is representable by the vendor API.
     * Permit padding, reject unrepresented extensions/SBR/PCE/core dependency. */
    while (cursor < len * 8) {
        uint32_t bit;
        if (!bits_read(asc, len * 8, &cursor, 1, &bit) || bit) return ESP_ERR_NOT_SUPPORTED;
    }
    return ESP_OK;
}

esp_err_t corep4x_audio_decoder_open(const corep4x_audio_decoder_config_t *config,
                                    corep4x_audio_decoder_handle_t *out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    *out = NULL;
    if (!config || !corep4x_audio_decoder_supports(config->codec, config->sample_rate, config->channels))
        return ESP_ERR_NOT_SUPPORTED;
    int duration = -1;
    if (config->codec == COREP4X_AUDIO_CODEC_AAC_LC) {
        if (config->aac_asc || config->aac_asc_len) {
            esp_err_t err = corep4x_audio_aac_validate_asc(config->aac_asc, config->aac_asc_len,
                                                         config->sample_rate, config->channels);
            if (err != ESP_OK) return err;
        } else if (!config->aac_lc_profile_verified) return ESP_ERR_INVALID_ARG;
    } else {
        duration = duration_index(config->opus_frame_duration_us ? config->opus_frame_duration_us : 120000U);
        if (duration < 0) return ESP_ERR_INVALID_ARG;
    }
    struct corep4x_audio_decoder *d = adapter_alloc(sizeof(*d));
    if (!d) return ESP_ERR_NO_MEM;
    d->config = *config;
    /* No dangling caller-owned ASC references: validation is completed above. */
    d->config.aac_asc = NULL;
    d->config.aac_asc_len = 0;
    uint32_t max_duration_us = config->opus_frame_duration_us ? config->opus_frame_duration_us : 120000U;
    d->pcm_bytes = config->codec == COREP4X_AUDIO_CODEC_AAC_LC ? COREP4X_AUDIO_AAC_PCM_BYTES :
                   (size_t)((uint64_t)config->sample_rate * max_duration_us / 1000000U) * 2U;
    d->scratch = adapter_alloc(d->pcm_bytes);
    d->input = adapter_alloc(COREP4X_AUDIO_MAX_PACKET_BYTES);
    if (!d->scratch || !d->input) { corep4x_audio_decoder_close(&d); return ESP_ERR_NO_MEM; }
    esp_audio_err_t err;
    if (config->codec == COREP4X_AUDIO_CODEC_AAC_LC) {
        esp_aac_dec_cfg_t cfg = {
            .sample_rate = (int32_t)config->sample_rate, .channel = 2, .bits_per_sample = 16,
            .no_adts_header = true, .aac_plus_enable = false,
        };
        err = esp_aac_dec_open(&cfg, sizeof(cfg), &d->vendor);
    } else {
        esp_opus_dec_cfg_t cfg = {
            .sample_rate = config->sample_rate, .channel = 1,
            .frame_duration = (esp_opus_dec_frame_duration_t)duration, .self_delimited = false,
        };
        err = esp_opus_dec_open(&cfg, sizeof(cfg), &d->vendor);
    }
    if (err != ESP_AUDIO_ERR_OK || !d->vendor) {
        corep4x_audio_decoder_close(&d);
        return err == ESP_AUDIO_ERR_OK ? ESP_FAIL : vendor_error(err);
    }
    *out = d;
    return ESP_OK;
}

size_t corep4x_audio_decoder_pcm_bytes(corep4x_audio_decoder_handle_t d)
{
    return d ? d->pcm_bytes : 0;
}

static bool opus_packet_samples(const uint8_t *packet, size_t len, uint32_t rate, uint32_t *samples)
{
    if (!packet || !len) return false;
    uint32_t per_frame;
    if (packet[0] & 0x80) per_frame = (rate << ((packet[0] >> 3) & 3)) / 400;
    else if ((packet[0] & 0x60) == 0x60) per_frame = (packet[0] & 8) ? rate / 50 : rate / 100;
    else {
        unsigned mode = (packet[0] >> 3) & 3;
        per_frame = mode == 3 ? rate * 60 / 1000 : (rate << mode) / 100;
    }
    unsigned count;
    switch (packet[0] & 3) {
    case 0: count = 1; break;
    case 1: if (len < 3 || (len - 1) % 2) return false; count = 2; break;
    case 2: if (len < 3) return false; count = 2; break;
    default: if (len < 2 || !(count = packet[1] & 0x3f)) return false; break;
    }
    if (count > 48 || per_frame * count > rate * 120 / 1000) return false;
    *samples = per_frame * count;
    return true;
}

esp_err_t corep4x_audio_decoder_reset(corep4x_audio_decoder_handle_t d)
{
    if (!d || !d->vendor) return ESP_ERR_INVALID_ARG;
    memset(d->input, 0, COREP4X_AUDIO_MAX_PACKET_BYTES);
    memset(d->scratch, 0, d->pcm_bytes);
    esp_audio_err_t err = d->config.codec == COREP4X_AUDIO_CODEC_AAC_LC ?
                          esp_aac_dec_reset(d->vendor) : esp_opus_dec_reset(d->vendor);
    d->poisoned = err != ESP_AUDIO_ERR_OK;
    return vendor_error(err);
}

esp_err_t corep4x_audio_decoder_decode(corep4x_audio_decoder_handle_t d,
                                      const uint8_t *packet, size_t packet_len,
                                      int16_t *pcm, size_t capacity,
                                      corep4x_audio_frame_result_t *result)
{
    if (result) memset(result, 0, sizeof(*result));
    if (capacity > COREP4X_AUDIO_MAX_PCM_BYTES) return ESP_ERR_INVALID_SIZE;
    if (pcm) memset(pcm, 0, capacity);
    if (!d || !packet || !packet_len || !pcm || !result) return ESP_ERR_INVALID_ARG;
    if (buffers_overlap(packet, packet_len, pcm, capacity)) return ESP_ERR_INVALID_ARG;
    if (d->poisoned) return ESP_ERR_INVALID_STATE;
    if (packet_len > COREP4X_AUDIO_MAX_PACKET_BYTES || capacity < d->pcm_bytes) return ESP_ERR_INVALID_SIZE;
    uint32_t expected_samples = (uint32_t)(d->pcm_bytes / (d->config.channels * 2U));
    if (d->config.codec == COREP4X_AUDIO_CODEC_OPUS) {
        uint32_t packet_samples;
        if (packet[0] & 4U) return ESP_ERR_NOT_SUPPORTED; /* Reject stereo packets, do not silently downmix. */
        if (!opus_packet_samples(packet, packet_len, d->config.sample_rate, &packet_samples) ||
            (d->config.opus_frame_duration_us && packet_samples != expected_samples)) return ESP_ERR_INVALID_SIZE;
        expected_samples = packet_samples;
    } else if (packet_len >= 2 && packet[0] == 0xff && (packet[1] & 0xf0) == 0xf0) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    memcpy(d->input, packet, packet_len);
    memset(d->scratch, 0, d->pcm_bytes);
    esp_audio_dec_in_raw_t raw = {.buffer = d->input, .len = (uint32_t)packet_len};
    esp_audio_dec_out_frame_t frame = {.buffer = d->scratch, .len = (uint32_t)d->pcm_bytes};
    esp_audio_dec_info_t info = {0};
    esp_audio_err_t err = d->config.codec == COREP4X_AUDIO_CODEC_AAC_LC ?
        esp_aac_dec_decode(d->vendor, &raw, &frame, &info) : esp_opus_dec_decode(d->vendor, &raw, &frame, &info);
    size_t expected_bytes = (size_t)expected_samples * d->config.channels * 2U;
    if (err != ESP_AUDIO_ERR_OK || raw.consumed != packet_len || frame.decoded_size != expected_bytes ||
        info.sample_rate != d->config.sample_rate || info.channel != d->config.channels || info.bits_per_sample != 16) {
#ifdef ESP_PLATFORM
        if (d->config.codec == COREP4X_AUDIO_CODEC_AAC_LC)
            log_aac_failure(err, packet_len, &raw, &frame, &info, d->config.sample_rate, expected_bytes);
#endif
        corep4x_audio_decoder_reset(d);
        return err == ESP_AUDIO_ERR_OK ? ESP_ERR_INVALID_RESPONSE : vendor_error(err);
    }
    memcpy(pcm, d->scratch, expected_bytes);
    memset(d->input, 0, packet_len);
    memset(d->scratch, 0, d->pcm_bytes);
    *result = (corep4x_audio_frame_result_t){
        .input_consumed = packet_len, .output_bytes = expected_bytes, .samples_per_channel = expected_samples,
        .sample_rate = d->config.sample_rate, .channels = d->config.channels,
    };
    return ESP_OK;
}

void corep4x_audio_decoder_close(corep4x_audio_decoder_handle_t *handle)
{
    if (!handle || !*handle) return;
    struct corep4x_audio_decoder *d = *handle;
    *handle = NULL;
    if (d->vendor) {
        if (d->config.codec == COREP4X_AUDIO_CODEC_AAC_LC) esp_aac_dec_close(d->vendor);
        else esp_opus_dec_close(d->vendor);
    }
    if (d->scratch) { memset(d->scratch, 0, d->pcm_bytes); free(d->scratch); }
    if (d->input) { memset(d->input, 0, COREP4X_AUDIO_MAX_PACKET_BYTES); free(d->input); }
    memset(d, 0, sizeof(*d));
    free(d);
}

esp_err_t corep4x_audio_opus_encoder_open(const corep4x_audio_opus_encoder_config_t *config,
                                         corep4x_audio_opus_encoder_handle_t *out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    *out = NULL;
    if (!config || !corep4x_audio_decoder_supports(COREP4X_AUDIO_CODEC_OPUS, config->sample_rate, 1))
        return ESP_ERR_NOT_SUPPORTED;
    int duration = duration_index(config->frame_duration_us);
    if (duration < 0 || config->complexity > 10 || config->bitrate < 6000 || config->bitrate > 510000 ||
        (config->enable_dtx && (!config->voice_application || config->sample_rate > 16000 || config->frame_duration_us <= 5000)))
        return ESP_ERR_INVALID_ARG;
    esp_opus_enc_config_t cfg = {
        .sample_rate = (int)config->sample_rate, .channel = 1, .bits_per_sample = 16, .bitrate = (int)config->bitrate,
        .frame_duration = (esp_opus_enc_frame_duration_t)duration,
        .application_mode = config->voice_application ? ESP_OPUS_ENC_APPLICATION_VOIP : ESP_OPUS_ENC_APPLICATION_AUDIO,
        .complexity = config->complexity, .enable_fec = config->enable_fec, .enable_dtx = config->enable_dtx,
        .enable_vbr = config->enable_vbr,
    };
    esp_audio_enc_frame_info_t info = {0};
    esp_audio_err_t err = esp_opus_enc_get_frame_info_by_cfg(&cfg, &info);
    if (err != ESP_AUDIO_ERR_OK) return vendor_error(err);
    size_t expected_pcm = (size_t)((uint64_t)config->sample_rate * config->frame_duration_us / 1000000U) * 2U;
    if (info.in_frame_size <= 0 || (size_t)info.in_frame_size != expected_pcm ||
        info.out_frame_size <= 0 || (size_t)info.out_frame_size > COREP4X_AUDIO_MAX_PACKET_BYTES ||
        info.in_frame_align > 4 || info.out_frame_align > 4 ||
        info.in_frame_align == 3 || info.out_frame_align == 3) return ESP_ERR_NOT_SUPPORTED;
    struct corep4x_audio_opus_encoder *e = adapter_alloc(sizeof(*e));
    if (!e) return ESP_ERR_NO_MEM;
    e->config = *config;
    e->pcm_bytes = expected_pcm;
    e->packet_bytes = (size_t)info.out_frame_size;
    e->scratch = adapter_alloc(e->packet_bytes);
    e->input = adapter_alloc(e->pcm_bytes);
    if (!e->scratch || !e->input) { corep4x_audio_opus_encoder_close(&e); return ESP_ERR_NO_MEM; }
    err = esp_opus_enc_open(&cfg, sizeof(cfg), &e->vendor);
    if (err != ESP_AUDIO_ERR_OK || !e->vendor) {
        corep4x_audio_opus_encoder_close(&e);
        return err == ESP_AUDIO_ERR_OK ? ESP_FAIL : vendor_error(err);
    }
    *out = e;
    return ESP_OK;
}

size_t corep4x_audio_opus_encoder_pcm_bytes(corep4x_audio_opus_encoder_handle_t e) { return e ? e->pcm_bytes : 0; }
size_t corep4x_audio_opus_encoder_packet_bytes(corep4x_audio_opus_encoder_handle_t e) { return e ? e->packet_bytes : 0; }

esp_err_t corep4x_audio_opus_encoder_reset(corep4x_audio_opus_encoder_handle_t e)
{
    if (!e || !e->vendor) return ESP_ERR_INVALID_ARG;
    memset(e->input, 0, e->pcm_bytes);
    memset(e->scratch, 0, e->packet_bytes);
    esp_audio_err_t err = esp_opus_enc_reset(e->vendor);
    e->poisoned = err != ESP_AUDIO_ERR_OK;
    return vendor_error(err);
}

esp_err_t corep4x_audio_opus_encoder_encode(corep4x_audio_opus_encoder_handle_t e,
                                          const int16_t *pcm, size_t pcm_bytes,
                                          uint8_t *packet, size_t capacity,
                                          corep4x_audio_frame_result_t *result)
{
    if (result) memset(result, 0, sizeof(*result));
    if (capacity > COREP4X_AUDIO_MAX_PACKET_BYTES) return ESP_ERR_INVALID_SIZE;
    if (packet) memset(packet, 0, capacity);
    if (!e || !pcm || !packet || !result) return ESP_ERR_INVALID_ARG;
    if (buffers_overlap(pcm, pcm_bytes, packet, capacity)) return ESP_ERR_INVALID_ARG;
    if (e->poisoned) return ESP_ERR_INVALID_STATE;
    if (pcm_bytes != e->pcm_bytes || capacity < e->packet_bytes) return ESP_ERR_INVALID_SIZE;
    memcpy(e->input, pcm, pcm_bytes);
    memset(e->scratch, 0, e->packet_bytes);
    esp_audio_enc_in_frame_t in = {.buffer = e->input, .len = (uint32_t)pcm_bytes};
    esp_audio_enc_out_frame_t out = {.buffer = e->scratch, .len = (uint32_t)e->packet_bytes};
    esp_audio_err_t err = esp_opus_enc_process(e->vendor, &in, &out);
    uint32_t samples = 0;
    if (err != ESP_AUDIO_ERR_OK || !out.encoded_bytes || out.encoded_bytes > e->packet_bytes ||
        (e->scratch[0] & 4U) ||
        !opus_packet_samples(e->scratch, out.encoded_bytes, e->config.sample_rate, &samples) || samples * 2U != pcm_bytes) {
        corep4x_audio_opus_encoder_reset(e);
        return err == ESP_AUDIO_ERR_OK ? ESP_ERR_INVALID_RESPONSE : vendor_error(err);
    }
    memcpy(packet, e->scratch, out.encoded_bytes);
    memset(e->input, 0, e->pcm_bytes);
    memset(e->scratch, 0, e->packet_bytes);
    *result = (corep4x_audio_frame_result_t){.input_consumed = pcm_bytes, .output_bytes = out.encoded_bytes,
        .samples_per_channel = samples, .sample_rate = e->config.sample_rate, .channels = 1};
    return ESP_OK;
}

void corep4x_audio_opus_encoder_close(corep4x_audio_opus_encoder_handle_t *handle)
{
    if (!handle || !*handle) return;
    struct corep4x_audio_opus_encoder *e = *handle;
    *handle = NULL;
    if (e->vendor) esp_opus_enc_close(e->vendor);
    if (e->scratch) { memset(e->scratch, 0, e->packet_bytes); free(e->scratch); }
    if (e->input) { memset(e->input, 0, e->pcm_bytes); free(e->input); }
    memset(e, 0, sizeof(*e));
    free(e);
}
