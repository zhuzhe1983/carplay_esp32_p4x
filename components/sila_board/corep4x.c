// SPDX-License-Identifier: GPL-3.0-or-later
#include "bsp/board.h"

#include <string.h>
#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "driver/sdspi_host.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_codec_dev_defaults.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_ops.h"
#include "esp_ldo_regulator.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "st7102_init.h"

/* M5IOE1 names IO1..IO14 are one-based; register bits are zero-based. */
enum {
    IO_AUDIO = 0, IO_USBA = 1, IO_AMP = 2, IO_USBC = 3,
    IO_TOUCH_RST = 7, IO_BACKLIGHT = 8, IO_LCD_POWER = 9,
    IO_LCD_RST = 10, IO_L3B = 11,
};
enum { IOE_MODE = 0x03, IOE_OUT = 0x05, IOE_PU = 0x09,
       IOE_PD = 0x0b, IOE_DRIVE = 0x13, IOE_PWM = 0x1b, IOE_PWM_FREQ = 0x25 };
static const char *TAG = "COREP4X_BSP";
static i2c_master_bus_handle_t bus;
static i2c_master_dev_handle_t ioe, touch;
static SemaphoreHandle_t ioe_lock;
static bool ioe_ready;
static esp_lcd_panel_handle_t panel;
static esp_lcd_panel_io_handle_t panel_io;
static esp_lcd_dsi_bus_handle_t dsi;
static esp_ldo_channel_handle_t phy_ldo;
static lv_display_t *display;
static lv_indev_t *input;
static TaskHandle_t touch_task;
static portMUX_TYPE touch_lock = portMUX_INITIALIZER_UNLOCKED;
static uint16_t touch_x, touch_y;
static bool touch_down;
static esp_codec_dev_handle_t speaker, microphone;
static sdmmc_card_t *sdcard;

static esp_err_t ioe_read16(uint8_t reg, uint16_t *value)
{
    uint8_t data[2];
    esp_err_t e = i2c_master_transmit_receive(ioe, &reg, 1, data, sizeof(data), 100);
    if (e == ESP_OK) *value = data[0] | ((uint16_t)data[1] << 8);
    return e;
}

static esp_err_t ioe_write16(uint8_t reg, uint16_t value)
{
    const uint8_t data[] = {reg, value & 0xff, value >> 8};
    return i2c_master_transmit(ioe, data, sizeof(data), 100);
}

/* Caller owns ioe_lock for each complete read/modify/write sequence. */
static esp_err_t ioe_update(uint8_t reg, uint16_t mask, uint16_t value)
{
    uint16_t old;
    ESP_RETURN_ON_ERROR(ioe_read16(reg, &old), TAG, "read IOE register");
    return ioe_write16(reg, (old & ~mask) | (value & mask));
}

static esp_err_t ioe_output(unsigned pin, bool high, bool open_drain)
{
    const uint16_t mask = 1u << pin;
    xSemaphoreTake(ioe_lock, portMAX_DELAY);
    esp_err_t e = ioe_update(IOE_OUT, mask, high ? mask : 0);
    if (e == ESP_OK) e = ioe_update(IOE_PU, mask, 0);
    if (e == ESP_OK) e = ioe_update(IOE_PD, mask, 0);
    if (e == ESP_OK) e = ioe_update(IOE_DRIVE, mask, open_drain ? mask : 0);
    if (e == ESP_OK) e = ioe_update(IOE_MODE, mask, mask);
    xSemaphoreGive(ioe_lock);
    return e;
}

