/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AIRPLAY_COMPRESSED_KEY_BYTES 32U
#define AIRPLAY_COMPRESSED_MAX_WIRE_BYTES 4096U
#define AIRPLAY_COMPRESSED_HEADER_BYTES 12U
#define AIRPLAY_COMPRESSED_OVERHEAD_BYTES 36U
#define AIRPLAY_COMPRESSED_REPLAY_WINDOW 64U

typedef struct airplay_compressed_receiver airplay_compressed_receiver_t;

typedef enum {
    AIRPLAY_COMPRESSED_OK = 0,
    AIRPLAY_COMPRESSED_INVALID_ARGUMENT,
    AIRPLAY_COMPRESSED_NO_MEMORY,
    AIRPLAY_COMPRESSED_FORMAT_ERROR,
    AIRPLAY_COMPRESSED_AUTH_ERROR,
    AIRPLAY_COMPRESSED_REPLAY,
    AIRPLAY_COMPRESSED_TOO_OLD,
    AIRPLAY_COMPRESSED_CRYPTO_ERROR,
} airplay_compressed_result_t;

typedef struct {
    /* Sequence and payload_type are clear RTP fields outside the protocol's
     * AAD. Do not use them as authenticated identity or replay evidence. */
    uint16_t sequence;
    uint8_t payload_type; /* RTP wire[1] low seven bits; independent of SETUP type. */
    uint8_t marker;       /* RTP wire[1] high bit, normalized to 0 or 1. */
    uint32_t timestamp;   /* Authenticated RTP sample timestamp, network u32. */
    uint32_t ssrc;        /* Authenticated RTP SSRC, network u32. */
    uint64_t nonce;       /* Explicit little-endian wire nonce suffix. */
    const uint8_t *payload;
    size_t payload_size;
} airplay_compressed_packet_t;

/* For authenticated AirPlay UDP audio types 100/101/102. The session owner
 * validates codec/format and supplies its verified, stream-specific 32-byte
 * receive key. This module does not derive keys or decide AAC/Opus formats.
 *
 * One receiver belongs to one key epoch and sender. Serialize all calls.
 * Keep it for repeated active SETUP; never reset it or recreate it with the
 * same key to restart a connection. The owner must enforce fresh key epochs
 * across teardown/reconnect (including any externally retained key ledger).
 * Destroy releases key material. No task, socket or callback is created. */
airplay_compressed_result_t airplay_compressed_receiver_create(
    const uint8_t key[AIRPLAY_COMPRESSED_KEY_BYTES],
    airplay_compressed_receiver_t **out_receiver);

/* Opens one complete UDP datagram in place:
 * [fixed RTP 12][ciphertext N][Poly1305 tag 16][nonce suffix 8].
 * The AEAD nonce is zero4 || suffix8; AAD is exactly wire[4..12).
 * RTP byte 0 must be 0x80 (no CSRC, extension or padding). N must be nonzero.
 *
 * Success returns the exact raw compressed payload at wire+12. AAC is one raw
 * access unit: no ADTS or RFC3640 AU headers are added or stripped. The caller
 * must keep wire alive through synchronous decoding. Its header/tag/nonce
 * remain unchanged. There is no PCM sample/alignment assumption.
 *
 * A local replay policy accepts each authenticated nonce once, with at most
 * 63 packets of reordering behind the highest nonce. Nonce rollover is not
 * allowed. Only successful authentication commits the replay window. This is
 * a bounded local policy, not a claim that the peer requires in-order RTP.
 *
 * On every error *out is cleared. Once decryption has been attempted, an
 * authentication/replay failure also wipes the payload region. Format errors
 * leave ciphertext untouched. A bad datagram does not poison the receiver. */
airplay_compressed_result_t airplay_compressed_packet_open(
    airplay_compressed_receiver_t *receiver, uint8_t *wire, size_t wire_size,
    airplay_compressed_packet_t *out);

void airplay_compressed_receiver_destroy(airplay_compressed_receiver_t *receiver);

#ifdef __cplusplus
}
#endif
