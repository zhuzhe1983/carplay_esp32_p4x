/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "airplay_compressed_packet.h"
#include "golden_vectors.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static airplay_compressed_receiver_t *create(void)
{
    airplay_compressed_receiver_t *receiver = NULL;
    assert(airplay_compressed_receiver_create(golden_key, &receiver) == AIRPLAY_COMPRESSED_OK);
    assert(receiver != NULL);
    return receiver;
}

static size_t vector_for(uint64_t nonce)
{
    for (size_t i = 0; i < sizeof(golden) / sizeof(golden[0]); ++i)
        if (golden[i].nonce == nonce) return i;
    abort();
}

static void cleared(const airplay_compressed_packet_t *packet)
{
    const uint8_t *p = (const uint8_t *)packet;
    for (size_t i = 0; i < sizeof(*packet); ++i) assert(p[i] == 0);
}

static void check_one(airplay_compressed_receiver_t *receiver, uint64_t nonce,
                      airplay_compressed_result_t expected)
{
    size_t i = vector_for(nonce);
    uint8_t wire[sizeof(golden_wire_0)];
    assert(golden[i].size == sizeof(wire));
    memcpy(wire, golden[i].wire, sizeof(wire));
    airplay_compressed_packet_t packet;
    memset(&packet, 0xa5, sizeof(packet));
    assert(airplay_compressed_packet_open(receiver, wire, sizeof(wire), &packet) == expected);
    if (expected == AIRPLAY_COMPRESSED_OK) {
        assert(packet.sequence == 65534U && packet.payload_type == 0x60 && packet.marker == 0);
        assert(packet.timestamp == UINT32_C(0x01020304));
        assert(packet.ssrc == UINT32_C(0x11223344));
        assert(packet.nonce == nonce);
        assert(packet.payload == wire + 12 && packet.payload_size == sizeof(golden_aac));
        assert(memcmp(packet.payload, golden_aac, sizeof(golden_aac)) == 0);
    } else {
        cleared(&packet);
        for (size_t n = 12; n < sizeof(wire) - 24; ++n) assert(wire[n] == 0);
    }
    /* RTP header, tag and explicit nonce never serve as mutable scratch. */
    assert(memcmp(wire, golden[i].wire, 12) == 0);
    assert(memcmp(wire + sizeof(wire) - 24, golden[i].wire + sizeof(wire) - 24, 24) == 0);
}

static void test_fixed_raw_aac(void)
{
    /* Actual AAC bytes are neither ADTS nor RFC3640. No bytes may be stripped
     * or fabricated, and six compressed bytes are not stereo PCM aligned. */
    assert(sizeof(golden_aac) == 6 && sizeof(golden_aac) % 4 != 0);
    for (size_t i = 0; i < sizeof(golden) / sizeof(golden[0]); ++i) {
        airplay_compressed_receiver_t *receiver = create();
        check_one(receiver, golden[i].nonce, AIRPLAY_COMPRESSED_OK);
        airplay_compressed_receiver_destroy(receiver);
    }
}

static void test_variable_lengths(void)
{
    const struct { const uint8_t *wire; size_t size; } cases[] = {
        {golden_length_1, sizeof(golden_length_1)},
        {golden_length_5, sizeof(golden_length_5)},
        {golden_length_127, sizeof(golden_length_127)},
        {golden_length_4060, sizeof(golden_length_4060)},
    };
    assert(sizeof(golden_length_4060) == AIRPLAY_COMPRESSED_MAX_WIRE_BYTES);
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); ++c) {
        uint8_t *wire = malloc(cases[c].size + 16);
        assert(wire != NULL);
        memset(wire, 0x5a, cases[c].size + 16);
        memcpy(wire, cases[c].wire, cases[c].size);
        airplay_compressed_receiver_t *receiver = create();
        airplay_compressed_packet_t packet;
        assert(airplay_compressed_packet_open(receiver, wire, cases[c].size, &packet) == AIRPLAY_COMPRESSED_OK);
        assert(packet.payload_size == cases[c].size - 36 && packet.nonce == 7);
        for (size_t n = 0; n < packet.payload_size; ++n)
            assert(packet.payload[n] == (uint8_t)(n * 29U + 7U));
        for (size_t n = cases[c].size; n < cases[c].size + 16; ++n) assert(wire[n] == 0x5a);
        airplay_compressed_receiver_destroy(receiver);
        free(wire);
    }
}

