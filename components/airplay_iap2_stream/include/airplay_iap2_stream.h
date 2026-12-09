/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "airplay_rtsp_pairing.h"
#include "airplay_iap2_codec.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef void (*airplay_iap2_stream_exit_cb_t)(void *context);
/* Initialize once on the session owner before starting reader/writer tasks. */
esp_err_t airplay_iap2_stream_init(void);
/* No discovery/advertisement is performed. The owner supplies counted text
 * from SETUP `seed` (integer -> unsigned decimal, or exact string bytes).
 * This is distinct from optional streamConnectionID and response streamID.
 * The RTSP owner validates clientTypeUUID and rejects missing/unsupported seed.
 * An explicitly supplied empty string is valid; seed must be non-NULL.
 * The pairing wrapper bounds seed at 128 bytes and rejects embedded NUL.
 * Pairing must already be verified; the caller may destroy it after start.
 * Repeating start with identical derived keys on the active instance returns
 * its current port, preserving nonce counters, queues and original callback.
 * A different key or terminated instance requires owner stop first.
 * Exactly one TCP connection is accepted per start. Used key epochs cannot be
 * restarted; reconnect needs fresh Pair-Verify keys or a fresh seed.
 * Stores up to 64 consumed key fingerprints per boot; exhausted storage fails
 * closed. Keys and plaintext are wiped at worker exit/stop.
 * on_exit runs without locks on the internal worker for unexpected termination.
 * It may call stop (request only in this context), but must not call start or
 * block waiting for session teardown. A later owner stop reaps the worker. */
esp_err_t airplay_iap2_stream_start(const airplay_rtsp_pairing_t *pairing,
    const char *seed, size_t seed_len, airplay_iap2_stream_exit_cb_t on_exit,
    void *context, uint16_t *out_port);
/* Owner stop joins the worker and quiesces all callbacks before returning.
 * When called by the worker's exit callback, requests stop without joining;
 * the owner must call stop afterward to reclaim the stopped instance. */
void airplay_iap2_stream_stop(void);
uint32_t airplay_iap2_stream_generation(void);
/* Alive includes the listening phase; connected indicates the single peer. */
bool airplay_iap2_stream_alive(uint32_t generation);
bool airplay_iap2_stream_connected(uint32_t generation);
/* read: >0 bytes, 0 timeout, -1 closed/stale/invalid. Complete authenticated comm
 * package bodies form one byte stream; a read can split/coalesce these bodies.
 * write: true means the whole byte sequence entered the bounded TX queue, not
 * that the peer acknowledged it. Blocks at most timeout_ms for queue space;
 * no partial enqueue. len <= AIRPLAY_IAP2_WRITE_MAX_BYTES. TX uses generic LIVI
 * cmnd; actual iAP uplink is integrated through event iAPSendMessage instead. */
int airplay_iap2_stream_read(uint32_t generation, uint8_t *data,
                            size_t capacity, uint32_t timeout_ms);
bool airplay_iap2_stream_write(uint32_t generation, const uint8_t *data,
                              size_t len, uint32_t timeout_ms);
uint16_t airplay_iap2_stream_get_port(void);
#ifdef __cplusplus
}
#endif
