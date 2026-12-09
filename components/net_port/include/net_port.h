// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_netif.h"
#include "lwip/sockets.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef enum {
    NET_PORT_NETWORK_NCM = 0,
    NET_PORT_NETWORK_WIFI_AP,
} net_port_network_t;

/* One media network at a time. The session owner MUST stop/close every old
 * listener and media socket before changing this selection. Serialize selection
 * with service startup/teardown. Wi-Fi requires its live AP netif; NCM requires
 * NULL and remains the startup default. Selection never changes the IP route. */
esp_err_t net_port_select_network(net_port_network_t network, esp_netif_t *wifi_ap);
net_port_network_t net_port_selected_network(void);
/* Increments on selection changes, for detecting a stale service/session. */
uint32_t net_port_network_generation(void);
// Legacy upstream name; returns the explicitly selected media interface.
esp_netif_t *net_port_get_ap_netif(void);
/* A real IPv6 link-local address only; never encodes an IPv4 address here. */
bool net_port_local_address(struct sockaddr_in6 *address,uint16_t port);
/* family is AF_INET, AF_INET6, or AF_UNSPEC (NCM: IPv6; AP: IPv4).
 * Create socket(address->ss_family,...), bind with the returned address_length.
 * Output is cleared on failure. No wildcard or address from another netif. */
bool net_port_local_address_native(struct sockaddr_storage *address,
                                   socklen_t *address_length, int family,
                                   uint16_t port);
#ifdef __cplusplus
}
#endif
