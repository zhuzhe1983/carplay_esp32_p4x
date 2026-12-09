/* SPDX-License-Identifier: GPL-3.0-or-later
 * Based on LIVI by Lasse Heitgres (https://github.com/f-io/LIVI).
 * Bounded C adaptation; see ../NOTICE.md for pinned protocol sources. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AIRPLAY_IAP2_RECORD_MAX_BYTES 0x4000U
#define AIRPLAY_IAP2_PACKAGE_HEADER_BYTES 32U
#define AIRPLAY_IAP2_PACKAGE_MAX_BYTES 65536U
#define AIRPLAY_IAP2_WRITE_MAX_BYTES (AIRPLAY_IAP2_PACKAGE_MAX_BYTES - 32U)
#define AIRPLAY_IAP2_SERVICE_UUID "E9459FD0-BCAD-4C45-820F-1E72447EF2F2"

typedef struct airplay_iap2_codec airplay_iap2_codec_t;
typedef enum {
    AIRPLAY_IAP2_CODEC_OK = 0,
    AIRPLAY_IAP2_CODEC_INVALID_ARGUMENT,
    AIRPLAY_IAP2_CODEC_NO_MEMORY,
    AIRPLAY_IAP2_CODEC_LENGTH_ERROR,
    AIRPLAY_IAP2_CODEC_AUTH_ERROR,
    AIRPLAY_IAP2_CODEC_IO_ERROR,
    AIRPLAY_IAP2_CODEC_TRUNCATED,
    AIRPLAY_IAP2_CODEC_FAILED,
} airplay_iap2_codec_result_t;

/* Callbacks are synchronous; data views expire on return. false permanently
 * fails this crypto epoch. Caller serializes all codec operations. */
typedef bool (*airplay_iap2_bytes_cb_t)(const uint8_t *, size_t, void *);
airplay_iap2_codec_result_t airplay_iap2_codec_create(
    const uint8_t read_key[32], const uint8_t write_key[32],
    airplay_iap2_bytes_cb_t on_iap, airplay_iap2_bytes_cb_t send_record,
    void *context, airplay_iap2_codec_t **out);
/* Accepts arbitrary TCP fragmentation/coalescing; only authenticated complete
 * comm packages reach on_iap. A sync package receives rply/type0/empty ACK. */
airplay_iap2_codec_result_t airplay_iap2_codec_feed(
    airplay_iap2_codec_t *, const uint8_t *, size_t);
/* LIVI duplex profile: asyn/cmnd, token0. Not the PlayPort event command route. */
airplay_iap2_codec_result_t airplay_iap2_codec_write(
    airplay_iap2_codec_t *, const uint8_t *, size_t);
/* Check EOF for truncated authenticated record or partial package. */
airplay_iap2_codec_result_t airplay_iap2_codec_finish(airplay_iap2_codec_t *);
void airplay_iap2_codec_destroy(airplay_iap2_codec_t *);

#ifdef __cplusplus
}
#endif
