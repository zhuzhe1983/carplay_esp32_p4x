// SPDX-License-Identifier: GPL-3.0-or-later
#include "corep4x_stackchan.h"
#include "bsp/board.h"
#include "esp_system.h"
#include "usb_probe.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_memory_utils.h"
#include "esp32p4/rom/cache.h"
#include "esp_timer.h"
#include "airplay_audio_packet.h"
#include "mbedtls/chachapoly.h"
#if COREP4X_C6_NETWORK
#include "corep4x_network.h"
#endif
#include <stdio.h>
#include <string.h>
#if CONFIG_COREP4X_USB_BT_PROBE
#include "usb_bt_host.h"
#if CONFIG_COREP4X_WIRELESS_CARPLAY
#include "corep4x_bt.h"
#include "corep4x_wireless.h"
#endif
#endif
/* Local synthetic packet benchmark: no live stream keys or speaker output. */
static void audio_benchmark(void)
{
    enum { payload = 1416, wire_size = payload + 36, rounds = 32 };
    uint8_t *wire = heap_caps_calloc(1, wire_size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    uint8_t *sealed = heap_caps_malloc(wire_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!wire || !sealed) { heap_caps_free(wire); heap_caps_free(sealed); printf("AUDIO_BENCH no_memory\n"); return; }
    const uint8_t key[32] = {0}, nonce[12] = {0};
    wire[0] = 0x80;
    mbedtls_chachapoly_context cipher;
    mbedtls_chachapoly_init(&cipher);
    int result = mbedtls_chachapoly_setkey(&cipher, key);
    if (!result) result = mbedtls_chachapoly_encrypt_and_tag(&cipher, payload, nonce,
        wire + 4, 8, wire + 12, wire + 12, wire + 12 + payload);
    mbedtls_chachapoly_free(&cipher);
    memcpy(sealed, wire, wire_size);
    uint64_t total = 0; uint32_t maximum = 0; unsigned completed = 0;
    for (; !result && completed < rounds; ++completed) {
        memcpy(wire, sealed, wire_size);
        airplay_audio_packet decoded;
        const int64_t before = esp_timer_get_time();
        result = airplay_audio_packet_decode(key, 2, wire, wire_size, &decoded);
        const uint32_t us = (uint32_t)(esp_timer_get_time() - before);
        total += us; if (us > maximum) maximum = us;
        if (!result && decoded.size != payload) result = -1;
        if (!result) for (unsigned i = 0; i < payload; ++i) if (decoded.pcm[i]) { result = -1; break; }
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    printf("AUDIO_BENCH ok=%d core=%d wire_rtc=%d stack_rtc=%d packets=%u frames=354 budget_us=7375 avg_us=%lu max_us=%lu\n",
        !result, xPortGetCoreID(), esp_ptr_in_rtc_dram_fast(wire), esp_ptr_in_rtc_dram_fast(&cipher), completed,
        (unsigned long)(total / (completed ? completed : 1)), (unsigned long)maximum);
    heap_caps_free(wire);
    heap_caps_free(sealed);
}
static void pinned_audio_benchmark(void *arg)
{
    audio_benchmark();
    xSemaphoreGive((SemaphoreHandle_t)arg);
    vTaskSuspend(NULL);
}
static void command(const char *line)
{
    esp_err_t e = ESP_OK;
    if (!strcmp(line,"sc audio bench")) { audio_benchmark(); return; }
    if (!strcmp(line,"sc audio memory")) {
        printf("AUDIO_MEMORY internal=%u dma_internal=%u dma_largest=%u rtc=%u\n",
            (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),
            (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_DMA|MALLOC_CAP_8BIT),
            (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_DMA|MALLOC_CAP_8BIT),
            (unsigned)heap_caps_get_free_size(MALLOC_CAP_RTCRAM|MALLOC_CAP_8BIT));
        const UBaseType_t count=uxTaskGetNumberOfTasks()+8;
        TaskStatus_t *tasks=heap_caps_calloc(count,sizeof(*tasks),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
        if (tasks) {
            const UBaseType_t used=uxTaskGetSystemState(tasks,count,NULL);
            for (UBaseType_t i=0;i<used;++i) {
                const char *name=tasks[i].pcTaskName;
                if (strstr(name,"audio") || strstr(name,"pcm_") || strstr(name,"h264") || strstr(name,"video") || strstr(name,"usb_probe")) {
                    printf("AUDIO_TASK_MEMORY task=%s stack_rtc=%d\n",name,esp_ptr_in_rtc_dram_fast(tasks[i].pxStackBase));
                }
            }
            heap_caps_free(tasks);
        }
        return;
    }
    if (!strcmp(line,"sc audio bench0") || !strcmp(line,"sc audio bench1")) {
        SemaphoreHandle_t done = xSemaphoreCreateBinary();
        if (done) {
            const int core = line[strlen(line)-1]-'0';
            TaskHandle_t benchmark=NULL;
            (void)xTaskCreatePinnedToCore(pinned_audio_benchmark,"audio_bench",4096,done,5,&benchmark,core);
            if (benchmark) {
                xSemaphoreTake(done,portMAX_DELAY);
                vTaskDelete(benchmark);
                vTaskDelay(pdMS_TO_TICKS(2));
            } else printf("AUDIO_BENCH no_task_memory\n");
            vSemaphoreDelete(done);
        }
        return;
    }
#if CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
    if (!strcmp(line,"sc tasks")) {
        const size_t size = (uxTaskGetNumberOfTasks() + 8u) * 128u;
        char *stats = heap_caps_calloc(1,size,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
        if (stats) { vTaskGetRunTimeStats(stats); printf("TASK_RUNTIME\n%s",stats); heap_caps_free(stats); }
        return;
    }
#endif
    if (!strcmp(line,"sc cache off")) { Cache_Disable_L2_Cache_Autoload(); printf("CACHE_PREFETCH disabled\n"); return; }
    if (!strcmp(line,"sc cache on")) { Cache_Enable_L2_Cache_Autoload(); printf("CACHE_PREFETCH enabled\n"); return; }
    if (!strcmp(line,"usb diag")) { tab5_usb_log_diagnostics(); return; }
    if (!strcmp(line,"usb port")) {
        printf("USB_PORT active=%s (a=USB-A HS, c=side Type-C FS; saved selection applies after restart)\n",
            bsp_usb_host_port()==BSP_USB_HOST_C?"c":"a");
        return;
    }
    if (!strcmp(line,"usb port a") || !strcmp(line,"usb port c")) {
        e=bsp_usb_host_save_port(line[9]=='c'?BSP_USB_HOST_C:BSP_USB_HOST_A);
        printf("USB_PORT save=%s %s\n",line+9,esp_err_to_name(e));
        if (e==ESP_OK) {
            (void)stackchan_set_mode(SC_STOP);
            vTaskDelay(pdMS_TO_TICKS(500));
            esp_restart();
        }
        return;
    }
#if CONFIG_COREP4X_USB_BT_PROBE
    if (!strcmp(line,"bt status")) {
        cp_usb_bt_status s; usb_bt_host_status(&s);
        const cp_bt_controller *c=&s.controller;
        printf("BT_STATUS state=%s addr=%u vid=%04x pid=%04x error=%d opcode=%04x hci_error=%02x manufacturer=%u hci=%u rev=%04x lmp=%u/%04x bd_addr=%02x:%02x:%02x:%02x:%02x:%02x classic=%d ssp=%d acl_size=%u acl_count=%u\n",
            usb_bt_host_state_name(s.state),s.address,s.vid,s.pid,s.error,s.opcode,s.hci_error,
            c->manufacturer,c->hci_version,c->hci_revision,c->lmp_version,c->lmp_subversion,
            c->address[0],c->address[1],c->address[2],c->address[3],c->address[4],c->address[5],
            c->classic,c->ssp,c->acl_size,c->acl_count);
#if CONFIG_COREP4X_WIRELESS_CARPLAY
        corep4x_bt_status host; corep4x_bt_get_status(&host);
        printf("BT_HOST state=%s ready=%u service=%u connected=%u pairing=%u number=%06lu bonds=%u error=%d epoch=%lu\n",
            corep4x_bt_state_name(host.state),host.host_ready,host.service_ready,host.connected,host.pairing_pending,
            (unsigned long)host.pairing_number,host.bonds,host.error,(unsigned long)host.generation);
        corep4x_wireless_status wireless; corep4x_wireless_get_status(&wireless);
        printf("WIRELESS_STATUS listening=%u bt_auth=%u credentials=%u start=%u tunnel=%u tunnel_auth=%u media=%u generation=%lu error=%d\n",
            wireless.listening,wireless.bluetooth_authenticated,wireless.credentials_sent,wireless.start_sent,wireless.tunnel_connected,
            wireless.tunnel_authenticated,wireless.media_active,(unsigned long)wireless.generation,wireless.error);
#endif
        return;
    }
#if CONFIG_COREP4X_WIRELESS_CARPLAY
    if (!strcmp(line,"bt confirm") || !strcmp(line,"bt reject")) {
        printf("BT_PAIR_DECISION accepted=%u\n",corep4x_bt_confirm(!strcmp(line,"bt confirm"))); return;
    }
#endif
#endif
    if (!strcmp(line, "sc diag")) {
        stackchan_diagnostic d; stackchan_get_diagnostic(&d);
        printf("SC_DIAG version=%lu tx=39 rx=12 baud=1000000 power_error=%d off_error=%d vm_out=%02x vm_in=%02x bat_mv=%d/%d bat_error=%d/%d shunt_ua=%d/%d\n",
            (unsigned long)d.version, d.power_error, d.off_error, d.vm_out, d.vm_in,
            d.battery_mv[0], d.battery_mv[1], d.battery_error[0], d.battery_error[1], d.shunt_ua[0], d.shunt_ua[1]);
        for (unsigned a = 0; a < 2; ++a) {
            const sc_link_diagnostic *l = &d.link[a];
            printf("SC_LINK id=%u raw=%d error=%d reg=%u rx_bytes=%u flags=%02x attempts=%u baud=%lu tx_edges=%d rx_edges=%d rx_after_tx=%d frame_errors=%u fifo_errors=%u data=", a + 1, l->raw, l->error, l->reg, l->count, l->flags, l->attempts,
                (unsigned long)l->baud,l->tx_edges,l->rx_edges,l->rx_after_tx,l->frame_errors,l->fifo_errors);
            for (unsigned b = 0; b < l->count && b < sizeof(l->bytes); ++b) printf("%02x", l->bytes[b]);
            printf("\n");
        }
        printf("SC_SEARCH queries=%u replies=%u",d.search_queries,d.search_count);
        for (unsigned i=0;i<d.search_count && i<sizeof(d.found)/sizeof(d.found[0]);++i) printf(" ID%u@%u",d.found[i].id,d.found[i].baud);
        printf("\n");
        return;
    }
    if (!strcmp(line, "sc status")) {
        stackchan_status s; stackchan_get_status(&s);
        printf("SC_STATUS {\"body\":%d,\"servos\":%d,\"touch\":%d,\"mode\":\"%s\",\"yaw\":%d,\"pitch\":%d,\"brightness\":%u,\"error\":%d,\"motor_test\":%d,\"test_only\":%d,\"usb_motion_blocked\":%d,\"pitch_min\":%d,\"pitch_max\":%d,\"pitch_zero\":%d,\"pitch_direction\":%d,\"calibration_released\":%d,\"test_state\":%d,\"raw\":[%d,%d]}\n", s.body,s.servos,s.touch,sc_mode_name(s.mode),s.yaw,s.pitch,s.limits.brightness,s.last_error,s.motor_test_enabled,s.motor_test_only,s.motion_usb_blocked,s.limits.pitch_min,s.limits.pitch_max,s.pitch_zero,s.pitch_direction,s.calibration_released,s.test_state,s.test_raw[0],s.test_raw[1]);
        return;
    }
#if COREP4X_C6_NETWORK
    if (!strcmp(line,"sc net")) { corep4x_network_log_diagnostics(); return; }
    if (!strcmp(line,"sc wifi")) {
        printf("SC_WIFI ready=%d ssid=%s password=%s url=%s\n",corep4x_network_ready(),corep4x_network_ssid(),corep4x_network_password(),corep4x_network_url());
        return;
    }
#endif
    if (!strncmp(line, "sc mode ",8)) {
        sc_mode mode;
        e = sc_mode_parse(line+8,&mode) ? stackchan_set_mode(mode) : ESP_ERR_INVALID_ARG;
    } else if (!strcmp(line,"sc stop")) e = stackchan_set_mode(SC_STOP);
    else if (!strcmp(line,"sc detect")) e = stackchan_test_detect();
    else if (!strcmp(line,"sc cal release")) e = stackchan_calibration_release();
    else if (!strcmp(line,"sc cal read")) e = stackchan_calibration_read();
    else if (!strncmp(line,"sc cal capture ",15)) {
        int direction;char extra;
        e=sscanf(line+15,"%d %c",&direction,&extra)==1 ? stackchan_calibration_capture(direction) : ESP_ERR_INVALID_ARG;
    }
    else if (!strcmp(line,"sc uartcheck")) e = stackchan_uart_check();
    else if (!strncmp(line,"sc rgb ",7)) {
        unsigned r,g,b;char extra;
        e=sscanf(line+7,"%u %u %u %c",&r,&g,&b,&extra)==3 && r<=255 && g<=255 && b<=255 ? stackchan_set_rgb(r,g,b) : ESP_ERR_INVALID_ARG;
    }
    else if (!strncmp(line,"sc brightness ",14)) {
        unsigned value;char extra;stackchan_status s;stackchan_get_status(&s);
        if(sscanf(line+14,"%u %c",&value,&extra)==1 && value<=100) {
            s.limits.brightness=value;e=stackchan_set_limits(&s.limits);
        } else e=ESP_ERR_INVALID_ARG;
    }
    else if (!strncmp(line,"sc pitchmin ",12)) {
        int value;char extra;stackchan_status s;stackchan_get_status(&s);
        if(sscanf(line+12,"%d %c",&value,&extra)==1) {
            s.limits.pitch_min=value;e=stackchan_set_limits(&s.limits);
        } else e=ESP_ERR_INVALID_ARG;
    }
    else if (!strncmp(line,"sc pose ",8)) {
        int yaw,pitch;char extra;
        e = sscanf(line+8,"%d %d %c",&yaw,&pitch,&extra)==2 ? stackchan_manual(yaw,pitch) : ESP_ERR_INVALID_ARG;
    } else if (!strncmp(line,"sc limits ",10)) {
        sc_limits l;char extra;
        e = sscanf(line+10,"%d %d %d %u %c",&l.yaw_limit,&l.pitch_min,&l.pitch_max,&l.brightness,&extra)==4 ? stackchan_set_limits(&l) : ESP_ERR_INVALID_ARG;
    } else return;
    printf("SC_RESULT %s %s\n",line,esp_err_to_name(e));
}
static void console(void *arg)
{
    (void)arg;
    char line[96];size_t used=0;
    for (;;) {
        uint8_t ch;
        if (usb_serial_jtag_read_bytes(&ch,1,pdMS_TO_TICKS(100))!=1) continue;
        if(ch=='\n' || ch=='\r') { if(used) { line[used]=0;command(line);used=0; } }
        else if(ch>=32 && ch<127) { if(used+1<sizeof(line)) line[used++]=(char)ch; else used=0; }
    }
}
void stackchan_console_start(void)
{
    usb_serial_jtag_driver_config_t cfg={.tx_buffer_size=8192,.rx_buffer_size=1024};
    esp_err_t e=usb_serial_jtag_driver_install(&cfg);
    if(e!=ESP_OK) { ESP_LOGW("STACKCHAN","USB console unavailable: %s",esp_err_to_name(e));return; }
    usb_serial_jtag_vfs_use_driver();
    if(xTaskCreate(console,"stackchan_console",4096,NULL,5,NULL)!=pdPASS) ESP_LOGW("STACKCHAN","console task unavailable");
}
