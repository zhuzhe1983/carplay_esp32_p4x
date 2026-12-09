// SPDX-License-Identifier: GPL-3.0-or-later
#include "corep4x_bt.h"
#include "corep4x_bt_sdp.h"
#include "usb_bt_transport.h"
#include "esp_bluedroid_hci.h"
#include "esp_bt_main.h"
#include "esp_gap_bt_api.h"
#include "esp_spp_api.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include <limits.h>
#include <string.h>

#define RX_BYTES 256
#define RX_DEPTH 16
#define TX_BYTES 2048
#define TX_DEPTH 4
#define EVENT_DEPTH 32
#define STEP_TIMEOUT_US 5000000LL
#define PAIR_TIMEOUT_US 60000000LL

static const char *TAG = "CoreP4X_BT";
typedef enum {
    EV_SPP_INIT, EV_SPP_START, EV_SPP_UNINIT, EV_SPP_CLOSE, EV_SPP_WRITE,
    EV_SPP_CONG, EV_REJECT, EV_CONFIRM, EV_PIN, EV_PASSKEY, EV_AUTH, EV_BONDS
} event_kind;
typedef struct {
    event_kind kind;
    uint32_t host_epoch, generation, handle, ticket;
    int value;
    bool flag;
    uint8_t address[6];
} event;
typedef struct { uint32_t generation; uint16_t size; uint8_t data[RX_BYTES]; } rx_chunk;
typedef struct { uint32_t generation; uint16_t size; uint8_t data[TX_BYTES]; } tx_job;
typedef enum { SPP_OFF, SPP_INIT_WAIT, SPP_IAP_WAIT, SPP_CP_WAIT, SDP_WAIT, SPP_ACTIVE } service_stage;

static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static corep4x_bt_status view;
static QueueHandle_t events, rx_queue, tx_queue;
static SemaphoreHandle_t reader_mutex, writer_mutex;
static TaskHandle_t manager_task;
static bool initialized, desired, hci_live, profile_callbacks, stopping, radio_suspended;
static bool transport_lost, full_fault, flush_pending;
static uint32_t host_epoch, connection_handle, disconnect_handle;
static uint32_t pair_ticket;
static uint8_t pair_address[6];
static int64_t pair_deadline;
static esp_bluedroid_hci_driver_callbacks_t host_callbacks;
/* Manager-owned state. Payloads live outside the manager task's stack. */
static bool transport_started, spp_requested, spp_initialized;
static service_stage stage;
static uint8_t server_scn[2];
static int64_t stage_deadline;
static int64_t write_deadline;
static tx_job outgoing;
static tx_job write_staging; /* Protected by writer_mutex, never a 2 KiB caller local. */
static size_t outgoing_offset, sent_size;
static bool write_waiting, write_ack, congested;
static rx_chunk read_cache;
static size_t read_offset;

static void wake_manager(void) { if (manager_task) xTaskNotifyGive(manager_task); }
static uint32_t bump_generation_locked(void)
{
    if (++view.generation == 0) ++view.generation;
    return view.generation;
}
static void invalidate_locked(void)
{
    view.connected = false;
    connection_handle = 0;
    bump_generation_locked();
    flush_pending = true;
    if (!view.pairing_pending) memset(view.peer_addr, 0, sizeof(view.peer_addr));
}
static void fail_host(esp_err_t error)
{
    portENTER_CRITICAL(&lock);
    view.error = error; full_fault = true;
    portEXIT_CRITICAL(&lock);
    wake_manager();
}
static void fail_stream_generation(esp_err_t error, uint32_t expected_generation)
{
    portENTER_CRITICAL(&lock);
    if (!expected_generation || expected_generation == view.generation) {
        view.error = error;
        if (view.connected) { disconnect_handle = connection_handle; invalidate_locked(); }
    }
    portEXIT_CRITICAL(&lock);
    wake_manager();
}
static void fail_stream(esp_err_t error) { fail_stream_generation(error, 0); }
static bool post(event *message)
{
    if (xQueueSend(events, message, 0) == pdTRUE) { wake_manager(); return true; }
    fail_host(ESP_ERR_NO_MEM); /* Losing a lifecycle/ack event is never silent. */
    return false;
}
static bool begin_profile_event(event *message, event_kind kind)
{
    memset(message, 0, sizeof(*message));
    portENTER_CRITICAL(&lock);
    bool accept = profile_callbacks;
    message->host_epoch = host_epoch;
    message->generation = view.generation;
    message->kind = kind;
    portEXIT_CRITICAL(&lock);
    return accept;
}