static void test_tamper_and_no_window_advance(void)
{
    airplay_compressed_receiver_t *receiver = create();
    /* Every AAD, ciphertext, authentication-tag and nonce byte is checked. */
    for (size_t offset = 4; offset < sizeof(golden_wire_0); ++offset) {
        uint8_t wire[sizeof(golden_wire_0)];
        memcpy(wire, golden_wire_0, sizeof(wire));
        wire[offset] ^= 0x01;
        airplay_compressed_packet_t packet;
        memset(&packet, 0xa5, sizeof(packet));
        assert(airplay_compressed_packet_open(receiver, wire, sizeof(wire), &packet) == AIRPLAY_COMPRESSED_AUTH_ERROR);
        cleared(&packet);
        for (size_t n = 12; n < sizeof(wire) - 24; ++n) assert(wire[n] == 0);
    }
    /* A forged high nonce did not exclude authentic counter zero. */
    check_one(receiver, 0, AIRPLAY_COMPRESSED_OK);
    airplay_compressed_receiver_destroy(receiver);

    uint8_t wrong_key[32] = {0};
    assert(airplay_compressed_receiver_create(wrong_key, &receiver) == AIRPLAY_COMPRESSED_OK);
    uint8_t wire[sizeof(golden_wire_0)];
    memcpy(wire, golden_wire_0, sizeof(wire));
    airplay_compressed_packet_t packet;
    assert(airplay_compressed_packet_open(receiver, wire, sizeof(wire), &packet) == AIRPLAY_COMPRESSED_AUTH_ERROR);
    cleared(&packet);
    airplay_compressed_receiver_destroy(receiver);
}

static void test_replay_and_reordering(void)
{
    airplay_compressed_receiver_t *receiver = create();
    check_one(receiver, 100, AIRPLAY_COMPRESSED_OK);
    check_one(receiver, 102, AIRPLAY_COMPRESSED_OK);
    check_one(receiver, 101, AIRPLAY_COMPRESSED_OK);
    check_one(receiver, 99, AIRPLAY_COMPRESSED_OK);
    check_one(receiver, 101, AIRPLAY_COMPRESSED_REPLAY);
    check_one(receiver, 102, AIRPLAY_COMPRESSED_REPLAY);
    check_one(receiver, 129, AIRPLAY_COMPRESSED_OK);
    check_one(receiver, 66, AIRPLAY_COMPRESSED_OK);     /* Behind by 63. */
    check_one(receiver, 65, AIRPLAY_COMPRESSED_TOO_OLD); /* Behind by 64. */
    check_one(receiver, 100, AIRPLAY_COMPRESSED_REPLAY);
    check_one(receiver, 66, AIRPLAY_COMPRESSED_REPLAY);
    airplay_compressed_receiver_destroy(receiver);

    receiver = create();
    check_one(receiver, 0, AIRPLAY_COMPRESSED_OK);
    check_one(receiver, 64, AIRPLAY_COMPRESSED_OK); /* Exactly one window jump. */
    check_one(receiver, 0, AIRPLAY_COMPRESSED_TOO_OLD);
    check_one(receiver, 1, AIRPLAY_COMPRESSED_OK);
    check_one(receiver, UINT64_MAX, AIRPLAY_COMPRESSED_OK);
    check_one(receiver, UINT64_MAX - 1, AIRPLAY_COMPRESSED_OK);
    check_one(receiver, 0, AIRPLAY_COMPRESSED_TOO_OLD); /* Never wraps to a new epoch. */
    check_one(receiver, UINT64_MAX, AIRPLAY_COMPRESSED_REPLAY);
    airplay_compressed_receiver_destroy(receiver);
}

