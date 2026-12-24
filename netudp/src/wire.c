/* SPDX-License-Identifier: MIT */
#include "base.h"

enum { BYTE_BITS = 8, RESERVED_AT = 2 };

/** Writes the low bytes of a number, the lowest first. */
static void put_le(uint8_t *out, uint64_t value, size_t count) {
    for (size_t i = 0; i < count; i++) {
        out[i] = (uint8_t)(value >> (BYTE_BITS * i));
    }
}

/** Reads bytes into a number, the lowest first. */
static uint64_t get_le(const uint8_t *in, size_t count) {
    uint64_t value = 0;
    for (size_t i = 0; i < count; i++) {
        value |= (uint64_t)in[i] << (BYTE_BITS * i);
    }
    return value;
}

void netudp_put_u32(uint8_t *out, uint32_t value) {
    put_le(out, value, sizeof(value));
}

void netudp_put_u64(uint8_t *out, uint64_t value) {
    put_le(out, value, sizeof(value));
}

uint32_t netudp_get_u32(const uint8_t *in) {
    return (uint32_t)get_le(in, sizeof(uint32_t));
}

uint64_t netudp_get_u64(const uint8_t *in) {
    return get_le(in, sizeof(uint64_t));
}

void netudp_put_prefix(uint8_t *out, NetudpKind kind) {
    out[0] = (uint8_t)kind;
    out[1] = NETUDP_WIRE_VERSION;
    out[RESERVED_AT] = 0;
    out[RESERVED_AT + 1] = 0;
}