esp_err_t bsp_i2c_init(void)
{
    if (!bus) {
        const i2c_master_bus_config_t cfg = {
            .i2c_port = I2C_NUM_0, .sda_io_num = GPIO_NUM_11, .scl_io_num = GPIO_NUM_9,
            .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7,
            .flags.enable_internal_pullup = true,
        };
        ESP_RETURN_ON_ERROR(i2c_new_master_bus(&cfg, &bus), TAG, "create internal I2C");
    }
    if (!ioe_lock) ioe_lock = xSemaphoreCreateMutex();
    if (!ioe_lock) return ESP_ERR_NO_MEM;
    if (!ioe_ready) {
        i2c_device_config_t cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = 0x4f, .scl_speed_hz = 100000,
        };
        /* CoreP4X uses 0x4F; StackChan Body uses 0x6F on this same bus. */
        if (!ioe) ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &cfg, &ioe), TAG, "attach M5IOE1");
        /* IOE1 powers up in standard-mode I2C. A CPU reset does not reset its
         * bus-speed setting, so using 400kHz directly only worked after the
         * factory application had configured it. Start at 100kHz on every boot
         * and verify registers, rather than treating an address ACK as readiness. */
        const int64_t deadline = esp_timer_get_time() + 1200000;
        const uint8_t config_reg = 0x23, id_reg = 0;
        uint8_t id[3] = {0}, previous = 0, actual = 0;
        esp_err_t e;
        do {
            e = i2c_master_transmit_receive(ioe, &id_reg, 1, id, sizeof(id), 100);
            if (e == ESP_OK) e = i2c_master_transmit_receive(ioe, &config_reg, 1, &previous, 1, 100);
            if (e == ESP_OK) break;
            vTaskDelay(pdMS_TO_TICKS(20));
        } while (esp_timer_get_time() < deadline);
        ESP_RETURN_ON_ERROR(e, TAG, "M5IOE1 register access at power-on");
        /* Keep interrupt pull/wake options; use 100kHz with I2C sleep disabled. */
        const uint8_t configure[] = {config_reg, previous & 0xe0};
        ESP_RETURN_ON_ERROR(i2c_master_transmit(ioe, configure, sizeof(configure), 100), TAG, "configure M5IOE1 I2C");
        vTaskDelay(pdMS_TO_TICKS(10));
        ESP_RETURN_ON_ERROR(i2c_master_transmit_receive(ioe, &config_reg, 1, &actual, 1, 100), TAG, "verify M5IOE1 I2C");
        ESP_RETURN_ON_FALSE(actual == configure[1], ESP_ERR_INVALID_RESPONSE, TAG, "M5IOE1 I2C config mismatch");
        ioe_ready = true;
        ESP_LOGI(TAG, "M5IOE1 at 0x%02x UID=%02x%02x FW=%02x I2C=%02x; SDA11/SCL9 100kHz", cfg.device_address, id[1], id[0], id[2], actual);
    }
    return ESP_OK;
}

i2c_master_bus_handle_t bsp_i2c_get_handle(void) { return bus; }

esp_err_t bsp_display_brightness_set(int brightness)
{
    if (brightness < 0 || brightness > 100) return ESP_ERR_INVALID_ARG;
    ESP_RETURN_ON_ERROR(bsp_i2c_init(), TAG, "init backlight I2C");
    ESP_RETURN_ON_ERROR(ioe_output(IO_BACKLIGHT, false, false), TAG, "configure backlight");
    xSemaphoreTake(ioe_lock, portMAX_DELAY);
    esp_err_t e = ioe_write16(IOE_PWM_FREQ, 50000);
    if (e == ESP_OK) e = ioe_write16(IOE_PWM, (brightness * 4095u / 100u) | (brightness ? 0x8000 : 0));
    xSemaphoreGive(ioe_lock);
    return e;
}

static esp_err_t touch_command(uint32_t command)
{
    const uint8_t data[] = {command >> 24, command >> 16, command >> 8, command};
    return i2c_master_transmit(touch, data, sizeof(data), 100);
}

static void touch_read(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    portENTER_CRITICAL(&touch_lock);
    data->point.x = touch_x;
    data->point.y = touch_y;
    data->state = touch_down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    portEXIT_CRITICAL(&touch_lock);
}

static void IRAM_ATTR touch_interrupt(void *context)
{
    (void)context;
    BaseType_t woken = pdFALSE;
    vTaskNotifyGiveFromISR(touch_task, &woken);
    if (woken) portYIELD_FROM_ISR();
}

