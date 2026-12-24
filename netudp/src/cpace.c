/* SPDX-License-Identifier: MIT */
#include "internal.h"

#include "monocypher-ed25519.h"
#include "monocypher.h"

#include <string.h>

/*
 * CPACE-X25519-SHA512 of draft-irtf-cfrg-cpace-21 in the initiator and responder setting, with the
 * key confirmation of its section 10.4. Monocypher supplies every primitive.
 */

enum {
    HASH_BYTES = 64,
    HASH_BLOCK_BYTES = 128,
    LENGTH_BYTES_MAX = 10,
    LENGTH_BITS = 7,
    LENGTH_MORE = 0x80,
    LENGTH_MASK = 0x7F,
    BYTE_BITS = 8,
    FIELD_TOP = NETUDP_KEY_BYTES - 1,
    FIELD_TOP_MASK = 0x7F, /* the field element has 255 bits */
    FIELD_HALF_BIT = 6,    /* bit 254, counted in the top byte */
    PRIME_LOW = 0xED,      /* 2^255 - 19 in little endian bytes */
    PRIME_MIDDLE = 0xFF,
    PRIME_TOP = 0x7F
};

static const char GROUP_LABEL[] = "CPace255";
static const char SECRET_LABEL[] = "CPace255_ISK";
static const char CONFIRM_LABEL[] = "CPaceMac";
static const char KEYS_LABEL[] = "motech.net.udp packet keys";

/** A view of a text without its end mark. */
static NetudpSpan text_span(const char *text) {
    return (NetudpSpan){(const uint8_t *)text, strlen(text)};
}

/** Writes a length in base 128 and returns its byte count. */
static size_t encode_length(size_t length, uint8_t out[LENGTH_BYTES_MAX]) {
    size_t used = 0;
    do {
        uint8_t more = length > LENGTH_MASK ? LENGTH_MORE : 0;
        out[used++] = (uint8_t)((length & LENGTH_MASK) | more);
        length >>= LENGTH_BITS;
    } while (length != 0);
    return used;
}

/** Hashes a byte string with its length in front. */
static void hash_prefixed(crypto_sha512_ctx *hash, NetudpSpan part) {
    uint8_t length[LENGTH_BYTES_MAX];
    crypto_sha512_update(hash, length, encode_length(part.size, length));
    crypto_sha512_update(hash, part.data, part.size);
}

/** The bytes of a byte string with its length in front. */
static size_t prefixed_size(NetudpSpan part) {
    uint8_t length[LENGTH_BYTES_MAX];
    return encode_length(part.size, length) + part.size;
}

/**
 * Maps a 255 bit field element to the curve. Monocypher reads only 254 bits, so an element with
 * bit 254 set is replaced by its negative. Both have the same square and so the same point. The
 * time does not depend on the element.
 */
static void map_to_curve(const uint8_t element[NETUDP_KEY_BYTES], uint8_t out[NETUDP_KEY_BYTES]) {
    uint8_t folded[NETUDP_KEY_BYTES];
    uint32_t negate = 0u - ((uint32_t)(element[FIELD_TOP] >> FIELD_HALF_BIT) & 1u);
    uint32_t borrow = 0;
    for (size_t i = 0; i < NETUDP_KEY_BYTES; i++) {
        uint32_t prime = PRIME_MIDDLE;
        prime = i == 0 ? PRIME_LOW : prime;
        prime = i == FIELD_TOP ? PRIME_TOP : prime;
        uint32_t difference = prime - element[i] - borrow;
        borrow = (difference >> BYTE_BITS) & 1u;
        folded[i] = (uint8_t)((difference & negate) | (element[i] & ~negate));
    }
    crypto_elligator_map(out, folded);
    crypto_wipe(folded, sizeof(folded));
}

void netudp_cpace_generator(NetudpSpan passphrase, NetudpSpan channel, NetudpSpan sid,
                            uint8_t out[NETUDP_KEY_BYTES]) {
    static const uint8_t zeros[HASH_BLOCK_BYTES];
    NetudpSpan label = text_span(GROUP_LABEL);
    size_t used = prefixed_size(label) + prefixed_size(passphrase) + 1;
    NetudpSpan padding = {zeros, used < HASH_BLOCK_BYTES ? HASH_BLOCK_BYTES - used : 0};
    crypto_sha512_ctx hash;
    crypto_sha512_init(&hash);
    hash_prefixed(&hash, label);
    hash_prefixed(&hash, passphrase);
    hash_prefixed(&hash, padding);
    hash_prefixed(&hash, channel);
    hash_prefixed(&hash, sid);
    uint8_t digest[HASH_BYTES];
    crypto_sha512_final(&hash, digest);
    digest[FIELD_TOP] &= FIELD_TOP_MASK;
    map_to_curve(digest, out);
    crypto_wipe(digest, sizeof(digest));
    crypto_wipe(&hash, sizeof(hash));
}

