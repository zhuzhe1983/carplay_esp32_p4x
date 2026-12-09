// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdbool.h>
#include <stdint.h>
/* SSID and password lengths are UTF-8 byte counts, as required by Wi-Fi. */
bool sc_wifi_credentials_valid(const char *ssid, const char *password);
/* All addresses/masks must use the same byte order. */
bool sc_wifi_subnets_overlap(uint32_t first, uint32_t first_mask,
                             uint32_t second, uint32_t second_mask);