static void touch_worker(void *arg)
{
    (void)arg;
    for (;;) {
        const uint32_t notified = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(50));
        if (!notified && gpio_get_level(GPIO_NUM_1)) continue;
        uint8_t data[29] = {0};
        /* CST3530 selects its report with a four-byte command. Reads then send
         * a zero command byte, as in M5Stack's esp_lcd_touch_cst3xx driver. */
        const uint8_t zero = 0;
        esp_err_t e = touch_command(0xd0070000);
        if (e == ESP_OK) e = i2c_master_transmit_receive(touch, &zero, 1, data, 9, 100);
        unsigned fingers = data[3] & 15, keys = data[3] >> 4;
        unsigned items = fingers + keys;
        if (items > 5) items = 5;
        if (e == ESP_OK && items > 1)
            e = i2c_master_transmit_receive(touch, &zero, 1, data + 9, (items - 1) * 5, 100);
        const esp_err_t ack = touch_command(0xd00002ab);
        unsigned offset = keys * 5;
        bool down = e == ESP_OK && ack == ESP_OK && fingers && keys < items && (data[8] >> 4);
        uint16_t x = 0, y = 0;
        if (down) {
            x = data[offset + 4] | ((uint16_t)(data[offset + 7] & 15) << 8);
            y = data[offset + 5] | ((uint16_t)(data[offset + 7] & 0xf0) << 4);
            down = x < BSP_LCD_H_RES && y < BSP_LCD_V_RES;
            if (down) {
                /* CST3530 axes oppose the ST7102's native framebuffer axes.
                 * Match the factory mirror_x/mirror_y touch configuration
                 * first; LVGL then applies the display's selected rotation. */
                x = BSP_LCD_H_RES - 1 - x;
                y = BSP_LCD_V_RES - 1 - y;
            }
        }
        portENTER_CRITICAL(&touch_lock);
        if (down) { touch_x = x; touch_y = y; }
        touch_down = down;
        portEXIT_CRITICAL(&touch_lock);
    }
}

static esp_err_t touch_init(void)
{
    ESP_RETURN_ON_ERROR(ioe_output(IO_TOUCH_RST, false, true), TAG, "reset touch");
    vTaskDelay(pdMS_TO_TICKS(100));
    ESP_RETURN_ON_ERROR(ioe_output(IO_TOUCH_RST, true, true), TAG, "release touch reset");
    vTaskDelay(pdMS_TO_TICKS(100));
    const i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = 0x58, .scl_speed_hz = 400000,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &cfg, &touch), TAG, "attach CST3530");
    ESP_RETURN_ON_ERROR(touch_command(0xd0000400), TAG, "disable touch low power");
    vTaskDelay(pdMS_TO_TICKS(20));
    ESP_RETURN_ON_ERROR(touch_command(0xd0000400), TAG, "disable touch low power");
    vTaskDelay(pdMS_TO_TICKS(20));
    const uint32_t commands[] = {0xd0000000, 0xd0000c00, 0xd0000100};
    for (unsigned i = 0; i < sizeof(commands) / sizeof(commands[0]); ++i)
        ESP_RETURN_ON_ERROR(touch_command(commands[i]), TAG, "configure CST3530");
    const gpio_config_t irq = {
        .pin_bit_mask = 1ULL << GPIO_NUM_1, .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE, .intr_type = GPIO_INTR_NEGEDGE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&irq), TAG, "configure touch interrupt");
    esp_err_t e = gpio_install_isr_service(0);
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) return e;
    if (!lvgl_port_lock(1000)) return ESP_ERR_TIMEOUT;
    input = lv_indev_create();
    if (input) {
        lv_indev_set_type(input, LV_INDEV_TYPE_POINTER);
        lv_indev_set_display(input, display);
        lv_indev_set_read_cb(input, touch_read);
    }
    lvgl_port_unlock();
    if (!input) return ESP_ERR_NO_MEM;
    if (xTaskCreate(touch_worker, "corep4x_touch", 4096, NULL, 5, &touch_task) != pdPASS)
        return ESP_ERR_NO_MEM;
    return gpio_isr_handler_add(GPIO_NUM_1, touch_interrupt, NULL);
}

