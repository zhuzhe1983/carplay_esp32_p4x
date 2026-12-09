// SPDX-License-Identifier: GPL-3.0-or-later
#include "usb_bt_host.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include <string.h>
#if CONFIG_COREP4X_WIRELESS_CARPLAY
#include "usb_bt_transport_owner.h"
#endif

static const char *TAG="USB_BT";
static struct {
    usb_host_client_handle_t client;
    usb_device_handle_t device;
    unsigned address;
    cp_bt_descriptor descriptor;
    cp_bt_preflight preflight;
    usb_transfer_t *event, *command;
#if CONFIG_COREP4X_WIRELESS_CARPLAY
    usb_transfer_t *acl_in,*acl_out;
    bool acl_in_busy,acl_out_busy,acl_in_done,acl_out_done,checked,pending;
    cp_bt_tx_packet tx;
#endif
    bool claimed, event_busy, command_busy, event_done, command_done, stopping, halted;
    int64_t deadline;
    uint8_t packet[257];
    size_t used;
} hci;
static cp_usb_bt_status snapshot;
static portMUX_TYPE status_lock=portMUX_INITIALIZER_UNLOCKED;

const char *usb_bt_host_state_name(cp_usb_bt_state state)
{
    switch (state) {
    case CP_USB_BT_ABSENT: return "absent";
    case CP_USB_BT_PROBING: return "probing";
    case CP_USB_BT_CHECKED: return "controller_checked";
    case CP_USB_BT_FAILED: return "failed";
    case CP_USB_BT_DISCONNECTED: return "disconnected";
    default: return "unknown";
    }
}
void usb_bt_host_status(cp_usb_bt_status *out)
{
    if (!out) return;
    portENTER_CRITICAL(&status_lock); *out=snapshot; portEXIT_CRITICAL(&status_lock);
}
static void publish(cp_usb_bt_state state, int error)
{
    portENTER_CRITICAL(&status_lock);
    snapshot.state=state; snapshot.error=error; snapshot.opcode=hci.preflight.opcode;
    snapshot.hci_error=hci.preflight.hci_error; snapshot.controller=hci.preflight.controller;
    portEXIT_CRITICAL(&status_lock);
}
static void failed(int error, const char *reason)
{
    if (hci.stopping) return;
    ESP_LOGE(TAG,"PREFLIGHT_FAILED addr=%u opcode=%04x hci_error=%02x error=%d reason=%s",
        hci.address,hci.preflight.opcode,hci.preflight.hci_error,error,reason);
    hci.stopping=true; publish(CP_USB_BT_FAILED,error);
#if CONFIG_COREP4X_WIRELESS_CARPLAY
    usb_bt_transport_set_ready(hci.client,false);
#endif
}
static void completed(usb_transfer_t *t)
{
    if (t==hci.event) { hci.event_busy=false; hci.event_done=true; }
    else if (t==hci.command) { hci.command_busy=false; hci.command_done=true; }
#if CONFIG_COREP4X_WIRELESS_CARPLAY
    else if (t==hci.acl_in) { hci.acl_in_busy=false; hci.acl_in_done=true; }
    else if (t==hci.acl_out) { hci.acl_out_busy=false; hci.acl_out_done=true; }
#endif
}
static void free_transfers(void)
{
    if (hci.event) { usb_host_transfer_free(hci.event); hci.event=NULL; }
    if (hci.command) { usb_host_transfer_free(hci.command); hci.command=NULL; }
#if CONFIG_COREP4X_WIRELESS_CARPLAY
    if(hci.acl_in) { usb_host_transfer_free(hci.acl_in); hci.acl_in=NULL; }
    if(hci.acl_out) { usb_host_transfer_free(hci.acl_out); hci.acl_out=NULL; }
#endif
}
static void halt_event(void)
{
    if (hci.halted || !hci.claimed) return;
    hci.halted=true;
    if (usb_host_endpoint_halt(hci.device,hci.descriptor.event_in)==ESP_OK)
        usb_host_endpoint_flush(hci.device,hci.descriptor.event_in);
#if CONFIG_COREP4X_WIRELESS_CARPLAY
    if (usb_host_endpoint_halt(hci.device,hci.descriptor.acl_in)==ESP_OK)
        usb_host_endpoint_flush(hci.device,hci.descriptor.acl_in);
    if (usb_host_endpoint_halt(hci.device,hci.descriptor.acl_out)==ESP_OK)
        usb_host_endpoint_flush(hci.device,hci.descriptor.acl_out);
#endif
    /* Endpoint zero is shared with other users of this device. Its outstanding
     * callback must drain naturally; never free a control transfer on timeout. */
}
void usb_bt_host_attach(usb_host_client_handle_t client, usb_device_handle_t device,
                        unsigned address, const usb_device_desc_t *desc,
                        const usb_config_desc_t *config)
{
    cp_bt_descriptor d;
    if (!desc || !config || !cp_bt_discover((const uint8_t *)config,config->wTotalLength,&d)) return;
    if (hci.device) { ESP_LOGW(TAG,"Ignoring second HCI controller addr=%u",address); return; }
    memset(&hci,0,sizeof(hci));
    hci.client=client; hci.device=device; hci.address=address; hci.descriptor=d;
    cp_bt_preflight_init(&hci.preflight);
    portENTER_CRITICAL(&status_lock);
    memset(&snapshot,0,sizeof(snapshot)); snapshot.vid=desc->idVendor;
    snapshot.pid=desc->idProduct; snapshot.address=address;
    portEXIT_CRITICAL(&status_lock);
    publish(CP_USB_BT_PROBING,ESP_OK);
    ESP_LOGI(TAG,"HCI candidate addr=%u VID=%04x PID=%04x interface=%u event=%02x ACL=%02x/%02x; verifying controller",
        address,desc->idVendor,desc->idProduct,d.interface,d.event_in,d.acl_in,d.acl_out);
    esp_err_t rc=usb_host_interface_claim(client,device,d.interface,0);
    if (rc!=ESP_OK) { failed(rc,"claim"); return; }
    hci.claimed=true;
    /* Receive one interrupt transaction at a time. In IDF 5.5.3 the DWC HCD
     * multi-descriptor interrupt path can assert on a controller's short
     * event packet. HCI events larger than MPS are assembled below. */
    const size_t capacity=d.event_mps;
    rc=usb_host_transfer_alloc(capacity,0,&hci.event);
    #if CONFIG_COREP4X_WIRELESS_CARPLAY
    if (rc==ESP_OK) rc=usb_host_transfer_alloc(8+258,0,&hci.command);
    if (rc==ESP_OK) rc=usb_host_transfer_alloc(d.acl_in_mps,0,&hci.acl_in);
    if (rc==ESP_OK) rc=usb_host_transfer_alloc(CP_BT_H4_MAX,0,&hci.acl_out);
#else
    if (rc==ESP_OK) rc=usb_host_transfer_alloc(11,0,&hci.command);
#endif
    if (rc!=ESP_OK) { failed(rc,"allocation"); return; }
    hci.event->device_handle=device; hci.event->bEndpointAddress=d.event_in;
    hci.event->callback=completed; hci.event->num_bytes=capacity;
    hci.command->device_handle=device; hci.command->bEndpointAddress=0;
    hci.command->callback=completed; hci.command->num_bytes=11;
    usb_setup_packet_t *setup=(usb_setup_packet_t *)hci.command->data_buffer;
    memset(setup,0,sizeof(*setup));
    const bool single=desc->bDeviceClass==0xe0 && desc->bDeviceSubClass==1 && desc->bDeviceProtocol==1;
    setup->bmRequestType=single?0x20:0x21;
    setup->wIndex=single?0:d.interface; setup->wLength=3;
#if CONFIG_COREP4X_WIRELESS_CARPLAY
    hci.acl_in->device_handle=device; hci.acl_in->bEndpointAddress=d.acl_in;
    hci.acl_in->callback=completed; hci.acl_in->num_bytes=d.acl_in_mps;
    hci.acl_out->device_handle=device; hci.acl_out->bEndpointAddress=d.acl_out;
    hci.acl_out->callback=completed;
#endif
    /* No vendor firmware, PSKEY write or clone workaround without actual
     * controller evidence. USB VID/PID alone cannot establish genuine CSR. */
}
static void receive_events(const uint8_t *bytes, size_t size)
{
    while (size && !hci.stopping && !hci.preflight.ready) {
        hci.packet[hci.used++]=*bytes++; --size;
        if (hci.used<2) continue;
        const size_t wanted=(size_t)hci.packet[1]+2;
        if (hci.used<wanted) continue;
        const bool waiting=hci.preflight.waiting;
        if (!cp_bt_preflight_event(&hci.preflight,hci.packet,hci.used)) {
            failed(ESP_ERR_INVALID_RESPONSE,"malformed_hci_event"); return;
        }
        hci.used=0;
        if (hci.preflight.failed) { failed(ESP_FAIL,"hci_command_rejected"); return; }
        if (waiting && !hci.preflight.waiting) hci.deadline=esp_timer_get_time()+3000000;
    }
}
#if CONFIG_COREP4X_WIRELESS_CARPLAY
static void poll_transport(void)
{
    if(hci.command_done) {
        hci.command_done=false;
        if(hci.command->status!=USB_TRANSFER_STATUS_COMPLETED || hci.command->actual_num_bytes!=hci.command->num_bytes) { failed(ESP_FAIL,"host_command_transfer"); return; }
        usb_bt_transport_tx_returned();
    }
    if(hci.acl_out_done) {
        hci.acl_out_done=false;
        if(hci.acl_out->status!=USB_TRANSFER_STATUS_COMPLETED || hci.acl_out->actual_num_bytes!=hci.acl_out->num_bytes) { failed(ESP_FAIL,"ACL_output_transfer"); return; }
        usb_bt_transport_tx_returned();
    }
    if(hci.event_done) {
        hci.event_done=false;
        if(hci.event->status!=USB_TRANSFER_STATUS_COMPLETED || hci.event->actual_num_bytes<0 || hci.event->actual_num_bytes>hci.event->num_bytes ||
           !usb_bt_transport_rx(4,hci.event->data_buffer,hci.event->actual_num_bytes)) { failed(ESP_FAIL,"host_event_transfer"); return; }
    }
    if(hci.acl_in_done) {
        hci.acl_in_done=false;
        if(hci.acl_in->status!=USB_TRANSFER_STATUS_COMPLETED || hci.acl_in->actual_num_bytes<0 || hci.acl_in->actual_num_bytes>hci.acl_in->num_bytes ||
           !usb_bt_transport_rx(2,hci.acl_in->data_buffer,hci.acl_in->actual_num_bytes)) { failed(ESP_FAIL,"ACL_input_transfer"); return; }
    }
    if(!usb_bt_transport_active()) { hci.pending=false; return; }
    if(usb_bt_transport_rx_room()) {
        if(!hci.event_busy) {
            esp_err_t rc=usb_host_transfer_submit(hci.event);
            if(rc!=ESP_OK) { failed(rc,"host_event_submit"); return; } hci.event_busy=true;
        }
        if(!hci.acl_in_busy) {
            esp_err_t rc=usb_host_transfer_submit(hci.acl_in);
            if(rc!=ESP_OK) { failed(rc,"ACL_input_submit"); return; } hci.acl_in_busy=true;
        }
    }
    if(hci.pending && !usb_bt_transport_tx_current(&hci.tx)) hci.pending=false;
    if(!hci.pending) hci.pending=usb_bt_transport_tx_take(&hci.tx);
    if(!hci.pending) return;
    const uint8_t type=hci.tx.data[0];
    if(type==1 && !hci.command_busy) {
        usb_setup_packet_t *setup=(usb_setup_packet_t *)hci.command->data_buffer;
        setup->wLength=hci.tx.size-1; hci.command->num_bytes=8+setup->wLength;
        memcpy(hci.command->data_buffer+8,hci.tx.data+1,setup->wLength);
        esp_err_t rc=usb_host_transfer_submit_control(hci.client,hci.command);
        if(rc!=ESP_OK) { failed(rc,"host_command_submit"); return; }
        hci.command_busy=true; hci.pending=false;
    } else if(type==2 && !hci.acl_out_busy) {
        hci.acl_out->num_bytes=hci.tx.size-1;
        memcpy(hci.acl_out->data_buffer,hci.tx.data+1,hci.tx.size-1);
        esp_err_t rc=usb_host_transfer_submit(hci.acl_out);
        if(rc!=ESP_OK) { failed(rc,"ACL_output_submit"); return; }
        hci.acl_out_busy=true; hci.pending=false;
    }
}
#endif
void usb_bt_host_poll(void)
{
    if (!hci.device) return;
    if (hci.stopping) { halt_event(); return; }
    if (!hci.event || !hci.command) return;
#if CONFIG_COREP4X_WIRELESS_CARPLAY
    if(hci.checked) { poll_transport(); return; }
#endif
    if (hci.command_done) {
        hci.command_done=false;
        if (hci.command->status!=USB_TRANSFER_STATUS_COMPLETED || hci.command->actual_num_bytes!=11) {
            failed(ESP_FAIL,"control_transfer"); return;
        }
    }
    if (hci.event_done) {
        hci.event_done=false;
        if (hci.event->status!=USB_TRANSFER_STATUS_COMPLETED || hci.event->actual_num_bytes<0 ||
            hci.event->actual_num_bytes>hci.event->num_bytes) {
            failed(ESP_FAIL,"event_transfer"); return;
        }
        receive_events(hci.event->data_buffer,hci.event->actual_num_bytes);
    }
    if (hci.stopping) return;
    if (hci.preflight.ready) {
        cp_bt_controller *c=&hci.preflight.controller;
        if (!c->classic) { failed(ESP_ERR_NOT_SUPPORTED,"controller_has_no_classic"); return; }
        if (hci.command_busy) return;
        publish(CP_USB_BT_CHECKED,ESP_OK);
        ESP_LOGI(TAG,"PREFLIGHT_OK HCI=%u rev=%04x manufacturer=%u LMP=%u/%04x BD_ADDR=%02x:%02x:%02x:%02x:%02x:%02x ACL=%u/%u Classic=%u SSP=%u",
            c->hci_version,c->hci_revision,c->manufacturer,c->lmp_version,c->lmp_subversion,
            c->address[0],c->address[1],c->address[2],c->address[3],c->address[4],c->address[5],
            c->acl_size,c->acl_count,c->classic,c->ssp);
#if CONFIG_COREP4X_WIRELESS_CARPLAY
        hci.checked=true; usb_bt_transport_set_ready(hci.client,true);
#else
        hci.stopping=true; /* Diagnostic only. */
#endif
        return;
    }
    const int64_t now=esp_timer_get_time();
    if (!hci.deadline) hci.deadline=now+3000000;
    if (now>=hci.deadline) { failed(ESP_ERR_TIMEOUT,"hci_response_or_credit_timeout"); return; }
    if (!hci.event_busy) {
        esp_err_t rc=usb_host_transfer_submit(hci.event);
        if (rc!=ESP_OK) { failed(rc,"event_submit"); return; }
        hci.event_busy=true;
    }
    if (!hci.command_busy && !hci.used && cp_bt_preflight_command(&hci.preflight,hci.command->data_buffer+8)) {
        esp_err_t rc=usb_host_transfer_submit_control(hci.client,hci.command);
        if (rc!=ESP_OK) { failed(rc,"command_submit"); return; }
        hci.command_busy=true; hci.deadline=now+3000000;
        publish(CP_USB_BT_PROBING,ESP_OK);
    }
}
bool usb_bt_host_release(unsigned address)
{
    if (!hci.device || hci.address!=address) return true;
    hci.stopping=true;
#if CONFIG_COREP4X_WIRELESS_CARPLAY
    usb_bt_transport_set_ready(hci.client,false);
#endif
    halt_event();
    if (hci.event_busy || hci.command_busy) return false;
#if CONFIG_COREP4X_WIRELESS_CARPLAY
    if(hci.acl_in_busy || hci.acl_out_busy) return false;
#endif
    if (hci.claimed) {
        esp_err_t rc=usb_host_interface_release(hci.client,hci.device,hci.descriptor.interface);
        if (rc!=ESP_OK) return false;
    }
    publish(CP_USB_BT_DISCONNECTED,ESP_OK);
    free_transfers(); memset(&hci,0,sizeof(hci));
    return true;
}
