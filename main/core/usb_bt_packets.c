// SPDX-License-Identifier: GPL-3.0-or-later
#include "usb_bt_packets.h"
#include <string.h>
void cp_bt_packet_stream_init(cp_bt_packet_stream *s, uint8_t type)
{
    memset(s,0,sizeof(*s)); s->type=type; s->bytes[0]=type; s->used=1;
}
bool cp_bt_packet_stream_feed(cp_bt_packet_stream *s, const uint8_t *p, size_t n, cp_bt_packet_emit emit, void *ctx)
{
    if (!s || (!p && n) || !emit || (s->type!=2 && s->type!=4)) return false;
    const size_t header=s->type==4?3:5;
    while (n--) {
        if (s->used>=sizeof(s->bytes)) return false;
        s->bytes[s->used++]=*p++;
        if (s->used==header) {
            const size_t payload=s->type==4?s->bytes[2]:(size_t)s->bytes[3]+((size_t)s->bytes[4]<<8);
            s->wanted=header+payload;
            if (s->wanted>sizeof(s->bytes)) return false;
        }
        if (s->wanted && s->used==s->wanted) {
            if (!emit(ctx,s->bytes,s->used)) return false;
            s->used=1; s->wanted=0;
        }
    }
    return true;
}
bool cp_bt_h4_valid_tx(const uint8_t *p, size_t n)
{
    if (!p || n>CP_BT_H4_MAX) return false;
    if (n>=4 && p[0]==1) return n==(size_t)p[3]+4;
    if (n>=5 && p[0]==2) return n==(size_t)p[3]+((size_t)p[4]<<8)+5;
    return false;
}
