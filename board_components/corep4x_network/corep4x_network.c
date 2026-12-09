// SPDX-License-Identifier: GPL-3.0-or-later
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "corep4x_network.h"
#include "corep4x_station.h"
#include "corep4x_stackchan.h"
#include "cJSON.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "lwip/sockets.h"
#include "mdns.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
static const char *TAG = "STACKCHAN_WIFI";
/* User-selected AP credentials, shared by Body HTTP and future CarPlay Wi-Fi. */
static const char ssid[]="Carplay-Core-P4X", password[]="12345678";
static bool started, ready;
static httpd_handle_t server, legacy_server;
static esp_netif_t *ap_netif;
static bool airplay_registered;
static char airplay_instance[64];
extern const uint8_t controls_start[] asm("_binary_corep4x_controls_html_start");
extern const uint8_t controls_end[] asm("_binary_corep4x_controls_html_end");
#define SHORTCUT_ASSET(name) \
    extern const uint8_t name##_start[] asm("_binary_stackchan_" #name "_shortcut_start"); \
    extern const uint8_t name##_end[] asm("_binary_stackchan_" #name "_shortcut_end")
SHORTCUT_ASSET(idle);
SHORTCUT_ASSET(dance);
SHORTCUT_ASSET(night);
SHORTCUT_ASSET(alert);
SHORTCUT_ASSET(stop);
typedef struct { const char *path, *filename; const uint8_t *start, *end; } shortcut_asset;
static const shortcut_asset shortcuts[]={
    {"/shortcuts/stackchan_idle.shortcut","stackchan_idle.shortcut",idle_start,idle_end},
    {"/shortcuts/stackchan_dance.shortcut","stackchan_dance.shortcut",dance_start,dance_end},
    {"/shortcuts/stackchan_night.shortcut","stackchan_night.shortcut",night_start,night_end},
    {"/shortcuts/stackchan_alert.shortcut","stackchan_alert.shortcut",alert_start,alert_end},
    {"/shortcuts/stackchan_stop.shortcut","stackchan_stop.shortcut",stop_start,stop_end},
};
const char *corep4x_network_ssid(void) { return ssid; }
const char *corep4x_network_password(void) { return password; }
const char *corep4x_network_url(void) { return "http://stackchan.local"; }
bool corep4x_network_ready(void) { return __atomic_load_n(&ready, __ATOMIC_ACQUIRE); }

esp_err_t corep4x_network_get_ap_info(corep4x_network_ap_info *out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    if (!corep4x_network_ready()) return ESP_ERR_INVALID_STATE;
    esp_netif_t *netif = ap_netif;
    if (!netif || !esp_netif_is_netif_up(netif)) return ESP_ERR_INVALID_STATE;
    wifi_config_t config = {0};
    wifi_second_chan_t secondary;
    esp_err_t e = esp_wifi_get_config(WIFI_IF_AP, &config);
    if (e == ESP_OK) e = esp_wifi_get_mac(WIFI_IF_AP, out->bssid);
    /* APSTA can follow the connected station channel; do not return the
     * startup config's channel when the radio has actually moved. */
    if (e == ESP_OK) e = esp_wifi_get_channel(&out->channel, &secondary);
    if (e == ESP_OK) e = esp_netif_get_ip_info(netif, &out->ipv4);
    const size_t ssid_length = config.ap.ssid_len ? config.ap.ssid_len :
        strnlen((const char *)config.ap.ssid, sizeof(config.ap.ssid));
    if (e == ESP_OK && (!ssid_length || ssid_length > 32 || !out->channel ||
                       !out->ipv4.ip.addr)) e = ESP_ERR_INVALID_STATE;
    if (e == ESP_OK) {
        memcpy(out->ssid, config.ap.ssid, ssid_length);
        out->ssid_length = (uint8_t)ssid_length;
        memcpy(out->password, config.ap.password, sizeof(config.ap.password));
        out->authmode = config.ap.authmode;
        out->netif = netif;
        out->ipv6_ready = esp_netif_get_ip6_linklocal(netif, &out->ipv6_linklocal) == ESP_OK &&
            (out->ipv6_linklocal.addr[0] | out->ipv6_linklocal.addr[1] |
             out->ipv6_linklocal.addr[2] | out->ipv6_linklocal.addr[3]);
        out->ready = true;
    } else memset(out, 0, sizeof(*out));
    memset(&config, 0, sizeof(config));
    return e;
}

