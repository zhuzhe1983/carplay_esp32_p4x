// SPDX-License-Identifier: GPL-3.0-or-later
#include "usb_bt_host.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t config[]={9,2,39,0,1,1,0,0x80,50,
    9,4,3,0,3,0xe0,1,1,0,
    7,5,0x81,3,16,0,1, 7,5,0x82,2,64,0,0, 7,5,2,2,64,0,0};
static const uint8_t reset[]={0x0e,4,1,3,0x0c,0};
static const uint8_t version[]={0x0e,12,1,1,0x10,0,6,0x31,0x20,6,10,0,0x34,0x12};
static const uint8_t features[]={0x0e,12,1,3,0x10,0,0,0,0,0,0,0,8,0};
static const uint8_t buffers[]={0x0e,11,1,5,0x10,0,0x36,1,0,10,0,0,0};
static const uint8_t address[]={0x0e,10,1,9,0x10,0,0x66,0x55,0x44,0x33,0x22,0x11};
static const uint8_t *replies[]={reset,version,features,buffers,address};
static const size_t sizes[]={sizeof(reset),sizeof(version),sizeof(features),sizeof(buffers),sizeof(address)};
static usb_transfer_t *event_pending,*command_pending;
static unsigned allocations,frees,claims,releases,halts,flushes,submissions;
static int fail_alloc,fail_claim,fail_event,fail_control;
static int64_t now;
int64_t esp_timer_get_time(void) { return now; }
esp_err_t usb_host_transfer_alloc(size_t n,int iso,usb_transfer_t **out)
{
    assert(!iso);
    if (fail_alloc && --fail_alloc==0) return ESP_FAIL;
    *out=calloc(1,sizeof(**out)); assert(*out);
    (*out)->data_buffer=calloc(1,n); assert((*out)->data_buffer); ++allocations;
    return ESP_OK;
}
esp_err_t usb_host_transfer_free(usb_transfer_t *t)
{
    assert(t && t!=event_pending && t!=command_pending);
    free(t->data_buffer); free(t); ++frees; return ESP_OK;
}
esp_err_t usb_host_transfer_submit(usb_transfer_t *t)
{
    /* CSR8510 interrupt MPS=16. Multi-transaction interrupt requests trigger
     * IDF 5.5.3's HCD assertion when the controller replies with a short. */
    assert(!event_pending && t->bEndpointAddress==0x81 && t->num_bytes==16);
    if (fail_event) return ESP_FAIL;
    event_pending=t; return ESP_OK;
}
esp_err_t usb_host_transfer_submit_control(usb_host_client_handle_t c,usb_transfer_t *t)
{
    (void)c; assert(!command_pending);
    const usb_setup_packet_t *s=(void *)t->data_buffer;
    assert(s->bmRequestType==0x20 || s->bmRequestType==0x21);
    assert(s->wIndex==(s->bmRequestType==0x20?0:3));
    assert(!s->bRequest && !s->wValue && s->wLength==3 && t->num_bytes==11);
    assert(t->data_buffer[10]==0); /* No H4 type prefix. */
    if (fail_control) return ESP_FAIL;
    command_pending=t; ++submissions; return ESP_OK;
}
esp_err_t usb_host_interface_claim(usb_host_client_handle_t c,usb_device_handle_t d,uint8_t i,uint8_t a)
{ (void)c; (void)d; assert(i==3 && !a); if(fail_claim)return ESP_FAIL; ++claims; return ESP_OK; }
esp_err_t usb_host_interface_release(usb_host_client_handle_t c,usb_device_handle_t d,uint8_t i)
{ (void)c; (void)d; assert(i==3 && !event_pending && !command_pending); ++releases; return ESP_OK; }
esp_err_t usb_host_endpoint_halt(usb_device_handle_t d,uint8_t e)
{ (void)d; assert(e==0x81); ++halts; return ESP_OK; }
esp_err_t usb_host_endpoint_flush(usb_device_handle_t d,uint8_t e)
{ (void)d; assert(e==0x81); ++flushes; return ESP_OK; }
static void control_done(int status)
{
    usb_transfer_t *t=command_pending; assert(t); command_pending=NULL;
    t->actual_num_bytes=11; t->status=status; t->callback(t);
}
static void event_done(const uint8_t *p,size_t n,int status)
{
    usb_transfer_t *t=event_pending; assert(t); event_pending=NULL;
    assert(n<=(size_t)t->num_bytes);
    if (n) memcpy(t->data_buffer,p,n);
    t->actual_num_bytes=n; t->status=status; t->callback(t);
}
static void attach(bool composite)
{
    const usb_device_desc_t d={.idVendor=0x0a12,.idProduct=1,
        .bDeviceClass=composite?0:0xe0,.bDeviceSubClass=1,.bDeviceProtocol=1};
    usb_bt_host_attach((void *)1,(void *)2,7,&d,(const void *)config);
}
static cp_usb_bt_status status(void) { cp_usb_bt_status s; usb_bt_host_status(&s); return s; }
static void drain(void)
{
    bool done=usb_bt_host_release(7);
    if (command_pending) control_done(1);
    if (event_pending) event_done(NULL,0,1);
    if (!done) assert(usb_bt_host_release(7));
    assert(allocations==frees && claims==releases);
    assert(status().state==CP_USB_BT_DISCONNECTED);
}
static void test_descriptors(void)
{
    cp_bt_descriptor d={0};
    assert(cp_bt_discover(config,sizeof(config),&d));
    assert(d.interface==3 && d.event_mps==16 && d.acl_in==0x82 && d.acl_out==2);
    for (size_t n=0;n<sizeof(config);++n) assert(!cp_bt_discover(config,n,&d));
    uint8_t bad[sizeof(config)];
    memcpy(bad,config,sizeof(bad)); bad[12]=1; assert(!cp_bt_discover(bad,sizeof(bad),&d)); /* alt 1 */
    memcpy(bad,config,sizeof(bad)); bad[14]=0xff; assert(!cp_bt_discover(bad,sizeof(bad),&d)); /* class */
    memcpy(bad,config,sizeof(bad)); bad[27]=0x81; assert(!cp_bt_discover(bad,sizeof(bad),&d)); /* duplicate */
    memcpy(bad,config,sizeof(bad)); bad[25]=0; assert(!cp_bt_discover(bad,sizeof(bad),&d)); /* zero length */
    memcpy(bad,config,sizeof(bad)); bad[22]=0; assert(!cp_bt_discover(bad,sizeof(bad),&d)); /* mps */
    memcpy(bad,config,sizeof(bad)); bad[24]=0; assert(!cp_bt_discover(bad,sizeof(bad),&d)); /* interval */
    uint8_t two[sizeof(config)+30]; memcpy(two,config,sizeof(config));
    memcpy(two+sizeof(config),config+9,30); two[2]=sizeof(two); two[4]=2;
    assert(!cp_bt_discover(two,sizeof(two),&d));
    /* The second SCO interface's alternates must not replace the HCI function. */
    two[sizeof(config)+5]=0xff;
    assert(cp_bt_discover(two,sizeof(two),&d));
}
static void test_preflight(void)
{
    cp_bt_preflight p; uint8_t command[3]; cp_bt_preflight_init(&p);
    for (unsigned i=0;i<5;++i) {
        assert(cp_bt_preflight_command(&p,command)); assert(!cp_bt_preflight_command(&p,command));
        assert(command[0]==replies[i][3] && command[1]==replies[i][4]);
        uint8_t unrelated[]={0x0e,4,1,0xff,0xff,0};
        assert(cp_bt_preflight_event(&p,unrelated,sizeof(unrelated)) && p.waiting);
        uint8_t accepted[]={0x0f,4,0,1,command[0],command[1]};
        assert(cp_bt_preflight_event(&p,accepted,sizeof(accepted)) && p.waiting);
        for(size_t n=0;n<sizes[i];++n) assert(!cp_bt_preflight_event(&p,replies[i],n));
        assert(cp_bt_preflight_event(&p,replies[i],sizes[i]));
    }
    assert(p.ready && !cp_bt_preflight_command(&p,command));
    assert(p.controller.classic && p.controller.ssp && p.controller.manufacturer==10);
    assert(p.controller.hci_revision==0x2031 && p.controller.acl_size==310 && p.controller.acl_count==10);
    assert(!memcmp(p.controller.address,"\x11\x22\x33\x44\x55\x66",6));
    cp_bt_preflight_init(&p); assert(cp_bt_preflight_command(&p,command));
    const uint8_t error[]={0x0e,4,1,3,0x0c,0x0c};
    assert(cp_bt_preflight_event(&p,error,sizeof(error)) && p.failed && p.hci_error==12);
    cp_bt_preflight_init(&p); assert(cp_bt_preflight_command(&p,command));
    const uint8_t rejected[]={0x0f,4,0x11,1,3,0x0c};
    assert(cp_bt_preflight_event(&p,rejected,sizeof(rejected)) && p.failed);
    cp_bt_preflight_init(&p); assert(cp_bt_preflight_command(&p,command));
    const uint8_t no_credit[]={0x0e,4,0,3,0x0c,0};
    assert(cp_bt_preflight_event(&p,no_credit,sizeof(no_credit)));
    assert(!cp_bt_preflight_command(&p,command));
}
static void test_success(bool composite)
{
    attach(composite); assert(status().state==CP_USB_BT_PROBING);
    for (unsigned i=0;i<5;++i) {
        usb_bt_host_poll(); assert(event_pending && command_pending);
        assert(command_pending->data_buffer[8]==replies[i][3]);
        /* Event can arrive before the command USB completion, even fragmented. */
        event_done(replies[i],1,0); usb_bt_host_poll();
        assert(event_pending && command_pending);
        event_done(replies[i]+1,sizes[i]-1,0); usb_bt_host_poll();
        assert(command_pending);
        control_done(0); usb_bt_host_poll();
    }
    assert(status().state==CP_USB_BT_CHECKED && status().controller.classic);
    drain();
}
static void test_event_across_usb_packets(void)
{
    attach(false); usb_bt_host_poll(); assert(command_pending && event_pending);
    /* A vendor event is longer than one USB interrupt packet, followed by a
     * short Reset completion. The vendor event must not complete Reset. */
    uint8_t vendor[32]={0xff,30};
    event_done(vendor,16,0); usb_bt_host_poll();
    assert(event_pending && status().state==CP_USB_BT_PROBING);
    event_done(vendor+16,16,0); usb_bt_host_poll();
    assert(event_pending && command_pending);
    control_done(0); event_done(reset,sizeof(reset),0); usb_bt_host_poll();
    for (unsigned i=1;i<5;++i) {
        assert(command_pending && event_pending);
        control_done(0); event_done(replies[i],sizes[i],0); usb_bt_host_poll();
    }
    assert(status().state==CP_USB_BT_CHECKED); drain();
}
static void test_controller_failures(void)
{
    for (unsigned bad=0;bad<3;++bad) {
        attach(false);
        for (unsigned i=0;i<5;++i) {
            usb_bt_host_poll();
            uint8_t reply[14]; memcpy(reply,replies[i],sizes[i]);
            if (bad==0 && i==2) reply[10]=0x20; /* BR/EDR Not Supported. */
            if (bad==1 && i==3) reply[9]=reply[10]=0; /* No ACL credits. */
            if (bad==2 && i==4) memset(reply+6,0,6); /* Invalid BD_ADDR. */
            control_done(0); event_done(reply,sizes[i],0); usb_bt_host_poll();
            if (status().state==CP_USB_BT_FAILED) break;
        }
        assert(status().state==CP_USB_BT_FAILED);
        drain();
    }
}
int main(void)
{
    test_descriptors(); test_preflight();
    assert(status().state==CP_USB_BT_ABSENT);
    test_success(false); test_success(true); test_event_across_usb_packets(); test_controller_failures();
    /* Do not reset or claim a non-HCI phone. */
    uint8_t saved=config[14]; config[14]=0xff; unsigned before=submissions;
    attach(false); usb_bt_host_poll(); assert(submissions==before); config[14]=saved;
    /* USB timeout never frees an outstanding DMA buffer or touches EP0. */
    attach(false); usb_bt_host_poll(); now+=3000001; usb_bt_host_poll();
    assert(status().state==CP_USB_BT_FAILED && status().error==ESP_ERR_TIMEOUT);
    assert(!usb_bt_host_release(7) && command_pending && event_pending); drain();
    /* Unplug while both transfers are pending; fresh plug restarts at Reset. */
    attach(false); usb_bt_host_poll(); assert(!usb_bt_host_release(7)); drain();
    attach(false); usb_bt_host_poll(); assert(command_pending->data_buffer[8]==3); drain();
    fail_alloc=2; attach(false); assert(status().state==CP_USB_BT_FAILED); drain(); fail_alloc=0;
    fail_claim=1; attach(false); assert(status().state==CP_USB_BT_FAILED); drain(); fail_claim=0;
    fail_event=1; attach(false); usb_bt_host_poll(); assert(status().state==CP_USB_BT_FAILED); drain(); fail_event=0;
    fail_control=1; attach(false); usb_bt_host_poll(); assert(status().state==CP_USB_BT_FAILED); drain(); fail_control=0;
    attach(false); usb_bt_host_poll(); control_done(1); usb_bt_host_poll();
    assert(status().state==CP_USB_BT_FAILED); drain();
    attach(false); usb_bt_host_poll(); event_done(NULL,0,1); usb_bt_host_poll();
    assert(status().state==CP_USB_BT_FAILED); drain();
    assert(halts==flushes && !event_pending && !command_pending);
    puts("PASS: USB HCI descriptors, command credits/response ordering, partial events, control targeting, hotplug DMA drain, timeouts and allocation/submit failures");
}
