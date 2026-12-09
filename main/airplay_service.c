#include "airplay_service.h"
#include "app_session.h"
#include <stdatomic.h>
#include "airplay_software_provider.h"
#include "airplay_identity_port.h"
#include "airplay_rtsp_server.h"
#include "airplay_audio.h"
#include "audio_output.h"
#include "video_output.h"
#include "hid_output.h"
#include "ncm_host.h"
#include "app_ui.h"
#include "nvs_flash.h"
#include "entropy_source.h"
#include "auth_port.h"
#ifdef TAB5_SOFTWARE_AUTH
#include "auth_software_provider.h"
#endif
#include "esp_log.h"
#include "sd_log.h"
#include "net_port.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#if CONFIG_COREP4X_WIRELESS_CARPLAY
#include "corep4x_wireless.h"
#endif
static airplay_rtsp_server_t *server;
static atomic_uint_fast32_t owner;
static atomic_bool wireless_owner;
static SemaphoreHandle_t lifecycle;
static StaticSemaphore_t lifecycle_storage;
static portMUX_TYPE lifecycle_init=portMUX_INITIALIZER_UNLOCKED;
static void lock_lifecycle(void) {
    portENTER_CRITICAL(&lifecycle_init);
    if(!lifecycle) lifecycle=xSemaphoreCreateMutexStatic(&lifecycle_storage);
    portEXIT_CRITICAL(&lifecycle_init);
    xSemaphoreTake(lifecycle,portMAX_DELAY);
}
static esp_err_t start_service(uint32_t generation,bool wireless)
{
    if(!generation) return ESP_ERR_INVALID_ARG;
    if(server) return owner==generation?ESP_OK:ESP_ERR_INVALID_STATE;
    if(!wireless) {
        char address[64];
        if(!ncm_host_ipv6(address,sizeof(address))) return ESP_ERR_INVALID_STATE;
        if(net_port_select_network(NET_PORT_NETWORK_NCM,NULL)!=ESP_OK) return ESP_ERR_INVALID_STATE;
    } else if(net_port_selected_network()!=NET_PORT_NETWORK_WIFI_AP) return ESP_ERR_INVALID_STATE;
    /* No erase fallback: preserve existing Lockdown and receiver identities. */
    tab5_entropy_acquire();
    esp_err_t err=nvs_flash_init();
    /* Wireless bypasses Lockdown, which initializes the wired provider. Prepare
     * and validate the same provider before any wireless listener/discovery.
     * An installed hardware provider takes precedence over software fallback. */
    if(err==ESP_OK && wireless && !auth_port_is_configured()) {
#ifdef TAB5_SOFTWARE_AUTH
        err=auth_software_provider_init();
#else
        err=ESP_ERR_NOT_SUPPORTED;
#endif
    }
    if(err==ESP_OK && wireless && !auth_port_is_configured()) err=ESP_ERR_INVALID_STATE;
    if(err==ESP_OK && wireless) ESP_LOGI("AIRPLAY","Wireless authentication provider ready; stack_free=%u",
        (unsigned)uxTaskGetStackHighWaterMark(NULL));
#if CONFIG_COREP4X_WIRELESS_CARPLAY
    if(err==ESP_OK && wireless) err=airplay_audio_prepare_wireless();
    if(err==ESP_OK) err=airplay_software_provider_set_wireless_audio(wireless);
#endif
    if(err==ESP_OK) err=airplay_software_provider_init();
    airplay_identity_config_t identity;
    if(err==ESP_OK) err=airplay_identity_port_get_config(&identity);
    if(err==ESP_OK) err=airplay_rtsp_server_start(&identity.rtsp_server,&server);
    if(err!=ESP_OK) { tab5_entropy_release(); ESP_LOGE("AIRPLAY","Service start failed: %s",esp_err_to_name(err));return err; }
    owner=generation; wireless_owner=wireless;
    if(!wireless) tab5_ui_status(CP_SESSION,CP_ERR_NONE);
    return ESP_OK;
}
esp_err_t tab5_airplay_start(uint64_t generation)
{
    if(generation>UINT32_MAX) return ESP_ERR_INVALID_ARG;
    lock_lifecycle(); esp_err_t rc=start_service((uint32_t)generation,false); xSemaphoreGive(lifecycle); return rc;
}
esp_err_t tab5_airplay_set_bluetooth_address(const uint8_t address[6])
{
    lock_lifecycle();
    esp_err_t rc=server?ESP_ERR_INVALID_STATE:airplay_software_provider_set_bluetooth_address(address);
    xSemaphoreGive(lifecycle); return rc;
}
esp_err_t tab5_airplay_start_wireless(uint32_t generation)
{
    lock_lifecycle(); esp_err_t rc=start_service(generation,true); xSemaphoreGive(lifecycle); return rc;
}
static void stop_service(void)
{
    if(server) { tab5_log_event("airplay_stop"); airplay_rtsp_server_stop(server); server=NULL; tab5_entropy_release(); }
    airplay_audio_stop(0); tab5_audio_stop_all(); tab5_video_stop(); tab5_hid_reset(); owner=0;
}
uint16_t tab5_airplay_port(void) { return server?airplay_rtsp_server_get_port(server):0; }

void tab5_airplay_stop(void) { lock_lifecycle(); stop_service(); xSemaphoreGive(lifecycle); }
void tab5_airplay_stop_owned(uint32_t generation) {
    lock_lifecycle(); if(atomic_load(&owner)==generation) stop_service(); xSemaphoreGive(lifecycle);
}
void tab5_airplay_media_ready(void) {
    uint32_t epoch=atomic_load(&owner);
#if CONFIG_COREP4X_WIRELESS_CARPLAY
    if(epoch && wireless_owner) { corep4x_wireless_media_ready(); return; }
#endif
    if(epoch) tab5_session_post(epoch,CP_MEDIA_OK);
}
