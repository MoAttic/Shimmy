/* SPDX-License-Identifier: MIT */
/* Raw deflate decoder shared by the PNG reader and the compressed payload reader. Plain C, no
 * zlib, every block type, and it never writes past the buffer it is given. */

#include "shimmy/payload.h"

#include <string.h>

typedef struct {
    const uint8_t *src;
    size_t len;
    size_t pos;
    uint32_t bitbuf;
    unsigned bitcnt;
    uint8_t *out;
    size_t out_len;
    size_t out_cap;
    bool err;
} Inflate;

typedef struct {
    short count[16];
    short symbol[288];
} Huff;

static int take_bits(Inflate *s, unsigned need)
{
    uint32_t val = s->bitbuf;
    while (s->bitcnt < need) {
        if (s->pos >= s->len) {
            s->err = true;
            return 0;
        }
        val |= (uint32_t)s->src[s->pos++] << s->bitcnt;
        s->bitcnt += 8u;
    }
    /* No field of the format is wider than 13 bits. */
    unsigned shift = need & 31u;
    s->bitbuf = val >> shift;
    s->bitcnt -= need;
    return (int)(val & ((1u << shift) - 1u));
}

static bool inflate_stored(Inflate *s)
{
    s->bitbuf = 0;
    s->bitcnt = 0;
    if (s->len - s->pos < 4) {
        return false;
    }
    size_t n = (size_t)s->src[s->pos] | ((size_t)s->src[s->pos + 1] << 8);
    size_t nn = (size_t)s->src[s->pos + 2] | ((size_t)s->src[s->pos + 3] << 8);
    s->pos += 4;
    if (n != (~nn & 0xFFFFu) || n > s->len - s->pos || n > s->out_cap - s->out_len) {
        return false;
    }
    if (n > 0 && s->out) {
        memcpy(s->out + s->out_len, s->src + s->pos, n);
    }
    s->pos += n;
    s->out_len += n;
    return true;
}

static int huff_decode(Inflate *s, const Huff *h)
{
    int code = 0;
    int first = 0;
    int index = 0;
    for (int len = 1; len < 16; ++len) {
        code += take_bits(s, 1); /* the low bit of code is clear here */
        if (s->err) {
            return -1;
        }
        int count = h->count[len];
        if (code - count < first) {
            return h->symbol[index + (code - first)];
        }
        index += count;
        first += count;
        first *= 2;
        code *= 2;
    }
    return -1;
}

/* Builds a canonical Huffman table. Answers 0 for a complete code, more for an incomplete one and
 * less than 0 for an oversubscribed one. */
static int huff_build(Huff *h, const short *length, int n)
{
    for (int len = 0; len < 16; ++len) {
        h->count[len] = 0;
    }
    for (int sym = 0; sym < n; ++sym) {
        h->count[length[sym]]++;
    }
    if (h->count[0] == n) {
        return 0;
    }
    int left = 1;
    for (int len = 1; len < 16; ++len) {
        left *= 2;
        left -= h->count[len];
        if (left < 0) {
            return left;
        }
    }
    short offs[16];
    offs[1] = 0;
    for (int len = 1; len < 15; ++len) {
        offs[len + 1] = (short)(offs[len] + h->count[len]);
    }
    for (int sym = 0; sym < n; ++sym) {
        if (length[sym] != 0) {
            h->symbol[offs[length[sym]]++] = (short)sym;
        }
    }
    return left;
}

