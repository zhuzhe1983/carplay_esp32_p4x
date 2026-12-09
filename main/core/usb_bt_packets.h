// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#define CP_BT_H4_MAX 4101
/* A USB endpoint has a fixed HCI type; H4 itself is not sent on USB. */
typedef struct { uint8_t bytes[CP_BT_H4_MAX]; size_t used, wanted; uint8_t type; } cp_bt_packet_stream;
typedef bool (*cp_bt_packet_emit)(void *, const uint8_t *, size_t);
void cp_bt_packet_stream_init(cp_bt_packet_stream *, uint8_t type);
bool cp_bt_packet_stream_feed(cp_bt_packet_stream *, const uint8_t *, size_t, cp_bt_packet_emit, void *);
bool cp_bt_h4_valid_tx(const uint8_t *, size_t);
