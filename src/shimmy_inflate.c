/* SPDX-License-Identifier: MIT */
/* Raw deflate decoder shared by the PNG reader and the compressed payload reader. Plain C, no
 * zlib, every block type, and it never writes past the buffer it is given. */

#include "shimmy/payload.h"

#include <string.h>

/** Sizes and symbol numbers of the deflate format, RFC 1951. */
enum {
    CODE_LENGTH_COUNTS = 16,
    MAX_CODE_BITS = 15,
    LITERAL_SYMBOLS = 288,
    DISTANCE_SYMBOLS = 30,
    LENGTH_SYMBOLS = 29,
    ORDER_SYMBOLS = 19,
    DYNAMIC_LENGTHS = 320,
    STORED_HEADER_BYTES = 4,
    END_OF_BLOCK = 256,
    FIRST_LENGTH_SYMBOL = 257,
    LAST_LENGTH_SYMBOL = 285
};

/** The block types and the code lengths of the fixed tables. */
enum {
    BLOCK_STORED = 0,
    BLOCK_FIXED = 1,
    BLOCK_DYNAMIC = 2,
    FIXED_EIGHT_END = 144,
    FIXED_NINE_END = 256,
    FIXED_SEVEN_END = 280,
    FIXED_EIGHT_BITS = 8,
    FIXED_NINE_BITS = 9,
    FIXED_SEVEN_BITS = 7,
    FIXED_DISTANCE_BITS = 5
};

/** The field widths and repeat instructions of a dynamic block header. */
enum {
    HLIT_BITS = 5,
    HDIST_BITS = 5,
    HCLEN_BITS = 4,
    HCLEN_MIN = 4,
    MAX_HLIT = 29,
    MAX_HDIST = 29,
    ORDER_LENGTH_BITS = 3,
    REPEAT_PREVIOUS = 16,
    REPEAT_ZERO_SHORT = 17,
    REPEAT_PREVIOUS_BITS = 2,
    REPEAT_ZERO_SHORT_BITS = 3,
    REPEAT_ZERO_LONG_BITS = 7,
    REPEAT_SHORT_MIN = 3,
    REPEAT_LONG_MIN = 11
};

static const unsigned BYTE_BITS = 8u;
static const unsigned SHIFT_MASK = 31u;
static const size_t WORD_MASK = 0xFFFFu;

/** The input, the output and the bit buffer of one decode. */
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

/** A canonical Huffman table. */
typedef struct {
    short count[CODE_LENGTH_COUNTS];
    short symbol[LITERAL_SYMBOLS];
} Huff;

/** Reads the next bits of the stream, low bit first. */
static int take_bits(Inflate *s, unsigned need)
{
    uint32_t val = s->bitbuf;
    while (s->bitcnt < need) {
        if (s->pos >= s->len) {
            s->err = true;
            return 0;
        }
        val |= (uint32_t)s->src[s->pos++] << s->bitcnt;
        s->bitcnt += BYTE_BITS;
    }
    /* No field of the format is wider than 13 bits. */
    unsigned shift = need & SHIFT_MASK;
    s->bitbuf = val >> shift;
    s->bitcnt -= need;
    return (int)(val & ((1u << shift) - 1u));
}

/** Reads the two bytes of a little endian number. */
static size_t le16(const uint8_t *p)
{
    return (size_t)p[0] | ((size_t)p[1] << BYTE_BITS);
}

/** Copies a stored block whose length and its complement agree. */
static bool inflate_stored(Inflate *s)
{
    s->bitbuf = 0;
    s->bitcnt = 0;
    if (s->len - s->pos < STORED_HEADER_BYTES) {
        return false;
    }
    size_t n = le16(s->src + s->pos);
    size_t nn = le16(s->src + s->pos + 2);
    s->pos += STORED_HEADER_BYTES;
    if (n != (~nn & WORD_MASK) || n > s->len - s->pos || n > s->out_cap - s->out_len) {
        return false;
    }
    if (n > 0 && s->out) {
        memcpy(s->out + s->out_len, s->src + s->pos, n);
    }
    s->pos += n;
    s->out_len += n;
    return true;
}

