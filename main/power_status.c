#include "power_status.h"
#include "bsp/board.h"
#include "driver/i2c_master.h"
#include "esp_log.h"

static i2c_master_dev_handle_t pmic;
static const char *TAG = "POWER";

esp_err_t tab5_power_init(void)
{
#if CONFIG_BOARD_M5STACK_COREP4X
    const i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = 0x6e,
        .scl_speed_hz = 100000,
    };
    esp_err_t err = i2c_master_bus_add_device(bsp_i2c_get_handle(), &cfg, &pmic);
    if (err != ESP_OK) return err;
    const uint8_t reg = 0x03;
    uint8_t version = 0;
    err = i2c_master_transmit_receive(pmic, &reg, 1, &version, 1, 100);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "M5PM1 not responding: %s", esp_err_to_name(err));
        i2c_master_bus_rm_device(pmic); pmic = NULL;
    } else {
        ESP_LOGI(TAG, "M5PM1 firmware=0x%02x; charging and power policy preserved", version);
    }
    return ESP_OK;
#else
    /* Preserve AXP2101 rail/charging configuration. Tab5 uses unrelated ICs. */
    const i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = 0x34,
        .scl_speed_hz = 100000,
    };
    esp_err_t err = i2c_master_bus_add_device(bsp_i2c_get_handle(), &cfg, &pmic);
    if (err != ESP_OK) return err;
    const uint8_t reg = 0x03;
    uint8_t id = 0;
    err = i2c_master_transmit_receive(pmic, &reg, 1, &id, 1, 100);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "AXP2101 not responding: %s; keeping existing power configuration", esp_err_to_name(err));
        i2c_master_bus_rm_device(pmic); pmic = NULL;
    } else {
        ESP_LOGI(TAG, "AXP2101 chip_id=0x%02x; rail voltages and charging settings preserved", id);
    }
    return ESP_OK;
#endif
}

void tab5_power_log(void)
{
    if (!pmic) return;
#if CONFIG_BOARD_M5STACK_COREP4X
    const uint8_t reg = 0x22;
#else
    const uint8_t reg = 0;
#endif
    uint8_t status[2] = {0};
    const esp_err_t err = i2c_master_transmit_receive(pmic, &reg, 1, status, 2, 100);
#if CONFIG_BOARD_M5STACK_COREP4X
    if (err == ESP_OK) ESP_LOGI(TAG, "M5PM1 battery=%u mV", (status[0] | ((unsigned)status[1] << 8)) & 0xfff);
#else
    if (err == ESP_OK) ESP_LOGI(TAG, "AXP2101 status=%02x/%02x", status[0], status[1]);
#endif
    if (err != ESP_OK) ESP_LOGW(TAG, "power status read failed: %s", esp_err_to_name(err));
}
