// SPDX-License-Identifier: GPL-3.0-or-later
#include "net_port.h"
#include <string.h>
#include "freertos/FreeRTOS.h"
extern esp_netif_t *carplay_netif_handle(void);
static portMUX_TYPE selection_lock = portMUX_INITIALIZER_UNLOCKED;
static net_port_network_t selected_network = NET_PORT_NETWORK_NCM;
static esp_netif_t *selected_ap;
static uint32_t generation = 1;

static esp_netif_t *selected_netif(net_port_network_t *network)
{
    portENTER_CRITICAL(&selection_lock);
    const net_port_network_t selected = selected_network;
    esp_netif_t *netif = selected_ap;
    portEXIT_CRITICAL(&selection_lock);
    if (network) *network = selected;
    return selected == NET_PORT_NETWORK_NCM ? carplay_netif_handle() : netif;
}

esp_err_t net_port_select_network(net_port_network_t network, esp_netif_t *wifi_ap)
{
    if ((network != NET_PORT_NETWORK_NCM && network != NET_PORT_NETWORK_WIFI_AP) ||
        (network == NET_PORT_NETWORK_NCM && wifi_ap) ||
        (network == NET_PORT_NETWORK_WIFI_AP && !wifi_ap)) return ESP_ERR_INVALID_ARG;
    if (wifi_ap && !esp_netif_is_netif_up(wifi_ap)) return ESP_ERR_INVALID_STATE;
    portENTER_CRITICAL(&selection_lock);
    if (network != selected_network || wifi_ap != selected_ap) {
        selected_network = network;
        selected_ap = wifi_ap;
        if (++generation == 0) ++generation;
    }
    portEXIT_CRITICAL(&selection_lock);
    return ESP_OK;
}

net_port_network_t net_port_selected_network(void)
{
    portENTER_CRITICAL(&selection_lock);
    const net_port_network_t network = selected_network;
    portEXIT_CRITICAL(&selection_lock);
    return network;
}

uint32_t net_port_network_generation(void)
{
    portENTER_CRITICAL(&selection_lock);
    const uint32_t value = generation;
    portEXIT_CRITICAL(&selection_lock);
    return value;
}

esp_netif_t *net_port_get_ap_netif(void) { return selected_netif(NULL); }

bool net_port_local_address_native(struct sockaddr_storage *address,
    socklen_t *address_length, int family, uint16_t port)
{
    if (address) memset(address, 0, sizeof(*address));
    if (address_length) *address_length = 0;
    if (!address || !address_length) return false;
    net_port_network_t network;
    esp_netif_t *netif = selected_netif(&network);
    if (!netif) return false;
    if (family == AF_UNSPEC)
        family = network == NET_PORT_NETWORK_NCM ? AF_INET6 : AF_INET;
    if (family == AF_INET) {
        esp_netif_ip_info_t ip = {0};
        if (esp_netif_get_ip_info(netif, &ip) != ESP_OK || !ip.ip.addr) return false;
        struct sockaddr_in *v4 = (struct sockaddr_in *)address;
        v4->sin_family = AF_INET;
        v4->sin_port = htons(port);
        v4->sin_addr.s_addr = ip.ip.addr;
        *address_length = sizeof(*v4);
    } else if (family == AF_INET6) {
        esp_ip6_addr_t ip = {0};
        const int index = esp_netif_get_netif_impl_index(netif);
        if (index <= 0 || esp_netif_get_ip6_linklocal(netif, &ip) != ESP_OK ||
            !(ip.addr[0] | ip.addr[1] | ip.addr[2] | ip.addr[3])) return false;
        struct sockaddr_in6 *v6 = (struct sockaddr_in6 *)address;
        v6->sin6_family = AF_INET6;
        v6->sin6_port = htons(port);
        v6->sin6_scope_id = (uint32_t)index;
        memcpy(&v6->sin6_addr, ip.addr, sizeof(v6->sin6_addr));
        *address_length = sizeof(*v6);
    } else return false;
    return true;
}

bool net_port_local_address(struct sockaddr_in6 *address, uint16_t port)
{
    if (!address) return false;
    memset(address, 0, sizeof(*address));
    struct sockaddr_storage native;
    socklen_t length;
    if (!net_port_local_address_native(&native, &length, AF_INET6, port)) return false;
    memcpy(address, &native, sizeof(*address));
    return true;
}
