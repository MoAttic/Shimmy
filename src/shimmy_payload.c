/* SPDX-License-Identifier: MIT */
/* The reading side of the compressed payload format: CRC-32, gzip framing and the checked unpack.
 * The compressor lives in shimmy_payload_pack.c so an installer links only what it runs. */

#include "shimmy/payload.h"

#include <stdlib.h>
#include <string.h>

/** Sizes of the gzip frame, RFC 1952, and of the CRC table. */
enum {
    GZIP_MAGIC_BYTES = 2,
    GZIP_ID_FIRST = 0x1F,
    GZIP_ID_SECOND = 0x8B,
    GZIP_METHOD_DEFLATE = 8,
    GZIP_HEADER_BYTES = 10,
    GZIP_FLAGS_AT = 3,
    GZIP_TRAILER_BYTES = 8,
    GZIP_FIELD_BYTES = 2,
    WORD_BYTES = 4,
    CRC_TABLE_SIZE = 256,
    DEFLATE_MAX_RATIO = 1032
};

static const uint32_t BYTE_BITS = 8u;
static const uint32_t BYTE_MASK = 0xFFu;
static const uint32_t CRC_POLYNOMIAL = 0xEDB88320u;
static const unsigned FLAG_HEADER_CRC = 2u;
static const unsigned FLAG_EXTRA = 4u;
static const unsigned FLAG_NAME = 8u;
static const unsigned FLAG_COMMENT = 16u;
static const unsigned FLAG_RESERVED = 0xE0u;

const char *shimmy_payload_status_string(ShimmyPayloadStatus status)
{
    switch (status) {
    case SHIMMY_PAYLOAD_OK:
        return "ok";
    case SHIMMY_PAYLOAD_ERR_ARG:
        return "bad argument";
    case SHIMMY_PAYLOAD_ERR_NOMEM:
        return "out of memory";
    case SHIMMY_PAYLOAD_ERR_TOO_BIG:
        return "payload larger than allowed";
    case SHIMMY_PAYLOAD_ERR_HEADER:
        return "not a gzip payload";
    case SHIMMY_PAYLOAD_ERR_TRUNCATED:
        return "payload is truncated";
    case SHIMMY_PAYLOAD_ERR_CORRUPT:
        return "payload data is corrupt";
    case SHIMMY_PAYLOAD_ERR_CHECKSUM:
        return "payload checksum mismatch";
    case SHIMMY_PAYLOAD_ERR_TRAILING:
        return "unexpected bytes after the payload";
    }
    return "unknown payload error";
}

uint32_t shimmy_crc32(uint32_t crc, const uint8_t *data, size_t len)
{
    static uint32_t table[CRC_TABLE_SIZE];
    static int ready;
    if (!ready) {
        for (uint32_t i = 0; i < CRC_TABLE_SIZE; ++i) {
            uint32_t c = i;
            for (uint32_t k = 0; k < BYTE_BITS; ++k) {
                c = (c & 1u) ? CRC_POLYNOMIAL ^ (c >> 1) : c >> 1;
            }
            table[i] = c;
        }
        ready = 1;
    }
    crc = ~crc;
    for (size_t i = 0; i < len; ++i) {
        crc = table[(crc ^ data[i]) & BYTE_MASK] ^ (crc >> BYTE_BITS);
    }
    return ~crc;
}

/** Reads the four bytes of a little endian number. */
static uint32_t le32(const uint8_t *p)
{
    uint32_t value = 0;
    for (uint32_t i = 0; i < WORD_BYTES; ++i) {
        value |= (uint32_t)p[i] << (BYTE_BITS * i);
    }
    return value;
}

/** Steps over the optional extra field. */
static bool skip_extra(const uint8_t *p, size_t n, size_t *pos)
{
    if (n - *pos < GZIP_FIELD_BYTES) {
        return false;
    }
    size_t xlen = (size_t)p[*pos] | ((size_t)p[*pos + 1] << BYTE_BITS);
    *pos += GZIP_FIELD_BYTES;
    if (n - *pos < xlen) {
        return false;
    }
    *pos += xlen;
    return true;
}

/** Steps over the optional file name and comment, each ended by a zero byte. */
static bool skip_strings(const uint8_t *p, size_t n, unsigned flags, size_t *pos)
{
    for (unsigned bit = FLAG_NAME; bit <= FLAG_COMMENT; bit <<= 1) {
        if (!(flags & bit)) {
            continue;
        }
        while (*pos < n && p[*pos] != 0) {
            (*pos)++;
        }
        if (*pos >= n) {
            return false;
        }
        (*pos)++;
    }
    return true;
}

