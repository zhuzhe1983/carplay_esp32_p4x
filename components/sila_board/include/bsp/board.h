// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "bsp/board_config.h"
#include <stdbool.h>
#include <stdint.h>
#include "driver/i2c_master.h"
#include "esp_err.h"
#include "esp_codec_dev.h"
#include "esp_lvgl_port.h"
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BSP_SD_MOUNT_POINT "/sdcard"

typedef struct {
    lvgl_port_cfg_t lvgl_port_cfg;
    uint32_t buffer_size;
    bool double_buffer;
    struct {
        bool buff_dma;
        bool buff_spiram;
        bool sw_rotate;
    } flags;
} bsp_display_cfg_t;

typedef enum { BSP_FEATURE_USB } bsp_feature_t;

esp_err_t bsp_i2c_init(void);
/* Shared board peripheral I2C bus; pins depend on the selected board. */
i2c_master_bus_handle_t bsp_i2c_get_handle(void);
lv_display_t *bsp_display_start_with_config(const bsp_display_cfg_t *config);
lv_display_t *bsp_display_start(void);
bool bsp_display_lock(uint32_t timeout_ms);
void bsp_display_unlock(void);
void bsp_display_rotate(lv_display_t *display, lv_display_rotation_t rotation);
lv_indev_t *bsp_display_get_input_dev(void);
esp_err_t bsp_display_brightness_set(int brightness);
esp_codec_dev_handle_t bsp_audio_codec_speaker_init(void);
esp_codec_dev_handle_t bsp_audio_codec_microphone_init(void);
esp_err_t bsp_feature_enable(bsp_feature_t feature, bool enable);
#if CONFIG_BOARD_M5STACK_COREP4X
typedef enum { BSP_USB_HOST_A=0, BSP_USB_HOST_C=1 } bsp_usb_host_port_t;
/* Active port is read once at boot. Saving another port applies after restart. */
bsp_usb_host_port_t bsp_usb_host_port(void);
esp_err_t bsp_usb_host_save_port(bsp_usb_host_port_t port);
/* IOE register readback only; enable bits do not measure actual USB VBUS. */
typedef struct { uint16_t mode,output,input,pullup,pulldown,drive; } bsp_usb_power_diagnostic;
esp_err_t bsp_usb_host_power_diagnostic(bsp_usb_power_diagnostic *out);
#endif
esp_err_t bsp_sdcard_mount(void);
esp_err_t bsp_sdcard_unmount(void);

#ifdef __cplusplus
}
#endif
