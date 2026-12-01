// SPDX-License-Identifier: GPL-3.0-or-later
#include "bsp/sila_p4c5.h"

#include <string.h>
#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "driver/ledc.h"
#include "driver/sdmmc_host.h"
#include "esp_check.h"
#include "esp_codec_dev_defaults.h"
#include "esp_lcd_axs15260.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_touch_axs15260.h"
#include "esp_ldo_regulator.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define LCD_RESET GPIO_NUM_26
#define LCD_BACKLIGHT GPIO_NUM_30
#define TOUCH_IRQ GPIO_NUM_27
#define AUDIO_PA GPIO_NUM_31

static const char *TAG = "SILA_BSP";
static i2c_master_bus_handle_t touch_bus, codec_bus;
static esp_lcd_panel_handle_t control_panel, dpi_panel;
static esp_lcd_panel_io_handle_t panel_io;
static esp_lcd_dsi_bus_handle_t dsi_bus;
static esp_ldo_channel_handle_t phy_ldo;
static lv_display_t *display;
static lv_indev_t *input;
static axs15260_touch_handle_t touch;
static TaskHandle_t touch_task;
static portMUX_TYPE touch_lock = portMUX_INITIALIZER_UNLOCKED;
static uint16_t touch_x, touch_y;
static bool touch_down;
static bool brightness_initialized;
static esp_codec_dev_handle_t codec;
static sdmmc_card_t *sdcard;

esp_err_t bsp_i2c_init(void)
{
    if (!touch_bus) {
        const i2c_master_bus_config_t cfg = {
            .i2c_port = I2C_NUM_0,
            .sda_io_num = GPIO_NUM_28, .scl_io_num = GPIO_NUM_29,
            .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7,
            .flags.enable_internal_pullup = true,
        };
        ESP_RETURN_ON_ERROR(i2c_new_master_bus(&cfg, &touch_bus), TAG, "创建触摸/电源 I2C 总线失败");
    }
    if (!codec_bus) {
        const i2c_master_bus_config_t cfg = {
            .i2c_port = I2C_NUM_1,
            .sda_io_num = GPIO_NUM_7, .scl_io_num = GPIO_NUM_8,
            .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7,
            .flags.enable_internal_pullup = true,
        };
        ESP_RETURN_ON_ERROR(i2c_new_master_bus(&cfg, &codec_bus), TAG, "创建音频 I2C 总线失败");
    }
    return ESP_OK;
}

i2c_master_bus_handle_t bsp_i2c_get_handle(void) { return touch_bus; }

esp_err_t bsp_display_brightness_set(int brightness)
{
    if (brightness < 0 || brightness > 100) return ESP_ERR_INVALID_ARG;
    if (!brightness_initialized) {
        const ledc_timer_config_t timer = {
            .speed_mode = LEDC_LOW_SPEED_MODE, .duty_resolution = LEDC_TIMER_10_BIT,
            .timer_num = LEDC_TIMER_0, .freq_hz = 20000, .clk_cfg = LEDC_AUTO_CLK,
        };
        ESP_RETURN_ON_ERROR(ledc_timer_config(&timer), TAG, "配置背光 PWM 定时器失败");
        const ledc_channel_config_t channel = {
            .gpio_num = LCD_BACKLIGHT, .speed_mode = LEDC_LOW_SPEED_MODE,
            .channel = LEDC_CHANNEL_0, .intr_type = LEDC_INTR_DISABLE,
            .timer_sel = LEDC_TIMER_0, .duty = 0, .hpoint = 0,
        };
        ESP_RETURN_ON_ERROR(ledc_channel_config(&channel), TAG, "配置背光 PWM 通道失败");
        brightness_initialized = true;
    }
    ESP_RETURN_ON_ERROR(ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0,
                                    (uint32_t)brightness * 1023 / 100), TAG, "设置背光亮度失败");
    return ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

static void touch_read(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    portENTER_CRITICAL(&touch_lock);
    data->point.x = touch_x;
    data->point.y = touch_y;
    data->state = touch_down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    portEXIT_CRITICAL(&touch_lock);
    /* LVGL 9.3 自行把物理坐标旋转至当前显示方向。 */
}

static void IRAM_ATTR touch_interrupt(axs15260_touch_handle_t handle, void *context)
{
    (void)handle; (void)context;
    if (!touch_task) return;
    BaseType_t woken = pdFALSE;
    vTaskNotifyGiveFromISR(touch_task, &woken);
    if (woken) portYIELD_FROM_ISR();
}