/* Transport callbacks run on the adapter worker, never USB event owner/ISR. */
static int receive_h4(void *context, const uint8_t *packet, uint16_t size)
{
    int (*receive)(uint8_t *, uint16_t) = NULL;
    portENTER_CRITICAL(&lock);
    if (hci_live && host_epoch == (uint32_t)(uintptr_t)context)
        receive = host_callbacks.notify_host_recv;
    portEXIT_CRITICAL(&lock);
    /* Before register_host_callback, no host command has been issued. Ignore
     * unsolicited controller traffic; delivering into a missing stack fails. */
    return receive ? receive((uint8_t *)packet, size) : 0;
}
static void available_h4(void *context)
{
    void (*available)(void) = NULL;
    portENTER_CRITICAL(&lock);
    if (hci_live && host_epoch == (uint32_t)(uintptr_t)context)
        available = host_callbacks.notify_host_send_available;
    portEXIT_CRITICAL(&lock);
    if (available) available();
}
static void disconnected_h4(void *context)
{
    portENTER_CRITICAL(&lock);
    if (host_epoch == (uint32_t)(uintptr_t)context) {
        transport_lost = true; hci_live = false;
        view.host_ready = false; view.service_ready = false;
        view.pairing_pending = false;
        view.state = COREP4X_BT_STOPPING;
        invalidate_locked();
    }
    portEXIT_CRITICAL(&lock);
    wake_manager();
}
static bool hci_can_send(void)
{
    portENTER_CRITICAL(&lock); bool live = hci_live; portEXIT_CRITICAL(&lock);
    return live && usb_bt_host_transport_can_send();
}
static void send_h4(uint8_t *packet, uint16_t size)
{
    if (!usb_bt_host_transport_send(packet, size)) {
        portENTER_CRITICAL(&lock); bool report = !stopping && !transport_lost; portEXIT_CRITICAL(&lock);
        if (report) fail_host(ESP_ERR_INVALID_STATE);
    }
}
static esp_err_t register_h4(const esp_bluedroid_hci_driver_callbacks_t *callbacks)
{
    if (!callbacks || !callbacks->notify_host_recv || !callbacks->notify_host_send_available)
        return ESP_ERR_INVALID_ARG;
    portENTER_CRITICAL(&lock); host_callbacks = *callbacks; portEXIT_CRITICAL(&lock);
    return ESP_OK;
}

static void gap_callback(esp_bt_gap_cb_event_t kind, esp_bt_gap_cb_param_t *parameter)
{
    event message;
    if (!parameter || !begin_profile_event(&message, EV_BONDS)) return;
    switch (kind) {
    case ESP_BT_GAP_CFM_REQ_EVT:
        portENTER_CRITICAL(&lock);
        if (desired && view.service_ready && !stopping) {
            view.pairing_pending = true;
            view.pairing_number = parameter->cfm_req.num_val;
            memcpy(pair_address, parameter->cfm_req.bda, 6);
            memcpy(view.peer_addr, pair_address, 6);
            if (++pair_ticket == 0) ++pair_ticket;
            pair_deadline = esp_timer_get_time() + PAIR_TIMEOUT_US;
        } else {
            message.kind = EV_CONFIRM;
            message.flag = false;
            memcpy(message.address, parameter->cfm_req.bda, 6);
        }
        portEXIT_CRITICAL(&lock);
        /* Normal numeric comparison stays pending until corep4x_bt_confirm(). */
        if (message.kind == EV_CONFIRM) post(&message);
        wake_manager();
        break;
    case ESP_BT_GAP_PIN_REQ_EVT:
        message.kind = EV_PIN; memcpy(message.address, parameter->pin_req.bda, 6); post(&message); break;
    case ESP_BT_GAP_KEY_REQ_EVT:
        message.kind = EV_PASSKEY; memcpy(message.address, parameter->key_req.bda, 6); post(&message); break;
    case ESP_BT_GAP_KEY_NOTIF_EVT:
        portENTER_CRITICAL(&lock); view.pairing_number = parameter->key_notif.passkey; portEXIT_CRITICAL(&lock);
        break;
    case ESP_BT_GAP_AUTH_CMPL_EVT:
        message.kind = EV_AUTH; message.value = parameter->auth_cmpl.stat;
        memcpy(message.address, parameter->auth_cmpl.bda, 6); post(&message); break;
    case ESP_BT_GAP_REMOVE_BOND_DEV_COMPLETE_EVT:
        post(&message); break;
    default: break;
    }
}

