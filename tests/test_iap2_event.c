/* SPDX-License-Identifier: GPL-3.0-or-later
 * Focused host semantic test. RTOS declarations are supplied by the temporary
 * host stubs documented in parallel/iap2-event-implementation.md; production
 * control-port, cipher, RTSP stream and bplist parser implementations are used. */
#include "airplay_iap_event.h"
#include "airplay_control_port.h"
#include "airplay_bplist.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct { bool held; } mutex;
SemaphoreHandle_t xSemaphoreCreateMutex(void) { return &mutex; }
BaseType_t xSemaphoreTake(SemaphoreHandle_t handle,TickType_t ticks) {
    (void)ticks; assert(handle==&mutex && !mutex.held); mutex.held=true; return pdTRUE;
}
BaseType_t xSemaphoreGive(SemaphoreHandle_t handle) {
    assert(handle==&mutex && mutex.held); mutex.held=false; return pdTRUE;
}
static TickType_t ticks=1000;
TickType_t xTaskGetTickCount(void) { return ticks; }
static unsigned incoming_requests;
bool airplay_host_ui_handle(const airplay_rtsp_request_t *request) {
    assert(request && !strcmp(request->method,"POST")); ++incoming_requests; return false;
}

typedef struct {
    uint8_t bytes[16384];
    size_t size,calls,fail_on;
    bool partial;
} capture_t;
static capture_t capture;
static const uint8_t key[32]={1,2,3,4}; // Synthetic symmetric test key only.
static bool write_bytes(const uint8_t *bytes,size_t size,void *context) {
    capture_t *c=context;
    assert(mutex.held && bytes && size>=AIRPLAY_CONTROL_CIPHER_OVERHEAD_BYTES);
    assert(size<=512U+AIRPLAY_CONTROL_CIPHER_OVERHEAD_BYTES);
    ++c->calls;
    bool fail=c->fail_on && c->calls==c->fail_on;
    size_t copied=fail?(c->partial?size/2U:0U):size;
    assert(copied<=sizeof(c->bytes)-c->size);
    memcpy(c->bytes+c->size,bytes,copied); c->size+=copied;
    return !fail;
}
static void reset_capture(void) { memset(&capture,0,sizeof(capture)); }
static uint32_t attach(uint32_t stream_id,uint32_t cseq) {
    assert(airplay_control_port_attach(key,key,stream_id,cseq,write_bytes,&capture)==ESP_OK);
    uint32_t epoch=airplay_control_port_hid_epoch(); assert(epoch); return epoch;
}
static airplay_control_cipher_t *remote_cipher(void) {
    airplay_control_cipher_t *cipher=NULL;
    assert(airplay_control_cipher_create(key,key,&cipher)==AIRPLAY_CONTROL_CIPHER_OK);
    return cipher;
}
static size_t decrypt_capture(airplay_control_cipher_t *remote,uint8_t *plain,size_t capacity) {
    size_t consumed=0,produced=0;
    assert(airplay_control_cipher_decrypt(remote,capture.bytes,capture.size,&consumed,
        plain,capacity,&produced)==AIRPLAY_CONTROL_CIPHER_OK);
    assert(consumed==capture.size); return produced;
}
static const char *header(const airplay_rtsp_request_t *r,const char *name) {
    for (size_t n=0;n<r->header_count;++n)
        if (!strcmp(r->headers[n].name,name)) return r->headers[n].value;
    return NULL;
}
static void verify_plist(const uint8_t *bytes,size_t size,const uint8_t *data,size_t data_size) {
    airplay_bplist_doc_t doc;
    airplay_bplist_object_t root,type,params,value;
    char text[32]; size_t text_size=0,actual_size=0; const uint8_t *actual=NULL;
    assert(airplay_bplist_open(bytes,size,&doc)==AIRPLAY_BPLIST_OK);
    assert(airplay_bplist_root(&doc,&root)==AIRPLAY_BPLIST_OK);
    assert(airplay_bplist_dict_get(&doc,root,"type",&type)==AIRPLAY_BPLIST_OK);
    assert(airplay_bplist_get_string(&doc,type,text,sizeof(text),&text_size)==AIRPLAY_BPLIST_OK);
    assert(text_size==14 && !strcmp(text,"iAPSendMessage"));
    assert(airplay_bplist_dict_get(&doc,root,"params",&params)==AIRPLAY_BPLIST_OK);
    assert(airplay_bplist_dict_get(&doc,params,"data",&value)==AIRPLAY_BPLIST_OK);
    assert(airplay_bplist_get_data(&doc,value,&actual,&actual_size)==AIRPLAY_BPLIST_OK);
    assert(actual_size==data_size && !memcmp(actual,data,data_size));
}
static void verify_command(const uint8_t *plain,size_t size,uint32_t cseq,uint32_t stream_id,
    const uint8_t *data,size_t data_size) {
    airplay_rtsp_request_t request;
    assert(airplay_rtsp_parse_request(plain,size,&request)==AIRPLAY_RTSP_PARSE_COMPLETE);
    assert(request.consumed==size && !strcmp(request.method,"POST") &&
        !strcmp(request.path,"/command") && !strcmp(request.protocol,"RTSP/1.0"));
    char number[16]; snprintf(number,sizeof(number),"%u",cseq);
    assert(!strcmp(request.cseq,number));
    assert(header(&request,"content-type") &&
        !strcmp(header(&request,"content-type"),"application/x-apple-binary-plist"));
    snprintf(number,sizeof(number),"%u",(unsigned)request.body_len);
    assert(header(&request,"content-length") && !strcmp(header(&request,"content-length"),number));
    if (stream_id) {
        snprintf(number,sizeof(number),"%u",stream_id);
        assert(header(&request,"x-apple-streamid") && !strcmp(header(&request,"x-apple-streamid"),number));
    } else assert(!header(&request,"x-apple-streamid"));
    verify_plist(request.body,request.body_len,data,data_size);
}
static uint8_t digit(char c) { return c<='9'?(uint8_t)(c-'0'):(uint8_t)(c-'a'+10); }
static void golden_encoding(void) {
    static const uint8_t data[]={0xff,0x55,2,0,0xee,0x10};
    /* Python 3 plistlib.dumps({"type":"iAPSendMessage","params":{"data":
     * bytes.fromhex("ff550200ee10")}},fmt=plistlib.FMT_BINARY,sort_keys=False). */
    static const char golden[]=
        "62706c6973743030d201020304547479706556706172616d735e69415053656e644d657373616765"
        "d10506546461746146ff550200ee10080d1219282b3000000000000001010000000000000007"
        "00000000000000000000000000000037";
    uint8_t encoded[AIRPLAY_IAP_EVENT_MAX_PLAINTEXT]; size_t size=0;
    assert(airplay_iap_event_plist_encode(data,sizeof(data),encoded,sizeof(encoded),&size));
    assert(size==94 && strlen(golden)==size*2U);
    for (size_t n=0;n<size;++n) assert(encoded[n]==(uint8_t)((digit(golden[2*n])<<4U)|digit(golden[2*n+1])));
    verify_plist(encoded,size,data,sizeof(data));
    size_t failed=123;
    assert(!airplay_iap_event_plist_encode(data,sizeof(data),encoded,size-1,&failed) && !failed);
    assert(!airplay_iap_event_plist_encode(NULL,1,encoded,sizeof(encoded),&failed) && !failed);
    assert(!airplay_iap_event_plist_encode(data,0,encoded,sizeof(encoded),&failed) && !failed);
    assert(!airplay_iap_event_plist_encode(data,SIZE_MAX,encoded,sizeof(encoded),&failed) && !failed);
    assert(!airplay_iap_event_plist_encode(data,sizeof(data),NULL,sizeof(encoded),&failed) && !failed);
    assert(!airplay_iap_event_plist_encode(data,sizeof(data),encoded,sizeof(encoded),NULL));
    assert(airplay_iap_event_build_command(9,42,data,sizeof(data),encoded,sizeof(encoded),&size));
    static const char expected_header[]="POST /command RTSP/1.0\r\nX-Apple-StreamID: 9\r\n"
        "Content-Type: application/x-apple-binary-plist\r\nContent-Length: 94\r\nCSeq: 42\r\n\r\n";
    assert(!memcmp(encoded,expected_header,sizeof(expected_header)-1));
    assert(size==sizeof(expected_header)-1+94);
    verify_command(encoded,size,42,9,data,sizeof(data));
    assert(!airplay_iap_event_build_command(9,42,data,sizeof(data),encoded,size-1,&failed) && !failed);
    assert(!airplay_iap_event_build_command(9,0,data,sizeof(data),encoded,sizeof(encoded),&failed));
}
static void size_boundaries(const char *fixture_directory) {
    uint8_t data[AIRPLAY_IAP_EVENT_MAX_DATA_BYTES];
    for (size_t n=0;n<sizeof(data);++n) data[n]=(uint8_t)n;
    static const size_t lengths[]={1,14,15,203,204,207,208,255,256,2048};
    for (size_t n=0;n<sizeof(lengths)/sizeof(*lengths);++n) {
        uint8_t encoded[AIRPLAY_IAP_EVENT_MAX_PLAINTEXT]; size_t size=0,command_size=0;
        size_t data_size=lengths[n];
        assert(airplay_iap_event_plist_encode(data,data_size,encoded,sizeof(encoded),&size));
        verify_plist(encoded,size,data,data_size);
        if (data_size==2048) assert(size==AIRPLAY_IAP_EVENT_MAX_PLIST_BYTES);
        if (fixture_directory) {
            char path[512]; int len=snprintf(path,sizeof(path),"%s/iap-%u.plist",fixture_directory,(unsigned)data_size);
            assert(len>0 && (size_t)len<sizeof(path));
            FILE *out=fopen(path,"wb"); assert(out);
            assert(fwrite(encoded,1,size,out)==size && !fclose(out));
        }
        assert(airplay_iap_event_build_command(UINT32_MAX,UINT32_MAX,data,data_size,
            encoded,sizeof(encoded),&command_size));
        verify_command(encoded,command_size,UINT32_MAX,UINT32_MAX,data,data_size);
    }
}
static void epoch_and_interleaved_cipher(void) {
    static const uint8_t iap[]={0xff,0x55,2,0,0xee,0x10};
    uint8_t plain[8192];
    assert(!airplay_control_port_send_iap_for_epoch(1,iap,sizeof(iap)));
    assert(airplay_control_port_init()==ESP_OK);
    assert(!airplay_control_port_send_iap_for_epoch(1,iap,sizeof(iap)));
    assert(airplay_control_port_attach(NULL,key,0,0,write_bytes,&capture)==ESP_ERR_INVALID_ARG);
    reset_capture(); uint32_t epoch=attach(17,40);
    airplay_control_cipher_t *remote=remote_cipher();
    assert(!airplay_control_port_send_iap_for_epoch(0,iap,sizeof(iap)));
    assert(!airplay_control_port_send_iap_for_epoch(epoch+1,iap,sizeof(iap)));
    assert(!airplay_control_port_send_iap_for_epoch(epoch,NULL,1));
    assert(!airplay_control_port_send_iap_for_epoch(epoch,iap,0));
    assert(!airplay_control_port_send_iap_for_epoch(epoch,iap,2049));
    assert(!capture.calls && airplay_control_port_hid_epoch()==epoch);
    assert(airplay_control_port_send_iap_for_epoch(epoch,iap,sizeof(iap)) && capture.calls==1);
    size_t size=decrypt_capture(remote,plain,sizeof(plain));
    verify_command(plain,size,41,17,iap,sizeof(iap));

    /* HID and iAP share the actual outgoing CSeq and cipher nonce sequence. */
    reset_capture(); const uint8_t report[]={1,2,3};
    assert(airplay_control_port_send_hid_for_epoch(epoch,1,report,sizeof(report)));
    size=decrypt_capture(remote,plain,sizeof(plain)); airplay_rtsp_request_t request;
    assert(airplay_rtsp_parse_request(plain,size,&request)==AIRPLAY_RTSP_PARSE_COMPLETE);
    assert(!strcmp(request.cseq,"42") && header(&request,"x-apple-streamid"));
    reset_capture(); assert(airplay_control_port_request_main_screen_keyframe());
    size=decrypt_capture(remote,plain,sizeof(plain));
    assert(airplay_rtsp_parse_request(plain,size,&request)==AIRPLAY_RTSP_PARSE_COMPLETE);
    assert(!strcmp(request.cseq,"43"));

    reset_capture(); uint8_t large[2048]; for (size_t n=0;n<sizeof(large);++n) large[n]=(uint8_t)n;
    assert(airplay_control_port_send_iap_for_epoch(epoch,large,sizeof(large)));
    assert(capture.calls==5); // Five <=512-byte encrypted records, one RTSP POST.
    size=decrypt_capture(remote,plain,sizeof(plain));
    verify_command(plain,size,44,17,large,sizeof(large));

    /* Incoming authenticated requests still receive their encrypted ACK on the
     * same outgoing cipher sequence; RX storage is independent from iAP TX. */
    airplay_control_cipher_t *phone_tx=remote_cipher();
    static const uint8_t event[]="POST /command RTSP/1.0\r\nCSeq: 70\r\nContent-Length: 0\r\n\r\n";
    uint8_t encrypted[256]; size_t encrypted_size=0;
    assert(airplay_control_cipher_encrypt(phone_tx,event,sizeof(event)-1,encrypted,sizeof(encrypted),
        &encrypted_size)==AIRPLAY_CONTROL_CIPHER_OK);
    reset_capture(); assert(airplay_control_port_receive_encrypted(encrypted,encrypted_size)==ESP_OK);
    assert(incoming_requests==1 && capture.calls==1);
    size=decrypt_capture(remote,plain,sizeof(plain)); assert(size<sizeof(plain)); plain[size]=0;
    assert(strstr((char *)plain,"RTSP/1.0 200 OK\r\n") && strstr((char *)plain,"CSeq: 70\r\n"));
    reset_capture(); assert(airplay_control_port_send_iap_for_epoch(epoch,iap,sizeof(iap)));
    size=decrypt_capture(remote,plain,sizeof(plain)); verify_command(plain,size,45,17,iap,sizeof(iap));
    encrypted[encrypted_size-1]^=1;
    assert(airplay_control_port_receive_encrypted(encrypted,encrypted_size)!=ESP_OK);
    assert(!airplay_control_port_hid_epoch());
    reset_capture(); assert(!airplay_control_port_send_iap_for_epoch(epoch,iap,sizeof(iap)) && !capture.calls);
    airplay_control_cipher_destroy(phone_tx); airplay_control_cipher_destroy(remote);

    uint32_t next=attach(0,UINT32_MAX); assert(next && next!=epoch);
    remote=remote_cipher();
    assert(!airplay_control_port_send_iap_for_epoch(epoch,iap,sizeof(iap)) && !capture.calls);
    assert(airplay_control_port_send_iap_for_epoch(next,iap,sizeof(iap)));
    size=decrypt_capture(remote,plain,sizeof(plain)); verify_command(plain,size,1,0,iap,sizeof(iap));
    airplay_control_port_detach(); assert(!airplay_control_port_hid_epoch());
    assert(!airplay_control_port_send_iap_for_epoch(next,iap,sizeof(iap)));
    airplay_control_cipher_destroy(remote);
}
static void failed_writes_invalidate(void) {
    uint8_t data[2048]={0xff,0x5a};
    for (size_t fail_on=1;fail_on<=2;++fail_on) for (unsigned partial=0;partial<2;++partial) {
        reset_capture(); uint32_t epoch=attach(1,0);
        capture.fail_on=fail_on; capture.partial=partial!=0;
        assert(!airplay_control_port_send_iap_for_epoch(epoch,data,sizeof(data)));
        assert(capture.calls==fail_on && !airplay_control_port_hid_epoch());
        size_t written=capture.size;
        assert(!airplay_control_port_send_iap_for_epoch(epoch,data,sizeof(data)));
        assert(capture.calls==fail_on && capture.size==written);
        assert(!airplay_control_port_send_hid_for_epoch(epoch,1,data,1));
    }
    airplay_control_port_detach();
}
int main(int argc,char **argv) {
    golden_encoding(); size_boundaries(argc>1?argv[1]:NULL);
    epoch_and_interleaved_cipher(); failed_writes_invalidate();
    puts("iAP event: golden plist, bounds, epoch, encrypted HID/ACK interleave and partial-write invalidation passed");
    return 0;
}
