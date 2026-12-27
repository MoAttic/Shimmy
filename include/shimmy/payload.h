/* SPDX-License-Identifier: MIT */
/* Compressed payloads. One portable format, gzip (RFC 1952) with a deterministic header
 * (mtime 0, XFL 2, OS 3), so `gzip -dc`, `tar -xzf -` and these functions all read the same bytes.
 * Build tools pack a game executable or a tar with shimmy_payload_compress. An installer unpacks it
 * with shimmy_payload_decompress, which is plain C with no zlib and no DLL, and which refuses a
 * truncated, corrupt, oversized or trailing garbage stream before it hands out a byte. */
#ifndef SHIMMY_PAYLOAD_H
#define SHIMMY_PAYLOAD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The outcome of packing or unpacking a payload. */
typedef enum {
    SHIMMY_PAYLOAD_OK = 0,
    SHIMMY_PAYLOAD_ERR_ARG,       /* a null pointer or a size the format cannot carry */
    SHIMMY_PAYLOAD_ERR_NOMEM,     /* an allocation failed */
    SHIMMY_PAYLOAD_ERR_TOO_BIG,   /* the stream announces more than the caller allows */
    SHIMMY_PAYLOAD_ERR_HEADER,    /* not a gzip stream this library wrote or reads */
    SHIMMY_PAYLOAD_ERR_TRUNCATED, /* the stream ends early */
    SHIMMY_PAYLOAD_ERR_CORRUPT,   /* the deflate data is invalid */
    SHIMMY_PAYLOAD_ERR_CHECKSUM,  /* the CRC-32 or the length does not match */
    SHIMMY_PAYLOAD_ERR_TRAILING   /* bytes follow the stream */
} ShimmyPayloadStatus;

/** Names a payload status for a message. */
const char *shimmy_payload_status_string(ShimmyPayloadStatus status);

/** CRC-32 (IEEE, as gzip and PNG use). Start with crc 0 and chain the calls. */
uint32_t shimmy_crc32(uint32_t crc, const uint8_t *data, size_t len);

/** Compresses data at the strongest level into a newly allocated gzip stream. The output is the
 * same for the same input on every host. Free it with shimmy_payload_free. */
ShimmyPayloadStatus shimmy_payload_compress(const uint8_t *data, size_t len, uint8_t **out, size_t *out_len);

/** Reads the uncompressed size a gzip stream announces, without inflating it. It checks only the
 * header and the trailer. */
ShimmyPayloadStatus shimmy_payload_raw_size(const uint8_t *packed, size_t packed_len, size_t *raw_len);

/** Inflates and verifies a whole gzip stream into a newly allocated buffer. max_out caps the size
 * the caller accepts, and nothing is allocated for a stream that announces more. Free the result
 * with shimmy_payload_free. A zero length payload answers a non null one byte buffer. */
ShimmyPayloadStatus shimmy_payload_decompress(const uint8_t *packed, size_t packed_len, size_t max_out,
                                              uint8_t **out, size_t *out_len);

/** Frees a buffer that compress or decompress returned. */
void shimmy_payload_free(void *p);

/** Raw deflate (RFC 1951) into a caller buffer. consumed reports the input bytes used when it is
 * not null. Returns false on invalid, truncated or oversized data. */
bool shimmy_inflate_raw(const uint8_t *src, size_t len, size_t *consumed, uint8_t *out, size_t out_cap,
                        size_t *out_len);

#ifdef __cplusplus
}
#endif

#endif