static void spp_callback(esp_spp_cb_event_t kind, esp_spp_cb_param_t *parameter)
{
    event message;
    if (!parameter || !begin_profile_event(&message, EV_BONDS)) return;
    switch (kind) {
    case ESP_SPP_INIT_EVT:
        message.kind = EV_SPP_INIT; message.value = parameter->init.status; post(&message); break;
    case ESP_SPP_START_EVT:
        message.kind = EV_SPP_START; message.value = parameter->start.status;
        message.handle = parameter->start.handle;
        message.ticket = parameter->start.scn; post(&message); break;
    case ESP_SPP_UNINIT_EVT:
        message.kind = EV_SPP_UNINIT; message.value = parameter->uninit.status; post(&message); break;
    case ESP_SPP_SRV_OPEN_EVT: {
        bool accepted = false;
        portENTER_CRITICAL(&lock);
        if (parameter->srv_open.status == ESP_SPP_SUCCESS && view.host_ready && desired &&
            view.service_ready && !view.connected && !disconnect_handle && !flush_pending && !stopping) {
            bump_generation_locked();
            connection_handle = parameter->srv_open.handle;
            view.connected = true;
            view.error = ESP_OK;
            memcpy(view.peer_addr, parameter->srv_open.rem_bda, 6);
            accepted = true;
        }
        portEXIT_CRITICAL(&lock);
        if (!accepted && parameter->srv_open.status == ESP_SPP_SUCCESS) {
            message.kind = EV_REJECT; message.handle = parameter->srv_open.handle; post(&message);
        }
        wake_manager();
        break;
    }
    case ESP_SPP_CLOSE_EVT:
        portENTER_CRITICAL(&lock);
        if (view.connected && connection_handle == parameter->close.handle) invalidate_locked();
        portEXIT_CRITICAL(&lock);
        message.kind = EV_SPP_CLOSE; message.handle = parameter->close.handle; post(&message); break;
    case ESP_SPP_DATA_IND_EVT: {
        uint32_t generation;
        portENTER_CRITICAL(&lock);
        bool accept = view.connected && desired && !stopping &&
                      connection_handle == parameter->data_ind.handle;
        generation = view.generation;
        portEXIT_CRITICAL(&lock);
        if (!accept) break;
        if (parameter->data_ind.status != ESP_SPP_SUCCESS || !parameter->data_ind.data) {
            fail_stream_generation(ESP_ERR_INVALID_RESPONSE, generation); break;
        }
        size_t offset = 0;
        while (offset < parameter->data_ind.len) {
            rx_chunk chunk = {.generation = generation};
            size_t remaining = parameter->data_ind.len - offset;
            chunk.size = remaining < RX_BYTES ? remaining : RX_BYTES;
            memcpy(chunk.data, parameter->data_ind.data + offset, chunk.size);
            if (xQueueSend(rx_queue, &chunk, 0) != pdTRUE) {
                fail_stream_generation(ESP_ERR_NO_MEM, generation); break; /* No silent byte-stream loss. */
            }
            offset += chunk.size;
        }
        break;
    }
    case ESP_SPP_WRITE_EVT:
        message.kind = EV_SPP_WRITE; message.handle = parameter->write.handle;
        message.value = parameter->write.status;
        message.ticket = parameter->write.len;
        message.flag = parameter->write.cong; post(&message); break;
    case ESP_SPP_CONG_EVT:
        message.kind = EV_SPP_CONG; message.handle = parameter->cong.handle;
        message.flag = parameter->cong.cong; post(&message); break;
    default: break;
    }
}