bool netudp_cpace_secret(const uint8_t scalar[NETUDP_KEY_BYTES],
                         const uint8_t theirs[NETUDP_KEY_BYTES], const NetudpTranscript *transcript,
                         uint8_t isk[NETUDP_ISK_BYTES]) {
    static const uint8_t neutral[NETUDP_KEY_BYTES];
    uint8_t point[NETUDP_KEY_BYTES];
    crypto_x25519(point, scalar, theirs);
    bool valid = crypto_verify32(point, neutral) != 0;
    crypto_sha512_ctx hash;
    crypto_sha512_init(&hash);
    hash_prefixed(&hash, text_span(SECRET_LABEL));
    hash_prefixed(&hash, transcript->sid);
    hash_prefixed(&hash, (NetudpSpan){point, sizeof(point)});
    hash_prefixed(&hash, (NetudpSpan){transcript->client_share, NETUDP_KEY_BYTES});
    hash_prefixed(&hash, transcript->client_data);
    hash_prefixed(&hash, (NetudpSpan){transcript->host_share, NETUDP_KEY_BYTES});
    hash_prefixed(&hash, transcript->host_data);
    crypto_sha512_final(&hash, isk);
    crypto_wipe(point, sizeof(point));
    crypto_wipe(&hash, sizeof(hash));
    if (!valid) {
        crypto_wipe(isk, NETUDP_ISK_BYTES);
    }
    return valid;
}

/** Authenticates the share and the associated data that one side sent. */
static void confirm(const uint8_t key[HASH_BYTES], const uint8_t *share, NetudpSpan data,
                    uint8_t tag[NETUDP_TAG_BYTES]) {
    uint8_t length[LENGTH_BYTES_MAX];
    crypto_sha512_hmac_ctx mac;
    crypto_sha512_hmac_init(&mac, key, HASH_BYTES);
    crypto_sha512_hmac_update(&mac, length, encode_length(NETUDP_KEY_BYTES, length));
    crypto_sha512_hmac_update(&mac, share, NETUDP_KEY_BYTES);
    crypto_sha512_hmac_update(&mac, length, encode_length(data.size, length));
    crypto_sha512_hmac_update(&mac, data.data, data.size);
    crypto_sha512_hmac_final(&mac, tag);
}

void netudp_cpace_keys(const uint8_t isk[NETUDP_ISK_BYTES], const NetudpTranscript *transcript,
                       NetudpKeys *out) {
    NetudpSpan label = text_span(CONFIRM_LABEL);
    uint8_t mac_key[HASH_BYTES];
    crypto_sha512_ctx hash;
    crypto_sha512_init(&hash);
    crypto_sha512_update(&hash, label.data, label.size);
    crypto_sha512_update(&hash, transcript->sid.data, transcript->sid.size);
    crypto_sha512_update(&hash, isk, NETUDP_ISK_BYTES);
    crypto_sha512_final(&hash, mac_key);
    confirm(mac_key, transcript->client_share, transcript->client_data, out->client_tag);
    confirm(mac_key, transcript->host_share, transcript->host_data, out->host_tag);
    NetudpSpan info = text_span(KEYS_LABEL);
    uint8_t keys[2 * NETUDP_KEY_BYTES];
    crypto_sha512_hkdf(keys, sizeof(keys), isk, NETUDP_ISK_BYTES, transcript->sid.data,
                       transcript->sid.size, info.data, info.size);
    memcpy(out->client_key, keys, NETUDP_KEY_BYTES);
    memcpy(out->host_key, keys + NETUDP_KEY_BYTES, NETUDP_KEY_BYTES);
    crypto_wipe(keys, sizeof(keys));
    crypto_wipe(mac_key, sizeof(mac_key));
    crypto_wipe(&hash, sizeof(hash));
}
