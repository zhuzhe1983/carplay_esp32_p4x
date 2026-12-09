// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/usb_bt_packets.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>
static unsigned count;
static uint8_t saved[CP_BT_H4_MAX];
static size_t saved_size;
static bool emit(void *ctx,const uint8_t *p,size_t n) { (void)ctx; ++count; memcpy(saved,p,n); saved_size=n; return true; }
int main(void) {
    cp_bt_packet_stream stream;
    const uint8_t event[]={0x0e,4,1,3,12,0, 0xff,0};
    const uint8_t h4_event[]={4,0x0e,4,1,3,12,0};
    cp_bt_packet_stream_init(&stream,4);
    for(size_t i=0;i<6;i++) assert(cp_bt_packet_stream_feed(&stream,event+i,1,emit,NULL));
    assert(count==1 && saved_size==sizeof(h4_event) && !memcmp(saved,h4_event,sizeof(h4_event)));
    assert(cp_bt_packet_stream_feed(&stream,event+6,2,emit,NULL)); assert(count==2 && saved_size==3);
    const uint8_t acl[]={1,0x20,3,0,0xaa,0xbb,0xcc,2,0x20,0,0};
    cp_bt_packet_stream_init(&stream,2); count=0;
    assert(cp_bt_packet_stream_feed(&stream,acl,3,emit,NULL)); assert(!count);
    assert(cp_bt_packet_stream_feed(&stream,acl+3,sizeof(acl)-3,emit,NULL)); assert(count==2 && saved_size==5 && saved[1]==2);
    const uint8_t oversized[]={0,0,0xff,0xff};
    cp_bt_packet_stream_init(&stream,2); assert(!cp_bt_packet_stream_feed(&stream,oversized,4,emit,NULL));
    const uint8_t reset[]={1,3,12,0},send[]={2,1,0x20,2,0,4,5};
    assert(cp_bt_h4_valid_tx(reset,sizeof(reset))); assert(cp_bt_h4_valid_tx(send,sizeof(send)));
    assert(!cp_bt_h4_valid_tx(send,sizeof(send)-1)); assert(!cp_bt_h4_valid_tx(NULL,0));
    assert(!cp_bt_h4_valid_tx(h4_event,sizeof(h4_event)));
    puts("USB HCI packet fragmentation/bounds tests passed");
}