static void test_truncation_and_format(void)
{
    airplay_compressed_receiver_t *receiver = create();
    for (size_t length = 0; length < sizeof(golden_wire_0); ++length) {
        uint8_t wire[sizeof(golden_wire_0)];
        memcpy(wire, golden_wire_0, sizeof(wire));
        airplay_compressed_packet_t packet;
        memset(&packet, 0xa5, sizeof(packet));
        airplay_compressed_result_t result = airplay_compressed_packet_open(receiver, wire, length, &packet);
        assert(result == (length <= 36 ? AIRPLAY_COMPRESSED_FORMAT_ERROR : AIRPLAY_COMPRESSED_AUTH_ERROR));
        cleared(&packet);
    }
    for (unsigned h = 0; h < 256; ++h) {
        if (h == 0x80) continue;
        uint8_t wire[sizeof(golden_wire_0)];
        memcpy(wire, golden_wire_0, sizeof(wire));
        wire[0] = (uint8_t)h;
        airplay_compressed_packet_t packet;
        assert(airplay_compressed_packet_open(receiver, wire, sizeof(wire), &packet) == AIRPLAY_COMPRESSED_FORMAT_ERROR);
        cleared(&packet);
        assert(memcmp(wire + 12, golden_wire_0 + 12, sizeof(wire) - 12) == 0);
    }
    uint8_t *oversize = calloc(AIRPLAY_COMPRESSED_MAX_WIRE_BYTES + 1, 1);
    assert(oversize != NULL);
    oversize[0] = 0x80;
    airplay_compressed_packet_t packet;
    assert(airplay_compressed_packet_open(receiver, oversize, AIRPLAY_COMPRESSED_MAX_WIRE_BYTES + 1, &packet) == AIRPLAY_COMPRESSED_FORMAT_ERROR);
    cleared(&packet);
    free(oversize);
    check_one(receiver, 0, AIRPLAY_COMPRESSED_OK);
    airplay_compressed_receiver_destroy(receiver);
}

static void test_clear_header_is_not_authenticated(void)
{
    /* Source protocols exclude RTP[0..4) from AAD. This limitation must stay
     * visible: accepting sequence changes cannot be called integrity coverage. */
    for (size_t field = 1; field <= 3; ++field) {
        airplay_compressed_receiver_t *receiver = create();
        uint8_t wire[sizeof(golden_wire_0)];
        memcpy(wire, golden_wire_0, sizeof(wire));
        wire[field] ^= 0x80;
        airplay_compressed_packet_t packet;
        assert(airplay_compressed_packet_open(receiver, wire, sizeof(wire), &packet) == AIRPLAY_COMPRESSED_OK);
        assert(memcmp(packet.payload, golden_aac, sizeof(golden_aac)) == 0);
        if (field == 1) assert(packet.payload_type == 96 && packet.marker == 1);
        airplay_compressed_receiver_destroy(receiver);
    }
}

static void test_invalid_arguments(void)
{
    airplay_compressed_receiver_t *receiver = (void *)1;
    assert(airplay_compressed_receiver_create(NULL, &receiver) == AIRPLAY_COMPRESSED_INVALID_ARGUMENT);
    assert(receiver == NULL);
    assert(airplay_compressed_receiver_create(golden_key, NULL) == AIRPLAY_COMPRESSED_INVALID_ARGUMENT);
    receiver = create();
    airplay_compressed_packet_t packet;
    memset(&packet, 0xa5, sizeof(packet));
    assert(airplay_compressed_packet_open(receiver, NULL, 42, &packet) == AIRPLAY_COMPRESSED_INVALID_ARGUMENT);
    cleared(&packet);
    uint8_t wire[sizeof(golden_wire_0)];
    memcpy(wire, golden_wire_0, sizeof(wire));
    assert(airplay_compressed_packet_open(NULL, wire, sizeof(wire), &packet) == AIRPLAY_COMPRESSED_INVALID_ARGUMENT);
    cleared(&packet);
    assert(airplay_compressed_packet_open(receiver, wire, sizeof(wire), NULL) == AIRPLAY_COMPRESSED_INVALID_ARGUMENT);
    check_one(receiver, 0, AIRPLAY_COMPRESSED_OK);
    airplay_compressed_receiver_destroy(receiver);
    airplay_compressed_receiver_destroy(NULL);
}

int main(void)
{
    test_fixed_raw_aac();
    test_variable_lengths();
    test_tamper_and_no_window_advance();
    test_replay_and_reordering();
    test_truncation_and_format();
    test_clear_header_is_not_authenticated();
    test_invalid_arguments();
    puts("compressed RTP packet tests passed");
    return 0;
}