static void clear_stream_queues(void)
{
    xQueueReset(rx_queue); xQueueReset(tx_queue);
    memset(&outgoing, 0, sizeof(outgoing));
    outgoing_offset = sent_size = 0;
    write_waiting = write_ack = congested = false;
    portENTER_CRITICAL(&lock); flush_pending = false; portEXIT_CRITICAL(&lock);
    /* read_cache is reader-owned; its generation makes any remainder stale. */
}
static void start_server(const char *name)
{
    const esp_spp_start_srv_cfg_t cfg = {
        .local_scn = 0, .create_spp_record = false,
        .sec_mask = ESP_SPP_SEC_AUTHENTICATE | ESP_SPP_SEC_ENCRYPT,
        .role = ESP_SPP_ROLE_SLAVE, .name = name,
    };
    esp_err_t rc = esp_spp_start_srv_with_cfg(&cfg);
    if (rc != ESP_OK) fail_host(rc);
    stage_deadline = esp_timer_get_time() + STEP_TIMEOUT_US;
}
static void update_bonds(void)
{
    int count = esp_bt_gap_get_bond_device_num();
    portENTER_CRITICAL(&lock); view.bonds = count > 0 ? (unsigned)count : 0; portEXIT_CRITICAL(&lock);
}
static void handle_event(const event *message)
{
    if (message->host_epoch != host_epoch) return;
    switch (message->kind) {
    case EV_SPP_INIT:
        if (message->value != ESP_SPP_SUCCESS) { fail_host(ESP_FAIL); break; }
        spp_initialized = true;
        if (stage == SPP_INIT_WAIT) { stage = SPP_IAP_WAIT; start_server("Wireless iAP"); }
        break;
    case EV_SPP_START:
        if (message->value != ESP_SPP_SUCCESS || !message->ticket || message->ticket > 30) {
            fail_host(ESP_FAIL); break;
        }
        if (stage == SPP_IAP_WAIT) {
            server_scn[0] = message->ticket; stage = SPP_CP_WAIT; start_server("CarPlay");
        } else if (stage == SPP_CP_WAIT) {
            server_scn[1] = message->ticket;
            esp_err_t rc = corep4x_bt_sdp_request(true, server_scn[0], server_scn[1]);
            if (rc != ESP_OK) fail_host(rc);
            else { stage = SDP_WAIT; stage_deadline = esp_timer_get_time() + STEP_TIMEOUT_US; }
        }
        break;
    case EV_SPP_UNINIT:
        spp_initialized = spp_requested = false; break;
    case EV_REJECT:
        esp_spp_disconnect(message->handle); break;
    case EV_CONFIRM: {
        bool valid = message->ticket == 0;
        bool accept = false;
        portENTER_CRITICAL(&lock);
        if (view.pairing_pending && pair_ticket == message->ticket &&
            !memcmp(message->address, pair_address, 6)) {
            valid = true; view.pairing_pending = false;
        }
        accept = message->flag && desired && view.service_ready && !stopping;
        portEXIT_CRITICAL(&lock);
        if (valid) esp_bt_gap_ssp_confirm_reply((uint8_t *)message->address, accept);
        break;
    }
    case EV_PIN: {
        esp_bt_pin_code_t unused = {0};
        esp_bt_gap_pin_reply((uint8_t *)message->address, false, 0, unused);
        break; /* This DisplayYesNo backend has no legacy PIN entry UI. */
    }
    case EV_PASSKEY:
        esp_bt_gap_ssp_passkey_reply((uint8_t *)message->address, false, 0); break;
    case EV_AUTH:
        portENTER_CRITICAL(&lock);
        if (!memcmp(pair_address, message->address, 6)) view.pairing_pending = false;
        if (message->value != ESP_BT_STATUS_SUCCESS) view.error = ESP_FAIL;
        portEXIT_CRITICAL(&lock);
        update_bonds(); break;
    case EV_BONDS: update_bonds(); break;
    case EV_SPP_WRITE: {
        portENTER_CRITICAL(&lock); uint32_t handle = connection_handle; portEXIT_CRITICAL(&lock);
        if (write_waiting && message->handle == handle && message->generation == outgoing.generation) {
            if (message->value != ESP_SPP_SUCCESS || message->ticket != sent_size) fail_stream(ESP_FAIL);
            else { write_ack = true; congested = message->flag; }
        }
        break;
    }
    case EV_SPP_CONG: {
        portENTER_CRITICAL(&lock);
        uint32_t handle = connection_handle, generation = view.generation;
        portEXIT_CRITICAL(&lock);
        if (message->handle == handle && message->generation == generation)
            congested = message->flag;
        break;
    }
    case EV_SPP_CLOSE: break; /* Callback already fenced the stream. */
    }
}

static void advance_tx(void)
{
    portENTER_CRITICAL(&lock);
    bool connected = view.connected && desired && !stopping;
    uint32_t generation = view.generation, handle = connection_handle;
    portEXIT_CRITICAL(&lock);
    if (!connected) return;
    if (outgoing.size && outgoing.generation != generation) {
        memset(&outgoing, 0, sizeof(outgoing));
        outgoing_offset = 0; write_waiting = write_ack = congested = false;
    }
    if (write_waiting) {
        if (esp_timer_get_time() >= write_deadline) { fail_stream(ESP_ERR_TIMEOUT); return; }
        if (!write_ack || congested) return;
        outgoing_offset += sent_size;
        write_waiting = write_ack = false;
        if (outgoing_offset == outgoing.size) { outgoing.size = 0; outgoing_offset = 0; }
    }
    if (!outgoing.size) {
        while (xQueueReceive(tx_queue, &outgoing, 0) == pdTRUE) {
            if (outgoing.generation == generation) break;
            outgoing.size = 0;
        }
    }
    if (!outgoing.size || congested) return;
    size_t remaining = outgoing.size - outgoing_offset;
    sent_size = remaining < ESP_SPP_MAX_MTU ? remaining : ESP_SPP_MAX_MTU;
    write_waiting = true; write_ack = false;
    write_deadline = esp_timer_get_time() + 10000000LL;
    esp_err_t rc = esp_spp_write(handle, sent_size, outgoing.data + outgoing_offset);
    if (rc != ESP_OK) { write_waiting = false; fail_stream(rc); }
}