/** Parses the gzip header and answers the offset of the deflate data. */
static ShimmyPayloadStatus gzip_header(const uint8_t *p, size_t n, size_t *start)
{
    if (n < GZIP_MAGIC_BYTES) {
        return SHIMMY_PAYLOAD_ERR_TRUNCATED;
    }
    if (p[0] != GZIP_ID_FIRST || p[1] != GZIP_ID_SECOND) {
        return SHIMMY_PAYLOAD_ERR_HEADER;
    }
    if (n < GZIP_HEADER_BYTES) {
        return SHIMMY_PAYLOAD_ERR_TRUNCATED;
    }
    uint8_t flags = p[GZIP_FLAGS_AT];
    if (p[2] != GZIP_METHOD_DEFLATE || (flags & FLAG_RESERVED)) {
        return SHIMMY_PAYLOAD_ERR_HEADER;
    }
    size_t pos = GZIP_HEADER_BYTES;
    if ((flags & FLAG_EXTRA) && !skip_extra(p, n, &pos)) {
        return SHIMMY_PAYLOAD_ERR_TRUNCATED;
    }
    if (!skip_strings(p, n, flags, &pos)) {
        return SHIMMY_PAYLOAD_ERR_TRUNCATED;
    }
    if (flags & FLAG_HEADER_CRC) {
        if (n - pos < GZIP_FIELD_BYTES) {
            return SHIMMY_PAYLOAD_ERR_TRUNCATED;
        }
        pos += GZIP_FIELD_BYTES;
    }
    *start = pos;
    return SHIMMY_PAYLOAD_OK;
}

ShimmyPayloadStatus shimmy_payload_raw_size(const uint8_t *packed, size_t packed_len, size_t *raw_len)
{
    if (!packed || !raw_len) {
        return SHIMMY_PAYLOAD_ERR_ARG;
    }
    size_t start = 0;
    ShimmyPayloadStatus st = gzip_header(packed, packed_len, &start);
    if (st != SHIMMY_PAYLOAD_OK) {
        return st;
    }
    if (packed_len - start < GZIP_TRAILER_BYTES) {
        return SHIMMY_PAYLOAD_ERR_TRUNCATED;
    }
    *raw_len = (size_t)le32(packed + packed_len - WORD_BYTES);
    return SHIMMY_PAYLOAD_OK;
}

ShimmyPayloadStatus shimmy_payload_decompress(const uint8_t *packed, size_t packed_len, size_t max_out,
                                              uint8_t **out, size_t *out_len)
{
    if (!packed || !out || !out_len) {
        return SHIMMY_PAYLOAD_ERR_ARG;
    }
    *out = NULL;
    *out_len = 0;
    size_t start = 0;
    ShimmyPayloadStatus st = gzip_header(packed, packed_len, &start);
    if (st != SHIMMY_PAYLOAD_OK) {
        return st;
    }
    if (packed_len - start < GZIP_TRAILER_BYTES) {
        return SHIMMY_PAYLOAD_ERR_TRUNCATED;
    }
    size_t body_end = packed_len - GZIP_TRAILER_BYTES;
    uint32_t want_crc = le32(packed + body_end);
    size_t want_len = (size_t)le32(packed + body_end + WORD_BYTES);
    if (want_len > max_out) {
        return SHIMMY_PAYLOAD_ERR_TOO_BIG;
    }
    /* Deflate cannot expand more than 1032 to 1, so a larger claim is a lie and costs no allocation. */
    if (want_len / DEFLATE_MAX_RATIO > body_end - start) {
        return SHIMMY_PAYLOAD_ERR_CORRUPT;
    }
    uint8_t *buf = (uint8_t *)malloc(want_len ? want_len : 1);
    if (!buf) {
        return SHIMMY_PAYLOAD_ERR_NOMEM;
    }
    size_t used = 0;
    size_t got = 0;
    if (!shimmy_inflate_raw(packed + start, body_end - start, &used, buf, want_len, &got)) {
        free(buf);
        /* A cut stream and a bad stream differ only in where the data stops. */
        return SHIMMY_PAYLOAD_ERR_CORRUPT;
    }
    if (start + used != body_end) {
        free(buf);
        return start + used > body_end ? SHIMMY_PAYLOAD_ERR_TRUNCATED : SHIMMY_PAYLOAD_ERR_TRAILING;
    }
    if (got != want_len || shimmy_crc32(0, buf, got) != want_crc) {
        free(buf);
        return SHIMMY_PAYLOAD_ERR_CHECKSUM;
    }
    *out = buf;
    *out_len = got;
    return SHIMMY_PAYLOAD_OK;
}

void shimmy_payload_free(void *p)
{
    free(p);
}
