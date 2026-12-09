/* SPDX-License-Identifier: GPL-3.0-or-later; RTP framing and formats follow DiPlay AudioStream.kt,
 * MicrophonePacketizer.kt and MicrophoneStart.kt. */
#include "airplay_audio.h"
#include "airplay_audio_sink.h"
#include "airplay_pair_verify.h"
#include "net_port.h"
#include "net_port_address.h"
#include "airplay_audio_packet.h"
#include "airplay_audio_format.h"
#if CONFIG_COREP4X_WIRELESS_CARPLAY
#include "corep4x_audio_codecs.h"
#include "airplay_compressed_packet.h"
#endif
#include "mbedtls/platform_util.h"
#include "mbedtls/chachapoly.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_crc.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include <sys/socket.h>
#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <errno.h>

#define AUDIO_SLOTS 4
#if CONFIG_BOARD_M5STACK_COREP4X
/* Drain NCM's aggregated audio before the priority-8 USB probe feeds the next
 * block. Keep below USB's priority-10 library daemon and TCP/IP (18). */
#define AUDIO_TASK_PRIORITY 9
#define AUDIO_POLL_MS 1
#define AUDIO_RX_BURST 32
#else
#define AUDIO_TASK_PRIORITY 5
#define AUDIO_POLL_MS 5
#define AUDIO_RX_BURST 8
#endif
#define RTP_HEADER_BYTES 12
#define SEAL_OVERHEAD (RTP_HEADER_BYTES + 16 + 8)
/* A 1500-byte link MTU less the IPv6 and UDP headers. */
#define MAX_UDP_PAYLOAD (1500 - 40 - 8)
/* Start the uplink this long after SETUP when the phone plays nothing (Siri, voice notes). */
#define SILENT_START_US 500000
typedef struct {
    bool wanted, running;
    struct sockaddr_storage address;
    socklen_t address_length;
    uint8_t key[32];
    unsigned frames;
    uint16_t sequence;
    uint32_t timestamp;
    uint64_t nonce;
    int64_t start_at, next_at;
    uint32_t sent, failed, starved;
    bool live;      /* true: real microphone; false: sealed silence */
    int peak;
} uplink_t;
typedef struct {
    int data,control;
    unsigned type,rate,channels;
    uint64_t id,format,sink_generation;
    airplay_audio_codec codec;
#if CONFIG_COREP4X_WIRELESS_CARPLAY
    corep4x_audio_decoder_handle_t decoder;
    corep4x_audio_opus_encoder_handle_t encoder;
    airplay_compressed_receiver_t *compressed;
#endif
    char usage[32];
    uint8_t key[32];
    uint16_t data_port,control_port,last_seq;
    bool have_seq;
    uint32_t packets,bytes,bad,lost,reordered,crc,auth_errors,format_errors,sink_drops;
    uint32_t received, decode_max_us, submit_max_us, gap_max_us, last_timestamp;
    int64_t received_at;
    uint64_t decode_total_us, submit_total_us, tail_total_us;
    int peak;
    uplink_t mic;
} audio_slot_t;
static audio_slot_t slots[AUDIO_SLOTS];
static airplay_audio_sink sink;
static bool sink_installed;
bool airplay_audio_install_sink(const airplay_audio_sink *p) {
    if(sink_installed || !p || !p->open || !p->write || !p->close) return false;
    sink=*p; sink_installed=true; return true;
}
static SemaphoreHandle_t lock;
static uint8_t *packet, *uplink_packet;
static int16_t *mic_samples;
#if CONFIG_COREP4X_WIRELESS_CARPLAY
static int16_t *decoded_pcm;
static uint8_t *encoded_opus;
static bool wireless_prepared,selftest_requested;
static esp_err_t selftest_result;
static corep4x_audio_selftest_report_t selftest_report;
static SemaphoreHandle_t selftest_done;
#endif
static esp_err_t prepare_worker(void);