static esp_err_t panel_init(void)
{
    ESP_RETURN_ON_ERROR(bsp_display_brightness_set(0), TAG, "backlight off");
    ESP_RETURN_ON_ERROR(ioe_output(IO_LCD_POWER, true, false), TAG, "LCD power");
    ESP_RETURN_ON_ERROR(ioe_output(IO_LCD_RST, false, true), TAG, "LCD reset");
    vTaskDelay(pdMS_TO_TICKS(100));
    ESP_RETURN_ON_ERROR(ioe_output(IO_LCD_RST, true, true), TAG, "release LCD reset");
    vTaskDelay(pdMS_TO_TICKS(120));
    const esp_ldo_channel_config_t ldo = {.chan_id = 3, .voltage_mv = 2500};
    ESP_RETURN_ON_ERROR(esp_ldo_acquire_channel(&ldo, &phy_ldo), TAG, "DSI PHY power");
    /* Zero/default PHY clock source lets IDF select the P4 v3 clock tree. */
    const esp_lcd_dsi_bus_config_t dsi_cfg = {.bus_id = 0, .num_data_lanes = 2, .lane_bit_rate_mbps = 700};
    ESP_RETURN_ON_ERROR(esp_lcd_new_dsi_bus(&dsi_cfg, &dsi), TAG, "create DSI bus");
    const esp_lcd_dbi_io_config_t dbi = {.virtual_channel = 0, .lcd_cmd_bits = 8, .lcd_param_bits = 8};
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_dbi(dsi, &dbi, &panel_io), TAG, "create DBI IO");
    const esp_lcd_dpi_panel_config_t dpi = {
        .dpi_clk_src = MIPI_DSI_DPI_CLK_SRC_DEFAULT, .dpi_clock_freq_mhz = 24,
        .in_color_format = LCD_COLOR_FMT_RGB888, .out_color_format = LCD_COLOR_FMT_RGB888,
        .num_fbs = 2,
        .video_timing = {.h_size = 480, .v_size = 480,
            .hsync_pulse_width = 2, .hsync_back_porch = 40, .hsync_front_porch = 40,
            .vsync_pulse_width = 4, .vsync_back_porch = 8, .vsync_front_porch = 200},
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_dpi(dsi, &dpi, &panel), TAG, "create DPI panel");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(panel), TAG, "init DPI panel");
    const uint8_t rgb888 = 0x77, madctl = 0;
    ESP_RETURN_ON_ERROR(esp_lcd_panel_io_tx_param(panel_io, 0x36, &madctl, 1), TAG, "set RGB order");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_io_tx_param(panel_io, 0x3a, &rgb888, 1), TAG, "set RGB888");
    for (unsigned i = 0; i < sizeof(st7102_init_cmds) / sizeof(st7102_init_cmds[0]); ++i) {
        const st7102_lcd_init_cmd_t *cmd = &st7102_init_cmds[i];
        ESP_RETURN_ON_ERROR(esp_lcd_panel_io_tx_param(panel_io, cmd->cmd, cmd->data, cmd->data_bytes), TAG, "ST7102 init");
        if (cmd->delay_ms) vTaskDelay(pdMS_TO_TICKS(cmd->delay_ms));
    }
    return ESP_OK;
}

lv_display_t *bsp_display_start_with_config(const bsp_display_cfg_t *config)
{
    if (display) return display;
    if (!config || bsp_i2c_init() != ESP_OK) return NULL;
    esp_err_t e = panel_init();
    if (e != ESP_OK) goto fail;
    lvgl_port_cfg_t port = config->lvgl_port_cfg;
    if (port.task_stack < 16384) port.task_stack = 16384;
    e = lvgl_port_init(&port);
    if (e != ESP_OK) goto fail;
    const lvgl_port_display_cfg_t cfg = {
        .io_handle = panel_io, .panel_handle = panel,
        .buffer_size = config->buffer_size, .double_buffer = config->double_buffer,
        .hres = BSP_LCD_H_RES, .vres = BSP_LCD_V_RES, .color_format = LV_COLOR_FORMAT_RGB888,
        .flags = {.buff_spiram = true, .sw_rotate = true},
    };
    const lvgl_port_display_dsi_cfg_t dsi_cfg = {.flags.avoid_tearing = false};
    display = lvgl_port_add_disp_dsi(&cfg, &dsi_cfg);
    if (!display) { e = ESP_ERR_NO_MEM; goto fail; }
    e = touch_init();
    if (e != ESP_OK) goto fail;
    ESP_LOGI(TAG, "ST7102/CST3530 ready: 480x480 RGB888, 2 lane 700Mbps, DPI 24MHz");
    return display;
fail:
    ESP_LOGE(TAG, "display init failed: %s", esp_err_to_name(e));
    if (touch_task) { vTaskDelete(touch_task); touch_task = NULL; }
    if (input && lvgl_port_lock(1000)) { lv_indev_delete(input); input = NULL; lvgl_port_unlock(); }
    if (touch) { i2c_master_bus_rm_device(touch); touch = NULL; }
    if (display) { lvgl_port_remove_disp(display); display = NULL; }
    if (panel) { esp_lcd_panel_del(panel); panel = NULL; }
    if (panel_io) { esp_lcd_panel_io_del(panel_io); panel_io = NULL; }
    if (dsi) { esp_lcd_del_dsi_bus(dsi); dsi = NULL; }
    if (phy_ldo) { esp_ldo_release_channel(phy_ldo); phy_ldo = NULL; }
    return NULL;
}

