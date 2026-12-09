/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include "esp_err.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Active values stay fixed for the running phone session. Saved choices apply
 * after a receiver restart, alongside the matching video/HID capability set. */
unsigned corep4x_display_scale_index(void);
unsigned corep4x_display_pending_scale_index(void);
unsigned corep4x_display_pending_profile_index(void);
esp_err_t corep4x_display_save(unsigned profile_index, unsigned scale_index);
#ifdef __cplusplus
}
#endif