static void touch_worker(void *arg)
{
    (void)arg;
    for (;;) {
        /* 空闲读取会使 AXS15260 内部指针漫游，只消费 INT 通知。 */
        ulTaskNotifyTake(pdFALSE, portMAX_DELAY);
        axs15260_touch_data_t points;
        const esp_err_t e = axs15260_touch_read(touch, &points);
        if (e == ESP_OK && points.point_num) {
            const axs15260_touch_point_t *p = &points.points[0];
            portENTER_CRITICAL(&touch_lock);
            touch_x = p->x; touch_y = p->y;
            touch_down = p->event != AXS15260_TOUCH_EVT_UP;
            portEXIT_CRITICAL(&touch_lock);
        }
    }
}

static esp_err_t touch_init(void)
{
    const axs15260_touch_config_t cfg = {
        .bus_handle = touch_bus,
        .i2c_sda = GPIO_NUM_28, .i2c_scl = GPIO_NUM_29,
        .rst_gpio = GPIO_NUM_NC, .int_gpio = TOUCH_IRQ,
        .i2c_port = I2C_NUM_0, .i2c_freq_hz = 100000,
        .x_max = BSP_LCD_H_RES, .y_max = BSP_LCD_V_RES,
    };
    ESP_RETURN_ON_ERROR(axs15260_touch_new(&cfg, &touch), TAG, "初始化 AXS15260 触摸失败");
    if (!lvgl_port_lock(1000)) {
        axs15260_touch_del(touch); touch = NULL;
        return ESP_ERR_TIMEOUT;
    }
    input = lv_indev_create();
    if (input) {
        lv_indev_set_type(input, LV_INDEV_TYPE_POINTER);
        lv_indev_set_display(input, display);
        lv_indev_set_read_cb(input, touch_read);
        /* 保留轮询计时器；回调仅读缓存，I2C 在中断任务里执行。 */
    }
    lvgl_port_unlock();
    if (!input) {
        axs15260_touch_del(touch); touch = NULL;
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreate(touch_worker, "sila_touch", 4096, NULL, 5, &touch_task) != pdPASS) {
        if (lvgl_port_lock(1000)) { lv_indev_delete(input); input = NULL; lvgl_port_unlock(); }
        axs15260_touch_del(touch); touch = NULL;
        return ESP_ERR_NO_MEM;
    }
    esp_err_t e = axs15260_touch_register_cb(touch, touch_interrupt, NULL);
    if (e != ESP_OK) {
        vTaskDelete(touch_task); touch_task = NULL;
        if (lvgl_port_lock(1000)) { lv_indev_delete(input); input = NULL; lvgl_port_unlock(); }
        axs15260_touch_del(touch); touch = NULL;
        return e;
    }
    ESP_LOGI(TAG, "触摸已就绪：I2C0 0x3B，GPIO27 中断读取，GPIO26 共享复位不再翻转");
    return ESP_OK;
}

static esp_err_t panel_init(void)
{
    ESP_RETURN_ON_ERROR(bsp_display_brightness_set(0), TAG, "关闭背光失败");
    const esp_ldo_channel_config_t ldo_cfg = {.chan_id = 3, .voltage_mv = 2500};
    ESP_RETURN_ON_ERROR(esp_ldo_acquire_channel(&ldo_cfg, &phy_ldo), TAG, "启用 DSI PHY 电源失败");
    const gpio_config_t rst_cfg = {
        .pin_bit_mask = 1ULL << LCD_RESET, .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE, .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&rst_cfg), TAG, "配置共享复位失败");
    gpio_set_level(LCD_RESET, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(LCD_RESET, 1);
    vTaskDelay(pdMS_TO_TICKS(170));

    const esp_lcd_dsi_bus_config_t bus_cfg = AXS15260_PANEL_BUS_DSI_2CH_CONFIG();
    ESP_RETURN_ON_ERROR(esp_lcd_new_dsi_bus(&bus_cfg, &dsi_bus), TAG, "创建 DSI 总线失败");
    const esp_lcd_dbi_io_config_t io_cfg = AXS15260_PANEL_IO_DBI_CONFIG();
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_dbi(dsi_bus, &io_cfg, &panel_io), TAG, "创建 DBI 命令接口失败");
    esp_lcd_dpi_panel_config_t dpi_cfg = AXS15260_452_1280_PANEL_60HZ_DPI_CONFIG(LCD_COLOR_PIXEL_FORMAT_RGB888);
    dpi_cfg.num_fbs = 2;
    dpi_cfg.in_color_format = LCD_COLOR_FMT_RGB888;
    dpi_cfg.out_color_format = LCD_COLOR_FMT_RGB888;
    const axs15260_vendor_config_t vendor_cfg = {
        .mipi_config = {.dsi_bus = dsi_bus, .dpi_config = &dpi_cfg, .lane_num = 2},
        .flags.use_mipi_interface = 1,
    };
    const esp_lcd_panel_dev_config_t dev_cfg = {
        .reset_gpio_num = LCD_RESET, .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 24, .vendor_config = (void *)&vendor_cfg,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_axs15260(panel_io, &dev_cfg, &control_panel), TAG, "创建 AXS15260 面板失败");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(control_panel), TAG, "初始化 AXS15260 面板失败");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_disp_on_off(control_panel, true), TAG, "打开 AXS15260 显示失败");
    dpi_panel = esp_lcd_axs15260_get_dpi_panel(control_panel);
    return dpi_panel ? ESP_OK : ESP_FAIL;
}

