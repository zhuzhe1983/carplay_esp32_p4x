/* SPDX-License-Identifier: GPL-3.0-or-later; test-only POSIX FreeRTOS seam. */
#pragma once
#include <pthread.h>
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>

typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_NO_MEM 0x101
#define ESP_LOGI(tag,...) do { (void)(tag); if(0) fprintf(stderr,__VA_ARGS__); } while(0)
#define MALLOC_CAP_INTERNAL 1
#define MALLOC_CAP_8BIT 2
#define pdPASS 1
#define portMAX_DELAY UINT32_MAX
#define pdMS_TO_TICKS(n) ((uint32_t)(n))
typedef uint32_t TickType_t;
typedef int BaseType_t;
typedef struct host_semaphore {
    pthread_mutex_t mutex;
    pthread_cond_t changed;
    unsigned value;
    bool dynamic;
} StaticSemaphore_t, *SemaphoreHandle_t;
typedef enum {eRunning,eSuspended} eTaskState;
typedef struct host_task *TaskHandle_t;
SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *);
SemaphoreHandle_t xSemaphoreCreateBinary(void);
int xSemaphoreTake(SemaphoreHandle_t,uint32_t);
int xSemaphoreGive(SemaphoreHandle_t);
void vSemaphoreDelete(SemaphoreHandle_t);
int xTaskCreateWithCaps(void (*)(void *),const char *,unsigned,void *,unsigned,TaskHandle_t *,unsigned);
TaskHandle_t xTaskGetCurrentTaskHandle(void);
TickType_t xTaskGetTickCount(void);
void vTaskDelay(TickType_t);
void vTaskSuspend(TaskHandle_t);
eTaskState eTaskGetState(TaskHandle_t);
void vTaskDeleteWithCaps(TaskHandle_t);

typedef struct airplay_rtsp_pairing { bool verified; } airplay_rtsp_pairing_t;
typedef enum {AIRPLAY_PAIR_VERIFY_OK,AIRPLAY_PAIR_VERIFY_STATE_ERROR} airplay_pair_verify_result_t;
airplay_pair_verify_result_t airplay_rtsp_pairing_derive_data_stream_keys(
    const airplay_rtsp_pairing_t *,const char *,size_t,uint8_t[32],uint8_t[32]);
bool net_port_local_address_native(struct sockaddr_storage *,socklen_t *,int,uint16_t);
uint32_t net_port_network_generation(void);
extern atomic_uint test_network_generation;
extern int test_address_family;