lv_display_t *bsp_display_start(void)
{
    const bsp_display_cfg_t cfg = {
        .lvgl_port_cfg = ESP_LVGL_PORT_INIT_CONFIG(),
        .buffer_size = BSP_LCD_H_RES * CONFIG_BSP_LCD_DRAW_BUF_HEIGHT, .double_buffer = true,
        .flags = {.buff_spiram = true, .sw_rotate = true},
    };
    return bsp_display_start_with_config(&cfg);
}
bool bsp_display_lock(uint32_t timeout_ms) { return lvgl_port_lock(timeout_ms); }
void bsp_display_unlock(void) { lvgl_port_unlock(); }
void bsp_display_rotate(lv_display_t *disp, lv_display_rotation_t rotation) { lv_display_set_rotation(disp, rotation); }
lv_indev_t *bsp_display_get_input_dev(void) { return input; }

/* Codec PA callbacks target the IO expander, never a same-numbered P4 GPIO. */
static int amp_setup(int16_t pin, audio_gpio_dir_t dir, audio_gpio_mode_t mode)
{
    (void)mode;
    return pin == IO_AMP && dir == AUDIO_GPIO_DIR_OUT ? ioe_output(IO_AMP, false, false) : ESP_ERR_INVALID_ARG;
}
static int amp_set(int16_t pin, bool on) { return pin == IO_AMP ? ioe_output(IO_AMP, on, false) : ESP_ERR_INVALID_ARG; }
static bool amp_get(int16_t pin)
{
    uint16_t value = 0;
    xSemaphoreTake(ioe_lock, portMAX_DELAY);
    esp_err_t e = ioe_read16(IOE_OUT, &value);
    xSemaphoreGive(ioe_lock);
    return e == ESP_OK && pin == IO_AMP && (value & (1u << IO_AMP));
}
static const audio_codec_gpio_if_t amp_gpio = {.setup = amp_setup, .set = amp_set, .get = amp_get};

