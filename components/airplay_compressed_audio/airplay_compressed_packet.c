/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Interoperable wire layout follows PlayPort AudioStream.kt at
 * 9a0882dd0ffe48e467b59d58b12d81391df55ade and LIVI stream.rs at
 * 6f08c8c82634d3ec661b164df91d191c984267bf. See README.md for attribution.
 * Based on LIVI by Lasse Heitgres (https://github.com/f-io/LIVI).
 */
#include "airplay_compressed_packet.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "mbedtls/chachapoly.h"
#include "mbedtls/platform_util.h"

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

struct airplay_compressed_receiver {
    mbedtls_chachapoly_context cipher;
    uint64_t highest_nonce;
    uint64_t seen;
    bool nonce_valid;
};

static uint32_t u32be(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24U) | ((uint32_t)p[1] << 16U) |
           ((uint32_t)p[2] << 8U) | (uint32_t)p[3];
}

static uint64_t u64le(const uint8_t *p)
{
    uint64_t value = 0;
    for (unsigned i = 0; i < 8U; ++i) value |= (uint64_t)p[i] << (i * 8U);
    return value;
}

airplay_compressed_result_t airplay_compressed_receiver_create(
    const uint8_t key[AIRPLAY_COMPRESSED_KEY_BYTES],
    airplay_compressed_receiver_t **out_receiver)
{
    if (out_receiver == NULL) return AIRPLAY_COMPRESSED_INVALID_ARGUMENT;
    *out_receiver = NULL;
    if (key == NULL) return AIRPLAY_COMPRESSED_INVALID_ARGUMENT;
#ifdef ESP_PLATFORM
    /* Small cipher/key state must not compete with long audio/video PSRAM
     * queues or be allocated from RTC memory. Payload storage is caller-owned. */
    airplay_compressed_receiver_t *receiver = heap_caps_calloc(
        1U, sizeof(*receiver), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
#else
    airplay_compressed_receiver_t *receiver = calloc(1U, sizeof(*receiver));
#endif
    if (receiver == NULL) return AIRPLAY_COMPRESSED_NO_MEMORY;
    mbedtls_chachapoly_init(&receiver->cipher);
    if (mbedtls_chachapoly_setkey(&receiver->cipher, key) != 0) {
        airplay_compressed_receiver_destroy(receiver);
        return AIRPLAY_COMPRESSED_CRYPTO_ERROR;
    }
    *out_receiver = receiver;
    return AIRPLAY_COMPRESSED_OK;
}

/* Authentication precedes this decision, so untrusted packet counters cannot
 * advance the window and lock out legitimate packets. Differences do not wrap:
 * nonce reuse after UINT64_MAX is explicitly rejected as an old epoch. */
static airplay_compressed_result_t commit_nonce(
    airplay_compressed_receiver_t *receiver, uint64_t nonce)
{
    if (!receiver->nonce_valid) {
        receiver->nonce_valid = true;
        receiver->highest_nonce = nonce;
        receiver->seen = UINT64_C(1);
        return AIRPLAY_COMPRESSED_OK;
    }
    if (nonce > receiver->highest_nonce) {
        uint64_t advance = nonce - receiver->highest_nonce;
        receiver->seen = advance >= AIRPLAY_COMPRESSED_REPLAY_WINDOW
            ? UINT64_C(1) : (receiver->seen << (unsigned)advance) | UINT64_C(1);
        receiver->highest_nonce = nonce;
        return AIRPLAY_COMPRESSED_OK;
    }
    uint64_t behind = receiver->highest_nonce - nonce;
    if (behind >= AIRPLAY_COMPRESSED_REPLAY_WINDOW) return AIRPLAY_COMPRESSED_TOO_OLD;
    uint64_t mask = UINT64_C(1) << (unsigned)behind;
    if ((receiver->seen & mask) != 0U) return AIRPLAY_COMPRESSED_REPLAY;
    receiver->seen |= mask;
    return AIRPLAY_COMPRESSED_OK;
}

airplay_compressed_result_t airplay_compressed_packet_open(
    airplay_compressed_receiver_t *receiver, uint8_t *wire, size_t wire_size,
    airplay_compressed_packet_t *out)
{
    if (out == NULL) return AIRPLAY_COMPRESSED_INVALID_ARGUMENT;
    memset(out, 0, sizeof(*out));
    if (receiver == NULL || wire == NULL) return AIRPLAY_COMPRESSED_INVALID_ARGUMENT;
    if (wire_size <= AIRPLAY_COMPRESSED_OVERHEAD_BYTES ||
        wire_size > AIRPLAY_COMPRESSED_MAX_WIRE_BYTES || wire[0] != 0x80U)
        return AIRPLAY_COMPRESSED_FORMAT_ERROR;

    size_t payload_size = wire_size - AIRPLAY_COMPRESSED_OVERHEAD_BYTES;
    uint8_t nonce[12] = {0};
    memcpy(nonce + 4U, wire + wire_size - 8U, 8U);
    uint64_t counter = u64le(nonce + 4U);
    int rc = mbedtls_chachapoly_auth_decrypt(
        &receiver->cipher, payload_size, nonce, wire + 4U, 8U,
        wire + wire_size - 24U, wire + AIRPLAY_COMPRESSED_HEADER_BYTES,
        wire + AIRPLAY_COMPRESSED_HEADER_BYTES);
    mbedtls_platform_zeroize(nonce, sizeof(nonce));
    if (rc != 0) {
        mbedtls_platform_zeroize(wire + AIRPLAY_COMPRESSED_HEADER_BYTES, payload_size);
        return AIRPLAY_COMPRESSED_AUTH_ERROR;
    }
    airplay_compressed_result_t result = commit_nonce(receiver, counter);
    if (result != AIRPLAY_COMPRESSED_OK) {
        mbedtls_platform_zeroize(wire + AIRPLAY_COMPRESSED_HEADER_BYTES, payload_size);
        return result;
    }
    *out = (airplay_compressed_packet_t){
        .sequence = (uint16_t)(((uint16_t)wire[2] << 8U) | wire[3]),
        .payload_type = wire[1] & 0x7fU,
        .marker = wire[1] >> 7U,
        .timestamp = u32be(wire + 4U),
        .ssrc = u32be(wire + 8U),
        .nonce = counter,
        .payload = wire + AIRPLAY_COMPRESSED_HEADER_BYTES,
        .payload_size = payload_size,
    };
    return AIRPLAY_COMPRESSED_OK;
}

void airplay_compressed_receiver_destroy(airplay_compressed_receiver_t *receiver)
{
    if (receiver == NULL) return;
    mbedtls_chachapoly_free(&receiver->cipher);
    mbedtls_platform_zeroize(receiver, sizeof(*receiver));
#ifdef ESP_PLATFORM
    heap_caps_free(receiver);
#else
    free(receiver);
#endif
}
