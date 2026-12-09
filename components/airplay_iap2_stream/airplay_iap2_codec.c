/* SPDX-License-Identifier: GPL-3.0-or-later
 * Based on LIVI by Lasse Heitgres (https://github.com/f-io/LIVI).
 * APTransportPackage/control record adaptation, source and terms: NOTICE.md. */
#include "airplay_iap2_codec.h"
#include "airplay_iap2_memory.h"
#include "mbedtls/chachapoly.h"
#include "mbedtls/platform_util.h"
#include <string.h>

#define RECORD_OVERHEAD 18U
#define KIND_ASYN UINT32_C(0x6173796e)
#define KIND_SYNC UINT32_C(0x73796e63)
#define KIND_RPLY UINT32_C(0x72706c79)
#define TYPE_COMM UINT32_C(0x636f6d6d)
#define TYPE_CMND UINT32_C(0x636d6e64)

struct airplay_iap2_codec {
    mbedtls_chachapoly_context rx_cipher, tx_cipher;
    uint64_t rx_counter, tx_counter;
    bool rx_exhausted, tx_exhausted, failed;
    uint8_t *record, *package, *tx_plain, *tx_sealed;
    size_t record_used, record_need, package_used, package_need;
    airplay_iap2_bytes_cb_t on_iap, send_record;
    void *context;
};
static uint32_t be32(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 |
           (uint32_t)p[2] << 8 | p[3];
}
static uint64_t be64(const uint8_t *p) {
    return (uint64_t)be32(p) << 32 | be32(p + 4);
}
static void put32(uint8_t *p, uint32_t v) {
    for (unsigned i = 0; i < 4; ++i) p[i] = (uint8_t)(v >> (24 - 8*i));
}
static void header(uint8_t *p, size_t n, uint32_t kind, uint32_t type, uint64_t token) {
    memset(p, 0, 32); put32(p, (uint32_t)n); put32(p + 4, kind); put32(p + 16, type);
    put32(p + 20, (uint32_t)(token >> 32)); put32(p + 24, (uint32_t)token);
}
static void nonce_for(uint64_t counter, uint8_t nonce[12]) {
    memset(nonce, 0, 4);
    for (unsigned i = 0; i < 8; ++i) nonce[4+i] = (uint8_t)(counter >> (8*i));
}
static airplay_iap2_codec_result_t fail(airplay_iap2_codec_t *c,
                                        airplay_iap2_codec_result_t why) {
    c->failed = true;
    mbedtls_platform_zeroize(c->record, AIRPLAY_IAP2_RECORD_MAX_BYTES + RECORD_OVERHEAD);
    mbedtls_platform_zeroize(c->package, AIRPLAY_IAP2_PACKAGE_MAX_BYTES);
    mbedtls_platform_zeroize(c->tx_plain, AIRPLAY_IAP2_RECORD_MAX_BYTES);
    mbedtls_platform_zeroize(c->tx_sealed, AIRPLAY_IAP2_RECORD_MAX_BYTES + RECORD_OVERHEAD);
    return why;
}
static airplay_iap2_codec_result_t seal(airplay_iap2_codec_t *c, size_t len) {
    if (c->tx_exhausted) return fail(c, AIRPLAY_IAP2_CODEC_FAILED);
    uint8_t *out = c->tx_sealed, nonce[12];
    out[0] = (uint8_t)len; out[1] = (uint8_t)(len >> 8);
    nonce_for(c->tx_counter, nonce);
    int rc = mbedtls_chachapoly_encrypt_and_tag(&c->tx_cipher, len, nonce,
        out, 2, c->tx_plain, out + 2, out + 2 + len);
    mbedtls_platform_zeroize(nonce, sizeof(nonce));
    if (rc) return fail(c, AIRPLAY_IAP2_CODEC_AUTH_ERROR);
    if (c->tx_counter == UINT64_MAX) c->tx_exhausted = true; else ++c->tx_counter;
    bool ok = c->send_record(out, len + RECORD_OVERHEAD, c->context);
    mbedtls_platform_zeroize(c->tx_plain, len);
    mbedtls_platform_zeroize(out, len + RECORD_OVERHEAD);
    return ok ? AIRPLAY_IAP2_CODEC_OK : fail(c, AIRPLAY_IAP2_CODEC_IO_ERROR);
}
static airplay_iap2_codec_result_t package_ready(airplay_iap2_codec_t *c) {
    uint32_t kind = be32(c->package + 4), type = be32(c->package + 16);
    if (kind == KIND_RPLY) return AIRPLAY_IAP2_CODEC_OK;
    if (kind == KIND_SYNC) {
        header(c->tx_plain, 32, KIND_RPLY, 0, be64(c->package + 20));
        airplay_iap2_codec_result_t r = seal(c, 32);
        if (r) return r;
    }
    if ((kind == KIND_ASYN || kind == KIND_SYNC) && type == TYPE_COMM &&
        c->package_need > 32 &&
        !c->on_iap(c->package + 32, c->package_need - 32, c->context))
        return fail(c, AIRPLAY_IAP2_CODEC_IO_ERROR);
    return AIRPLAY_IAP2_CODEC_OK;
}
static airplay_iap2_codec_result_t plain(airplay_iap2_codec_t *c,
                                        const uint8_t *p, size_t n) {
    while (n) {
        size_t target = c->package_need ? c->package_need : 4;
        size_t take = target - c->package_used;
        if (take > n) take = n;
        memcpy(c->package + c->package_used, p, take);
        c->package_used += take; if (take) p += take; n -= take;
        if (!c->package_need && c->package_used == 4) {
            c->package_need = be32(c->package);
            if (c->package_need < 32 || c->package_need > AIRPLAY_IAP2_PACKAGE_MAX_BYTES)
                return fail(c, AIRPLAY_IAP2_CODEC_LENGTH_ERROR);
        }
        if (c->package_need && c->package_used == c->package_need) {
            airplay_iap2_codec_result_t r = package_ready(c);
            if (r) return r;
            mbedtls_platform_zeroize(c->package, c->package_used);
            c->package_used = c->package_need = 0;
        }
    }
    return AIRPLAY_IAP2_CODEC_OK;
}
airplay_iap2_codec_result_t airplay_iap2_codec_create(
    const uint8_t read_key[32], const uint8_t write_key[32],
    airplay_iap2_bytes_cb_t on_iap, airplay_iap2_bytes_cb_t send_record,
    void *context, airplay_iap2_codec_t **out) {
    if (!out) return AIRPLAY_IAP2_CODEC_INVALID_ARGUMENT;
    *out = NULL;
    if (!read_key || !write_key || !on_iap || !send_record)
        return AIRPLAY_IAP2_CODEC_INVALID_ARGUMENT;
    airplay_iap2_codec_t *c = calloc(1, sizeof(*c));
    if (!c) return AIRPLAY_IAP2_CODEC_NO_MEMORY;
    mbedtls_chachapoly_init(&c->rx_cipher); mbedtls_chachapoly_init(&c->tx_cipher);
    c->record = iap2_buffer_alloc(AIRPLAY_IAP2_RECORD_MAX_BYTES + RECORD_OVERHEAD);
    c->package = iap2_buffer_alloc(AIRPLAY_IAP2_PACKAGE_MAX_BYTES);
    c->tx_plain = iap2_buffer_alloc(AIRPLAY_IAP2_RECORD_MAX_BYTES);
    c->tx_sealed = iap2_buffer_alloc(AIRPLAY_IAP2_RECORD_MAX_BYTES + RECORD_OVERHEAD);
    if (!c->record || !c->package || !c->tx_plain || !c->tx_sealed) {
        airplay_iap2_codec_destroy(c); return AIRPLAY_IAP2_CODEC_NO_MEMORY;
    }
    if (mbedtls_chachapoly_setkey(&c->rx_cipher, read_key) ||
        mbedtls_chachapoly_setkey(&c->tx_cipher, write_key)) {
        airplay_iap2_codec_destroy(c); return AIRPLAY_IAP2_CODEC_AUTH_ERROR;
    }
    c->on_iap = on_iap; c->send_record = send_record; c->context = context;
    *out = c; return AIRPLAY_IAP2_CODEC_OK;
}
airplay_iap2_codec_result_t airplay_iap2_codec_feed(
    airplay_iap2_codec_t *c, const uint8_t *p, size_t n) {
    if (!c || (!p && n)) return AIRPLAY_IAP2_CODEC_INVALID_ARGUMENT;
    if (c->failed) return AIRPLAY_IAP2_CODEC_FAILED;
    while (n) {
        size_t target = c->record_need ? c->record_need : 2;
        size_t take = target - c->record_used;
        if (take > n) take = n;
        memcpy(c->record + c->record_used, p, take);
        c->record_used += take; if (take) p += take; n -= take;
        if (!c->record_need && c->record_used == 2) {
            size_t len = c->record[0] | (size_t)c->record[1] << 8;
            if (len > AIRPLAY_IAP2_RECORD_MAX_BYTES)
                return fail(c, AIRPLAY_IAP2_CODEC_LENGTH_ERROR);
            c->record_need = len + RECORD_OVERHEAD;
        }
        if (c->record_need && c->record_used == c->record_need) {
            if (c->rx_exhausted) return fail(c, AIRPLAY_IAP2_CODEC_FAILED);
            uint8_t nonce[12]; nonce_for(c->rx_counter, nonce);
            size_t len = c->record_need - RECORD_OVERHEAD;
            int rc = mbedtls_chachapoly_auth_decrypt(&c->rx_cipher, len, nonce,
                c->record, 2, c->record + 2 + len, c->record + 2, c->record + 2);
            mbedtls_platform_zeroize(nonce, sizeof(nonce));
            if (rc) return fail(c, AIRPLAY_IAP2_CODEC_AUTH_ERROR);
            if (c->rx_counter == UINT64_MAX) c->rx_exhausted = true; else ++c->rx_counter;
            airplay_iap2_codec_result_t r = plain(c, c->record + 2, len);
            if (r) return r;
            mbedtls_platform_zeroize(c->record, c->record_used);
            c->record_used = c->record_need = 0;
        }
    }
    return AIRPLAY_IAP2_CODEC_OK;
}
airplay_iap2_codec_result_t airplay_iap2_codec_write(
    airplay_iap2_codec_t *c, const uint8_t *p, size_t n) {
    if (!c || (!p && n) || n > AIRPLAY_IAP2_WRITE_MAX_BYTES)
        return AIRPLAY_IAP2_CODEC_INVALID_ARGUMENT;
    if (c->failed) return AIRPLAY_IAP2_CODEC_FAILED;
    header(c->tx_plain, n + 32, KIND_ASYN, TYPE_CMND, 0);
    size_t used = 32;
    do {
        size_t take = AIRPLAY_IAP2_RECORD_MAX_BYTES - used;
        if (take > n) take = n;
        if (take) memcpy(c->tx_plain + used, p, take);
        used += take; if (take) p += take; n -= take;
        airplay_iap2_codec_result_t r = seal(c, used);
        if (r) return r;
        used = 0;
    } while (n);
    return AIRPLAY_IAP2_CODEC_OK;
}
airplay_iap2_codec_result_t airplay_iap2_codec_finish(airplay_iap2_codec_t *c) {
    if (!c) return AIRPLAY_IAP2_CODEC_INVALID_ARGUMENT;
    if (c->failed) return AIRPLAY_IAP2_CODEC_FAILED;
    if (c->record_used || c->package_used) return fail(c, AIRPLAY_IAP2_CODEC_TRUNCATED);
    return AIRPLAY_IAP2_CODEC_OK;
}
void airplay_iap2_codec_destroy(airplay_iap2_codec_t *c) {
    if (!c) return;
    mbedtls_chachapoly_free(&c->rx_cipher); mbedtls_chachapoly_free(&c->tx_cipher);
    if (c->record) { mbedtls_platform_zeroize(c->record, AIRPLAY_IAP2_RECORD_MAX_BYTES + RECORD_OVERHEAD); free(c->record); }
    if (c->package) { mbedtls_platform_zeroize(c->package, AIRPLAY_IAP2_PACKAGE_MAX_BYTES); free(c->package); }
    if (c->tx_plain) { mbedtls_platform_zeroize(c->tx_plain, AIRPLAY_IAP2_RECORD_MAX_BYTES); free(c->tx_plain); }
    if (c->tx_sealed) { mbedtls_platform_zeroize(c->tx_sealed, AIRPLAY_IAP2_RECORD_MAX_BYTES + RECORD_OVERHEAD); free(c->tx_sealed); }
    mbedtls_platform_zeroize(c, sizeof(*c)); free(c);
}
