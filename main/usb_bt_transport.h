// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

/* Complete H4 packets. USB framing remains private to the USB owner.
 * Callbacks run on an adapter RX worker, never an ISR or the USB event owner.
 * receive() may consume synchronously; packet storage is borrowed until return.
 * stop() quiesces callbacks before returning. */
typedef struct {
    int (*receive)(void *context, const uint8_t *packet, uint16_t size);
    void (*send_available)(void *context);
    void (*disconnected)(void *context);
} cp_usb_bt_transport_callbacks;

/* Start only after successful preflight. The adapter copies these callbacks.
 * Called by one lifecycle manager, not the USB owner. */
esp_err_t usb_bt_host_transport_start(const cp_usb_bt_transport_callbacks *callbacks, void *context);
void usb_bt_host_transport_stop(void);
bool usb_bt_host_transport_can_send(void);
/* Copies the complete packet before return; false never accepts partial data. */
bool usb_bt_host_transport_send(const uint8_t *packet, uint16_t size);
