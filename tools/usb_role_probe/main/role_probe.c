// SPDX-License-Identifier: GPL-3.0-or-later
// API 依据 ESP-IDF v5.5.3 tusb_hid 示例；只枚举 HID，永不发送按键报告。
#include <inttypes.h>
#include <stdatomic.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "tusb.h"
#include "class/hid/hid_device.h"

static const char *TAG = "USB_ROLE_PROBE";
static atomic_uint device_requests, config_requests, string_requests, report_requests;

static const uint8_t report_descriptor[] = { TUD_HID_REPORT_DESC_KEYBOARD() };
static const tusb_desc_device_t device_descriptor = {
    .bLength = sizeof(tusb_desc_device_t), .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200, .bDeviceClass = 0, .bDeviceSubClass = 0, .bDeviceProtocol = 0,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = 0x303A, .idProduct = 0x4004, .bcdDevice = 0x0100,
    .iManufacturer = 1, .iProduct = 2, .iSerialNumber = 3, .bNumConfigurations = 1,
};
static const tusb_desc_device_qualifier_t qualifier_descriptor = {
    .bLength = sizeof(tusb_desc_device_qualifier_t), .bDescriptorType = TUSB_DESC_DEVICE_QUALIFIER,
    .bcdUSB = 0x0200, .bDeviceClass = 0, .bDeviceSubClass = 0, .bDeviceProtocol = 0,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE, .bNumConfigurations = 1, .bReserved = 0,
};
static const char *strings[] = {
    (const char[]){0x09, 0x04}, "Sila", "USBRoleProbe", "Sila-P4C5-RoleProbe", "Enumeration only - no keypress",
};
#define CONFIG_BYTES (TUD_CONFIG_DESC_LEN + TUD_HID_DESC_LEN)
static const uint8_t full_speed_config[] = {
    TUD_CONFIG_DESCRIPTOR(1, 1, 0, CONFIG_BYTES, TUSB_DESC_CONFIG_ATT_SELF_POWERED, 100),
    TUD_HID_DESCRIPTOR(0, 4, HID_ITF_PROTOCOL_KEYBOARD, sizeof(report_descriptor), 0x81, 8, 10),
};
static const uint8_t high_speed_config[] = {
    TUD_CONFIG_DESCRIPTOR(1, 1, 0, CONFIG_BYTES, TUSB_DESC_CONFIG_ATT_SELF_POWERED, 100),
    TUD_HID_DESCRIPTOR(0, 4, HID_ITF_PROTOCOL_KEYBOARD, sizeof(report_descriptor), 0x81, 8, 7),
};

/* 由 esp_tinyusb 提供原回调；链接器包装只记录枚举进度，仍返回原描述符。 */
extern const uint8_t *__real_tud_descriptor_device_cb(void);
extern const uint8_t *__real_tud_descriptor_configuration_cb(uint8_t index);
extern const uint16_t *__real_tud_descriptor_string_cb(uint8_t index, uint16_t language);
const uint8_t *__wrap_tud_descriptor_device_cb(void)
{
    const unsigned count = atomic_fetch_add(&device_requests, 1) + 1;
    ESP_LOGI(TAG, "DESCRIPTOR device callback #%u", count);
    return __real_tud_descriptor_device_cb();
}
const uint8_t *__wrap_tud_descriptor_configuration_cb(uint8_t index)
{
    const unsigned count = atomic_fetch_add(&config_requests, 1) + 1;
    ESP_LOGI(TAG, "DESCRIPTOR configuration index=%u callback #%u", index, count);
    return __real_tud_descriptor_configuration_cb(index);
}
const uint16_t *__wrap_tud_descriptor_string_cb(uint8_t index, uint16_t language)
{
    const unsigned count = atomic_fetch_add(&string_requests, 1) + 1;
    ESP_LOGI(TAG, "DESCRIPTOR string index=%u language=0x%04x callback #%u", index, language, count);
    return __real_tud_descriptor_string_cb(index, language);
}
const uint8_t *tud_hid_descriptor_report_cb(uint8_t instance)
{
    ESP_LOGI(TAG, "DESCRIPTOR HID report instance=%u callback #%u", instance,
             atomic_fetch_add(&report_requests, 1) + 1);
    return report_descriptor;
}
uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t type,
                             uint8_t *buffer, uint16_t requested)
{
    (void)instance; (void)report_id; (void)type; (void)buffer; (void)requested;
    ESP_LOGI(TAG, "HID GET_REPORT：不生成报告或按键");
    return 0;
}
void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t type,
                          const uint8_t *buffer, uint16_t bytes)
{
    (void)instance; (void)report_id; (void)type; (void)buffer;
    ESP_LOGI(TAG, "HID SET_REPORT：忽略主机数据 bytes=%u", bytes);
}

/* esp_tinyusb 2.0.1 自己实现 mount/umount，通过其事件接口记录。 */
static void device_event(tinyusb_event_t *event, void *arg)
{
    (void)arg;
    if (event->id == TINYUSB_EVENT_ATTACHED)
        ESP_LOGI(TAG, "MOUNT：主机已 SET_CONFIGURATION，port=%u", event->rhport);
    else if (event->id == TINYUSB_EVENT_DETACHED)
        ESP_LOGI(TAG, "UNMOUNT：主机断开或清除配置，port=%u", event->rhport);
}
void tud_suspend_cb(bool remote_wakeup_enabled)
{
    ESP_LOGI(TAG, "SUSPEND：remote_wakeup=%u，不执行远程唤醒", remote_wakeup_enabled);
}
void tud_resume_cb(void) { ESP_LOGI(TAG, "RESUME"); }

void app_main(void)
{
    ESP_LOGW(TAG, "USB 角色诊断：P4 高速原生端口作 Device；永不发送 HID 按键或报告");
    ESP_LOGW(TAG, "本程序不运行 CarPlay/LCD/音频/SD/C5；测试结束须恢复正常应用");
    ESP_LOGW(TAG, "描述符为自供电/100mA/无远程唤醒；板上无 VBUS 检测 GPIO，诊断禁用 VBUS 监测");
    tinyusb_config_t config = TINYUSB_CONFIG_HIGH_SPEED(device_event, NULL);
    config.task.size = 6144;
    config.descriptor.device = &device_descriptor;
    config.descriptor.qualifier = &qualifier_descriptor;
    config.descriptor.string = strings;
    config.descriptor.string_count = sizeof(strings) / sizeof(strings[0]);
    config.descriptor.full_speed_config = full_speed_config;
    config.descriptor.high_speed_config = high_speed_config;
    ESP_ERROR_CHECK(tinyusb_driver_install(&config));
    ESP_LOGI(TAG, "READY：native HS UTMI Device，USB Serial/JTAG 控制台保留在 GPIO24/25");
    for (;;) {
        ESP_LOGI(TAG, "STATUS connected=%u mounted=%u suspended=%u speed=%u descriptor_device=%u configuration=%u string=%u hid_report=%u",
                 tud_connected(), tud_mounted(), tud_suspended(), (unsigned)tud_speed_get(),
                 atomic_load(&device_requests), atomic_load(&config_requests),
                 atomic_load(&string_requests), atomic_load(&report_requests));
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}
