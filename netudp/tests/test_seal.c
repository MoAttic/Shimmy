/* SPDX-License-Identifier: MIT */
#include "check.h"
#include "internal.h"

#include "monocypher.h"

enum { TEXT_BYTES = 100, PACKET_BYTES = NETUDP_HEADER_BYTES + TEXT_BYTES + NETUDP_SEAL_BYTES };

/** Checks the library cipher against RFC 8439, section 2.8.2. */
static void test_rfc_vector(void) {
    static const char text[] = "Ladies and Gentlemen of the class of '99: If I could offer you "
                               "only one tip for the future, sunscreen would be it.";
    uint8_t key[NETUDP_KEY_BYTES];
    for (size_t i = 0; i < sizeof(key); i++) {
        key[i] = (uint8_t)(0x80 + i);
    }
    uint8_t nonce[12];
    uint8_t data[12];
    (void)from_hex("070000004041424344454647", nonce);
    (void)from_hex("50515253c0c1c2c3c4c5c6c7", data);
    uint8_t sealed[sizeof(text) - 1];
    uint8_t mac[NETUDP_SEAL_BYTES];
    crypto_aead_ctx cipher;
    crypto_aead_init_ietf(&cipher, key, nonce);
    crypto_aead_write(&cipher, sealed, mac, data, sizeof(data), (const uint8_t *)text,
                      sizeof(sealed));
    CHECK(sizeof(sealed) == 114);
    CHECK(equals_hex(sealed, "d31a8d34648e60db7b86afbc53ef7ec2a4aded51296e08fea9e2b5a736ee62d6"
                             "3dbea45e8ca9671282fafb69da92728b1a71de0a9e060b2905d6a5b67ecd3b36"
                             "92ddbd7f2d778b8c9803aee328091b58fab324e4fad675945585808b4831d7bc"
                             "3ff4def08e4b7a9de576d26586cec64b6116"));
    CHECK(equals_hex(mac, "1ae10b594f09e26a7e902ecbd0600691"));
}

/** Builds a sealed packet with a counter. */
static void make_packet(const uint8_t *key, uint64_t counter, uint8_t *packet) {
    for (size_t i = 0; i < PACKET_BYTES; i++) {
        packet[i] = (uint8_t)i;
    }
    netudp_put_u64(packet + NETUDP_COUNTER_AT, counter);
    netudp_seal(key, packet, PACKET_BYTES);
}

/** Checks that every changed byte, a cut packet and another key are refused. */
static void test_tamper(void) {
    uint8_t key[NETUDP_KEY_BYTES] = {1, 2, 3};
    uint8_t sealed[PACKET_BYTES];
    uint8_t copy[PACKET_BYTES];
    make_packet(key, 7, sealed);
    for (size_t i = 0; i < sizeof(sealed); i++) {
        memcpy(copy, sealed, sizeof(copy));
        copy[i] ^= 1;
        CHECK(!netudp_unseal(key, copy, sizeof(copy)));
    }
    for (size_t size = 0; size < sizeof(sealed); size++) {
        memcpy(copy, sealed, sizeof(copy));
        CHECK(!netudp_unseal(key, copy, size));
    }
    memcpy(copy, sealed, sizeof(copy));
    CHECK(netudp_unseal(key, copy, sizeof(copy)));
    bool restored = true;
    for (size_t i = NETUDP_HEADER_BYTES; i < NETUDP_HEADER_BYTES + TEXT_BYTES; i++) {
        restored = restored && copy[i] == (uint8_t)i;
    }
    CHECK(restored);
    key[0] ^= 1;
    CHECK(!netudp_unseal(key, sealed, sizeof(sealed)));
    uint8_t other[PACKET_BYTES];
    make_packet(key, 8, sealed);
    make_packet(key, 9, other);
    CHECK(memcmp(sealed + NETUDP_HEADER_BYTES, other + NETUDP_HEADER_BYTES, TEXT_BYTES) != 0);
}

/** Checks order, repeats, the far edge of the window and long jumps. */
static void test_replay(void) {
    NetudpReplay replay = {0};
    CHECK(netudp_replay_fresh(&replay, 0));
    netudp_replay_mark(&replay, 0);
    CHECK(!netudp_replay_fresh(&replay, 0));
    netudp_replay_mark(&replay, 5);
    CHECK(netudp_replay_fresh(&replay, 3));
    netudp_replay_mark(&replay, 3);
    CHECK(!netudp_replay_fresh(&replay, 3));
    CHECK(!netudp_replay_fresh(&replay, 5));
    CHECK(netudp_replay_fresh(&replay, 4));
    netudp_replay_mark(&replay, 1000000);
    CHECK(!netudp_replay_fresh(&replay, 4));
    CHECK(!netudp_replay_fresh(&replay, 1000000 - NETUDP_REPLAY_WINDOW));
    CHECK(netudp_replay_fresh(&replay, 1000000 - NETUDP_REPLAY_WINDOW / 2));
    CHECK(!netudp_replay_fresh(&replay, UINT64_MAX));
}

/** Compares the window with a full record of a shuffled counter stream. */
static void test_replay_model(void) {
    enum { COUNTERS = 20000, STEPS = 60000 };
    static bool seen[COUNTERS + NETUDP_REPLAY_WINDOW];
    NetudpReplay replay = {0};
    uint32_t random = 1;
    uint64_t newest = 0;
    int twice = 0;
    int missed = 0;
    for (uint32_t i = 0; i < STEPS; i++) {
        random = random * 1664525u + 1013904223u;
        uint64_t counter = i * (uint64_t)COUNTERS / STEPS + (random >> 16) % 700;
        bool fresh = netudp_replay_fresh(&replay, counter);
        twice += fresh && seen[counter] ? 1 : 0;
        missed += !fresh && !seen[counter] && counter + NETUDP_REPLAY_WINDOW - 64 > newest ? 1 : 0;
        if (fresh) {
            netudp_replay_mark(&replay, counter);
            seen[counter] = true;
            newest = counter > newest ? counter : newest;
        }
    }
    CHECK(twice == 0);
    CHECK(missed == 0);
}

int main(void) {
    test_rfc_vector();
    test_tamper();
    test_replay();
    test_replay_model();
    return finish("test_seal");
}
