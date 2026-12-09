// SPDX-License-Identifier: GPL-3.0-or-later
#include "usb_bt_transport_owner.h"
#include "usb_bt_host.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include <string.h>
#define RX_SLOTS 32
#define TX_SLOTS 16
#define CHUNK_MAX 512
typedef struct { uint32_t epoch; uint16_t size; uint8_t type, bytes[CHUNK_MAX]; } rx_chunk;
static QueueHandle_t rx_queue,tx_queue;
static StaticQueue_t rx_meta,tx_meta;
static SemaphoreHandle_t callback_mutex,tx_mutex;
static cp_bt_tx_packet *tx_scratch;
static portMUX_TYPE lock=portMUX_INITIALIZER_UNLOCKED;
static usb_host_client_handle_t owner;
static cp_usb_bt_transport_callbacks callbacks;
static void *callback_context;
static bool ready,active,disconnect_pending,available_pending;
static uint32_t epoch;
static TaskHandle_t worker;
static cp_bt_packet_stream event_stream,acl_stream;
static bool deliver(void *unused, const uint8_t *p, size_t n)
{
    (void)unused;
    return !callbacks.receive || callbacks.receive(callback_context,p,n)==0;
}
static void receive_task(void *unused)
{
    (void)unused; rx_chunk chunk; uint32_t parsed_epoch=0;
    for (;;) {
        const bool received=xQueueReceive(rx_queue,&chunk,pdMS_TO_TICKS(10))==pdTRUE;
        xSemaphoreTake(callback_mutex,portMAX_DELAY);
        portENTER_CRITICAL(&lock);
        const bool is_active=active, disconnected=disconnect_pending, available=available_pending;
        const uint32_t current_epoch=epoch;
        disconnect_pending=false; available_pending=false;
        portEXIT_CRITICAL(&lock);
        if (disconnected && is_active && callbacks.disconnected) callbacks.disconnected(callback_context);
        if (is_active && !disconnected) {
            if (current_epoch!=parsed_epoch) {
                parsed_epoch=current_epoch;
                cp_bt_packet_stream_init(&event_stream,4); cp_bt_packet_stream_init(&acl_stream,2);
            }
            if (received && chunk.epoch==current_epoch) {
                cp_bt_packet_stream *s=chunk.type==4?&event_stream:&acl_stream;
                if (!cp_bt_packet_stream_feed(s,chunk.bytes,chunk.size,deliver,NULL)) {
                    ESP_LOGE("USB_BT","Invalid or unaccepted controller packet; closing transport");
                    portENTER_CRITICAL(&lock); ready=false; portEXIT_CRITICAL(&lock);
                    if (callbacks.disconnected) callbacks.disconnected(callback_context);
                }
            }
            if (available && callbacks.send_available) callbacks.send_available(callback_context);
        }
        xSemaphoreGive(callback_mutex);
    }
}
esp_err_t usb_bt_host_transport_start(const cp_usb_bt_transport_callbacks *cb, void *ctx)
{
    if (!cb || !cb->receive) return ESP_ERR_INVALID_ARG;
    if (!callback_mutex) {
        uint8_t *rx=heap_caps_malloc(RX_SLOTS*sizeof(rx_chunk),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
        uint8_t *tx=heap_caps_malloc(TX_SLOTS*sizeof(cp_bt_tx_packet),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
        callback_mutex=xSemaphoreCreateMutex(); tx_mutex=xSemaphoreCreateMutex();
        tx_scratch=heap_caps_malloc(sizeof(*tx_scratch),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
        if (!rx || !tx || !callback_mutex || !tx_mutex || !tx_scratch) { heap_caps_free(rx); heap_caps_free(tx); heap_caps_free(tx_scratch); if(callback_mutex) vSemaphoreDelete(callback_mutex); if(tx_mutex) vSemaphoreDelete(tx_mutex); callback_mutex=NULL; return ESP_ERR_NO_MEM; }
        rx_queue=xQueueCreateStatic(RX_SLOTS,sizeof(rx_chunk),rx,&rx_meta);
        tx_queue=xQueueCreateStatic(TX_SLOTS,sizeof(cp_bt_tx_packet),tx,&tx_meta);
        if (xTaskCreate(receive_task,"bt_usb_rx",4096,NULL,8,&worker)!=pdPASS) return ESP_ERR_NO_MEM;
    }
    if (!worker) return ESP_ERR_NO_MEM;
    xSemaphoreTake(callback_mutex,portMAX_DELAY);
    portENTER_CRITICAL(&lock);
    const bool can_start=ready&&!active;
    if (can_start) { callbacks=*cb; callback_context=ctx; active=true; ++epoch; disconnect_pending=false; available_pending=true; }
    portEXIT_CRITICAL(&lock);
    xSemaphoreGive(callback_mutex);
    if (!can_start) return ESP_ERR_INVALID_STATE;
    usb_host_client_unblock(owner); return ESP_OK;
}
void usb_bt_host_transport_stop(void)
{
    portENTER_CRITICAL(&lock); active=false; ++epoch; portEXIT_CRITICAL(&lock);
    if (!callback_mutex) return;
    /* A callback may be inside the stack; do not deinit its target until it returns. */
    xSemaphoreTake(callback_mutex,portMAX_DELAY);
    memset(&callbacks,0,sizeof(callbacks)); callback_context=NULL;
    xQueueReset(rx_queue); xQueueReset(tx_queue);
    xSemaphoreGive(callback_mutex);
}
void usb_bt_transport_set_ready(usb_host_client_handle_t client, bool value)
{
    portENTER_CRITICAL(&lock); owner=client; if(ready&&!value&&active) disconnect_pending=true; ready=value; portEXIT_CRITICAL(&lock);
}
bool usb_bt_transport_active(void)
{
    portENTER_CRITICAL(&lock); bool result=ready&&active; portEXIT_CRITICAL(&lock); return result;
}
bool usb_bt_host_transport_can_send(void)
{
    return usb_bt_transport_active()&&tx_queue&&uxQueueSpacesAvailable(tx_queue)>0;
}
bool usb_bt_host_transport_send(const uint8_t *p, uint16_t size)
{
    if (!cp_bt_h4_valid_tx(p,size) || !usb_bt_host_transport_can_send()) return false;
    /* Host HCI calls are serialized by BTU; queue storage owns the copy. */
    xSemaphoreTake(tx_mutex,portMAX_DELAY);
    portENTER_CRITICAL(&lock); tx_scratch->epoch=epoch; portEXIT_CRITICAL(&lock);
    tx_scratch->size=size; memcpy(tx_scratch->data,p,size);
    const bool accepted=xQueueSend(tx_queue,tx_scratch,0)==pdTRUE;
    xSemaphoreGive(tx_mutex);
    if (!accepted) return false;
    usb_host_client_unblock(owner); return true;
}
bool usb_bt_transport_tx_take(cp_bt_tx_packet *p)
{
    while(usb_bt_transport_active() && xQueueReceive(tx_queue,p,0)==pdTRUE)
        if(usb_bt_transport_tx_current(p)) return true;
    return false;
}
bool usb_bt_transport_tx_current(const cp_bt_tx_packet *p)
{
    portENTER_CRITICAL(&lock); bool valid=active&&ready&&p&&p->epoch==epoch; portEXIT_CRITICAL(&lock); return valid;
}
void usb_bt_transport_tx_returned(void)
{
    portENTER_CRITICAL(&lock); available_pending=true; portEXIT_CRITICAL(&lock);
}
bool usb_bt_transport_rx_room(void)
{
    /* Reserve slots for both event and ACL transfers already in flight. */
    return usb_bt_transport_active()&&uxQueueSpacesAvailable(rx_queue)>=4;
}
bool usb_bt_transport_rx(uint8_t type, const uint8_t *p, size_t size)
{
    if (!usb_bt_transport_active()) return true; /* Old lifecycle completion. */
    if (size>CHUNK_MAX || (!p&&size) || (type!=2&&type!=4)) return false;
    if (!size) return true;
    rx_chunk chunk; chunk.type=type; chunk.size=size;
    portENTER_CRITICAL(&lock); chunk.epoch=epoch; portEXIT_CRITICAL(&lock);
    memcpy(chunk.bytes,p,size);
    return xQueueSend(rx_queue,&chunk,0)==pdTRUE;
}