static esp_err_t audio_init(void)
{
    if (speaker && microphone) return ESP_OK;
    ESP_RETURN_ON_ERROR(bsp_i2c_init(), TAG, "init audio I2C");
    ESP_RETURN_ON_ERROR(ioe_output(IO_AUDIO, true, false), TAG, "audio power");
    ESP_RETURN_ON_ERROR(ioe_output(IO_AMP, false, false), TAG, "amp off");
    vTaskDelay(pdMS_TO_TICKS(10));
    i2s_chan_handle_t tx = NULL, rx = NULL;
    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan.auto_clear = true; chan.dma_desc_num = 6; chan.dma_frame_num = 240;
    ESP_RETURN_ON_ERROR(i2s_new_channel(&chan, &tx, &rx), TAG, "create duplex I2S");
    const i2s_std_config_t std = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(48000),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {.mclk = GPIO_NUM_2, .bclk = GPIO_NUM_6, .ws = GPIO_NUM_4,
                     .dout = GPIO_NUM_3, .din = GPIO_NUM_5},
    };
    const audio_codec_data_if_t *data = NULL;
    const audio_codec_ctrl_if_t *dac_ctrl = NULL, *adc_ctrl = NULL;
    const audio_codec_if_t *dac = NULL, *adc = NULL;
    esp_err_t e = i2s_channel_init_std_mode(tx, &std);
    if (e == ESP_OK) e = i2s_channel_init_std_mode(rx, &std);
    if (e != ESP_OK) goto fail;
    audio_codec_i2s_cfg_t data_cfg = {.port = I2S_NUM_0, .tx_handle = tx, .rx_handle = rx};
    data = audio_codec_new_i2s_data(&data_cfg);
    audio_codec_i2c_cfg_t ctrl = {.port = I2C_NUM_0, .addr = ES8311_CODEC_DEFAULT_ADDR, .bus_handle = bus};
    dac_ctrl = audio_codec_new_i2c_ctrl(&ctrl);
    ctrl.addr = ES7210_CODEC_DEFAULT_ADDR;
    adc_ctrl = audio_codec_new_i2c_ctrl(&ctrl);
    if (!data || !dac_ctrl || !adc_ctrl) { e = ESP_ERR_NO_MEM; goto fail; }
    es8311_codec_cfg_t dac_cfg = {
        .ctrl_if = dac_ctrl, .gpio_if = &amp_gpio, .codec_mode = ESP_CODEC_DEV_WORK_MODE_DAC,
        .pa_pin = IO_AMP, .use_mclk = true,
        .hw_gain = {.pa_voltage = 5.0f, .codec_dac_voltage = 3.3f},
    };
    es7210_codec_cfg_t adc_cfg = {.ctrl_if = adc_ctrl, .mic_selected = ES7210_SEL_MIC1 | ES7210_SEL_MIC2};
    dac = es8311_codec_new(&dac_cfg); adc = es7210_codec_new(&adc_cfg);
    if (!dac || !adc) { e = ESP_FAIL; goto fail; }
    esp_codec_dev_cfg_t dev = {.dev_type = ESP_CODEC_DEV_TYPE_OUT, .codec_if = dac, .data_if = data};
    speaker = esp_codec_dev_new(&dev);
    dev.dev_type = ESP_CODEC_DEV_TYPE_IN; dev.codec_if = adc;
    microphone = esp_codec_dev_new(&dev);
    if (!speaker || !microphone) { e = ESP_ERR_NO_MEM; goto fail; }
    ESP_LOGI(TAG, "ES8311 + ES7210: MCLK2/BCLK6/WS4/DOUT3/DIN5, IOE1 amp");
    return ESP_OK;
fail:
    if (speaker) { esp_codec_dev_delete(speaker); speaker = NULL; }
    if (microphone) { esp_codec_dev_delete(microphone); microphone = NULL; }
    if (dac) audio_codec_delete_codec_if(dac);
    if (adc) audio_codec_delete_codec_if(adc);
    if (dac_ctrl) audio_codec_delete_ctrl_if(dac_ctrl);
    if (adc_ctrl) audio_codec_delete_ctrl_if(adc_ctrl);
    if (data) audio_codec_delete_data_if(data);
    i2s_del_channel(tx); i2s_del_channel(rx);
    (void)ioe_output(IO_AMP, false, false);
    return e;
}

esp_codec_dev_handle_t bsp_audio_codec_speaker_init(void) { return audio_init() == ESP_OK ? speaker : NULL; }
esp_codec_dev_handle_t bsp_audio_codec_microphone_init(void) { return audio_init() == ESP_OK ? microphone : NULL; }

