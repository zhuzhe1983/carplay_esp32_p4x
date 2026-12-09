// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "esp_netif.h"
esp_err_t corep4x_station_start(esp_netif_t **ap, const char *ssid, const char *password);