static bool bonjour_txt_valid(const corep4x_network_bonjour_txt *txt, size_t count)
{
    static const char *const required[] = {
        "deviceid", "features", "flags", "model", "srcvers", "protovers", "pi", "pk"
    };
    if (!txt || count < sizeof(required) / sizeof(*required) || count > 16) return false;
    unsigned found = 0;
    size_t total = 0;
    for (size_t i = 0; i < count; ++i) {
        if (!txt[i].key || !txt[i].value) return false;
        const size_t key_length = strnlen(txt[i].key, 256);
        const size_t value_length = strnlen(txt[i].value, 256);
        if (!key_length || key_length + 1 + value_length > 255) return false;
        for (size_t c = 0; c < key_length; ++c)
            if ((unsigned char)txt[i].key[c] < 0x21 ||
                (unsigned char)txt[i].key[c] > 0x7e || txt[i].key[c] == '=') return false;
        total += key_length + value_length + 2;
        if (total > 1024) return false;
        for (size_t j = 0; j < i; ++j)
            if (strcasecmp(txt[i].key, txt[j].key) == 0) return false;
        for (size_t j = 0; j < sizeof(required) / sizeof(*required); ++j)
            if (strcmp(txt[i].key, required[j]) == 0) {
                if (!value_length) return false;
                found |= 1u << j;
            }
    }
    return found == (1u << (sizeof(required) / sizeof(*required))) - 1;
}

esp_err_t corep4x_network_register_airplay(const char *instance_name,
    uint16_t actual_port, const corep4x_network_bonjour_txt *txt, size_t txt_count)
{
    if (!instance_name || !instance_name[0] || strnlen(instance_name, 64) > 63 ||
        !actual_port || !bonjour_txt_valid(txt, txt_count)) return ESP_ERR_INVALID_ARG;
    corep4x_network_status status;
    corep4x_network_get_status(&status);
    if (!corep4x_network_ready() || !status.mdns_ready || airplay_registered ||
        mdns_service_exists("_airplay", "_tcp", NULL))
        return ESP_ERR_INVALID_STATE;
    mdns_txt_item_t items[16];
    for (size_t i = 0; i < txt_count; ++i)
        items[i] = (mdns_txt_item_t){.key = txt[i].key, .value = txt[i].value};
    /* mdns_service_add copies instance/TXT. Keep the existing hostname and
     * _http service; only this receiver service belongs to the media owner. */
    const esp_err_t e = mdns_service_add(instance_name, "_airplay", "_tcp",
                                        actual_port, items, txt_count);
    if (e == ESP_OK) {
        memcpy(airplay_instance, instance_name, strlen(instance_name) + 1);
        airplay_registered = true;
    }
    return e;
}

esp_err_t corep4x_network_unregister_airplay(void)
{
    if (!airplay_registered) return ESP_OK;
    const esp_err_t e = mdns_service_remove_for_host(airplay_instance, "_airplay", "_tcp", NULL);
    if (e == ESP_OK || e == ESP_ERR_NOT_FOUND) {
        airplay_registered = false;
        airplay_instance[0] = 0;
    }
    return e;
}

esp_err_t corep4x_network_query_carplay_control(uint32_t timeout_ms,
    size_t max_results, corep4x_network_carplay_control_cb callback, void *context)
{
    if (!callback || !timeout_ms || timeout_ms > 10000 ||
        !max_results || max_results > 8) return ESP_ERR_INVALID_ARG;
    corep4x_network_status status;
    corep4x_network_get_status(&status);
    if (!corep4x_network_ready() || !status.mdns_ready) return ESP_ERR_INVALID_STATE;
    esp_netif_t *netif = ap_netif;
    const int index = netif ? esp_netif_get_netif_impl_index(netif) : 0;
    if (index <= 0) return ESP_ERR_INVALID_STATE;
    mdns_result_t *results = NULL;
    const esp_err_t e = mdns_query_ptr("_carplay-ctrl", "_tcp", timeout_ms,
                                      max_results, &results);
    if (e == ESP_OK) for (const mdns_result_t *r = results; r; r = r->next) {
        if (r->esp_netif != netif || !r->port || !r->instance_name || !r->hostname ||
            strlen(r->instance_name) > 63 || strlen(r->hostname) > 63) continue;
        for (const mdns_ip_addr_t *ip = r->addr; ip; ip = ip->next) {
            corep4x_network_carplay_control service = {.netif = netif};
            memcpy(service.instance_name, r->instance_name, strlen(r->instance_name) + 1);
            memcpy(service.hostname, r->hostname, strlen(r->hostname) + 1);
            if (ip->addr.type == ESP_IPADDR_TYPE_V4) {
                if (!ip->addr.u_addr.ip4.addr) continue;
                struct sockaddr_in *v4 = (struct sockaddr_in *)&service.address;
                v4->sin_family = AF_INET;
                v4->sin_port = htons(r->port);
                v4->sin_addr.s_addr = ip->addr.u_addr.ip4.addr;
                service.address_length = sizeof(*v4);
            } else if (ip->addr.type == ESP_IPADDR_TYPE_V6) {
                const esp_ip6_addr_t *address = &ip->addr.u_addr.ip6;
                if (!(address->addr[0] | address->addr[1] | address->addr[2] | address->addr[3])) continue;
                struct sockaddr_in6 *v6 = (struct sockaddr_in6 *)&service.address;
                v6->sin6_family = AF_INET6;
                v6->sin6_port = htons(r->port);
                memcpy(&v6->sin6_addr, address->addr, sizeof(v6->sin6_addr));
                if (IN6_IS_ADDR_LINKLOCAL(&v6->sin6_addr)) v6->sin6_scope_id = (uint32_t)index;
                service.address_length = sizeof(*v6);
            } else continue;
            callback(&service, context);
        }
    }
    mdns_query_results_free(results);
    return e;
}