static bool wait_sdp(int64_t deadline)
{
    corep4x_bt_sdp_status sdp;
    do {
        corep4x_bt_sdp_get_status(&sdp);
        if (!sdp.pending) return true;
        vTaskDelay(pdMS_TO_TICKS(10));
    } while (esp_timer_get_time() < deadline);
    return false;
}
static bool stop_host(void)
{
    portENTER_CRITICAL(&lock);
    stopping = true; view.state = COREP4X_BT_STOPPING; view.service_ready = false;
    view.pairing_pending = false; invalidate_locked();
    portEXIT_CRITICAL(&lock);
    if (esp_bluedroid_get_status() == ESP_BLUEDROID_STATUS_ENABLED) {
        esp_bt_gap_set_scan_mode(ESP_BT_NON_CONNECTABLE, ESP_BT_NON_DISCOVERABLE);
        if (!wait_sdp(esp_timer_get_time() + STEP_TIMEOUT_US)) goto quarantine;
        corep4x_bt_sdp_status sdp;
        corep4x_bt_sdp_get_status(&sdp);
        if (sdp.ready) {
            if (corep4x_bt_sdp_request(false, 0, 0) != ESP_OK ||
                !wait_sdp(esp_timer_get_time() + STEP_TIMEOUT_US)) goto quarantine;
        }
        if (spp_requested) {
            if (esp_spp_deinit() != ESP_OK) goto quarantine;
            const int64_t deadline = esp_timer_get_time() + STEP_TIMEOUT_US;
            while (spp_requested && esp_timer_get_time() < deadline) {
                event message;
                if (xQueueReceive(events, &message, pdMS_TO_TICKS(20)) == pdTRUE &&
                    message.host_epoch == host_epoch && message.kind == EV_SPP_UNINIT)
                    spp_requested = spp_initialized = false;
            }
            if (spp_requested) goto quarantine;
        }
        /* SDK future_await has no bounded cancellation. USB owner keeps running.
         * A controller loss can leave this manager here: report STOPPING, never
         * force-free the host or reset a shared USB bus to manufacture recovery. */
        if (esp_bluedroid_disable() != ESP_OK) goto quarantine;
    }
    /* Disable has finished; stop quiesces every transport callback before host
     * deinit destroys its queues. No callback-unregister hook exists in IDF. */
    if (transport_started) usb_bt_host_transport_stop();
    transport_started = false;
    portENTER_CRITICAL(&lock); hci_live = profile_callbacks = false; portEXIT_CRITICAL(&lock);
    if (esp_bluedroid_get_status() == ESP_BLUEDROID_STATUS_INITIALIZED &&
        esp_bluedroid_deinit() != ESP_OK) goto quarantine;
    esp_bluedroid_detach_hci_driver();
    corep4x_bt_sdp_host_reset();
    clear_stream_queues(); xQueueReset(events);
    stage = SPP_OFF; spp_requested = spp_initialized = false;
    memset(server_scn, 0, sizeof(server_scn));
    portENTER_CRITICAL(&lock);
    memset(&host_callbacks, 0, sizeof(host_callbacks));
    view.host_ready = false; stopping = false; disconnect_handle = 0;
    portEXIT_CRITICAL(&lock);
    return true;
quarantine:
    if (transport_started) usb_bt_host_transport_stop();
    transport_started = false;
    portENTER_CRITICAL(&lock);
    hci_live = profile_callbacks = false;
    view.host_ready = view.service_ready = false;
    view.error = ESP_ERR_TIMEOUT; view.state = COREP4X_BT_FAILED;
    portEXIT_CRITICAL(&lock);
    ESP_LOGE(TAG, "Host teardown incomplete; backend quarantined until reboot");
    return false;
}

