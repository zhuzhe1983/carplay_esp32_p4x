// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_netif.h"
#include "esp_wifi_types.h"
#include "lwip/sockets.h"
#ifdef __cplusplus
extern "C" {
#endif
esp_err_t corep4x_network_start(void);
const char *corep4x_network_ssid(void);
const char *corep4x_network_password(void);
const char *corep4x_network_url(void);
bool corep4x_network_ready(void);
typedef struct {
    bool configured, connected, connecting, paused, mdns_ready, subnet_conflict;
    char station_ssid[33], station_ip[16];
    unsigned attempts;
    int error, disconnect_reason;
} corep4x_network_status;
void corep4x_network_get_status(corep4x_network_status *out);
/* Queued changes; success means accepted, not a completed Wi-Fi connection. */
esp_err_t corep4x_network_configure(const char *ssid, const char *password);
esp_err_t corep4x_network_forget(void);
esp_err_t corep4x_network_retry(void);
/* Future wireless CarPlay must reserve the shared radio before its AP session.
 * While reserved, keep the AP and suspend STA connection/scanning/retries. */
void corep4x_network_reserve_radio(bool reserve);
typedef struct {
    /* This snapshot contains a credential. Do not log or publish it. */
    char ssid[33], password[65];
    uint8_t ssid_length, bssid[6], channel;
    wifi_auth_mode_t authmode;
    esp_netif_ip_info_t ipv4;
    esp_ip6_addr_t ipv6_linklocal;
    bool ready, ipv6_ready;
    esp_netif_t *netif;
} corep4x_network_ap_info;
/* Reads the applied AP configuration, MAC, current channel and addresses.
 * Call after ready; an error clears credentials and leaves ready false. */
esp_err_t corep4x_network_get_ap_info(corep4x_network_ap_info *out);

typedef struct { const char *key, *value; } corep4x_network_bonjour_txt;
/* Call only after the receiver is listening on actual_port. TXT must be the
 * identity/configuration used by /info and iAP2, including deviceid, features,
 * flags, model, srcvers, protovers, pi and pk. Copies all metadata. Preserves
 * stackchan.local and the HTTP service; never advertises _carplay-ctrl. Caller
 * serializes register/unregister with its media session lifecycle. */
esp_err_t corep4x_network_register_airplay(const char *instance_name,
    uint16_t actual_port, const corep4x_network_bonjour_txt *txt, size_t txt_count);
esp_err_t corep4x_network_unregister_airplay(void);

typedef struct {
    char instance_name[64], hostname[64];
    struct sockaddr_storage address;
    socklen_t address_length;
    esp_netif_t *netif;
} corep4x_network_carplay_control;
typedef void (*corep4x_network_carplay_control_cb)(
    const corep4x_network_carplay_control *service, void *context);
/* Synchronous bounded query (1..10000ms, 1..8 services); callback once per
 * resolved native IPv4/IPv6 address on our AP, with actual SRV port. Callback
 * data is borrowed for the call. Invoke from an application task, not mDNS. */
esp_err_t corep4x_network_query_carplay_control(uint32_t timeout_ms,
    size_t max_results, corep4x_network_carplay_control_cb callback, void *context);
/* Current ESP-Hosted transport lacks set_vendor_ie RPC. Explicit capability
 * result; does not claim that Apple/Interworking IEs were installed. */
esp_err_t corep4x_network_enable_apple_vendor_ie(void);
/* Explicit read-only console probe: AP address/clients and local HTTP replies. */
void corep4x_network_log_diagnostics(void);
#ifdef __cplusplus
}
#endif
