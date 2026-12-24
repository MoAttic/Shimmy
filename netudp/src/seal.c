/* SPDX-License-Identifier: MIT */
#include "internal.h"

#include "monocypher.h"

#include <string.h>

enum { IETF_NONCE_BYTES = 12, NONCE_COUNTER_AT = 4, WORD_BITS = 64 };

/** Prepares the RFC 8439 cipher for the counter in the header of a packet. */
static void start_cipher(crypto_aead_ctx *cipher, const uint8_t key[NETUDP_KEY_BYTES],
                         const uint8_t *packet) {
    uint8_t nonce[IETF_NONCE_BYTES] = {0};
    memcpy(nonce + NONCE_COUNTER_AT, packet + NETUDP_COUNTER_AT, sizeof(uint64_t));
    crypto_aead_init_ietf(cipher, key, nonce);
}

void netudp_seal(const uint8_t key[NETUDP_KEY_BYTES], uint8_t *packet, size_t size) {
    size_t text = size - NETUDP_HEADER_BYTES - NETUDP_SEAL_BYTES;
    uint8_t *body = packet + NETUDP_HEADER_BYTES;
    crypto_aead_ctx cipher;
    start_cipher(&cipher, key, packet);
    crypto_aead_write(&cipher, body, body + text, packet, NETUDP_HEADER_BYTES, body, text);
    crypto_wipe(&cipher, sizeof(cipher));
}

bool netudp_unseal(const uint8_t key[NETUDP_KEY_BYTES], uint8_t *packet, size_t size) {
    if (size < NETUDP_HEADER_BYTES + NETUDP_SEAL_BYTES) {
        return false;
    }
    size_t text = size - NETUDP_HEADER_BYTES - NETUDP_SEAL_BYTES;
    uint8_t *body = packet + NETUDP_HEADER_BYTES;
    crypto_aead_ctx cipher;
    start_cipher(&cipher, key, packet);
    int rc = crypto_aead_read(&cipher, body, body + text, packet, NETUDP_HEADER_BYTES, body, text);
    crypto_wipe(&cipher, sizeof(cipher));
    return rc == 0;
}

/** The word of the window that holds a counter. */
static size_t window_word(uint64_t counter) {
    return (size_t)(counter / WORD_BITS % NETUDP_REPLAY_WORDS);
}

/** The bit of a counter in its word. */
static uint64_t window_bit(uint64_t counter) {
    return 1ull << (counter % WORD_BITS);
}

bool netudp_replay_fresh(const NetudpReplay *replay, uint64_t counter) {
    if (counter == UINT64_MAX) {
        return false;
    }
    if (counter >= replay->next) {
        return true;
    }
    /* The word of the newest counter is cleared as a whole, so one word of reach is given up. */
    if (replay->next - counter > NETUDP_REPLAY_WINDOW - WORD_BITS) {
        return false;
    }
    return (replay->bits[window_word(counter)] & window_bit(counter)) == 0;
}

void netudp_replay_mark(NetudpReplay *replay, uint64_t counter) {
    if (counter >= replay->next) {
        /* Clears every word between the old and the new newest counter. */
        uint64_t first = (replay->next + WORD_BITS - 1) / WORD_BITS;
        uint64_t last = counter / WORD_BITS;
        for (uint64_t i = 0; i < NETUDP_REPLAY_WORDS && first + i <= last; i++) {
            replay->bits[(last - i) % NETUDP_REPLAY_WORDS] = 0;
        }
        replay->next = counter + 1;
    }
    replay->bits[window_word(counter)] |= window_bit(counter);
}