bsp_usb_host_port_t bsp_usb_host_port(void)
{
    /* First read is on app_main before USB/console tasks start. The selection
     * stays fixed for this boot; never reroute a live phone's controller. */
    static bool loaded;
    static bsp_usb_host_port_t selected=BSP_USB_HOST_A;
    if (!loaded) {
        nvs_handle_t n;
        esp_err_t e=nvs_open("corep4x_usb",NVS_READONLY,&n);
        if (e==ESP_OK) {
            uint8_t saved;
            if (nvs_get_u8(n,"port",&saved)==ESP_OK && saved<=BSP_USB_HOST_C) selected=(bsp_usb_host_port_t)saved;
            nvs_close(n);
        } else if (e!=ESP_ERR_NVS_NOT_FOUND) ESP_LOGW(TAG,"USB port preference unavailable: %s",esp_err_to_name(e));
        loaded=true;
    }
    return selected;
}
esp_err_t bsp_usb_host_save_port(bsp_usb_host_port_t port)
{
    if (port!=BSP_USB_HOST_A && port!=BSP_USB_HOST_C) return ESP_ERR_INVALID_ARG;
    nvs_handle_t n;
    esp_err_t e=nvs_open("corep4x_usb",NVS_READWRITE,&n);
    if (e!=ESP_OK) return e;
    e=nvs_set_u8(n,"port",(uint8_t)port);
    if (e==ESP_OK) e=nvs_commit(n);
    nvs_close(n);
    return e;
}
esp_err_t bsp_usb_host_power_diagnostic(bsp_usb_power_diagnostic *out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    memset(out,0,sizeof(*out));
    esp_err_t e=bsp_i2c_init();
    if (e!=ESP_OK) return e;
    xSemaphoreTake(ioe_lock,portMAX_DELAY);
    e=ioe_read16(IOE_MODE,&out->mode);
    if (e==ESP_OK) e=ioe_read16(IOE_OUT,&out->output);
    if (e==ESP_OK) e=ioe_read16(0x07,&out->input);
    if (e==ESP_OK) e=ioe_read16(IOE_PU,&out->pullup);
    if (e==ESP_OK) e=ioe_read16(IOE_PD,&out->pulldown);
    if (e==ESP_OK) e=ioe_read16(IOE_DRIVE,&out->drive);
    xSemaphoreGive(ioe_lock);
    return e;
}
esp_err_t bsp_feature_enable(bsp_feature_t feature, bool enable)
{
    if (feature != BSP_FEATURE_USB) return ESP_ERR_NOT_SUPPORTED;
    ESP_RETURN_ON_ERROR(bsp_i2c_init(), TAG, "init USB power I2C");
    const bool type_c=bsp_usb_host_port()==BSP_USB_HOST_C;
    /* IDF 5.5.3 supports one host controller. Keep the inactive connector's
     * VBUS off, including during phone re-enumeration/recovery. */
    ESP_RETURN_ON_ERROR(ioe_output(type_c?IO_USBA:IO_USBC,false,false), TAG, "inactive USB host off");
    return ioe_output(type_c?IO_USBC:IO_USBA,enable,false);
}

esp_err_t bsp_sdcard_mount(void)
{
    if (sdcard) return ESP_OK;
    ESP_RETURN_ON_ERROR(bsp_i2c_init(), TAG, "init SD power I2C");
    ESP_RETURN_ON_ERROR(ioe_output(IO_L3B, true, false), TAG, "SD L3B power");
    vTaskDelay(pdMS_TO_TICKS(50));
    const spi_bus_config_t spi = {
        .mosi_io_num = GPIO_NUM_7, .miso_io_num = GPIO_NUM_8, .sclk_io_num = GPIO_NUM_10,
        .quadwp_io_num = -1, .quadhd_io_num = -1, .max_transfer_sz = 4096,
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(SPI2_HOST, &spi, SPI_DMA_CH_AUTO), TAG, "init SD SPI");
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = SPI2_HOST;
    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.host_id = SPI2_HOST; slot.gpio_cs = GPIO_NUM_50;
    const esp_vfs_fat_sdmmc_mount_config_t mount = {.format_if_mount_failed = false, .max_files = 4, .allocation_unit_size = 16 * 1024};
    esp_err_t e = esp_vfs_fat_sdspi_mount(BSP_SD_MOUNT_POINT, &host, &slot, &mount, &sdcard);
    if (e != ESP_OK) { sdcard = NULL; spi_bus_free(SPI2_HOST); }
    return e;
}

esp_err_t bsp_sdcard_unmount(void)
{
    if (!sdcard) return ESP_OK;
    esp_err_t e = esp_vfs_fat_sdcard_unmount(BSP_SD_MOUNT_POINT, sdcard);
    if (e == ESP_OK) { sdcard = NULL; e = spi_bus_free(SPI2_HOST); }
    return e;
}