lv_display_t *bsp_display_start_with_config(const bsp_display_cfg_t *config)
{
    if (display) return display;
    if (!config || bsp_i2c_init() != ESP_OK) return NULL;
    esp_err_t e = panel_init();
    if (e != ESP_OK) { ESP_LOGE(TAG, "面板启动失败：%s", esp_err_to_name(e)); return NULL; }
    lvgl_port_cfg_t port_cfg = config->lvgl_port_cfg;
    if (port_cfg.task_stack < 16384) port_cfg.task_stack = 16384;
    e = lvgl_port_init(&port_cfg);
    if (e != ESP_OK) { ESP_LOGE(TAG, "LVGL 启动失败：%s", esp_err_to_name(e)); return NULL; }
    const lvgl_port_display_cfg_t disp_cfg = {
        .io_handle = panel_io, .panel_handle = dpi_panel, .control_handle = control_panel,
        .buffer_size = config->buffer_size, .double_buffer = config->double_buffer,
        .hres = BSP_LCD_H_RES, .vres = BSP_LCD_V_RES,
        .color_format = LV_COLOR_FORMAT_RGB888,
        .flags = {.buff_dma = false, .buff_spiram = true, .sw_rotate = true},
    };
    const lvgl_port_display_dsi_cfg_t dsi_cfg = {.flags.avoid_tearing = false};
    display = lvgl_port_add_disp_dsi(&disp_cfg, &dsi_cfg);
    if (!display) return NULL;
    e = touch_init();
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "触摸接入失败：%s", esp_err_to_name(e));
        lvgl_port_remove_disp(display); display = NULL;
        return NULL;
    }
    ESP_LOGI(TAG, "AXS15260D 显示已就绪：452x1280 RGB888，2 lane 1000Mbps，DPI 48MHz，双帧缓冲");
    return display;
}

lv_display_t *bsp_display_start(void)
{
    const bsp_display_cfg_t cfg = {
        .lvgl_port_cfg = ESP_LVGL_PORT_INIT_CONFIG(),
        .buffer_size = BSP_LCD_H_RES * CONFIG_BSP_LCD_DRAW_BUF_HEIGHT,
        .double_buffer = true,
        .flags = {.buff_spiram = true, .sw_rotate = true},
    };
    return bsp_display_start_with_config(&cfg);
}

bool bsp_display_lock(uint32_t timeout_ms) { return lvgl_port_lock(timeout_ms); }
void bsp_display_unlock(void) { lvgl_port_unlock(); }
void bsp_display_rotate(lv_display_t *disp, lv_display_rotation_t rotation) { lv_display_set_rotation(disp, rotation); }
lv_indev_t *bsp_display_get_input_dev(void) { return input; }

