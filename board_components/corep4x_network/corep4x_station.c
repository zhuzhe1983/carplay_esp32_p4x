// SPDX-License-Identifier: GPL-3.0-or-later
#include <stdio.h>
#include <string.h>
#include "corep4x_network.h"
#include "corep4x_station.h"
#include "network_settings.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "mdns.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#define MAX_ATTEMPTS 4u
static const char *TAG = "STACKCHAN_STA";
typedef struct { char ssid[33], password[65]; } credentials;
typedef enum { JOB_CONFIGURE, JOB_FORGET, JOB_RETRY } job_kind;
typedef struct { job_kind kind; credentials config; } station_job;
static QueueHandle_t jobs;
static portMUX_TYPE status_lock = portMUX_INITIALIZER_UNLOCKED;
static corep4x_network_status state;
static bool reserved;
static esp_netif_t *station, *hotspot;

void corep4x_network_get_status(corep4x_network_status *out)
{
    if (!out) return;
    portENTER_CRITICAL(&status_lock); *out = state; portEXIT_CRITICAL(&status_lock);
}
void corep4x_network_reserve_radio(bool reserve)
{
    __atomic_store_n(&reserved, reserve, __ATOMIC_RELEASE);
}
static esp_err_t queue_job(const station_job *job)
{
    if (!jobs || !corep4x_network_ready()) return ESP_ERR_INVALID_STATE;
    return xQueueSend(jobs, job, 0) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
}
esp_err_t corep4x_network_configure(const char *ssid, const char *password)
{
    if (!sc_wifi_credentials_valid(ssid, password)) return ESP_ERR_INVALID_ARG;
    station_job job = {.kind = JOB_CONFIGURE};
    memcpy(job.config.ssid, ssid, strlen(ssid));
    memcpy(job.config.password, password, strlen(password));
    return queue_job(&job);
}
esp_err_t corep4x_network_forget(void)
{
    const station_job job = {.kind = JOB_FORGET}; return queue_job(&job);
}
esp_err_t corep4x_network_retry(void)
{
    const station_job job = {.kind = JOB_RETRY}; return queue_job(&job);
}
static esp_err_t load_credentials(credentials *out)
{
    memset(out, 0, sizeof(*out));
    nvs_handle_t n;
    esp_err_t e = nvs_open("stackchan_wifi", NVS_READONLY, &n);
    if (e != ESP_OK) return e;
    size_t size = sizeof(*out);
    e = nvs_get_blob(n, "station", out, &size); nvs_close(n);
    if (e == ESP_OK && (size != sizeof(*out) || out->ssid[32] || out->password[64] ||
        !sc_wifi_credentials_valid(out->ssid, out->password))) e = ESP_ERR_INVALID_ARG;
    if (e != ESP_OK) memset(out, 0, sizeof(*out));
    return e;
}
static esp_err_t save_credentials(const credentials *config)
{
    nvs_handle_t n;
    esp_err_t e = nvs_open("stackchan_wifi", NVS_READWRITE, &n);
    if (e != ESP_OK) return e;
    /* A single blob keeps SSID and password together across a power failure. */
    if (config) e = nvs_set_blob(n, "station", config, sizeof(*config));
    else { e = nvs_erase_key(n, "station"); if (e == ESP_ERR_NVS_NOT_FOUND) e = ESP_OK; }
    if (e == ESP_OK) e = nvs_commit(n);
    nvs_close(n); return e;
}
static esp_err_t apply_credentials(const credentials *config)
{
    wifi_config_t wifi = {0};
    memcpy(wifi.sta.ssid, config->ssid, strlen(config->ssid));
    memcpy(wifi.sta.password, config->password, strlen(config->password));
    wifi.sta.scan_method = WIFI_FAST_SCAN;
    wifi.sta.threshold.authmode = config->password[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    wifi.sta.pmf_cfg.capable = true;
    return esp_wifi_set_config(WIFI_IF_STA, &wifi);
}
static void network_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *event = data;
        portENTER_CRITICAL(&status_lock);
        state.connected = state.connecting = false; state.station_ip[0] = 0;
        state.disconnect_reason = event->reason;
        portEXIT_CRITICAL(&status_lock);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *event = data;
        if (event->esp_netif != station) return;
        esp_netif_ip_info_t ap = {0};
        const bool overlap = esp_netif_get_ip_info(hotspot, &ap) == ESP_OK &&
            sc_wifi_subnets_overlap(event->ip_info.ip.addr, event->ip_info.netmask.addr, ap.ip.addr, ap.netmask.addr);
        char ip[16]; snprintf(ip, sizeof(ip), IPSTR, IP2STR(&event->ip_info.ip));
        portENTER_CRITICAL(&status_lock);
        state.connected = !overlap; state.connecting = false; state.subnet_conflict = overlap;
        state.error = overlap ? ESP_ERR_INVALID_STATE : ESP_OK;
        state.attempts = 0;
        state.disconnect_reason = 0;
        memcpy(state.station_ip, ip, sizeof(ip));
        portEXIT_CRITICAL(&status_lock);
        ESP_LOGI(TAG, "DHCP IP=%s subnet_conflict=%d", ip, overlap);
        uint8_t mac[6] = {0};
        if (esp_netif_get_mac(station, mac) == ESP_OK)
            ESP_LOGI(TAG, "STA MAC=%02x:%02x:%02x:%02x:%02x:%02x", mac[0],mac[1],mac[2],mac[3],mac[4],mac[5]);
    }
}
static void set_config_state(const credentials *config, esp_err_t error)
{
    portENTER_CRITICAL(&status_lock);
    state.configured = config && config->ssid[0];
    state.connected = state.connecting = state.subnet_conflict = false;
    state.station_ip[0] = 0; state.attempts = 0; state.error = error; state.disconnect_reason = 0;
    memset(state.station_ssid, 0, sizeof(state.station_ssid));
    if (config) memcpy(state.station_ssid, config->ssid, sizeof(state.station_ssid));
    portEXIT_CRITICAL(&status_lock);
}
static void station_worker(void *arg)
{
    (void)arg;
    credentials config = {0};
    esp_err_t e = load_credentials(&config);
    if (e == ESP_ERR_NVS_NOT_FOUND) e = ESP_OK;
    if (e == ESP_OK && config.ssid[0]) e = apply_credentials(&config);
    set_config_state(&config, e);
    int64_t next_try = esp_timer_get_time() + 1000000, connecting_at = 0;
    bool was_reserved = false, conflict_handled = false;
    for (;;) {
        station_job job;
        if (xQueueReceive(jobs, &job, pdMS_TO_TICKS(500)) == pdTRUE) {
            e = ESP_OK;
            if (job.kind == JOB_CONFIGURE) e = save_credentials(&job.config);
            else if (job.kind == JOB_FORGET) e = save_credentials(NULL);
            if (e == ESP_OK) {
                (void)esp_wifi_disconnect();
                if (job.kind == JOB_CONFIGURE) config = job.config;
                else if (job.kind == JOB_FORGET) memset(&config, 0, sizeof(config));
                if (config.ssid[0]) e = apply_credentials(&config);
                else { wifi_config_t blank = {0}; e = esp_wifi_set_config(WIFI_IF_STA, &blank); }
                set_config_state(&config, e);
                conflict_handled = false; next_try = esp_timer_get_time() + 1000000;
            } else {
                portENTER_CRITICAL(&status_lock); state.error = e; portEXIT_CRITICAL(&status_lock);
            }
            memset(&job, 0, sizeof(job));
        }
        const bool pause = __atomic_load_n(&reserved, __ATOMIC_ACQUIRE);
        if (pause != was_reserved) {
            if (pause) (void)esp_wifi_disconnect();
            else { set_config_state(&config, ESP_OK); next_try = esp_timer_get_time() + 1000000; }
            portENTER_CRITICAL(&status_lock); state.paused = pause; portEXIT_CRITICAL(&status_lock);
            was_reserved = pause;
        }
        corep4x_network_status s; corep4x_network_get_status(&s);
        if (pause || !s.configured) continue;
        if (s.subnet_conflict) {
            if (!conflict_handled) { (void)esp_wifi_disconnect(); conflict_handled = true; }
            continue;
        }
        if (s.error) continue;
        const int64_t now = esp_timer_get_time();
        if (s.connected) { next_try = now + 3000000; continue; }
        if (s.connecting) {
            if (now - connecting_at > 20000000) {
                (void)esp_wifi_disconnect();
                portENTER_CRITICAL(&status_lock); state.connecting = false; portEXIT_CRITICAL(&status_lock);
                next_try = now + 5000000;
            }
            continue;
        }
        if (s.attempts >= MAX_ATTEMPTS || now < next_try) continue;
        portENTER_CRITICAL(&status_lock); ++state.attempts; state.connecting = true; portEXIT_CRITICAL(&status_lock);
        connecting_at = now; next_try = now + 5000000;
        e = esp_wifi_connect();
        if (e != ESP_OK) {
            portENTER_CRITICAL(&status_lock); state.connecting = false; state.error = e; portEXIT_CRITICAL(&status_lock);
        }
        ESP_LOGI(TAG, "STA connection attempt=%u result=%s", s.attempts + 1, esp_err_to_name(e));
    }
}
esp_err_t corep4x_station_start(esp_netif_t **out_ap, const char *ssid, const char *password)
{
    esp_err_t e = esp_netif_init();
    if (e != ESP_OK) return e;
    e = esp_event_loop_create_default();
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) return e;
    hotspot = esp_netif_create_default_wifi_ap(); station = esp_netif_create_default_wifi_sta();
    if (!hotspot || !station) return ESP_ERR_NO_MEM;
    *out_ap = hotspot;
    (void)esp_netif_set_hostname(station, "stackchan");
    (void)esp_netif_set_hostname(hotspot, "stackchan");
    jobs = xQueueCreate(1, sizeof(station_job));
    if (!jobs) return ESP_ERR_NO_MEM;
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    e = esp_wifi_init(&init);
    if (e == ESP_OK) e = esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, network_event, NULL);
    if (e == ESP_OK) e = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, network_event, NULL);
    wifi_config_t ap = {0};
    memcpy(ap.ap.ssid, ssid, strlen(ssid));
    snprintf((char *)ap.ap.password, sizeof(ap.ap.password), "%s", password);
    ap.ap.ssid_len = strlen(ssid); ap.ap.channel = 6; ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
    ap.ap.max_connection = 4; ap.ap.pmf_cfg.capable = true;
    if (e == ESP_OK) e = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (e == ESP_OK) e = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (e == ESP_OK) e = esp_wifi_set_config(WIFI_IF_AP, &ap);
    if (e == ESP_OK) e = esp_wifi_start();
    if (e != ESP_OK) return e;
    /* Local HTTP/mDNS and future CarPlay need prompt delivery, including when
     * no phone is joined to our AP. Do not defer traffic to modem-sleep beacons. */
    const esp_err_t ps = esp_wifi_set_ps(WIFI_PS_NONE);
    if (ps != ESP_OK) ESP_LOGW(TAG, "Wi-Fi power-save disable: %s", esp_err_to_name(ps));
    /* Only the default AP/STA interfaces are registered. Do not advertise HTTP
     * or change the existing CarPlay identity on the USB NCM interface. */
    e = mdns_init();
    if (e == ESP_OK) e = mdns_hostname_set("stackchan");
    if (e == ESP_OK) e = mdns_instance_name_set("StackChan CoreP4X");
    mdns_txt_item_t txt[] = {{"path", "/"}};
    if (e == ESP_OK) e = mdns_service_add(NULL, "_http", "_tcp", 80, txt, 1);
    portENTER_CRITICAL(&status_lock); state.mdns_ready = e == ESP_OK; portEXIT_CRITICAL(&status_lock);
    ESP_LOGI(TAG, "mDNS stackchan.local HTTP80: %s", esp_err_to_name(e));
    if (xTaskCreate(station_worker, "stackchan_sta", 4096, NULL, 5, NULL) != pdPASS) return ESP_ERR_NO_MEM;
    return ESP_OK;
}
