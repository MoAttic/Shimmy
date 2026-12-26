/* SPDX-License-Identifier: MIT */
/* The reading side of the compressed payload format: CRC-32, gzip framing and the checked unpack.
 * The compressor lives in shimmy_payload_pack.c so an installer links only what it runs. */

#include "shimmy/payload.h"

#include <stdlib.h>
#include <string.h>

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
    static uint32_t table[256];
    static int ready;
    if (!ready) {
        for (uint32_t i = 0; i < 256u; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1u) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            }
            table[i] = c;
        }
        ready = 1;
    }
    crc = ~crc;
    for (size_t i = 0; i < len; ++i) {
        crc = table[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
    }
    return ~crc;
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Parses the gzip header and answers the offset of the deflate data. */
static ShimmyPayloadStatus gzip_header(const uint8_t *p, size_t n, size_t *start)
{
    if (n < 2) {
        return SHIMMY_PAYLOAD_ERR_TRUNCATED;
    }
    if (p[0] != 0x1F || p[1] != 0x8B) {
        return SHIMMY_PAYLOAD_ERR_HEADER;
    }
    if (n < 10) {
        return SHIMMY_PAYLOAD_ERR_TRUNCATED;
    }
    uint8_t flags = p[3];
    if (p[2] != 8 || (flags & 0xE0u)) {
        return SHIMMY_PAYLOAD_ERR_HEADER;
    }
    size_t pos = 10;
    if (flags & 4u) {
        if (n - pos < 2) {
            return SHIMMY_PAYLOAD_ERR_TRUNCATED;
        }
        size_t xlen = (size_t)p[pos] | ((size_t)p[pos + 1] << 8);
        pos += 2;
        if (n - pos < xlen) {
            return SHIMMY_PAYLOAD_ERR_TRUNCATED;
        }
        pos += xlen;
    }
    for (unsigned bit = 8; bit <= 16; bit <<= 1) {
        if (!(flags & bit)) {
            continue;
        }
        while (pos < n && p[pos] != 0) {
            pos++;
        }
        if (pos >= n) {
            return SHIMMY_PAYLOAD_ERR_TRUNCATED;
        }
        pos++;
    }
    if (flags & 2u) {
        if (n - pos < 2) {
            return SHIMMY_PAYLOAD_ERR_TRUNCATED;
        }
        pos += 2;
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
    if (packed_len - start < 8) {
        return SHIMMY_PAYLOAD_ERR_TRUNCATED;
    }
    *raw_len = (size_t)le32(packed + packed_len - 4);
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
    if (packed_len - start < 8) {
        return SHIMMY_PAYLOAD_ERR_TRUNCATED;
    }
    size_t body_end = packed_len - 8;
    uint32_t want_crc = le32(packed + body_end);
    size_t want_len = (size_t)le32(packed + body_end + 4);
    if (want_len > max_out) {
        return SHIMMY_PAYLOAD_ERR_TOO_BIG;
    }
    /* Deflate cannot expand more than 1032 to 1, so a larger claim is a lie and costs no allocation. */
    if (want_len / 1032u > body_end - start) {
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
