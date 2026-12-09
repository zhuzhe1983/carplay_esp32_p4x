/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "lwip/sockets.h"

typedef struct airplay_timing_port airplay_timing_port_t;

typedef struct {
    struct sockaddr_storage peer_address;
    socklen_t peer_address_length;
    uint16_t peer_port; /* Zero disables periodic clock requests. */
} airplay_timing_port_config_t;

/* Binds to the selected media network using the RTSP peer's native family. */
esp_err_t airplay_timing_port_start(const airplay_timing_port_config_t *config,
                                    airplay_timing_port_t **out_port);
uint16_t airplay_timing_port_get_port(const airplay_timing_port_t *port);
int airplay_timing_port_get_socket_fd(const airplay_timing_port_t *port);
void airplay_timing_port_poll(airplay_timing_port_t *port, bool socket_readable);
void airplay_timing_port_stop(airplay_timing_port_t *port);