static esp_err_t start_host(void)
{
    portENTER_CRITICAL(&lock);
    if (++host_epoch == 0) ++host_epoch;
    uint32_t epoch = host_epoch;
    transport_lost = full_fault = stopping = false;
    memset(&host_callbacks, 0, sizeof(host_callbacks));
    portEXIT_CRITICAL(&lock);
    const cp_usb_bt_transport_callbacks callbacks = {
        .receive = receive_h4, .send_available = available_h4, .disconnected = disconnected_h4,
    };
    esp_err_t rc = usb_bt_host_transport_start(&callbacks, (void *)(uintptr_t)epoch);
    if (rc != ESP_OK) return rc;
    transport_started = true;
    portENTER_CRITICAL(&lock); hci_live = true; view.state = COREP4X_BT_STARTING; portEXIT_CRITICAL(&lock);
    const esp_bluedroid_hci_driver_operations_t operations = {
        .send = send_h4, .check_send_available = hci_can_send, .register_host_callback = register_h4,
    };
    rc = esp_bluedroid_attach_hci_driver(&operations);
    if (rc != ESP_OK) return rc;
    esp_bluedroid_config_t cfg = BT_BLUEDROID_INIT_CONFIG_DEFAULT();
    rc = esp_bluedroid_init_with_cfg(&cfg);
    if (rc != ESP_OK) return rc;
    rc = esp_bluedroid_enable();
    if (rc != ESP_OK) return rc;
    portENTER_CRITICAL(&lock); profile_callbacks = true; portEXIT_CRITICAL(&lock);
    if ((rc = esp_bt_gap_register_callback(gap_callback)) != ESP_OK ||
        (rc = esp_spp_register_callback(spp_callback)) != ESP_OK) return rc;
    uint8_t io = ESP_BT_IO_CAP_IO; /* Visible six-digit comparison plus yes/no. */
    if ((rc = esp_bt_gap_set_security_param(ESP_BT_SP_IOCAP_MODE, &io, sizeof(io))) != ESP_OK ||
        (rc = esp_bt_gap_set_device_name("CoreP4X CarPlay")) != ESP_OK ||
        (rc = esp_bt_gap_set_scan_mode(ESP_BT_NON_CONNECTABLE, ESP_BT_NON_DISCOVERABLE)) != ESP_OK) return rc;
    /* LIVI host.rs CLASS=[20,04,20]: car audio device, audio service.
     * Standard HCI class only; no unsupported Bluetooth audio SDP profile. */
    esp_bt_cod_t cod={.minor=8,.major=ESP_BT_COD_MAJOR_DEV_AV,.service=ESP_BT_COD_SRVC_AUDIO};
    if((rc=esp_bt_gap_set_cod(cod,ESP_BT_INIT_COD))!=ESP_OK) return rc;
    update_bonds();
    portENTER_CRITICAL(&lock);
    view.host_ready = true; view.state = COREP4X_BT_HOST_READY; view.error = ESP_OK;
    portEXIT_CRITICAL(&lock);
    ESP_LOGI(TAG, "Classic host ready; wireless services remain gated by their owner");
    return ESP_OK;
}

