// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct {
    bool pending;
    bool ready;
    esp_err_t error;
} corep4x_bt_sdp_status;

/* Manager-only, after Bluedroid enable. The bounded builder runs on BTU and
 * bypasses v5.5.3's unsafe RAW UUID scratch array. No public esp_sdp_init needed. */
esp_err_t corep4x_bt_sdp_request(bool publish, uint8_t iap_scn, uint8_t carplay_scn);
void corep4x_bt_sdp_get_status(corep4x_bt_sdp_status *out);
/* Only after host deinit has destroyed its database and all BTU work has ended. */
void corep4x_bt_sdp_host_reset(void);
