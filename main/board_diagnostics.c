// SPDX-License-Identifier: GPL-3.0-or-later
#include "board_diagnostics.h"
#include "sdkconfig.h"

#if CONFIG_SILA_BOARD_DIAGNOSTICS
#include <inttypes.h>
#include <stdlib.h>
#include "app_ui.h"
#include "core/video_decoder.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

extern const uint8_t fixture_start[] __asm__("_binary_high_fixture_bin_start");
extern const uint8_t fixture_end[] __asm__("_binary_high_fixture_bin_end");

static const char *TAG = "DIAGNOSTICS";

/* 与 tests/decoder/test_decoder.cpp 相同：逐平面有效像素计算 CRC，忽略步长填充。 */
static uint32_t frame_crc(const cp_i420 *frame)
{
    uint32_t crc = ~0u;
    for (unsigned plane = 0; plane < 3; ++plane) {
        const unsigned rows = plane ? (frame->height + 1) / 2 : frame->height;
        const unsigned columns = plane ? (frame->width + 1) / 2 : frame->width;
        for (unsigned y = 0; y < rows; ++y) {
            for (unsigned x = 0; x < columns; ++x) {
                crc ^= frame->planes[plane][(size_t)y * frame->stride[plane] + x];
                for (unsigned bit = 0; bit < 8; ++bit)
                    crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1)));
            }
        }
    }
    return ~crc;
}

esp_err_t sila_board_diagnostics(void)
{
    static bool ran;
    static esp_err_t previous_result = ESP_ERR_INVALID_STATE;
    if (ran) return previous_result;
    ran = true;
    const int64_t started = esp_timer_get_time();
    esp_err_t result = ESP_FAIL;
    cp_decoder *decoder = NULL;
    uint8_t *packed = NULL;
    bool presented = false;
    const size_t packed_bytes = 160u * 96u * 3u / 2u;
    const size_t fixture_bytes = (size_t)(fixture_end - fixture_start);
    ESP_LOGW(TAG, "开始硬件自检：内置 160x96 样本，不是手机画面，不代表 CarPlay 连接成功");
    decoder = cp_decoder_create(160, 96);
    if (!decoder) {
        ESP_LOGE(TAG, "创建样本解码器失败");
        result = ESP_ERR_NO_MEM;
        goto done;
    }
    cp_i420 frame={0};
    const int64_t decode_started = esp_timer_get_time();
    const cp_decode_result decoded = cp_decoder_decode(decoder, fixture_start, fixture_bytes, 0, &frame);
    const int64_t decode_us = esp_timer_get_time() - decode_started;
    if (decoded != CP_DECODE_FRAME || frame.width != 160 || frame.height != 96) {
        ESP_LOGE(TAG, "样本解码失败：result=%d，size=%ux%u", decoded, frame.width, frame.height);
        result = ESP_ERR_INVALID_RESPONSE;
        goto done;
    }
    const uint32_t crc = frame_crc(&frame);
    if (crc != 0xf0cd6fba) {
        ESP_LOGE(TAG, "样本 CRC 不匹配：actual=%08" PRIx32 " expected=f0cd6fba", crc);
        result = ESP_ERR_INVALID_CRC;
        goto done;
    }
    ESP_LOGI(TAG, "H.264 样本解码及平面 CRC 通过：160x96，crc=%08" PRIx32 ", decode_us=%" PRIi64,
             crc, decode_us);
    packed = heap_caps_aligned_alloc(16, packed_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!packed) {
        ESP_LOGE(TAG, "分配样本 PPA 缓冲失败：bytes=%u", (unsigned)packed_bytes);
        result = ESP_ERR_NO_MEM;
        goto done;
    }
    if (!cp_i420_pack(&frame, packed, packed_bytes, 0)) {
        ESP_LOGE(TAG, "样本 YUV420 打包失败");
        result = ESP_ERR_INVALID_RESPONSE;
        goto done;
    }
    const int64_t present_started = esp_timer_get_time();
    if (!tab5_ui_frame(packed, 160, 96)) {
        ESP_LOGE(TAG, "样本 PPA 转换或 DPI 提交失败");
        result = ESP_FAIL;
        goto done;
    }
    presented = true;
    ESP_LOGI(TAG, "样本 PPA/显示提交通过：present_us=%" PRIi64 "；仅为 160x96 单帧自检，未测 CarPlay 帧率",
             esp_timer_get_time() - present_started);
    vTaskDelay(pdMS_TO_TICKS(1000));
    result = ESP_OK;
done:
    if (presented) tab5_ui_clear();
    free(packed);
    cp_decoder_destroy(decoder);
    previous_result = result;
    ESP_LOGI(TAG, "硬件样本自检结束：result=%s elapsed_us=%" PRIi64 "，已返回等待连接界面",
             esp_err_to_name(result), esp_timer_get_time() - started);
    return result;
}
#else
esp_err_t sila_board_diagnostics(void) { return ESP_ERR_NOT_SUPPORTED; }
#endif
