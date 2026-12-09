// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/usb_bt_hci.h"
#include "usb/usb_host.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    CP_USB_BT_ABSENT, CP_USB_BT_PROBING, CP_USB_BT_CHECKED,
    CP_USB_BT_FAILED, CP_USB_BT_DISCONNECTED
} cp_usb_bt_state;
typedef struct {
    cp_usb_bt_state state;
    uint16_t vid, pid, opcode;
    unsigned address;
    int error;
    uint8_t hci_error;
    cp_bt_controller controller;
} cp_usb_bt_status;

/* Owner: usb_probe_task, including transfer callbacks. Never open/close the
 * probe client's device here, or reset VBUS shared with a wired phone. */
void usb_bt_host_attach(usb_host_client_handle_t client, usb_device_handle_t device,
                        unsigned address, const usb_device_desc_t *desc,
                        const usb_config_desc_t *config);
void usb_bt_host_poll(void);
/* False until every submitted DMA transfer has returned its callback. */
bool usb_bt_host_release(unsigned address);
/* Snapshot may be read by the console from another task. */
void usb_bt_host_status(cp_usb_bt_status *out);
const char *usb_bt_host_state_name(cp_usb_bt_state state);

#ifdef __cplusplus
}
#endif
