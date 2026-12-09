// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    COREP4X_BT_ABSENT,
    COREP4X_BT_STARTING,
    COREP4X_BT_HOST_READY,
    COREP4X_BT_ENABLING_SERVICE,
    COREP4X_BT_LISTENING,
    COREP4X_BT_PAIRING,
    COREP4X_BT_CONNECTED,
    COREP4X_BT_STOPPING,
    COREP4X_BT_FAILED,
    COREP4X_BT_SUSPENDED,
} corep4x_bt_state;

typedef struct {
    corep4x_bt_state state;
    bool host_ready;
    bool service_enabled;  /* Explicit readiness gate supplied by the wireless owner. */
    bool service_ready;
    bool connected;
    bool pairing_pending;
    uint32_t pairing_number;
    uint32_t generation;   /* RFCOMM stream epoch; changes on open/invalidation. */
    unsigned bonds;
    uint8_t peer_addr[6];
    esp_err_t error;
} corep4x_bt_status;

/* NVS must already be initialized. Starts one manager task; services default OFF.
 * Build only for CoreP4X + host-only Classic Bluedroid. No internal controller API. */
esp_err_t corep4x_bt_init(void);
void corep4x_bt_set_service_enabled(bool enabled);
/* Wi-Fi owns the 2.4 GHz session: disable services and fully release the host's
 * working memory. Clearing suspension resumes an invisible host; the owner
 * explicitly enables discovery again after its network prerequisites. */
void corep4x_bt_set_radio_suspended(bool suspended);
void corep4x_bt_get_status(corep4x_bt_status *out);
const char *corep4x_bt_state_name(corep4x_bt_state state);
/* Submit the visible numeric-comparison decision. False means no current request
 * or queue space. Neither initialization nor the GAP callback autoaccepts SSP. */
bool corep4x_bt_confirm(bool accept);
/* One reader. Returns bytes, 0 on timeout, -1 if this stream is not connected.
 * Frames may be split/combined; callers must fence their own session by generation. */
int corep4x_bt_read(uint8_t *data, size_t capacity, uint32_t timeout_ms);
/* Atomically queues one complete write, maximum 2048 bytes, with a private copy.
 * False accepts no bytes. Accepted writes remain subject to disconnect/error. */
bool corep4x_bt_write(const uint8_t *data, size_t size);
uint32_t corep4x_bt_generation(void);
/* Invalidates queued stream data immediately and requests normal RFCOMM close. */
void corep4x_bt_disconnect(void);

#ifdef __cplusplus
}
#endif