static void manager(void *unused)
{
    (void)unused;
    bool active = false;
    for (;;) {
        if (!active) {
            portENTER_CRITICAL(&lock);
            bool suspended=radio_suspended;
            if(suspended) { view.state=COREP4X_BT_SUSPENDED; view.host_ready=false; view.service_ready=false; }
            portEXIT_CRITICAL(&lock);
            if(suspended) { ulTaskNotifyTake(pdTRUE,pdMS_TO_TICKS(250)); continue; }
            esp_err_t rc = start_host();
            if (rc != ESP_OK) {
                if (transport_started) {
                    /* An init failure can leave private SDK resources allocated
                     * while get_status still says UNINITIALIZED. Do not retry a
                     * partially initialized host over those resources. */
                    if (esp_bluedroid_get_status() == ESP_BLUEDROID_STATUS_UNINITIALIZED) {
                        usb_bt_host_transport_stop(); transport_started = false;
                        portENTER_CRITICAL(&lock); hci_live = false; view.error = rc; view.state = COREP4X_BT_FAILED; portEXIT_CRITICAL(&lock);
                        break;
                    }
                    if (!stop_host()) break;
                }
                portENTER_CRITICAL(&lock);
                view.state = (rc == ESP_ERR_INVALID_STATE || rc == ESP_ERR_NOT_FOUND) ? COREP4X_BT_ABSENT : COREP4X_BT_FAILED;
                view.error = (view.state == COREP4X_BT_ABSENT) ? ESP_OK : rc;
                portEXIT_CRITICAL(&lock);
                ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(500));
                continue;
            }
            active = true;
        }
        event message;
        while (xQueueReceive(events, &message, 0) == pdTRUE) handle_event(&message);
        portENTER_CRITICAL(&lock);
        bool want = desired, lost = transport_lost, fault = full_fault, suspended=radio_suspended;
        bool flush = flush_pending;
        uint32_t close = disconnect_handle;
        disconnect_handle = 0;
        bool pair_expired = view.pairing_pending && esp_timer_get_time() >= pair_deadline;
        portEXIT_CRITICAL(&lock);
        if (pair_expired) corep4x_bt_confirm(false);
        if (close) esp_spp_disconnect(close);
        if (flush) clear_stream_queues();
        if (lost || fault || suspended || (!want && stage != SPP_OFF)) {
            if (!stop_host()) break;
            active = false;
            portENTER_CRITICAL(&lock); view.state = lost ? COREP4X_BT_ABSENT : COREP4X_BT_HOST_READY; portEXIT_CRITICAL(&lock);
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(250));
            continue;
        }
        if (want && stage == SPP_OFF) {
            esp_spp_cfg_t cfg = BT_SPP_DEFAULT_CONFIG();
            cfg.mode = ESP_SPP_MODE_CB;
            cfg.enable_l2cap_ertm = false;
            esp_err_t rc = esp_spp_enhanced_init(&cfg);
            if (rc != ESP_OK) fail_host(rc);
            else {
                spp_requested = true; stage = SPP_INIT_WAIT;
                stage_deadline = esp_timer_get_time() + STEP_TIMEOUT_US;
            }
        }
        if (stage == SDP_WAIT) {
            corep4x_bt_sdp_status sdp;
            corep4x_bt_sdp_get_status(&sdp);
            if (!sdp.pending) {
                if (!sdp.ready || sdp.error != ESP_OK) fail_host(sdp.error ? sdp.error : ESP_FAIL);
                else {
                    esp_err_t rc = esp_bt_gap_set_scan_mode(ESP_BT_CONNECTABLE, ESP_BT_GENERAL_DISCOVERABLE);
                    if (rc != ESP_OK) fail_host(rc);
                    else { stage = SPP_ACTIVE; portENTER_CRITICAL(&lock); view.service_ready = true; portEXIT_CRITICAL(&lock); }
                }
            }
        }
        if (stage != SPP_OFF && stage != SPP_ACTIVE && esp_timer_get_time() >= stage_deadline)
            fail_host(ESP_ERR_TIMEOUT);
        advance_tx();
        portENTER_CRITICAL(&lock);
        view.service_enabled = desired;
        if (!full_fault) view.state = view.connected ? COREP4X_BT_CONNECTED :
            view.pairing_pending ? COREP4X_BT_PAIRING : view.service_ready ? COREP4X_BT_LISTENING :
            stage != SPP_OFF ? COREP4X_BT_ENABLING_SERVICE : COREP4X_BT_HOST_READY;
        portEXIT_CRITICAL(&lock);
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(50));
    }
    /* Keep a failed manager's resources alive. An automatic restart could race
     * unfinished SDK callbacks. Other product tasks, USB, and Body keep running. */
    for (;;) ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
}