/** Decodes one symbol, or answers -1. */
static int huff_decode(Inflate *s, const Huff *h)
{
    int code = 0;
    int first = 0;
    int index = 0;
    for (int len = 1; len < CODE_LENGTH_COUNTS; ++len) {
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

/** Builds a canonical Huffman table. Answers 0 for a complete code, more for an incomplete one and
 * less than 0 for an oversubscribed one. */
static int huff_build(Huff *h, const short *length, int n)
{
    for (int len = 0; len < CODE_LENGTH_COUNTS; ++len) {
        h->count[len] = 0;
    }
    for (int sym = 0; sym < n; ++sym) {
        h->count[length[sym]]++;
    }
    if (h->count[0] == n) {
        return 0;
    }
    int left = 1;
    for (int len = 1; len < CODE_LENGTH_COUNTS; ++len) {
        left *= 2;
        left -= h->count[len];
        if (left < 0) {
            return left;
        }
    }
    short offs[CODE_LENGTH_COUNTS];
    offs[1] = 0;
    for (int len = 1; len < MAX_CODE_BITS; ++len) {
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

static const short k_order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

/** Copies the back reference that a length symbol starts. */
static bool copy_match(Inflate *s, const Huff *dc, int sym)
{
    if (sym > LAST_LENGTH_SYMBOL) {
        return false;
    }
    unsigned code = (unsigned)(sym - FIRST_LENGTH_SYMBOL);
    size_t len = (size_t)k_len_base[code] + (size_t)take_bits(s, (unsigned)k_len_extra[code]);
    int ds = huff_decode(s, dc);
    if (ds < 0 || ds >= DISTANCE_SYMBOLS) {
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
    return true;
}

/** Decodes literals and back references up to the end of the block. */
static bool inflate_codes(Inflate *s, const Huff *lc, const Huff *dc)
{
    for (;;) {
        int sym = huff_decode(s, lc);
        if (sym < 0) {
            return false;
        }
        if (sym == END_OF_BLOCK) {
            return true;
        }
        if (sym < END_OF_BLOCK) {
            if (s->out_len >= s->out_cap) {
                return false;
            }
            s->out[s->out_len++] = (uint8_t)sym;
        } else if (!copy_match(s, dc, sym)) {
            return false;
        }
    }
}

/** Returns the code length of a literal symbol in the fixed table. */
static short fixed_length(int symbol)
{
    if (symbol < FIXED_EIGHT_END) {
        return FIXED_EIGHT_BITS;
    }
    if (symbol < FIXED_NINE_END) {
        return FIXED_NINE_BITS;
    }
    if (symbol < FIXED_SEVEN_END) {
        return FIXED_SEVEN_BITS;
    }
    return FIXED_EIGHT_BITS;
}

/** Decodes a block that uses the fixed tables of the format. */
static bool inflate_fixed(Inflate *s)
{
    short lengths[LITERAL_SYMBOLS];
    Huff lc;
    Huff dc;
    for (int i = 0; i < LITERAL_SYMBOLS; ++i) {
        lengths[i] = fixed_length(i);
    }
    huff_build(&lc, lengths, LITERAL_SYMBOLS);
    for (int i = 0; i < DISTANCE_SYMBOLS; ++i) {
        lengths[i] = FIXED_DISTANCE_BITS;
    }
    huff_build(&dc, lengths, DISTANCE_SYMBOLS);
    return inflate_codes(s, &lc, &dc);
}

/** Reads the table that codes the code lengths of a dynamic block. */
static bool read_order_code(Inflate *s, unsigned ncode, short *lengths, Huff *lc)
{
    unsigned i = 0;
    for (; i < ncode; ++i) {
        lengths[k_order[i]] = (short)take_bits(s, ORDER_LENGTH_BITS);
    }
    for (; i < ORDER_SYMBOLS; ++i) {
        lengths[k_order[i]] = 0;
    }
    return !s->err && huff_build(lc, lengths, ORDER_SYMBOLS) == 0;
}

/** A code length and how often it repeats. */
typedef struct {
    short len;
    unsigned rep;
} Run;

/** Reads the repeat instruction that a symbol of 16 or more stands for. */
static bool read_run(Inflate *s, int sym, unsigned index, const short *lengths, Run *run)
{
    run->len = 0;
    if (sym == REPEAT_PREVIOUS) {
        if (index == 0) {
            return false;
        }
        run->len = lengths[index - 1u];
        run->rep = REPEAT_SHORT_MIN + (unsigned)take_bits(s, REPEAT_PREVIOUS_BITS);
    } else if (sym == REPEAT_ZERO_SHORT) {
        run->rep = REPEAT_SHORT_MIN + (unsigned)take_bits(s, REPEAT_ZERO_SHORT_BITS);
    } else {
        run->rep = REPEAT_LONG_MIN + (unsigned)take_bits(s, REPEAT_ZERO_LONG_BITS);
    }
    return true;
}

/** Reads the code lengths of the literal and distance tables. */
static bool read_lengths(Inflate *s, const Huff *lc, short *lengths, unsigned total)
{
    unsigned index = 0;
    while (index < total) {
        int sym = huff_decode(s, lc);
        if (sym < 0) {
            return false;
        }
        if (sym < REPEAT_PREVIOUS) {
            lengths[index++] = (short)sym;
            continue;
        }
        Run run;
        if (!read_run(s, sym, index, lengths, &run)) {
            return false;
        }
        if (s->err || index + run.rep > total) {
            return false;
        }
        while (run.rep--) {
            lengths[index++] = run.len;
        }
    }
    return true;
}

/** Builds a table and accepts an incomplete code only when it has a single symbol. */
static bool build_usable(Huff *h, const short *length, int n)
{
    int left = huff_build(h, length, n);
    if (left < 0) {
        return false;
    }
    return left == 0 || n == h->count[0] + 1;
}

/** Decodes a block that carries its own tables. */
static bool inflate_dynamic(Inflate *s)
{
    short lengths[DYNAMIC_LENGTHS];
    unsigned hlit = (unsigned)take_bits(s, HLIT_BITS);
    unsigned hdist = (unsigned)take_bits(s, HDIST_BITS);
    unsigned nlen = hlit + FIRST_LENGTH_SYMBOL;
    unsigned ndist = hdist + 1u;
    unsigned ncode = (unsigned)take_bits(s, HCLEN_BITS) + HCLEN_MIN;
    if (s->err || hlit > MAX_HLIT || hdist > MAX_HDIST) {
        return false;
    }
    Huff lc;
    Huff dc;
    if (!read_order_code(s, ncode, lengths, &lc) || !read_lengths(s, &lc, lengths, nlen + ndist)) {
        return false;
    }
    if (lengths[END_OF_BLOCK] == 0) {
        return false;
    }
    if (!build_usable(&lc, lengths, (int)nlen) || !build_usable(&dc, lengths + nlen, (int)ndist)) {
        return false;
    }
    return inflate_codes(s, &lc, &dc);
}

/** Decodes one block of the given type. */
static bool inflate_block(Inflate *s, int type)
{
    if (type == BLOCK_STORED) {
        return inflate_stored(s);
    }
    if (type == BLOCK_FIXED) {
        return inflate_fixed(s);
    }
    if (type == BLOCK_DYNAMIC) {
        return inflate_dynamic(s);
    }
    return false;
}

bool shimmy_inflate_raw(const uint8_t *src, size_t len, size_t *consumed, uint8_t *out, size_t out_cap,
                        size_t *out_len)
{
    bool no_source = !src && len;
    bool no_target = !out && out_cap;
    if (no_source || no_target) {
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
        if (!inflate_block(&s, type) || s.err) {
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
