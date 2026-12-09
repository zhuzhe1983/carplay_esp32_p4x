// SPDX-License-Identifier: GPL-3.0-or-later
#include "network_settings.h"
#include <string.h>
bool sc_wifi_credentials_valid(const char *ssid, const char *password)
{
    if (!ssid || !password) return false;
    const size_t n = strlen(ssid), p = strlen(password);
    if (!n || n > 32 || (p && p < 8) || p > 64) return false;
    for (size_t i = 0; i < n; ++i)
        if ((unsigned char)ssid[i] < 32 || (unsigned char)ssid[i] == 127) return false;
    for (size_t i = 0; i < p; ++i) {
        const unsigned char c = password[i];
        if (c < 32 || c > 126) return false;
        if (p == 64 && !((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
    }
    return true;
}
bool sc_wifi_subnets_overlap(uint32_t first, uint32_t first_mask,
                             uint32_t second, uint32_t second_mask)
{
    return ((first ^ second) & first_mask & second_mask) == 0;
}
