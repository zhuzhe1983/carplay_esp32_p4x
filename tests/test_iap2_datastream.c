/* SPDX-License-Identifier: GPL-3.0-or-later
 * Protocol fixture independently specified and sealed using Python cryptography
 * ChaCha20Poly1305 (not this component): RX key=00..1f, TX=20..3f;
 * nonce=00000000||LE64(counter), AAD=LE16(plaintext length).
 * RX plaintext packages: sync/comm/token0102030405060708/ff550200ee10,
 * rply/comm/token9/"ignored", asyn/cmnd/token0/"dropped",
 * asyn/comm/token0/00aabb. Split after plaintext byte9 into nonce0/nonce1.
 * Expected TX: nonce0 rply/type0/same sync token/empty; nonce1 asyn/cmnd/
 * token0/"answer". All package fields are BE; reserved bytes are zero.
 */
#include "airplay_iap2_codec.h"
#include "mbedtls/chachapoly.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static const uint8_t gold_wire[] = {
    0x09, 0x00, 0x18, 0xb8, 0x42, 0x17, 0xde, 0x9f, 0xc8, 0xb2, 0x13, 0xfd,
    0x42, 0x27, 0x3b, 0x64, 0x4b, 0x33, 0xa5, 0xc2, 0xa5, 0x28, 0x95, 0x2e,
    0xf6, 0x95, 0x6b, 0x8e, 0x00, 0x9f, 0x57, 0xf3, 0x5f, 0xb5, 0x2a, 0xaf,
    0x7b, 0x46, 0xdb, 0xc3, 0x5d, 0x50, 0x96, 0x9d, 0x82, 0xc3, 0x7a, 0xe3,
    0x0e, 0x47, 0x6b, 0x60, 0x52, 0x96, 0x66, 0xb5, 0xb5, 0x9d, 0xe8, 0xdd,
    0xa4, 0xff, 0x38, 0xa6, 0xc0, 0x9d, 0xc8, 0xdf, 0x8b, 0x84, 0x2b, 0xf4,
    0x9f, 0x8b, 0xe7, 0xf3, 0x00, 0x2e, 0x36, 0x85, 0x66, 0xf3, 0x8c, 0x46,
    0x56, 0x8c, 0x14, 0x81, 0x60, 0x22, 0xed, 0x0c, 0xef, 0xa4, 0x75, 0x58,
    0x6b, 0xe4, 0xee, 0x2c, 0x07, 0x5d, 0x9c, 0x36, 0x98, 0x8a, 0x4d, 0x14,
    0xd2, 0x5c, 0x8e, 0x9f, 0x01, 0xcf, 0xc5, 0x6d, 0x23, 0x77, 0x54, 0x42,
    0x06, 0xec, 0xad, 0xf6, 0x26, 0xe5, 0xa9, 0xa3, 0x5f, 0xc6, 0x58, 0xf1,
    0xf6, 0xbc, 0xc1, 0x99, 0xfc, 0xcd, 0x73, 0x85, 0x3a, 0x1a, 0xcd, 0xb1,
    0x21, 0xdc, 0xbd, 0x5b, 0xdd, 0x1c, 0x8b, 0xcd, 0xa7, 0x0d, 0x64, 0x11,
    0xe8, 0x92, 0x21, 0x0a, 0x9f, 0xb1, 0x70, 0x8d, 0xb7, 0xf9, 0xb6, 0x2f,
    0xe9, 0x33, 0xe5, 0xd2, 0x52, 0x69, 0x17, 0x92, 0xe8, 0x8f, 0xbd, 0xde,
    0x19, 0x66, 0xf4, 0xaf, 0xbd, 0x86, 0xad,
};
static const uint8_t gold_ack[] = {
    0x20, 0x00, 0x80, 0x63, 0x5f, 0xfc, 0x61, 0xf8, 0xbb, 0x64, 0x9a, 0x28,
    0xf9, 0xe1, 0xe5, 0x89, 0x4e, 0x1d, 0xc6, 0x69, 0xbb, 0xce, 0x2c, 0x4d,
    0xb9, 0xdd, 0xc0, 0xb6, 0xc4, 0x21, 0x41, 0xb5, 0xb3, 0x16, 0x7d, 0x96,
    0x55, 0xa4, 0x2f, 0xc5, 0xc5, 0xca, 0xe9, 0x11, 0x46, 0xf9, 0x49, 0x6e,
    0x62, 0xb9,
};
static const uint8_t gold_write[] = {
    0x26, 0x00, 0x12, 0x43, 0xb6, 0x4b, 0x62, 0x07, 0x4c, 0xe7, 0xc3, 0x7a,
    0x42, 0x93, 0xea, 0x96, 0x98, 0x64, 0x7b, 0xb2, 0x07, 0x81, 0x66, 0xe6,
    0x0c, 0xa9, 0xe4, 0x9d, 0x87, 0x13, 0x5b, 0xb1, 0x4e, 0x8a, 0xaf, 0x2d,
    0x5b, 0x22, 0x12, 0xa2, 0x58, 0x20, 0x26, 0x42, 0x88, 0x37, 0xfe, 0xbc,
    0x19, 0x79, 0x33, 0x81, 0x29, 0x2a, 0x4a, 0xf9,
};
static uint8_t rxkey[32], txkey[32];
static uint8_t received[65536], sent[131072], plainbuf[65536], sealedbuf[131072];
static size_t received_size, sent_size, received_calls;
static bool refuse_rx, refuse_tx;
static bool on_data(const uint8_t *p, size_t n, void *ctx) {
    assert(ctx == (void *)42);
    if (refuse_rx) return false;
    assert(n <= sizeof(received) - received_size);
    memcpy(received + received_size, p, n); received_size += n; ++received_calls; return true;
}
static bool on_send(const uint8_t *p, size_t n, void *ctx) {
    assert(ctx == (void *)42);
    if (refuse_tx) return false;
    assert(n <= sizeof(sent) - sent_size);
    memcpy(sent + sent_size, p, n); sent_size += n; return true;
}
static airplay_iap2_codec_t *fresh(void) {
    airplay_iap2_codec_t *c = NULL;
    received_size = sent_size = received_calls = 0; refuse_rx = refuse_tx = false;
    assert(airplay_iap2_codec_create(rxkey, txkey, on_data, on_send, (void *)42, &c) == 0);
    return c;
}
/* Reference crypto helper only; package bytes are supplied manually by tests. */
static size_t reference_seal(const uint8_t *p, size_t n, uint64_t counter, uint8_t *out) {
    assert(n <= 16384);
    uint8_t nonce[12] = {0};
    for (unsigned i=0;i<8;++i) nonce[4+i] = (uint8_t)(counter >> (8*i));
    out[0] = (uint8_t)n; out[1] = (uint8_t)(n >> 8);
    mbedtls_chachapoly_context aead; mbedtls_chachapoly_init(&aead);
    assert(!mbedtls_chachapoly_setkey(&aead, rxkey));
    assert(!mbedtls_chachapoly_encrypt_and_tag(&aead,n,nonce,out,2,p,out+2,out+2+n));
    mbedtls_chachapoly_free(&aead); return n + 18;
}
static void test_golden(void) {
    static const uint8_t expected[] = {0xff,0x55,2,0,0xee,0x10,0,0xaa,0xbb};
    for (size_t split=0;split<=sizeof(gold_wire);++split) {
        airplay_iap2_codec_t *c=fresh();
        assert(!airplay_iap2_codec_feed(c,gold_wire,split));
        assert(!airplay_iap2_codec_feed(c,gold_wire+split,sizeof(gold_wire)-split));
        assert(received_calls==2 && received_size==sizeof(expected));
        assert(!memcmp(received,expected,sizeof(expected)));
        assert(sent_size==sizeof(gold_ack) && !memcmp(sent,gold_ack,sent_size));
        assert(!airplay_iap2_codec_write(c,(const uint8_t *)"answer",6));
        assert(sent_size==sizeof(gold_ack)+sizeof(gold_write));
        assert(!memcmp(sent+sizeof(gold_ack),gold_write,sizeof(gold_write)));
        assert(!airplay_iap2_codec_finish(c)); airplay_iap2_codec_destroy(c);
    }
    airplay_iap2_codec_t *c=fresh();
    for(size_t i=0;i<sizeof(gold_wire);++i) assert(!airplay_iap2_codec_feed(c,gold_wire+i,1));
    assert(received_calls==2); airplay_iap2_codec_destroy(c);
}
static void test_tamper_truncation_replay(void) {
    for(size_t i=0;i<sizeof(gold_wire);++i) {
        memcpy(sealedbuf,gold_wire,sizeof(gold_wire)); sealedbuf[i]^=0x80;
        airplay_iap2_codec_t *c=fresh();
        int result=airplay_iap2_codec_feed(c,sealedbuf,sizeof(gold_wire));
        if (!result) result=airplay_iap2_codec_finish(c);
        assert(result && received_calls==0);
        assert(airplay_iap2_codec_feed(c,gold_wire,sizeof(gold_wire))==AIRPLAY_IAP2_CODEC_FAILED);
        airplay_iap2_codec_destroy(c);
    }
    for(size_t n=1;n<sizeof(gold_wire);++n) {
        airplay_iap2_codec_t *c=fresh();
        assert(!airplay_iap2_codec_feed(c,gold_wire,n));
        assert(received_calls==0 && airplay_iap2_codec_finish(c)==AIRPLAY_IAP2_CODEC_TRUNCATED);
        airplay_iap2_codec_destroy(c);
    }
    airplay_iap2_codec_t *c=fresh();
    assert(!airplay_iap2_codec_feed(c,gold_wire,sizeof(gold_wire)));
    assert(airplay_iap2_codec_feed(c,gold_wire,sizeof(gold_wire))==AIRPLAY_IAP2_CODEC_AUTH_ERROR);
    assert(received_calls==2); airplay_iap2_codec_destroy(c);
    c=fresh();
    assert(!airplay_iap2_codec_feed(c,gold_wire,27));
    assert(airplay_iap2_codec_feed(c,gold_wire,27)==AIRPLAY_IAP2_CODEC_AUTH_ERROR);
    assert(received_calls==0); airplay_iap2_codec_destroy(c);
    rxkey[0]^=1; c=fresh();
    assert(airplay_iap2_codec_feed(c,gold_wire,sizeof(gold_wire))==AIRPLAY_IAP2_CODEC_AUTH_ERROR);
    assert(received_calls==0); airplay_iap2_codec_destroy(c); rxkey[0]^=1;
}
static void test_lengths_and_callbacks(void) {
    const uint32_t bad_sizes[]={0,1,31,65537,UINT32_MAX};
    for(size_t i=0;i<sizeof(bad_sizes)/sizeof(*bad_sizes);++i) {
        uint32_t n=bad_sizes[i];
        uint8_t bad[4]={(uint8_t)(n>>24),(uint8_t)(n>>16),(uint8_t)(n>>8),(uint8_t)n};
        size_t len=reference_seal(bad,4,0,sealedbuf); airplay_iap2_codec_t *c=fresh();
        assert(airplay_iap2_codec_feed(c,sealedbuf,len)==AIRPLAY_IAP2_CODEC_LENGTH_ERROR);
        assert(!received_calls && !sent_size); airplay_iap2_codec_destroy(c);
    }
    const uint8_t oversize[]={1,0x40}; airplay_iap2_codec_t *c=fresh();
    assert(airplay_iap2_codec_feed(c,oversize,2)==AIRPLAY_IAP2_CODEC_LENGTH_ERROR);
    airplay_iap2_codec_destroy(c);
    c=fresh(); refuse_rx=true;
    assert(airplay_iap2_codec_feed(c,gold_wire,sizeof(gold_wire))==AIRPLAY_IAP2_CODEC_IO_ERROR);
    assert(!received_calls && sent_size==sizeof(gold_ack)); airplay_iap2_codec_destroy(c);
    c=fresh(); refuse_tx=true;
    assert(airplay_iap2_codec_feed(c,gold_wire,sizeof(gold_wire))==AIRPLAY_IAP2_CODEC_IO_ERROR);
    assert(!received_calls && !sent_size); airplay_iap2_codec_destroy(c);
    /* A valid empty AEAD record advances its nonce without delivering bytes. */
    size_t len=reference_seal((const uint8_t *)"",0,0,sealedbuf); c=fresh();
    assert(!airplay_iap2_codec_feed(c,sealedbuf,len));
    assert(!airplay_iap2_codec_finish(c) && !received_calls); airplay_iap2_codec_destroy(c);
}
static void test_maximum_and_encoder_boundaries(void) {
    memset(plainbuf,0,sizeof(plainbuf));
    /* Independently specify BE 65536, asyn, comm; 65504 payload pattern bytes. */
    plainbuf[1]=1; memcpy(plainbuf+4,"asyn",4); memcpy(plainbuf+16,"comm",4);
    for(size_t i=32;i<sizeof(plainbuf);++i) plainbuf[i]=(uint8_t)i;
    size_t wire_size=0;
    for(size_t i=0;i<4;++i) wire_size+=reference_seal(plainbuf+i*16384,16384,i,sealedbuf+wire_size);
    airplay_iap2_codec_t *c=fresh();
    for(size_t i=0;i<wire_size;) {
        size_t take=137; if(take>wire_size-i) take=wire_size-i;
        assert(!airplay_iap2_codec_feed(c,sealedbuf+i,take)); i+=take;
    }
    assert(received_calls==1 && received_size==65504);
    assert(!memcmp(received,plainbuf+32,65504)); assert(!airplay_iap2_codec_finish(c));
    airplay_iap2_codec_destroy(c);
    c=fresh();
    assert(airplay_iap2_codec_write(c,plainbuf,65505)==AIRPLAY_IAP2_CODEC_INVALID_ARGUMENT);
    assert(!sent_size);
    assert(!airplay_iap2_codec_write(c,plainbuf+32,65504));
    assert(sent_size==65536+4*18);
    /* Independently open encoder output; assert 16 KiB cut and raw BE layout. */
    mbedtls_chachapoly_context aead; mbedtls_chachapoly_init(&aead);
    assert(!mbedtls_chachapoly_setkey(&aead,txkey));
    size_t offset=0;
    for(unsigned i=0;i<4;++i) {
        assert(sent[offset]==0 && sent[offset+1]==0x40);
        uint8_t nonce[12]={0}; nonce[4]=(uint8_t)i;
        assert(!mbedtls_chachapoly_auth_decrypt(&aead,16384,nonce,sent+offset,2,
            sent+offset+2+16384,sent+offset+2,plainbuf+i*16384));
        offset+=16384+18;
    }
    mbedtls_chachapoly_free(&aead);
    static const uint8_t expected_header[32]={0,1,0,0,'a','s','y','n',0,0,0,0,0,0,0,0,
        'c','m','n','d',0,0,0,0,0,0,0,0,0,0,0,0};
    assert(!memcmp(plainbuf,expected_header,32));
    for(size_t i=32;i<sizeof(plainbuf);++i) assert(plainbuf[i]==(uint8_t)i);
    airplay_iap2_codec_destroy(c);
    c=fresh(); assert(!airplay_iap2_codec_write(c,NULL,0));
    assert(sent_size==32+18); airplay_iap2_codec_destroy(c);
}
int main(void) {
    for(unsigned i=0;i<32;++i) {rxkey[i]=(uint8_t)i;txkey[i]=(uint8_t)(i+32);}
    test_golden(); test_tamper_truncation_replay(); test_lengths_and_callbacks();
    test_maximum_and_encoder_boundaries();
    puts("iAP2 DataStream: independent golden records/ACK/cmnd, every split/tamper/truncation, replay, bounds, max package and callback failures passed");
    return 0;
}
