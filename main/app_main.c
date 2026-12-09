#include <stdint.h>
#include "bsp/board.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "nvs_flash.h"
#include "usb_probe.h"
#include "power_status.h"
#include "app_session.h"
#include "ncm_host.h"
#include "app_ui.h"
#include "video_output.h"
#include "audio_output.h"
#include "media_routes.h"
#include "hid_output.h"
#include "airplay_control_port.h"
#include "sd_log.h"
#if CONFIG_SILA_BOARD_DIAGNOSTICS
#include "board_diagnostics.h"
#endif
#if CONFIG_BOARD_M5STACK_COREP4X
#include "corep4x_stackchan.h"
void stackchan_console_start(void);
#endif
#if COREP4X_C6_NETWORK
#include "corep4x_network.h"
#endif
#if CONFIG_COREP4X_WIRELESS_CARPLAY
#include "corep4x_bt.h"
#include "corep4x_wireless.h"
#endif
static const char *TAG = "APP";

void app_main(void)
{
    /* Sila preserves the original NVS; CoreP4X uses its own partition layout. */
    esp_err_t storage=nvs_flash_init();
    if(storage==ESP_ERR_NVS_NO_FREE_PAGES || storage==ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        storage=nvs_flash_init();
    }
    ESP_ERROR_CHECK(storage);
#if CONFIG_BOARD_M5STACK_COREP4X
    /* Finish shared-bus creation before the SD log worker can request it. */
    ESP_ERROR_CHECK(bsp_i2c_init());
#endif
    tab5_log_init();
    ESP_LOGI(TAG, "CarPlay / %s v%s | IDF %s", BSP_BOARD_NAME, esp_app_get_description()->version, esp_get_idf_version());
    ESP_ERROR_CHECK(bsp_i2c_init());
    ESP_ERROR_CHECK(tab5_power_init());
#if CONFIG_BOARD_M5STACK_COREP4X
    const esp_err_t body = stackchan_init();
    if (body != ESP_OK) ESP_LOGW(TAG, "StackChan optional body: %s", esp_err_to_name(body));
#endif
    ESP_ERROR_CHECK(tab5_audio_init());
    ESP_ERROR_CHECK(tab5_audio_routes_init());
    ESP_ERROR_CHECK(tab5_ui_init());
    ESP_ERROR_CHECK(tab5_video_init());
#if CONFIG_SILA_BOARD_DIAGNOSTICS
    ESP_ERROR_CHECK(sila_board_diagnostics());
#endif
    ESP_ERROR_CHECK(airplay_control_port_init());
    ESP_ERROR_CHECK(tab5_media_routes_init());
    ESP_ERROR_CHECK(tab5_hid_init());
    ESP_ERROR_CHECK(tab5_session_init());
    ESP_ERROR_CHECK(ncm_host_init());
#if COREP4X_C6_NETWORK
    const esp_err_t wifi = corep4x_network_start();
    if (wifi != ESP_OK) ESP_LOGW(TAG, "C6 control network: %s", esp_err_to_name(wifi));
#endif
    ESP_ERROR_CHECK(tab5_usb_start());
#if CONFIG_COREP4X_WIRELESS_CARPLAY
    ESP_ERROR_CHECK(corep4x_bt_init());
    ESP_ERROR_CHECK(corep4x_wireless_init());
#endif
#if CONFIG_BOARD_M5STACK_COREP4X
    stackchan_console_start();
#endif
    if (xTaskCreate(usb_probe_task, "usb_probe", 6144, NULL, 8, NULL) != pdPASS) abort();
    for (unsigned tick = 1;; tick++) {
        if (tick % 6 == 0) tab5_power_log();
        ESP_LOGI(TAG, "heap_internal=%u psram=%u min_heap=%u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), (unsigned)esp_get_minimum_free_heap_size());
        vTaskDelay(pdMS_TO_TICKS(10000));
    }
}