static bool number(const airplay_bplist_doc_t *doc,airplay_bplist_object_t stream,const char *key,uint64_t *out) {
    airplay_bplist_object_t value;
    return airplay_bplist_dict_get(doc,stream,key,&value)==AIRPLAY_BPLIST_OK &&
        airplay_bplist_get_uint(doc,value,out)==AIRPLAY_BPLIST_OK;
}
/* -1 when absent; the phone sends `input` as a boolean or an integer. */
static int flag(const airplay_bplist_doc_t *doc,airplay_bplist_object_t stream,const char *key) {
    airplay_bplist_object_t value; bool b; uint64_t n;
    if (airplay_bplist_dict_get(doc,stream,key,&value)!=AIRPLAY_BPLIST_OK) return -1;
    if (airplay_bplist_get_bool(doc,value,&b)==AIRPLAY_BPLIST_OK) return b;
    if (airplay_bplist_get_uint(doc,value,&n)==AIRPLAY_BPLIST_OK) return n!=0;
    return -1;
}
static int udp(uint16_t *port,int family) {
    struct sockaddr_storage addr;
    socklen_t len;
    if (!net_port_local_address_native(&addr,&len,family,0)) {
        ESP_LOGE("AUDIO","selected local address unavailable family=%d",family);return -1;
    }
    int fd=socket(addr.ss_family,SOCK_DGRAM,IPPROTO_UDP);
    if (fd<0) { ESP_LOGE("AUDIO","UDP socket failed errno=%d (%s)",errno,strerror(errno));return -1; }
    if (bind(fd,(struct sockaddr *)&addr,len)) {
        ESP_LOGE("AUDIO","UDP bind failed errno=%d (%s)",errno,strerror(errno));close(fd);return -1;
    }
    len=sizeof(addr);
    if (getsockname(fd,(struct sockaddr *)&addr,&len) ||
        !net_port_address_valid(&addr,len) || net_port_address_port(&addr)==0) {
        ESP_LOGE("AUDIO","UDP local port failed errno=%d (%s)",errno,strerror(errno));close(fd);return -1;
    }
    fcntl(fd,F_SETFL,O_NONBLOCK);
    *port=net_port_address_port(&addr); return fd;
}
static void clear(audio_slot_t *s) {
    if (s->type) {
        close(s->data); close(s->control);
        if(s->sink_generation) sink.close(s->sink_generation);
        if(s->mic.live && sink.mic_stop) sink.mic_stop();
        ESP_LOGI("AUDIO","stop type=%u usage=%s packets=%lu pcm_bytes=%lu bad=%lu auth_errors=%lu format_errors=%lu sink_drops=%lu uplink=%s sent=%lu failed=%lu starved=%lu",
            s->type,s->usage,(unsigned long)s->packets,(unsigned long)s->bytes,(unsigned long)s->bad,
                    (unsigned long)s->auth_errors,(unsigned long)s->format_errors,(unsigned long)s->sink_drops,
            s->mic.live?"mic":(s->mic.wanted?"silence":"off"),
            (unsigned long)s->mic.sent,(unsigned long)s->mic.failed,(unsigned long)s->mic.starved);
    }
#if CONFIG_COREP4X_WIRELESS_CARPLAY
    corep4x_audio_decoder_close(&s->decoder);
    corep4x_audio_opus_encoder_close(&s->encoder);
    airplay_compressed_receiver_destroy(s->compressed);
#endif
    mbedtls_platform_zeroize(s,sizeof(*s));
}
/* DiPlay's iPhone rule: calls and Siri always record; app audio only when the phone asks for input. */
static bool wants_microphone(const char *usage,int input,uint64_t phone_port) {
    if (!strcmp(usage,"telephony") || !strcmp(usage,"speechRecognition")) return true;
    if (!strcmp(usage,"default") || !strcmp(usage,"compatibility"))
        return input>=0 ? input==1 : (phone_port>0 && phone_port<65536);
    return false;
}
static unsigned uplink_frames(unsigned rate,unsigned channels,uint64_t frames_per_packet) {
    const unsigned max_frames=(MAX_UDP_PAYLOAD-SEAL_OVERHEAD)/(channels*2);
    if (frames_per_packet>0 && frames_per_packet<=max_frames) return (unsigned)frames_per_packet;
    static const unsigned millis[]={20,10,5};
    for (unsigned i=0;i<3;++i) if (rate*millis[i]/1000<=max_frames) return rate*millis[i]/1000;
    return max_frames;
}
/* Seals one uplink packet. samples: m->frames mono samples, or NULL for silence
 * (used only when the board has no microphone). Wire PCM is big-endian. */
