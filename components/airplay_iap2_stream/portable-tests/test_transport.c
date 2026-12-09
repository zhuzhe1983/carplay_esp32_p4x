/* SPDX-License-Identifier: GPL-3.0-or-later; test-only TCP lifecycle integration. */
#include "airplay_iap2_stream.h"
#include "host_runtime.h"
#include "mbedtls/chachapoly.h"
#include <assert.h>
#include <string.h>
#include <unistd.h>

static atomic_uint exits;
static void exited(void *p) {
    assert(p==(void *)1);
    /* Exercise the documented callback self-stop path: it must not selfjoin. */
    airplay_iap2_stream_stop();atomic_fetch_add(&exits,1);
}
static void await_exits(unsigned wanted) {
    TickType_t start=xTaskGetTickCount();
    while(atomic_load(&exits)<wanted) {assert(xTaskGetTickCount()-start<2000);vTaskDelay(1);}
}
static int connect_peer(uint16_t port,int family) {
    struct sockaddr_storage addr;socklen_t n=sizeof(addr);
    assert(net_port_local_address_native(&addr,&n,family,port));
    int fd=socket(family,SOCK_STREAM,0);assert(fd>=0);
    struct timeval timeout={.tv_sec=2};
    assert(!setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout)));
    assert(!connect(fd,(const struct sockaddr *)&addr,n));return fd;
}
static void exact_read(int fd,uint8_t *p,size_t n) {
    while(n) {ssize_t k=recv(fd,p,n,0);assert(k>0);p+=k;n-=(size_t)k;}
}
static size_t seal(const uint8_t key[32],uint64_t counter,const uint8_t *p,size_t n,uint8_t *out) {
    uint8_t nonce[12]={0};for(unsigned i=0;i<8;++i)nonce[4+i]=(uint8_t)(counter>>(8*i));
    out[0]=(uint8_t)n;out[1]=(uint8_t)(n>>8);
    mbedtls_chachapoly_context c;mbedtls_chachapoly_init(&c);assert(!mbedtls_chachapoly_setkey(&c,key));
    assert(!mbedtls_chachapoly_encrypt_and_tag(&c,n,nonce,out,2,p,out+2,out+2+n));
    mbedtls_chachapoly_free(&c);return n+18;
}
static size_t open_record(int fd,const uint8_t key[32],uint64_t counter,uint8_t *plain) {
    uint8_t sealed[256],nonce[12]={0};exact_read(fd,sealed,2);
    size_t n=sealed[0]|(size_t)sealed[1]<<8;assert(n<=sizeof(sealed)-18);
    exact_read(fd,sealed+2,n+16);
    for(unsigned i=0;i<8;++i)nonce[4+i]=(uint8_t)(counter>>(8*i));
    mbedtls_chachapoly_context c;mbedtls_chachapoly_init(&c);assert(!mbedtls_chachapoly_setkey(&c,key));
    assert(!mbedtls_chachapoly_auth_decrypt(&c,n,nonce,sealed,2,sealed+2+n,sealed+2,plain));
    mbedtls_chachapoly_free(&c);return n;
}
int main(void) {
    assert(!airplay_iap2_stream_init());
    airplay_rtsp_pairing_t pairing={.verified=false};uint16_t port=999,again=999;
    assert(airplay_iap2_stream_start(&pairing,"42",2,exited,(void *)1,&port)==ESP_ERR_INVALID_STATE && !port);
    pairing.verified=true;
    assert(airplay_iap2_stream_start(&pairing,NULL,0,NULL,NULL,&port)==ESP_ERR_INVALID_ARG && !port);
    assert(!airplay_iap2_stream_start(&pairing,"42",2,exited,(void *)1,&port));assert(port);
    uint32_t epoch=airplay_iap2_stream_generation();assert(epoch && airplay_iap2_stream_alive(epoch));
    assert(!airplay_iap2_stream_connected(epoch));
    assert(!airplay_iap2_stream_start(&pairing,"42",2,NULL,NULL,&again));
    assert(again==port && airplay_iap2_stream_generation()==epoch);
    assert(airplay_iap2_stream_start(&pairing,"43",2,NULL,NULL,&again)==ESP_ERR_INVALID_STATE && !again);
    assert(airplay_iap2_stream_write(epoch,(const uint8_t *)"out",3,0));
    int fd=connect_peer(port,AF_INET);
    uint8_t output[32],input[32],plain[128],wire[128];
    assert(!airplay_rtsp_pairing_derive_data_stream_keys(&pairing,"42",2,output,input));
    size_t n=open_record(fd,input,0,plain);
    assert(n==35 && !memcmp(plain+4,"asyn",4) && !memcmp(plain+16,"cmnd",4) && !memcmp(plain+32,"out",3));
    memset(plain,0,35);plain[3]=35;memcpy(plain+4,"sync",4);memcpy(plain+16,"comm",4);plain[27]=7;memcpy(plain+32,"iap",3);
    n=seal(output,0,plain,35,wire);
    for(size_t i=0;i<n;++i)assert(send(fd,wire+i,1,0)==1);
    n=open_record(fd,input,1,plain);
    assert(n==32 && !memcmp(plain+4,"rply",4) && !memcmp(plain+16,"\0\0\0\0",4) && plain[27]==7);
    assert(airplay_iap2_stream_read(epoch,plain,2,1000)==2 && !memcmp(plain,"ia",2));
    assert(airplay_iap2_stream_read(epoch,plain,2,1000)==1 && plain[0]=='p');
    assert(!airplay_iap2_stream_read(epoch,plain,2,0));
    /* Idempotence after both directional counters were consumed preserves them. */
    assert(!airplay_iap2_stream_start(&pairing,"42",2,NULL,NULL,&again) && again==port);
    assert(airplay_iap2_stream_write(epoch,(const uint8_t *)"next",4,10));
    assert(open_record(fd,input,2,plain)==36 && !memcmp(plain+32,"next",4));
    /* Duplicate nonce from first request fails; no unverified bytes escape. */
    assert(send(fd,wire,53,0)==53);
    await_exits(1);assert(!airplay_iap2_stream_alive(epoch));
    assert(airplay_iap2_stream_read(epoch,plain,sizeof(plain),0)==-1);
    airplay_iap2_stream_stop();close(fd);
    assert(!airplay_iap2_stream_write(epoch,(const uint8_t *)"stale",5,0));
    assert(airplay_iap2_stream_start(&pairing,"42",2,NULL,NULL,&port)==ESP_ERR_INVALID_STATE && !port);
    test_address_family=AF_INET6;
    assert(!airplay_iap2_stream_start(&pairing,"",0,exited,(void *)1,&port));
    uint32_t newer=airplay_iap2_stream_generation();assert(newer!=epoch);
    assert(!airplay_iap2_stream_alive(epoch));fd=connect_peer(port,AF_INET6);
    airplay_iap2_stream_stop();close(fd);assert(atomic_load(&exits)==1);
    test_address_family=AF_INET;
    assert(!airplay_iap2_stream_start(&pairing,"44",2,exited,(void *)1,&port));
    atomic_fetch_add(&test_network_generation,1);await_exits(2);airplay_iap2_stream_stop();
    /* The bounded registry permits exactly 64 distinct successfully started epochs. */
    for(unsigned i=0;i<61;++i) {
        char seed[16];int k=snprintf(seed,sizeof(seed),"epoch%u",i);assert(k>0);
        assert(!airplay_iap2_stream_start(&pairing,seed,(size_t)k,NULL,NULL,&port));
        assert(!airplay_iap2_stream_start(&pairing,seed,(size_t)k,NULL,NULL,&again) && again==port);
        airplay_iap2_stream_stop();
    }
    assert(airplay_iap2_stream_start(&pairing,"exhausted",9,NULL,NULL,&port)==ESP_ERR_INVALID_STATE && !port);
    puts("iAP2 transport host: IPv4/IPv6 TCP, queued write, split comm/read, sync ACK, post-nonce idempotence, replay closure, self-stop/join, stale generation, network fence and 64-key registry passed");
    return 0;
}