esp_err_t corep4x_network_enable_apple_vendor_ie(void)
{
    /* LIVI 6f08c8c82634d3ec661b164df91d191c984267bf/ap_config.rs
     * documents 2.4 GHz dd0800a0400000020022. The pinned ESP-Hosted API
     * has no vendor IE RPC implementation. Do not claim this IE (or the
     * independently required Interworking IE) was installed by setting SSID.
     * Do not reuse Wi-Fi IE bytes as Bluetooth EIR manufacturer data. */
    return ESP_ERR_NOT_SUPPORTED;
}
static esp_err_t status_get(httpd_req_t *req)
{
    stackchan_status s; stackchan_get_status(&s);
    char json[256];
    snprintf(json, sizeof(json), "{\"mode\":\"%s\",\"body\":%s,\"servos\":%s,\"touch\":%s,\"yaw\":%d,\"pitch\":%d,\"yaw_limit\":%d,\"error\":%d}",
        sc_mode_name(s.mode), s.body ? "true" : "false", s.servos ? "true" : "false", s.touch ? "true" : "false", s.yaw, s.pitch, s.limits.yaw_limit, s.last_error);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, json);
}
static esp_err_t mode_post(httpd_req_t *req)
{
    if (req->content_len == 0 || req->content_len >= 96) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Expected JSON: {\"mode\":\"idle\"}");
    char body[96]; int used = 0;
    while (used < req->content_len) {
        const int n = httpd_req_recv(req, body + used, req->content_len - used);
        if (n <= 0) return httpd_resp_send_err(req, HTTPD_408_REQ_TIMEOUT, "Incomplete body");
        used += n;
    }
    body[used] = 0;
    const char *end = NULL;
    cJSON *json = cJSON_ParseWithLengthOpts(body, used + 1, &end, true);
    cJSON *value = json ? cJSON_GetObjectItemCaseSensitive(json, "mode") : NULL;
    sc_mode mode;
    bool valid = cJSON_IsObject(json) && cJSON_GetArraySize(json) == 1 && cJSON_IsString(value) && sc_mode_parse(value->valuestring, &mode);
    cJSON_Delete(json);
    if (!valid) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "mode: stop, idle, dance, night or alert");
    const esp_err_t e = stackchan_set_mode(mode);
    if (e != ESP_OK) { httpd_resp_set_status(req, "503 Service Unavailable"); return httpd_resp_sendstr(req, "StackChan hardware unavailable; check device status"); }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_status(req, "202 Accepted");
    char response[64]; snprintf(response, sizeof(response), "{\"accepted\":\"%s\"}", sc_mode_name(mode));
    return httpd_resp_sendstr(req, response);
}
static esp_err_t controls_get(httpd_req_t *req)
{
    ESP_LOGI(TAG,"GET control page");
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req,"Cache-Control","no-store");
    return httpd_resp_send(req,(const char *)controls_start,controls_end-controls_start);
}
static esp_err_t network_get(httpd_req_t *req)
{
    corep4x_network_status s; corep4x_network_get_status(&s);
    cJSON *json = cJSON_CreateObject();
    if (!json) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Out of memory");
    cJSON_AddStringToObject(json, "hostname", "stackchan.local");
    cJSON_AddStringToObject(json, "ap_ssid", ssid);
    cJSON_AddStringToObject(json, "ap_ip", "192.168.4.1");
    cJSON_AddStringToObject(json, "station_ssid", s.station_ssid);
    cJSON_AddStringToObject(json, "station_ip", s.connected ? s.station_ip : "");
    cJSON_AddBoolToObject(json, "configured", s.configured);
    cJSON_AddBoolToObject(json, "connected", s.connected);
    cJSON_AddBoolToObject(json, "connecting", s.connecting);
    cJSON_AddBoolToObject(json, "paused", s.paused);
    cJSON_AddBoolToObject(json, "mdns_ready", s.mdns_ready);
    cJSON_AddBoolToObject(json, "subnet_conflict", s.subnet_conflict);
    cJSON_AddNumberToObject(json, "attempts", s.attempts);
    cJSON_AddNumberToObject(json, "error", s.error);
    cJSON_AddNumberToObject(json, "disconnect_reason", s.disconnect_reason);
    char *body = cJSON_PrintUnformatted(json); cJSON_Delete(json);
    if (!body) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Out of memory");
    httpd_resp_set_type(req, "application/json"); httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    const esp_err_t e = httpd_resp_sendstr(req, body); cJSON_free(body); return e;
}
static esp_err_t network_post(httpd_req_t *req)
{
    if (!req->content_len || req->content_len >= 768)
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid Wi-Fi request");
    char body[768]; int used = 0;
    while (used < req->content_len) {
        const int n = httpd_req_recv(req, body + used, req->content_len - used);
        if (n <= 0) return httpd_resp_send_err(req, HTTPD_408_REQ_TIMEOUT, "Incomplete body");
        used += n;
    }
    body[used] = 0;
    cJSON *json = cJSON_ParseWithLengthOpts(body, used + 1, NULL, true);
    const cJSON *name = cJSON_GetObjectItemCaseSensitive(json, "ssid"),
                *secret = cJSON_GetObjectItemCaseSensitive(json, "password"),
                *forget = cJSON_GetObjectItemCaseSensitive(json, "forget"),
                *retry = cJSON_GetObjectItemCaseSensitive(json, "retry");
    esp_err_t e = ESP_ERR_INVALID_ARG;
    if (cJSON_IsObject(json)) {
        const int count = cJSON_GetArraySize(json);
        if (count == 2 && cJSON_IsString(name) && cJSON_IsString(secret))
            e = corep4x_network_configure(name->valuestring, secret->valuestring);
        else if (count == 1 && cJSON_IsTrue(forget)) e = corep4x_network_forget();
        else if (count == 1 && cJSON_IsTrue(retry)) e = corep4x_network_retry();
    }
    cJSON_Delete(json); memset(body, 0, sizeof(body));
    if (e == ESP_ERR_INVALID_ARG) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "SSID: 1-32 bytes; password: empty, 8-63 ASCII characters or 64 hex digits");
    if (e != ESP_OK) { httpd_resp_set_status(req, "503 Service Unavailable"); return httpd_resp_sendstr(req, "Wi-Fi busy; retry shortly"); }
    httpd_resp_set_status(req, "202 Accepted"); httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"accepted\":true}");
}
static esp_err_t shortcut_get(httpd_req_t *req)
{
    const shortcut_asset *asset=req->user_ctx;
    ESP_LOGI(TAG,"GET signed shortcut %s",asset->filename);
    char disposition[96];
    snprintf(disposition,sizeof(disposition),"attachment; filename=\"%s\"",asset->filename);
    httpd_resp_set_type(req,"application/x-apple-shortcut");
    httpd_resp_set_hdr(req,"Content-Disposition",disposition);
    httpd_resp_set_hdr(req,"Cache-Control","no-store");
    return httpd_resp_send(req,(const char *)asset->start,asset->end-asset->start);
}
static esp_err_t start_http(unsigned port,unsigned control_port,unsigned sockets,httpd_handle_t *handle)
{
    httpd_config_t http=HTTPD_DEFAULT_CONFIG();
    http.server_port=port; http.ctrl_port=control_port; http.stack_size=6144;
    http.max_uri_handlers=10; http.max_open_sockets=sockets; http.lru_purge_enable=true;
    esp_err_t e=httpd_start(handle,&http);
    const httpd_uri_t routes[]={
        {.uri="/",.method=HTTP_GET,.handler=controls_get},
        {.uri="/api/stackchan/status",.method=HTTP_GET,.handler=status_get},
        {.uri="/api/stackchan/mode",.method=HTTP_POST,.handler=mode_post},
        {.uri="/api/network/status",.method=HTTP_GET,.handler=network_get},
        {.uri="/api/network/config",.method=HTTP_POST,.handler=network_post},
    };
    for (unsigned i=0;e==ESP_OK && i<sizeof(routes)/sizeof(*routes);++i)
        e=httpd_register_uri_handler(*handle,&routes[i]);
    for (unsigned i=0;e==ESP_OK && i<sizeof(shortcuts)/sizeof(*shortcuts);++i) {
        const httpd_uri_t route={.uri=shortcuts[i].path,.method=HTTP_GET,
            .handler=shortcut_get,.user_ctx=(void *)&shortcuts[i]};
        e=httpd_register_uri_handler(*handle,&route);
    }
    if (e!=ESP_OK && *handle) { httpd_stop(*handle); *handle=NULL; }
    ESP_LOGI(TAG,"HTTP port=%u start=%s",port,esp_err_to_name(e));
    return e;
}
static int probe_http(unsigned port)
{
    const int fd=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    if (fd<0) return -1;
    const struct timeval timeout={.tv_sec=1};
    setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout));
    setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&timeout,sizeof(timeout));
    const struct sockaddr_in address={.sin_family=AF_INET,.sin_port=htons(port),.sin_addr.s_addr=htonl(INADDR_LOOPBACK)};
    int result=-1;
    if (connect(fd,(const struct sockaddr *)&address,sizeof(address))==0) {
        static const char request[]="GET /api/stackchan/status HTTP/1.1\r\nHost: 192.168.4.1\r\nConnection: close\r\n\r\n";
        if (send(fd,request,sizeof(request)-1,0)==sizeof(request)-1) {
            char buffer[512],header[96]={0}; size_t used=0; int n;
            while ((n=recv(fd,buffer,sizeof(buffer),0))>0) {
                const size_t copy=(size_t)n<sizeof(header)-1-used?(size_t)n:sizeof(header)-1-used;
                memcpy(header+used,buffer,copy); used+=copy;
            }
            if (sscanf(header,"HTTP/%*s %d",&result)!=1) result=-1;
        }
    }
    close(fd);
    return result;
}
void corep4x_network_log_diagnostics(void)
{
    esp_netif_ip_info_t ip={0};
    const esp_err_t net=ap_netif?esp_netif_get_ip_info(ap_netif,&ip):ESP_ERR_INVALID_STATE;
    wifi_sta_list_t stations={0};
    const esp_err_t peers=corep4x_network_ready()?esp_wifi_ap_get_sta_list(&stations):ESP_ERR_INVALID_STATE;
    const int primary=probe_http(80),legacy=probe_http(8080);
    ESP_LOGI(TAG,"NET ready=%d ip=" IPSTR " ip_error=%s clients=%d clients_error=%s HTTP80=%d HTTP8080=%d",
        corep4x_network_ready(),IP2STR(&ip.ip),esp_err_to_name(net),peers==ESP_OK?stations.num:-1,
        esp_err_to_name(peers),primary,legacy);
    corep4x_network_status s; corep4x_network_get_status(&s);
    ESP_LOGI(TAG,"STA configured=%d connected=%d connecting=%d ip=%s attempts=%u error=%d reason=%d paused=%d mdns=%d conflict=%d",
        s.configured,s.connected,s.connecting,s.station_ip,s.attempts,s.error,s.disconnect_reason,s.paused,s.mdns_ready,s.subnet_conflict);
}
static void network_worker(void *arg)
{
    (void)arg;
    esp_err_t e = corep4x_station_start(&ap_netif, ssid, password);
    if (e != ESP_OK) { ESP_LOGE(TAG, "C6 AP failed: %s; check AddOn slave firmware", esp_err_to_name(e)); vTaskDelete(NULL); return; }
    const esp_err_t ipv6 = esp_netif_create_ip6_linklocal(ap_netif);
    if (ipv6 != ESP_OK) ESP_LOGW(TAG, "AP IPv6 link-local unavailable: %s", esp_err_to_name(ipv6));
    e=start_http(80,32768,4,&server);
    if (e==ESP_OK) {
        const esp_err_t legacy=start_http(8080,32769,2,&legacy_server);
        if (legacy!=ESP_OK) ESP_LOGW(TAG,"Legacy port 8080 unavailable: %s",esp_err_to_name(legacy));
    }
    if (e == ESP_OK) { __atomic_store_n(&ready, true, __ATOMIC_RELEASE); ESP_LOGI(TAG, "AP %s; controls %s (local Wi-Fi only, not wireless CarPlay)", ssid, corep4x_network_url()); }
    else ESP_LOGE(TAG, "HTTP server failed: %s", esp_err_to_name(e));
    vTaskDelete(NULL);
}
esp_err_t corep4x_network_start(void)
{
    if (started) return ESP_OK;
    if (xTaskCreate(network_worker, "stackchan_wifi", 6144, NULL, 3, NULL) != pdPASS) return ESP_ERR_NO_MEM;
    started = true; return ESP_OK;
}
