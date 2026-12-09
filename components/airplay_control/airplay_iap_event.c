/* SPDX-License-Identifier: GPL-3.0-or-later
 * iAP event dictionary follows PlayPort 9a0882dd0ffe48e467b59d58b12d81391df55ade:
 * protocol/src/main/java/com/shilapi/xcertplay/airplay/AirPlaySession.kt:129-143,194-199.
 * Cross-check: LIVI 6f08c8c82634d3ec661b164df91d191c984267bf,
 * native/crates/livi-cp/src/stack.rs:668-677.
 * Based on LIVI by Lasse Heitgres (https://github.com/f-io/LIVI).
 * Retain LIVI's GPL-3.0-or-later NOTICE attribution terms on integration.
 * No authentication identities or private data are embedded here.
 */
#include "airplay_iap_event.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

bool airplay_iap_event_plist_encode(const uint8_t *data,size_t size,
    uint8_t *output,size_t capacity,size_t *output_len)
{
    /* Object order matches Python plistlib with sort_keys=False:
     * root, "type", "params", "iAPSendMessage", params, "data", data. */
    static const uint8_t prefix[]={
        'b','p','l','i','s','t','0','0',
        0xd2,1,2,3,4,
        0x54,'t','y','p','e',
        0x56,'p','a','r','a','m','s',
        0x5e,'i','A','P','S','e','n','d','M','e','s','s','a','g','e',
        0xd1,5,6,
        0x54,'d','a','t','a',
    };
    static const size_t offsets[]={8U,13U,18U,25U,40U,43U,48U};
    if (output_len!=NULL) *output_len=0U;
    if (data==NULL || size==0U || size>AIRPLAY_IAP_EVENT_MAX_DATA_BYTES ||
        output==NULL || output_len==NULL) return false;
    size_t length_bytes=size<15U?1U:size<=UINT8_MAX?3U:4U;
    size_t offset_table=sizeof(prefix)+length_bytes+size;
    size_t offset_size=offset_table<=UINT8_MAX?1U:2U;
    size_t required=offset_table+7U*offset_size+32U;
    if (capacity<required) return false;

    memcpy(output,prefix,sizeof(prefix));
    size_t used=sizeof(prefix);
    if (size<15U) output[used++]=(uint8_t)(0x40U|size);
    else {
        output[used++]=0x4f;
        output[used++]=size<=UINT8_MAX?0x10:0x11;
        if (size>UINT8_MAX) output[used++]=(uint8_t)(size>>8U);
        output[used++]=(uint8_t)size;
    }
    memcpy(output+used,data,size); used+=size;
    for (size_t n=0;n<7U;++n) {
        if (offset_size==2U) output[used++]=(uint8_t)(offsets[n]>>8U);
        output[used++]=(uint8_t)offsets[n];
    }
    uint8_t *trailer=output+used;
    memset(trailer,0,32U);
    trailer[6]=(uint8_t)offset_size; trailer[7]=1;
    trailer[15]=7;
    /* Object count/top object/offset table location are BE u64 trailer fields. */
    for (size_t n=0;n<8U;++n) trailer[31U-n]=(uint8_t)((uint64_t)offset_table>>(n*8U));
    *output_len=required;
    return true;
}

bool airplay_iap_event_build_command(uint32_t stream_id,uint32_t cseq,
    const uint8_t *data,size_t size,uint8_t *output,size_t capacity,size_t *output_len)
{
    if (output_len!=NULL) *output_len=0U;
    if (output_len==NULL || cseq==0U) return false;
    size_t body_len=0U;
    if (!airplay_iap_event_plist_encode(data,size,output,capacity,&body_len)) return false;
    char header[192];
    int header_len;
    if (stream_id==0U) {
        header_len=snprintf(header,sizeof(header),
            "POST /command RTSP/1.0\r\n"
            "Content-Type: application/x-apple-binary-plist\r\n"
            "Content-Length: %u\r\n"
            "CSeq: %" PRIu32 "\r\n\r\n",(unsigned)body_len,cseq);
    } else {
        header_len=snprintf(header,sizeof(header),
            "POST /command RTSP/1.0\r\n"
            "X-Apple-StreamID: %" PRIu32 "\r\n"
            "Content-Type: application/x-apple-binary-plist\r\n"
            "Content-Length: %u\r\n"
            "CSeq: %" PRIu32 "\r\n\r\n",stream_id,(unsigned)body_len,cseq);
    }
    if (header_len<=0 || (size_t)header_len>=sizeof(header) ||
        (size_t)header_len>capacity-body_len) return false;
    memmove(output+(size_t)header_len,output,body_len);
    memcpy(output,header,(size_t)header_len);
    *output_len=(size_t)header_len+body_len;
    return true;
}