static esp_err_t audio_init(void)
{
    if (codec) return ESP_OK;
    ESP_RETURN_ON_ERROR(bsp_i2c_init(), TAG, "初始化音频 I2C 失败");
    const gpio_config_t pa_cfg = {.pin_bit_mask = 1ULL << AUDIO_PA, .mode = GPIO_MODE_OUTPUT};
    ESP_RETURN_ON_ERROR(gpio_config(&pa_cfg), TAG, "配置功放使能失败");
    gpio_set_level(AUDIO_PA, 0);
    i2s_chan_handle_t tx = NULL, rx = NULL;
    i2s_chan_config_t channel_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    channel_cfg.auto_clear = true;
    channel_cfg.dma_desc_num = 6;
    channel_cfg.dma_frame_num = 240;
    ESP_RETURN_ON_ERROR(i2s_new_channel(&channel_cfg, &tx, &rx), TAG, "创建双工 I2S 通道失败");
    const i2s_std_config_t standard_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(48000),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED, .bclk = GPIO_NUM_12, .ws = GPIO_NUM_10,
            .dout = GPIO_NUM_9, .din = GPIO_NUM_11,
        },
    };
    esp_err_t e = i2s_channel_init_std_mode(tx, &standard_cfg);
    if (e == ESP_OK) e = i2s_channel_init_std_mode(rx, &standard_cfg);
    if (e != ESP_OK) { i2s_del_channel(tx); i2s_del_channel(rx); return e; }
    audio_codec_i2s_cfg_t data_cfg = {.port = I2S_NUM_0, .tx_handle = tx, .rx_handle = rx};
    const audio_codec_data_if_t *data = audio_codec_new_i2s_data(&data_cfg);
    audio_codec_i2c_cfg_t ctrl_cfg = {.port = I2C_NUM_1, .addr = ES8389_CODEC_DEFAULT_ADDR, .bus_handle = codec_bus};
    const audio_codec_ctrl_if_t *ctrl = audio_codec_new_i2c_ctrl(&ctrl_cfg);
    const audio_codec_gpio_if_t *gpio = audio_codec_new_gpio();
    const audio_codec_if_t *device = NULL;
    if (!data || !ctrl || !gpio) { e = ESP_ERR_NO_MEM; goto fail; }
    es8389_codec_cfg_t device_cfg = {
        .ctrl_if = ctrl, .gpio_if = gpio, .codec_mode = ESP_CODEC_DEV_WORK_MODE_BOTH,
        .pa_pin = AUDIO_PA, .master_mode = false, .use_mclk = false, .no_dac_ref = true,
        .hw_gain = {.pa_voltage = 5.0f, .codec_dac_voltage = 3.3f},
    };
    device = es8389_codec_new(&device_cfg);
    if (!device) { e = ESP_FAIL; goto fail; }
    const esp_codec_dev_cfg_t cfg = {.dev_type = ESP_CODEC_DEV_TYPE_IN_OUT, .codec_if = device, .data_if = data};
    codec = esp_codec_dev_new(&cfg);
    if (!codec) { e = ESP_ERR_NO_MEM; goto fail; }
    ESP_LOGI(TAG, "ES8389 已创建：48kHz 双工，无 MCLK，BCLK12/WS10/DOUT9/DIN11，PA31");
    return ESP_OK;
fail:
    if (device) audio_codec_delete_codec_if(device);
    if (gpio) audio_codec_delete_gpio_if(gpio);
    if (ctrl) audio_codec_delete_ctrl_if(ctrl);
    if (data) audio_codec_delete_data_if(data);
    i2s_del_channel(tx);
    i2s_del_channel(rx);
    gpio_set_level(AUDIO_PA, 0);
    return e;
}

esp_codec_dev_handle_t bsp_audio_codec_speaker_init(void) { return audio_init() == ESP_OK ? codec : NULL; }
esp_codec_dev_handle_t bsp_audio_codec_microphone_init(void) { return audio_init() == ESP_OK ? codec : NULL; }

esp_err_t bsp_feature_enable(bsp_feature_t feature, bool enable)
{
    if (feature != BSP_FEATURE_USB) return ESP_ERR_NOT_SUPPORTED;
    if (!enable) return ESP_ERR_NOT_SUPPORTED;
    /* 两个 USB-C 的 CC 为下拉，原理图没有软件可控的主机 VBUS 开关。 */
    ESP_LOGW(TAG, "USB Host 数据接口启用；手机连接须使用已确认供电和角色的 USB Host 接线");
    return ESP_OK;
}

esp_err_t bsp_sdcard_mount(void)
{
    if (sdcard) return ESP_OK;
    const esp_vfs_fat_sdmmc_mount_config_t mount_cfg = {
        .format_if_mount_failed = false, .max_files = 4, .allocation_unit_size = 16 * 1024,
    };
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.max_freq_khz = SDMMC_FREQ_DEFAULT;
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 4;
    slot.clk = GPIO_NUM_43; slot.cmd = GPIO_NUM_44;
    slot.d0 = GPIO_NUM_39; slot.d1 = GPIO_NUM_40;
    slot.d2 = GPIO_NUM_41; slot.d3 = GPIO_NUM_42;
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
    esp_err_t e = esp_vfs_fat_sdmmc_mount(BSP_SD_MOUNT_POINT, &host, &slot, &mount_cfg, &sdcard);
    if (e != ESP_OK) sdcard = NULL;
    return e;
}

esp_err_t bsp_sdcard_unmount(void)
{
    if (!sdcard) return ESP_OK;
    esp_err_t e = esp_vfs_fat_sdcard_unmount(BSP_SD_MOUNT_POINT, sdcard);
    if (e == ESP_OK) sdcard = NULL;
    return e;
}
