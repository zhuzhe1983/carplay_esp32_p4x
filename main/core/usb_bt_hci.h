// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* USB HCI legacy transport, without the UART/H4 packet-type byte. */
typedef struct {
    uint8_t interface, event_in, acl_in, acl_out;
    uint16_t event_mps, acl_in_mps, acl_out_mps;
} cp_bt_descriptor;
bool cp_bt_discover(const uint8_t *config, size_t length, cp_bt_descriptor *out);

typedef struct {
    uint8_t hci_version, lmp_version, address[6], features[8];
    uint16_t hci_revision, manufacturer, lmp_subversion, acl_size, acl_count;
    bool classic, ssp;
} cp_bt_controller;
typedef struct {
    cp_bt_controller controller;
    unsigned step;
    uint16_t opcode;
    uint8_t credits, hci_error;
    bool waiting, failed, ready;
} cp_bt_preflight;
void cp_bt_preflight_init(cp_bt_preflight *probe);
bool cp_bt_preflight_command(cp_bt_preflight *probe, uint8_t command[3]);
/* False means a malformed response to our command, not an unrelated event. */
bool cp_bt_preflight_event(cp_bt_preflight *probe, const uint8_t *event, size_t length);