static void send_uplink(audio_slot_t *s,const int16_t *samples) {
    uplink_t *m=&s->mic;
    size_t body=(size_t)m->frames*s->channels*2;
#if CONFIG_COREP4X_WIRELESS_CARPLAY
    if(s->codec==AIRPLAY_CODEC_OPUS) {
        if(!s->encoder || !encoded_opus) { ++m->failed; return; }
        if(!samples) { memset(mic_samples,0,m->frames*sizeof(*mic_samples)); samples=mic_samples; }
        for(unsigned i=0;i<m->frames;++i) {
            int peak=samples[i]<0?-(int)samples[i]:samples[i]; if(peak>m->peak) m->peak=peak;
        }
        corep4x_audio_frame_result_t encoded;
        const esp_err_t rc=corep4x_audio_opus_encoder_encode(s->encoder,samples,
            m->frames*sizeof(*samples),encoded_opus,COREP4X_AUDIO_MAX_PACKET_BYTES,&encoded);
        if(rc!=ESP_OK || !encoded.output_bytes || encoded.output_bytes>MAX_UDP_PAYLOAD-SEAL_OVERHEAD) {
            ++m->failed; return;
        }
        body=encoded.output_bytes;
    }
#endif
    uint8_t *p=uplink_packet;
    memset(p,0,RTP_HEADER_BYTES+body);
#if CONFIG_COREP4X_WIRELESS_CARPLAY
    if(s->codec==AIRPLAY_CODEC_OPUS) memcpy(p+RTP_HEADER_BYTES,encoded_opus,body);
    else
#endif
    if (samples) {
        uint8_t *q=p+RTP_HEADER_BYTES;
        for (unsigned i=0;i<m->frames;++i) {
            const int v=samples[i];
            if ((v<0?-v:v)>m->peak) m->peak=v<0?-v:v;
            for (unsigned c=0;c<s->channels;++c) { *q++=(uint8_t)((uint16_t)v>>8); *q++=(uint8_t)v; }
        }
    }
    p[0]=0x80; p[1]=(uint8_t)(s->type&0x7f);
    p[2]=(uint8_t)(m->sequence>>8); p[3]=(uint8_t)m->sequence;
    p[4]=(uint8_t)(m->timestamp>>24); p[5]=(uint8_t)(m->timestamp>>16);
    p[6]=(uint8_t)(m->timestamp>>8); p[7]=(uint8_t)m->timestamp;
    uint8_t nonce[12]={0};
    for (unsigned i=0;i<8;++i) nonce[4+i]=(uint8_t)(m->nonce>>(8*i));
    mbedtls_chachapoly_context ctx;
    mbedtls_chachapoly_init(&ctx);
    int result=mbedtls_chachapoly_setkey(&ctx,m->key);
    if (!result) result=mbedtls_chachapoly_encrypt_and_tag(&ctx,body,nonce,p+4,8,
        p+RTP_HEADER_BYTES,p+RTP_HEADER_BYTES,p+RTP_HEADER_BYTES+body);
    mbedtls_chachapoly_free(&ctx);
    memcpy(p+RTP_HEADER_BYTES+body+16,nonce+4,8);
    const size_t length=RTP_HEADER_BYTES+body+24;
    if (!result && sendto(s->data,p,length,0,(struct sockaddr *)&m->address,m->address_length)==(ssize_t)length)
        ++m->sent;
    else ++m->failed;
    m->sequence++; m->timestamp+=m->frames; m->nonce++;
}
static void start_uplink(audio_slot_t *s,const char *reason) {
    uplink_t *m=&s->mic;
    if (!m->wanted || m->running) return;
    m->running=true; m->next_at=esp_timer_get_time();
    m->live=sink.mic_start && sink.mic_read && mic_samples && sink.mic_start();
    if (m->live) ESP_LOGI("AUDIO","uplink=mic start type=%u usage=%s reason=%s rate=%u channels=%u frames=%u",
        s->type,s->usage,reason,s->rate,s->channels,m->frames);
    else ESP_LOGW("AUDIO","uplink=silence start type=%u usage=%s reason=%s rate=%u channels=%u frames=%u (no microphone)",
        s->type,s->usage,reason,s->rate,s->channels,m->frames);
}
static void service_uplink(audio_slot_t *s,int64_t now) {
    uplink_t *m=&s->mic;
    if (!m->wanted) return;
    if (!m->running) {
        if (m->start_at && now>=m->start_at) start_uplink(s,"no_downlink_500ms");
        if (!m->running) return;
    }
    if (m->live) {
        /* Paced by the microphone clock: send whatever full packets are captured. */
        unsigned burst=0;
        for (;burst<4 && sink.mic_read(s->rate,mic_samples,m->frames)==m->frames;++burst) send_uplink(s,mic_samples);
        if (!burst && now-m->next_at>200000) { ++m->starved; m->next_at=now; }
        if (burst) m->next_at=now;
        return;
    }
    const int64_t period=(int64_t)m->frames*1000000/s->rate;
    if (now-m->next_at>8*period) m->next_at=now-period; /* after a long stall, do not burst */
    for (unsigned burst=0;burst<4 && now>=m->next_at;++burst) { send_uplink(s,NULL); m->next_at+=period; }
}
static void consume(audio_slot_t *s,int n) {
    const int64_t entered=esp_timer_get_time();
    if (s->received_at && entered-s->received_at>s->gap_max_us) s->gap_max_us=(uint32_t)(entered-s->received_at);
    s->received_at=entered; ++s->received;
    airplay_audio_packet decoded;
    airplay_audio_packet_result result;
#if CONFIG_COREP4X_WIRELESS_CARPLAY
    if(s->codec!=AIRPLAY_CODEC_PCM) {
        memset(&decoded,0,sizeof(decoded));
        airplay_compressed_packet_t frame;
        airplay_compressed_result_t opened=airplay_compressed_packet_open(s->compressed,packet,(size_t)n,&frame);
        if(opened!=AIRPLAY_COMPRESSED_OK) {
            result=opened==AIRPLAY_COMPRESSED_AUTH_ERROR?AIRPLAY_AUDIO_PACKET_AUTH_ERROR:AIRPLAY_AUDIO_PACKET_FORMAT_ERROR;
        } else {
            corep4x_audio_frame_result_t pcm;
            esp_err_t rc=corep4x_audio_decoder_decode(s->decoder,frame.payload,frame.payload_size,
                decoded_pcm,COREP4X_AUDIO_MAX_PCM_BYTES,&pcm);
            if(rc!=ESP_OK || pcm.input_consumed!=frame.payload_size || pcm.sample_rate!=s->rate || pcm.channels!=s->channels) {
                if(s->format_errors<3) ESP_LOGW("AUDIO","compressed_decode_failed type=%u codec=%u error=%d payload=%u",s->type,s->codec,rc,(unsigned)frame.payload_size);
                result=AIRPLAY_AUDIO_PACKET_FORMAT_ERROR;
            } else {
                /* Existing sink is network S16. Codec output is native S16;
                 * preserve the old wired sink contract and natural RTP clock. */
                uint8_t *bytes=(uint8_t *)decoded_pcm;
                for(size_t i=0;i<pcm.output_bytes;i+=2) { uint8_t b=bytes[i]; bytes[i]=bytes[i+1]; bytes[i+1]=b; }
                decoded=(airplay_audio_packet){frame.sequence,frame.timestamp,bytes,pcm.output_bytes};
                result=AIRPLAY_AUDIO_PACKET_OK;
            }
        }
    } else
#endif
    result=airplay_audio_packet_decode(s->key,s->channels,packet,(size_t)n,&decoded);
    const int64_t decrypted=esp_timer_get_time();
    s->decode_total_us+=(uint64_t)(decrypted-entered);
    if (decrypted-entered>s->decode_max_us) s->decode_max_us=(uint32_t)(decrypted-entered);
    if (result!=AIRPLAY_AUDIO_PACKET_OK) {
        ++s->bad;
        if (result==AIRPLAY_AUDIO_PACKET_AUTH_ERROR) ++s->auth_errors;
        else ++s->format_errors;
        return;
    }
    size_t size=decoded.size;
    uint16_t seq=decoded.sequence;
    if (s->received<=8) ESP_LOGI("AUDIO","RTP seq=%u step=%u timestamp=%lu step=%lu frames=%u decode_us=%lu",
        seq,(unsigned)(uint16_t)(seq-s->last_seq),(unsigned long)decoded.timestamp,
        (unsigned long)(decoded.timestamp-s->last_timestamp),(unsigned)(size/(s->channels*2)),(unsigned long)(decrypted-entered));
    s->last_timestamp=decoded.timestamp;
    if (s->have_seq) {
        int16_t delta=(int16_t)(seq-s->last_seq);
        if (delta<=0) { ++s->reordered; }
        if (delta>1) s->lost+=(unsigned)delta-1;
    }
    if(!s->have_seq || (uint16_t)(seq-s->last_seq)<0x8000) s->last_seq=seq;
    s->have_seq=true;
    uint32_t timestamp=decoded.timestamp;
    const bool accepted=!s->sink_generation || sink.write(s->sink_generation,timestamp,decoded.pcm,size);
    const int64_t submitted=esp_timer_get_time();
    s->submit_total_us+=(uint64_t)(submitted-decrypted);
    if (submitted-decrypted>s->submit_max_us) s->submit_max_us=(uint32_t)(submitted-decrypted);
    if (!accepted) { ++s->sink_drops; return; }
    ++s->packets; s->bytes+=size;
    s->crc=esp_rom_crc32_le(s->crc,decoded.pcm,size);
    // DiPlay byteSwapS16 converts this network-order LPCM to native little endian.
    for (size_t i=0;i<size;i+=2) {
        int value=(int16_t)((decoded.pcm[i]<<8)|decoded.pcm[i+1]);
        if (value<0) value=-value;
        if (value>s->peak) s->peak=value;
    }
    s->tail_total_us+=(uint64_t)(esp_timer_get_time()-submitted);
    if (s->packets==1) {
        ESP_LOGI("AUDIO","PCM_FIRST type=%u usage=%s rate=%u channels=%u bytes=%u sink=%s",
            s->type,s->usage,s->rate,s->channels,(unsigned)size,s->sink_generation?"pcm_playback":"none");
        start_uplink(s,"first_downlink");
    }
}
static void task(void *arg) {
    (void)arg;
    TickType_t last=0;
    while (true) {
        xSemaphoreTake(lock,portMAX_DELAY);
#if CONFIG_COREP4X_WIRELESS_CARPLAY
        if(selftest_requested) {
            selftest_requested=false;
            xSemaphoreGive(lock);
            esp_err_t result=corep4x_audio_codecs_selftest(&selftest_report);
            xSemaphoreTake(lock,portMAX_DELAY);
            selftest_result=result;
            wireless_prepared=result==ESP_OK && (selftest_report.aac_rates_passed&2)==2 &&
                (selftest_report.opus_decode_rates_passed&14)==14 && (selftest_report.opus_encode_rates_passed&14)==14;
            ESP_LOGI("AUDIO","WIRELESS_CODECS_TEST result=%d ready=%u AAC=%lu OpusRX=%lu OpusTX=%lu stack_free=%u",
                result,wireless_prepared,(unsigned long)selftest_report.aac_rates_passed,
                (unsigned long)selftest_report.opus_decode_rates_passed,(unsigned long)selftest_report.opus_encode_rates_passed,
                (unsigned)uxTaskGetStackHighWaterMark(NULL));
            xSemaphoreGive(lock); xSemaphoreGive(selftest_done); continue;
        }
#endif
        const int64_t now=esp_timer_get_time();
        for (unsigned i=0;i<AUDIO_SLOTS;++i) {
            audio_slot_t *s=&slots[i];
            if (!s->type) continue;
            // Bound per-stream work so music cannot starve guidance or control.
            for (unsigned burst=0;burst<AUDIO_RX_BURST;++burst) {
                int n=recv(s->data,packet,4096,MSG_DONTWAIT);
                if (n<=0) break;
                consume(s,n);
            }
            for (unsigned burst=0;burst<4;++burst) if (recv(s->control,packet,4096,MSG_DONTWAIT)<=0) break;
            service_uplink(s,now);
            if (xTaskGetTickCount()-last>=pdMS_TO_TICKS(3000)) {
                ESP_LOGI("AUDIO","PCM type=%u usage=%s packets=%lu bytes=%lu auth_or_format_errors=%lu auth_errors=%lu format_errors=%lu sink_drops=%lu lost=%lu reordered=%lu peak=%d crc=%08lx sink=%s uplink=%s sent=%lu failed=%lu starved=%lu mic_peak=%d",
                    s->type,s->usage,(unsigned long)s->packets,(unsigned long)s->bytes,(unsigned long)s->bad,
                    (unsigned long)s->auth_errors,(unsigned long)s->format_errors,(unsigned long)s->sink_drops,
                    (unsigned long)s->lost,(unsigned long)s->reordered,s->peak,(unsigned long)s->crc,
                    s->sink_generation?"pcm_playback":"none",
                    s->mic.running?(s->mic.live?"mic":"silence"):(s->mic.wanted?"pending":"off"),
                    (unsigned long)s->mic.sent,(unsigned long)s->mic.failed,(unsigned long)s->mic.starved,s->mic.peak);
                s->mic.peak=0;
                ESP_LOGI("AUDIO","RX received=%lu decode_max_us=%lu submit_max_us=%lu gap_max_us=%lu avg_us=%lu/%lu/%lu",
                    (unsigned long)s->received,(unsigned long)s->decode_max_us,(unsigned long)s->submit_max_us,(unsigned long)s->gap_max_us,
                    (unsigned long)(s->decode_total_us/(s->received?s->received:1)),(unsigned long)(s->submit_total_us/(s->received?s->received:1)),(unsigned long)(s->tail_total_us/(s->received?s->received:1)));
            }
        }
        if (xTaskGetTickCount()-last>=pdMS_TO_TICKS(3000)) last=xTaskGetTickCount();
        xSemaphoreGive(lock);
        vTaskDelay(pdMS_TO_TICKS(AUDIO_POLL_MS));
    }
}
static esp_err_t prepare_worker(void) {
    if (!lock) {
        lock=xSemaphoreCreateMutex();
#if CONFIG_BOARD_M5STACK_COREP4X
        /* The small working packet is read/written repeatedly by software
         * crypto. Keep it internal; the long PCM queues remain in PSRAM. */
        packet=heap_caps_malloc(4096,MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT);
#else
        packet=heap_caps_malloc(4096,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
#endif
        uplink_packet=heap_caps_malloc(MAX_UDP_PAYLOAD,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
        #if CONFIG_COREP4X_WIRELESS_CARPLAY
        mic_samples=heap_caps_malloc(1920,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
        decoded_pcm=heap_caps_malloc(COREP4X_AUDIO_MAX_PCM_BYTES,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
        encoded_opus=heap_caps_malloc(COREP4X_AUDIO_MAX_PACKET_BYTES,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
        selftest_done=xSemaphoreCreateBinary();
#else
        mic_samples=heap_caps_malloc(MAX_UDP_PAYLOAD,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
#endif
        if (!lock || !packet || !uplink_packet || !mic_samples
#if CONFIG_COREP4X_WIRELESS_CARPLAY
            || !decoded_pcm || !encoded_opus || !selftest_done
#endif
        ) {
            ESP_LOGE("AUDIO","worker buffer allocation failed");
            if (lock) vSemaphoreDelete(lock);
            heap_caps_free(packet); heap_caps_free(uplink_packet); heap_caps_free(mic_samples);
#if CONFIG_COREP4X_WIRELESS_CARPLAY
            heap_caps_free(decoded_pcm); heap_caps_free(encoded_opus); decoded_pcm=NULL; encoded_opus=NULL;
            if(selftest_done) vSemaphoreDelete(selftest_done);
            selftest_done=NULL;
#endif
            packet=uplink_packet=NULL; mic_samples=NULL; lock=NULL; return ESP_ERR_NO_MEM;
        }
        #if CONFIG_COREP4X_WIRELESS_CARPLAY
        const unsigned stack_bytes=32768;
#else
        const unsigned stack_bytes=4096;
#endif
        if (xTaskCreate(task,"audio_pcm",stack_bytes,NULL,AUDIO_TASK_PRIORITY,NULL)!=pdPASS) {
            ESP_LOGE("AUDIO","worker task allocation failed");
            heap_caps_free(packet); heap_caps_free(uplink_packet); heap_caps_free(mic_samples);
#if CONFIG_COREP4X_WIRELESS_CARPLAY
            heap_caps_free(decoded_pcm); heap_caps_free(encoded_opus); decoded_pcm=NULL; encoded_opus=NULL;
            if(selftest_done) vSemaphoreDelete(selftest_done);
            selftest_done=NULL;
#endif
            packet=uplink_packet=NULL; mic_samples=NULL;
            vSemaphoreDelete(lock); lock=NULL; return ESP_ERR_NO_MEM;
        }
    }
    return ESP_OK;
}
esp_err_t airplay_audio_prepare_wireless(void) {
#if CONFIG_COREP4X_WIRELESS_CARPLAY
    esp_err_t rc=prepare_worker(); if(rc!=ESP_OK) return rc;
    xSemaphoreTake(lock,portMAX_DELAY);
    if(wireless_prepared) { xSemaphoreGive(lock); return ESP_OK; }
    for(unsigned i=0;i<AUDIO_SLOTS;++i) if(slots[i].type) { xSemaphoreGive(lock); return ESP_ERR_INVALID_STATE; }
    (void)xSemaphoreTake(selftest_done,0);
    selftest_requested=true;
    xSemaphoreGive(lock);
    if(xSemaphoreTake(selftest_done,pdMS_TO_TICKS(30000))!=pdTRUE) return ESP_ERR_TIMEOUT;
    xSemaphoreTake(lock,portMAX_DELAY);
    rc=wireless_prepared?ESP_OK:(selftest_result!=ESP_OK?selftest_result:ESP_FAIL);
    xSemaphoreGive(lock); return rc;
#else
    return ESP_ERR_NOT_SUPPORTED;
#endif
}
bool airplay_audio_start(const airplay_rtsp_pairing_t *pairing,
    const airplay_bplist_doc_t *doc,airplay_bplist_object_t stream,
    const struct sockaddr_storage *peer,socklen_t peer_length,
    airplay_stream_ports_t *ports) {
    if (peer && !net_port_address_valid(peer,peer_length)) return false;
    const int family=peer?peer->ss_family:AF_UNSPEC;
    uint64_t type,id,format,phone_port=0,frames_per_packet=0;
    char keys[200]="";
    (void)airplay_bplist_dict_keys(doc,stream,keys,sizeof(keys));
    if (!number(doc,stream,"type",&type) || (type!=100 && type!=101 && type!=102) ||
        !number(doc,stream,"streamConnectionID",&id) || !number(doc,stream,"audioFormat",&format)) {
        ESP_LOGW("AUDIO","setup rejected: missing fields keys=[%s]",keys);
        return false;
    }
    (void)number(doc,stream,"dataPort",&phone_port);
    (void)number(doc,stream,"framesPerPacket",&frames_per_packet);
    const int input=flag(doc,stream,"input");
    bool wireless=false;
#if CONFIG_COREP4X_WIRELESS_CARPLAY
    wireless=wireless_prepared && net_port_selected_network()==NET_PORT_NETWORK_WIFI_AP;
#endif
    airplay_audio_format profile;
    if(!airplay_audio_format_get(type,format,wireless,&profile)) {
        ESP_LOGW("AUDIO","unsupported_format type=%u format=0x%llx wireless=%u",(unsigned)type,(unsigned long long)format,wireless);
        return false;
    }
    const unsigned rate=profile.rate,channels=profile.channels;
    char usage[32]="default";
    airplay_bplist_object_t value; size_t length;
    if (airplay_bplist_dict_get(doc,stream,"audioType",&value)==AIRPLAY_BPLIST_OK &&
        airplay_bplist_get_string(doc,value,usage,sizeof(usage),&length)!=AIRPLAY_BPLIST_OK) return false;
    const bool microphone=type==100 && peer && wants_microphone(usage,input,phone_port);
    ESP_LOGI("AUDIO","setup type=%u usage=%s format=0x%llx rate=%u channels=%u input=%d phone_port=%u frames_per_packet=%u microphone=%s keys=[%s]",
        (unsigned)type,usage,(unsigned long long)format,rate,channels,input,(unsigned)phone_port,
        (unsigned)frames_per_packet,microphone?"on":"off",keys);
    if (microphone && (phone_port==0 || phone_port>65535)) {
        ESP_LOGW("AUDIO","setup rejected: microphone wanted but no phone port");
        return false;
    }
    if(prepare_worker()!=ESP_OK) return false;
    xSemaphoreTake(lock,portMAX_DELAY);
    audio_slot_t *s=NULL;
    for (unsigned i=0;i<AUDIO_SLOTS;++i) if (slots[i].type && slots[i].id==id &&
        (slots[i].type!=type || slots[i].format!=format || strcmp(slots[i].usage,usage))) goto failed;
    for (unsigned i=0;i<AUDIO_SLOTS;++i) if (slots[i].type==type && !strcmp(slots[i].usage,usage)) { s=&slots[i]; break; }
    if (s && s->id==id && s->format==format) goto ready;
    if (!s) for (unsigned i=0;i<AUDIO_SLOTS;++i) if (!slots[i].type) { s=&slots[i]; break; }
    if (!s) goto failed;
    clear(s);
    s->codec=profile.codec;
    if (airplay_rtsp_pairing_derive_screen_output_key(pairing,id,s->key)!=AIRPLAY_PAIR_VERIFY_OK) { clear(s); goto failed; }
#if CONFIG_COREP4X_WIRELESS_CARPLAY
    if(profile.codec!=AIRPLAY_CODEC_PCM) {
        corep4x_audio_decoder_config_t cfg={.codec=profile.codec==AIRPLAY_CODEC_AAC_LC?COREP4X_AUDIO_CODEC_AAC_LC:COREP4X_AUDIO_CODEC_OPUS,
            .sample_rate=rate,.channels=channels,.aac_lc_profile_verified=profile.codec==AIRPLAY_CODEC_AAC_LC,.opus_frame_duration_us=0};
        if(corep4x_audio_decoder_open(&cfg,&s->decoder)!=ESP_OK ||
            airplay_compressed_receiver_create(s->key,&s->compressed)!=AIRPLAY_COMPRESSED_OK) { clear(s); goto failed; }
        if(microphone) {
            corep4x_audio_opus_encoder_config_t encoder={.sample_rate=rate,.frame_duration_us=20000,.bitrate=64000,
                .complexity=2,.voice_application=true,.enable_vbr=true};
            if(profile.codec!=AIRPLAY_CODEC_OPUS || corep4x_audio_opus_encoder_open(&encoder,&s->encoder)!=ESP_OK) { clear(s); goto failed; }
        }
    }
#endif
    if (microphone) {
        if (airplay_rtsp_pairing_derive_stream_input_key(pairing,id,s->mic.key)!=AIRPLAY_PAIR_VERIFY_OK) { clear(s); goto failed; }
        s->mic.wanted=true;
        s->mic.address=*peer;
        s->mic.address_length=net_port_address_size(peer);
        (void)net_port_address_set_port(&s->mic.address,(uint16_t)phone_port);
        s->mic.frames=profile.codec==AIRPLAY_CODEC_OPUS?rate/50:uplink_frames(rate,channels,frames_per_packet);
        // Calls wait for their downlink (it is the echo reference); everything else may start silent.
        if (strcmp(usage,"telephony")) s->mic.start_at=esp_timer_get_time()+SILENT_START_US;
    }
    s->data=udp(&s->data_port,family);
    s->control=udp(&s->control_port,family);
    if (s->data<0 || s->control<0) {
        if (s->data>=0) close(s->data);
        if (s->control>=0) close(s->control);
        clear(s); goto failed;
    }
    s->type=type; s->id=id; s->format=format; s->rate=rate; s->channels=channels;
    memcpy(s->usage,usage,sizeof(usage));
    // Media and guidance use separate playback lanes; unsupported lanes remain receive-only.
    s->sink_generation=sink_installed?sink.open(type,rate,channels):0;
    ESP_LOGI("AUDIO","ready type=%u usage=%s rate=%u channels=%u data=%u control=%u sink=%s",
        s->type,s->usage,rate,channels,s->data_port,s->control_port,s->sink_generation?"pcm_playback":"none");
ready:
    *ports=(airplay_stream_ports_t){.type=type,.connection_id=id,.data_port=s->data_port,.control_port=s->control_port};
    xSemaphoreGive(lock); return true;
failed:
    xSemaphoreGive(lock); return false;
}
void airplay_audio_duck(bool ducked) {
    if (sink_installed && sink.duck) sink.duck(ducked);
}
void airplay_audio_stop(unsigned type) {
    if (!lock) return;
    xSemaphoreTake(lock,portMAX_DELAY);
    for (unsigned i=0;i<AUDIO_SLOTS;++i) if (!type || slots[i].type==type) clear(&slots[i]);
    xSemaphoreGive(lock);
}

bool airplay_audio_stream_active(uint64_t connection_id,unsigned type) {
    if(!lock) return false;
    bool active=false;
    xSemaphoreTake(lock,portMAX_DELAY);
    for(unsigned i=0;i<AUDIO_SLOTS;++i)
        if(slots[i].type==type && slots[i].id==connection_id) { active=true; break; }
    xSemaphoreGive(lock); return active;
}