static const short k_len_base[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                     31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const short k_len_extra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                      2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const short k_dist_base[30] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
                                      193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const short k_dist_extra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6,
                                       6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

static bool inflate_codes(Inflate *s, const Huff *lc, const Huff *dc)
{
    for (;;) {
        int sym = huff_decode(s, lc);
        if (sym < 0) {
            return false;
        }
        if (sym < 256) {
            if (s->out_len >= s->out_cap) {
                return false;
            }
            s->out[s->out_len++] = (uint8_t)sym;
        } else if (sym == 256) {
            return true;
        } else {
            if (sym > 285) {
                return false;
            }
            unsigned code = (unsigned)sym - 257u;
            size_t len = (size_t)k_len_base[code] + (size_t)take_bits(s, (unsigned)k_len_extra[code]);
            int ds = huff_decode(s, dc);
            if (ds < 0 || ds >= 30) {
                return false;
            }
            size_t dist = (size_t)k_dist_base[ds] + (size_t)take_bits(s, (unsigned)k_dist_extra[ds]);
            if (s->err || dist > s->out_len || len > s->out_cap - s->out_len) {
                return false;
            }
            for (size_t i = 0; i < len; ++i) {
                s->out[s->out_len] = s->out[s->out_len - dist];
                s->out_len++;
            }
        }
    }
}

static bool inflate_fixed(Inflate *s)
{
    short lengths[288];
    Huff lc;
    Huff dc;
    for (int i = 0; i < 288; ++i) {
        lengths[i] = (short)(i < 144 ? 8 : (i < 256 ? 9 : (i < 280 ? 7 : 8)));
    }
    huff_build(&lc, lengths, 288);
    for (int i = 0; i < 30; ++i) {
        lengths[i] = 5;
    }
    huff_build(&dc, lengths, 30);
    return inflate_codes(s, &lc, &dc);
}

static bool inflate_dynamic(Inflate *s)
{
    static const short order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    short lengths[320];
    unsigned hlit = (unsigned)take_bits(s, 5);
    unsigned hdist = (unsigned)take_bits(s, 5);
    unsigned nlen = hlit + 257u;
    unsigned ndist = hdist + 1u;
    unsigned ncode = (unsigned)take_bits(s, 4) + 4u;
    if (s->err || hlit > 29u || hdist > 29u) {
        return false;
    }
    unsigned i = 0;
    for (; i < ncode; ++i) {
        lengths[order[i]] = (short)take_bits(s, 3);
    }
    for (; i < 19; ++i) {
        lengths[order[i]] = 0;
    }
    Huff lc;
    Huff dc;
    if (s->err || huff_build(&lc, lengths, 19) != 0) {
        return false;
    }
    unsigned index = 0;
    while (index < nlen + ndist) {
        int sym = huff_decode(s, &lc);
        if (sym < 0) {
            return false;
        }
        if (sym < 16) {
            lengths[index++] = (short)sym;
            continue;
        }
        short len = 0;
        unsigned rep;
        if (sym == 16) {
            if (index == 0) {
                return false;
            }
            len = lengths[index - 1u];
            rep = 3u + (unsigned)take_bits(s, 2);
        } else if (sym == 17) {
            rep = 3u + (unsigned)take_bits(s, 3);
        } else {
            rep = 11u + (unsigned)take_bits(s, 7);
        }
        if (s->err || index + rep > nlen + ndist) {
            return false;
        }
        while (rep--) {
            lengths[index++] = len;
        }
    }
    if (lengths[256] == 0) {
        return false;
    }
    int left = huff_build(&lc, lengths, (int)nlen);
    if (left < 0 || (left > 0 && (int)nlen != lc.count[0] + 1)) {
        return false;
    }
    left = huff_build(&dc, lengths + nlen, (int)ndist);
    if (left < 0 || (left > 0 && (int)ndist != dc.count[0] + 1)) {
        return false;
    }
    return inflate_codes(s, &lc, &dc);
}

bool shimmy_inflate_raw(const uint8_t *src, size_t len, size_t *consumed, uint8_t *out, size_t out_cap,
                        size_t *out_len)
{
    if ((!src && len) || (!out && out_cap)) {
        return false;
    }
    Inflate s;
    memset(&s, 0, sizeof s);
    s.src = src;
    s.len = len;
    s.out = out;
    s.out_cap = out_cap;
    int last = 0;
    while (!last) {
        last = take_bits(&s, 1);
        int type = take_bits(&s, 2);
        if (s.err) {
            return false;
        }
        bool ok = type == 0 ? inflate_stored(&s) : type == 1 ? inflate_fixed(&s) : type == 2 ? inflate_dynamic(&s) : false;
        if (!ok || s.err) {
            return false;
        }
    }
    if (consumed) {
        *consumed = s.pos;
    }
    if (out_len) {
        *out_len = s.out_len;
    }
    return true;
}
