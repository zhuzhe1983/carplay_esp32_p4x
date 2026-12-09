// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "usb_bt_transport.h"
#include "core/usb_bt_packets.h"
#include "usb/usb_host.h"
#include <stddef.h>
typedef struct { uint32_t epoch; uint16_t size; uint8_t data[CP_BT_H4_MAX]; } cp_bt_tx_packet;
/* Only usb_probe_task calls these. No callbacks into Bluedroid here. */
void usb_bt_transport_set_ready(usb_host_client_handle_t client, bool ready);
bool usb_bt_transport_active(void);
bool usb_bt_transport_tx_take(cp_bt_tx_packet *packet);
void usb_bt_transport_tx_returned(void);
bool usb_bt_transport_tx_current(const cp_bt_tx_packet *packet);
bool usb_bt_transport_rx_room(void);
bool usb_bt_transport_rx(uint8_t type, const uint8_t *data, size_t size);