esp_err_t corep4x_bt_init(void)
{
    portENTER_CRITICAL(&lock);
    if (initialized) { portEXIT_CRITICAL(&lock); return ESP_OK; }
    initialized = true;
    portEXIT_CRITICAL(&lock);
    events = xQueueCreate(EVENT_DEPTH, sizeof(event));
    rx_queue = xQueueCreate(RX_DEPTH, sizeof(rx_chunk));
    tx_queue = xQueueCreate(TX_DEPTH, sizeof(tx_job));
    reader_mutex = xSemaphoreCreateMutex();
    writer_mutex = xSemaphoreCreateMutex();
    if (events && rx_queue && tx_queue && reader_mutex && writer_mutex &&
        xTaskCreate(manager, "corep4x_bt", 6144, NULL, 5, &manager_task) == pdPASS) return ESP_OK;
    if (events) vQueueDelete(events);
    if (rx_queue) vQueueDelete(rx_queue);
    if (tx_queue) vQueueDelete(tx_queue);
    if (reader_mutex) vSemaphoreDelete(reader_mutex);
    if (writer_mutex) vSemaphoreDelete(writer_mutex);
    events = rx_queue = tx_queue = NULL; reader_mutex = writer_mutex = NULL;
    portENTER_CRITICAL(&lock); initialized = false; view.error = ESP_ERR_NO_MEM; view.state = COREP4X_BT_FAILED; portEXIT_CRITICAL(&lock);
    return ESP_ERR_NO_MEM;
}
void corep4x_bt_set_radio_suspended(bool suspended)
{
    portENTER_CRITICAL(&lock);
    radio_suspended=suspended;
    if(suspended) {
        desired=false; view.service_enabled=false; view.service_ready=false;
        view.pairing_pending=false;
        if(view.connected) { disconnect_handle=connection_handle; invalidate_locked(); }
    }
    portEXIT_CRITICAL(&lock);
    wake_manager();
}
void corep4x_bt_set_service_enabled(bool enabled)
{
    portENTER_CRITICAL(&lock);
    enabled=enabled&&!radio_suspended;
    desired = enabled; view.service_enabled = enabled;
    if (!enabled) {
        view.service_ready = false;
        if (view.connected) { disconnect_handle = connection_handle; invalidate_locked(); }
    }
    portEXIT_CRITICAL(&lock);
    wake_manager();
}
void corep4x_bt_get_status(corep4x_bt_status *out)
{
    if (!out) return;
    portENTER_CRITICAL(&lock); *out = view; portEXIT_CRITICAL(&lock);
}
const char *corep4x_bt_state_name(corep4x_bt_state state)
{
    switch (state) {
    case COREP4X_BT_ABSENT: return "absent";
    case COREP4X_BT_STARTING: return "starting";
    case COREP4X_BT_HOST_READY: return "host_ready";
    case COREP4X_BT_ENABLING_SERVICE: return "enabling_service";
    case COREP4X_BT_LISTENING: return "listening";
    case COREP4X_BT_PAIRING: return "pairing";
    case COREP4X_BT_CONNECTED: return "rfcomm_connected";
    case COREP4X_BT_STOPPING: return "stopping";
    case COREP4X_BT_FAILED: return "failed";
    case COREP4X_BT_SUSPENDED: return "suspended_for_wifi";
    default: return "unknown";
    }
}
bool corep4x_bt_confirm(bool accept)
{
    event message = {.kind = EV_CONFIRM, .flag = accept};
    portENTER_CRITICAL(&lock);
    bool pending = view.pairing_pending && !stopping && (!accept || (desired && view.service_ready));
    message.host_epoch = host_epoch; message.ticket = pair_ticket;
    memcpy(message.address, pair_address, 6);
    portEXIT_CRITICAL(&lock);
    return events && pending && post(&message);
}
uint32_t corep4x_bt_generation(void)
{
    portENTER_CRITICAL(&lock); uint32_t generation = view.generation; portEXIT_CRITICAL(&lock);
    return generation;
}
void corep4x_bt_disconnect(void)
{
    portENTER_CRITICAL(&lock);
    if (view.connected) { disconnect_handle = connection_handle; invalidate_locked(); }
    portEXIT_CRITICAL(&lock);
    wake_manager();
}
bool corep4x_bt_write(const uint8_t *data, size_t size)
{
    if (!data || !size || size > TX_BYTES || !tx_queue || !writer_mutex ||
        xSemaphoreTake(writer_mutex, 0) != pdTRUE) return false;
    portENTER_CRITICAL(&lock);
    bool connected = view.connected && desired && !stopping;
    write_staging.generation = view.generation;
    portEXIT_CRITICAL(&lock);
    bool accepted = false;
    if (connected) {
        write_staging.size = size;
        memcpy(write_staging.data, data, size);
        accepted = xQueueSend(tx_queue, &write_staging, 0) == pdTRUE;
    }
    xSemaphoreGive(writer_mutex);
    if (!accepted) return false;
    wake_manager();
    return true;
}
int corep4x_bt_read(uint8_t *data, size_t capacity, uint32_t timeout_ms)
{
    if (!data || !capacity || capacity > INT_MAX || !reader_mutex || !rx_queue) return -1;
    TickType_t initial_wait = pdMS_TO_TICKS(timeout_ms);
    if (timeout_ms && !initial_wait) initial_wait = 1;
    if (xSemaphoreTake(reader_mutex, initial_wait) != pdTRUE) return 0;
    const int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    uint32_t generation = corep4x_bt_generation();
    int result = 0;
    for (;;) {
        portENTER_CRITICAL(&lock);
        bool connected = view.connected && view.generation == generation && desired && !stopping;
        portEXIT_CRITICAL(&lock);
        if (!connected) { result = -1; break; }
        if (read_offset < read_cache.size && read_cache.generation == generation) {
            size_t bytes = read_cache.size - read_offset;
            if (bytes > capacity) bytes = capacity;
            memcpy(data, read_cache.data + read_offset, bytes);
            read_offset += bytes; result = bytes;
            if (corep4x_bt_generation() != generation) result = -1;
            break;
        }
        read_cache.size = 0; read_offset = 0;
        int64_t remaining = deadline - esp_timer_get_time();
        TickType_t ticks = remaining > 0 ? pdMS_TO_TICKS((remaining + 999) / 1000) : 0;
        /* Periodic generation checks let unplug wake a reader even without RX. */
        TickType_t slice = pdMS_TO_TICKS(50);
        if (!slice) slice = 1;
        if (ticks > slice) ticks = slice;
        if (xQueueReceive(rx_queue, &read_cache, ticks) != pdTRUE && esp_timer_get_time() >= deadline) break;
    }
    xSemaphoreGive(reader_mutex);
    return result;
}
