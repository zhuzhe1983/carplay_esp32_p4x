// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    bool listening, bluetooth_authenticated, credentials_sent, start_sent;
    bool tunnel_connected,tunnel_authenticated,media_active;
    uint32_t generation;
    esp_err_t error;
} corep4x_wireless_status;
esp_err_t corep4x_wireless_init(void);
void corep4x_wireless_get_status(corep4x_wireless_status *out);
void corep4x_wireless_media_ready(void);
#ifdef __cplusplus
}
#endif
