/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include "esp_err.h"
#include <stdint.h>
#include <stdbool.h>

/* Loads or creates a persistent AirPlay accessory identity and registers the
 * Pair-Setup/Pair-Verify, /info, and Bonjour configuration provider. */
esp_err_t airplay_software_provider_init(void);

/* Supply an actually verified external controller address. The session owner
 * MUST hold its service lifecycle lock and stop all listeners/media/discovery
 * before calling; initialized /info is rebuilt only between sessions. */
esp_err_t airplay_software_provider_set_bluetooth_address(const uint8_t address[6]);

/* Stopped-session lifecycle lock required, as for the Bluetooth address setter.
 * Enable only after the real wireless audio decoder/encoder preflight passes. */
esp_err_t airplay_software_provider_set_wireless_audio(bool enabled);
