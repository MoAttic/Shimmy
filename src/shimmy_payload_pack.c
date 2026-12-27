/* SPDX-License-Identifier: MIT */
/* The writing side of the compressed payload format: a deflate encoder at the strongest effort
 * (32 KiB window, hash chains, lazy matching, per block choice of stored, fixed or dynamic
 * Huffman codes) inside a deterministic gzip frame. Plain C, no zlib. Build tools use it, an
 * installer does not link it. */

#include "shimmy/payload.h"

#include <stdlib.h>
#include <string.h>

#define WSIZE 32768u
#define WMASK (WSIZE - 1u)
#define MAX_MATCH 258u
#define MIN_MATCH 3u
#define MAX_CHAIN 4096u
#define GOOD_MATCH 32u
#define TOO_FAR 4096u
#define HASH_BITS 16
#define MAX_TOKENS 65536u
#define MAX_BITS 15
#define MAX_CL_BITS 7

#define BYTE_BITS 8u
#define WORD_BITS 32u
#define WORD_BYTES 4u
#define WORD_MASK 0xFFFFu
#define HASH_MULTIPLIER 2654435761u
#define WRITER_FIRST_BYTES 65536u
#define MAX_PAYLOAD_BYTES 0xFFFFFFFEu

/* Alphabet sizes of RFC 1951, and the array sizes that hold them. */
#define LENGTH_CODES 29
#define DIST_SYMBOLS 30
#define DIST_SLOTS 32
#define CL_SYMBOLS 19
#define LITERAL_SYMBOLS 286
#define LITERAL_SLOTS 288
#define CODE_SLOTS 320
#define END_OF_BLOCK 256
#define FIRST_LENGTH_SYMBOL 257
#define DIRECT_DISTANCES 4
#define MAX_DEPTH_STORED 255

/* The repeat instructions of the code length alphabet. */
#define REPEAT_PREVIOUS 16
#define REPEAT_ZERO 17
#define REPEAT_ZERO_LONG 18
#define REPEAT_PREVIOUS_BITS 2
#define REPEAT_ZERO_BITS 3
#define REPEAT_ZERO_LONG_BITS 7
#define REPEAT_MIN 3u
#define REPEAT_PREVIOUS_MAX 6u
#define REPEAT_LONG_MIN 11u
#define REPEAT_LONG_MAX 138u

/* Block types, field widths and the fixed code. */
#define BLOCK_FIXED 1
#define BLOCK_DYNAMIC 2
#define BLOCK_HEADER_BITS 3
#define HLIT_BITS 5
#define HDIST_BITS 5
#define HCLEN_BITS 4
#define HCLEN_MIN 4
#define ORDER_LENGTH_BITS 3
#define STORED_MAX 65535u
#define STORED_SIZE_BITS 16
#define STORED_OVERHEAD_BITS 40u
#define FIXED_EIGHT_END 144
#define FIXED_NINE_END 256
#define FIXED_SEVEN_END 280
#define FIXED_DISTANCE_BITS 5
#define FIXED_SEVEN_BITS 7
#define FIXED_EIGHT_BITS 8
#define FIXED_NINE_BITS 9

static const uint8_t GZIP_HEADER[] = {0x1F, 0x8B, 8, 0, 0, 0, 0, 0, 2, 3};

/* ---- bit writer ---- */

/** The output stream and the bits that do not yet fill a byte. */
typedef struct {
    uint8_t *data;
    size_t size;
    size_t cap;
    uint64_t acc;
    unsigned nbits;
    bool oom;
} BitWriter;

/** Appends one byte, and remembers a failed allocation. */
static void bw_byte(BitWriter *w, uint8_t b)
{
    if (w->oom) {
        return;
    }
    if (w->size == w->cap) {
        size_t ncap = w->cap ? w->cap * 2u : WRITER_FIRST_BYTES;
        uint8_t *p = (uint8_t *)realloc(w->data, ncap);
        if (!p) {
            w->oom = true;
            return;
        }
        w->data = p;
        w->cap = ncap;
    }
    w->data[w->size++] = b;
}

/** Appends the low bits of a value, low bit first. */
static void bw_bits(BitWriter *w, uint32_t value, unsigned count)
{
    w->acc |= (uint64_t)value << w->nbits;
    w->nbits += count;
    while (w->nbits >= BYTE_BITS) {
        bw_byte(w, (uint8_t)w->acc);
        w->acc >>= BYTE_BITS;
        w->nbits -= BYTE_BITS;
    }
}

/** Fills the last byte with zero bits. */
static void bw_align(BitWriter *w)
{
    if (w->nbits > 0) {
        bw_bits(w, 0, BYTE_BITS - w->nbits);
    }
}

/* ---- tables ---- */

static const uint16_t k_len_base[LENGTH_CODES] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                        31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const uint8_t k_len_extra[LENGTH_CODES] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                        2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const uint16_t k_dist_base[30] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
                                         193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const uint8_t k_dist_extra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6,
                                         6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
static const uint8_t k_cl_order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

static uint8_t len_code_of[MAX_MATCH + 1u];

/** Fills the table from a match length to its length code. */
static void init_tables(void)
{
    for (int c = 0; c < LENGTH_CODES; ++c) {
        for (unsigned l = k_len_base[c]; l < (unsigned)k_len_base[c] + (1u << k_len_extra[c]) && l <= MAX_MATCH; ++l) {
            len_code_of[l] = (uint8_t)c;
        }
    }
    len_code_of[MAX_MATCH] = LENGTH_CODES - 1;
}

/** Returns the distance code of a match distance. */
static int dist_code_of(unsigned dist)
{
    if (dist <= DIRECT_DISTANCES) {
        return (int)dist - 1;
    }
    unsigned d = dist - 1;
    int n = 2; /* d is 4 or more, so its top bit is bit 2 or above. */
    while ((d >> ((unsigned)n + 1u)) != 0) {
        n++;
    }
    return 2 * n + (int)((d >> ((unsigned)n - 1u)) & 1u);
}

/* ---- Huffman code lengths ---- */

/** The nodes of a Huffman tree being built. */
typedef struct {
    uint32_t weight[2 * CODE_SLOTS];
    int parent[2 * CODE_SLOTS];
    int active[CODE_SLOTS];
} HuffTree;

/** Makes a leaf of every used symbol and returns how many there are. */
static unsigned collect_used(HuffTree *t, const uint32_t *freq, int n)
{
    unsigned count = 0;
    for (int i = 0; i < n; ++i) {
        t->parent[i] = -1;
        if (freq[i]) {
            t->weight[i] = freq[i];
            t->active[count++] = i;
        }
    }
    return count;
}

/** Finds the places of the lightest and the second lightest active node. */
static void pick_two(const HuffTree *t, unsigned count, int *first, int *second)
{
    int a = 0;
    int b = 1;
    if (t->weight[t->active[b]] < t->weight[t->active[a]]) {
        a = 1;
        b = 0;
    }
    for (unsigned k = 2; k < count; ++k) {
        int i = (int)k;
        if (t->weight[t->active[i]] < t->weight[t->active[a]]) {
            b = a;
            a = i;
        } else if (t->weight[t->active[i]] < t->weight[t->active[b]]) {
            b = i;
        }
    }
    *first = a;
    *second = b;
}

/** Joins the two lightest nodes until one is left and returns the number past the root. */
static unsigned merge_all(HuffTree *t, unsigned count, unsigned next)
{
    while (count > 1) {
        int a = 0;
        int b = 0;
        pick_two(t, count, &a, &b);
        t->weight[next] = t->weight[t->active[a]] + t->weight[t->active[b]];
        t->parent[next] = -1;
        t->parent[t->active[a]] = (int)next;
        t->parent[t->active[b]] = (int)next;
        int hi = a > b ? a : b;
        int lo = a > b ? b : a;
        t->active[lo] = (int)next;
        t->active[hi] = t->active[count - 1];
        count--;
        next++;
    }
    return next;
}

/** Writes the depth of every leaf and returns the greatest one. */
static unsigned leaf_depths(const HuffTree *t, const uint32_t *freq, int n, unsigned next, uint8_t *len)
{
    unsigned depth[2 * CODE_SLOTS];
    depth[next - 1u] = 0;
    unsigned maxd = 0;
    for (unsigned i = next - 1u; i-- > 0u;) {
        if (i < (unsigned)n && !freq[i]) {
            continue;
        }
        int up = t->parent[i];
        if (up < 0) {
            continue; /* Only the root has no parent, and the walk starts below it. */
        }
        depth[i] = depth[up] + 1u;
        if (i < (unsigned)n) {
            len[i] = (uint8_t)(depth[i] > MAX_DEPTH_STORED ? MAX_DEPTH_STORED : depth[i]);
            maxd = depth[i] > maxd ? depth[i] : maxd;
        }
    }
    return maxd;
}

/** Plain Huffman lengths for the used symbols, with a depth that may exceed the limit. */
static int huffman_depths(const uint32_t *freq, int n, uint8_t *len)
{
    HuffTree t;
    memset(len, 0, (size_t)n);
    unsigned count = collect_used(&t, freq, n);
    if (count == 0) {
        return 0;
    }
    if (count == 1) {
        len[t.active[0]] = 1;
        return 1;
    }
    unsigned next = merge_all(&t, count, (unsigned)n);
    return (int)leaf_depths(&t, freq, n, next, len);
}

/** Code lengths no longer than limit. Too deep a tree halves the weights and builds again. */
static void limited_lengths(const uint32_t *freq, int n, int limit, uint8_t *len)
{
    uint32_t f[CODE_SLOTS];
    memcpy(f, freq, (size_t)n * sizeof f[0]);
    while (huffman_depths(f, n, len) > limit) {
        for (int i = 0; i < n; ++i) {
            if (f[i]) {
                f[i] = (f[i] + 1u) >> 1;
            }
        }
    }
}

/** At least two used symbols, so every tree is a complete code. */
static void ensure_two(uint32_t *freq, int n)
{
    unsigned used = 0;
    for (int i = 0; i < n; ++i) {
        if (freq[i]) {
            used++;
        }
    }
    for (int i = 0; i < n && used < 2; ++i) {
        if (!freq[i]) {
            freq[i] = 1;
            used++;
        }
    }
}

/** Returns the low bits of a value in reverse order. */
static uint32_t reverse_bits(uint32_t v, int bits)
{
    uint32_t r = 0;
    for (int i = 0; i < bits; ++i) {
        r = (r << 1) | (v & 1u);
        v >>= 1;
    }
    return r;
}

/** Canonical codes, already bit reversed for the LSB first writer. */
static void assign_codes(const uint8_t *len, int n, uint16_t *code)
{
    uint32_t count[MAX_BITS + 1] = {0};
    uint32_t next[MAX_BITS + 2] = {0};
    for (int i = 0; i < n; ++i) {
        count[len[i]]++;
    }
    count[0] = 0;
    uint32_t c = 0;
    for (int b = 1; b <= MAX_BITS; ++b) {
        c = (c + count[b - 1]) << 1;
        next[b] = c;
    }
    for (int i = 0; i < n; ++i) {
        if (len[i]) {
            code[i] = (uint16_t)reverse_bits(next[len[i]]++, len[i]);
        } else {
            code[i] = 0;
        }
    }
}

/* ---- blocks ---- */

/** A literal or a back reference. */
typedef struct {
    uint16_t value; /* the literal, or the match length */
    uint16_t dist;  /* 0 for a literal */
} Token;

/** One symbol of the code length alphabet with its extra bits. */
typedef struct {
    uint16_t sym;
    uint8_t extra_bits;
    uint8_t extra;
} ClToken;

/** Codes a run of zero lengths. */
static size_t zero_run_tokens(size_t run, ClToken *out)
{
    size_t n = 0;
    while (run >= REPEAT_LONG_MIN) {
        size_t r = run > REPEAT_LONG_MAX ? REPEAT_LONG_MAX : run;
        out[n++] = (ClToken){REPEAT_ZERO_LONG, REPEAT_ZERO_LONG_BITS, (uint8_t)(r - REPEAT_LONG_MIN)};
        run -= r;
    }
    if (run >= REPEAT_MIN) {
        out[n++] = (ClToken){REPEAT_ZERO, REPEAT_ZERO_BITS, (uint8_t)(run - REPEAT_MIN)};
        run = 0;
    }
    while (run-- > 0) {
        out[n++] = (ClToken){0, 0, 0};
    }
    return n;
}

/** Codes a run of one length above zero. */
static size_t value_run_tokens(uint16_t v, size_t run, ClToken *out)
{
    size_t n = 0;
    out[n++] = (ClToken){v, 0, 0};
    run--;
    while (run >= REPEAT_MIN) {
        size_t r = run > REPEAT_PREVIOUS_MAX ? REPEAT_PREVIOUS_MAX : run;
        out[n++] = (ClToken){REPEAT_PREVIOUS, REPEAT_PREVIOUS_BITS, (uint8_t)(r - REPEAT_MIN)};
        run -= r;
    }
    while (run-- > 0) {
        out[n++] = (ClToken){v, 0, 0};
    }
    return n;
}

/** Run length codes the code lengths of both tables. */
static size_t code_length_tokens(const uint8_t *lens, size_t total, ClToken *out)
{
    size_t n = 0;
    size_t i = 0;
    while (i < total) {
        int v = lens[i];
        size_t run = 1;
        while (i + run < total && lens[i + run] == v) {
            run++;
        }
        i += run;
        n += v == 0 ? zero_run_tokens(run, out + n) : value_run_tokens((uint16_t)v, run, out + n);
    }
    return n;
}

/** Writes the tokens as stored blocks, which hold the bytes as they are. */
static void put_stored(BitWriter *w, const uint8_t *raw, size_t rawlen, bool final)
{
    size_t pos = 0;
    do {
        size_t n = rawlen - pos;
        if (n > STORED_MAX) {
            n = STORED_MAX;
        }
        bool last = final && pos + n == rawlen;
        bw_bits(w, last ? 1u : 0u, 1);
        bw_bits(w, 0, 2);
        bw_align(w);
        bw_bits(w, (uint32_t)n, STORED_SIZE_BITS);
        bw_bits(w, (uint32_t)(~n & WORD_MASK), STORED_SIZE_BITS);
        for (size_t i = 0; i < n; ++i) {
            bw_byte(w, raw[pos + i]);
        }
        pos += n;
    } while (pos < rawlen);
}

/** The codes and lengths of the literal and distance tables of a block. */
typedef struct {
    const uint16_t *lcode;
    const uint8_t *llen;
    const uint16_t *dcode;
    const uint8_t *dlen;
} Codes;

/** Writes one back reference with its extra bits. */
static void put_match(BitWriter *w, const Token *tok, const Codes *codes)
{
    int lc = len_code_of[tok->value];
    bw_bits(w, codes->lcode[FIRST_LENGTH_SYMBOL + lc], codes->llen[FIRST_LENGTH_SYMBOL + lc]);
    if (k_len_extra[lc]) {
        bw_bits(w, (uint32_t)(tok->value - k_len_base[lc]), k_len_extra[lc]);
    }
    int dc = dist_code_of(tok->dist);
    bw_bits(w, codes->dcode[dc], codes->dlen[dc]);
    if (k_dist_extra[dc]) {
        bw_bits(w, (uint32_t)(tok->dist - k_dist_base[dc]), k_dist_extra[dc]);
    }
}

/** Writes the tokens of a block and its end mark. */
static void put_tokens(BitWriter *w, const Token *tok, size_t ntok, const Codes *codes)
{
    for (size_t i = 0; i < ntok; ++i) {
        if (tok[i].dist == 0) {
            bw_bits(w, codes->lcode[tok[i].value], codes->llen[tok[i].value]);
        } else {
            put_match(w, &tok[i], codes);
        }
    }
    bw_bits(w, codes->lcode[END_OF_BLOCK], codes->llen[END_OF_BLOCK]);
}

/** The tokens of one block and the bytes they cover. */
typedef struct {
    const Token *tok;
    size_t ntok;
    const uint8_t *raw;
    size_t rawlen;
    bool final;
} Block;

/** Counts how often each symbol occurs and returns the extra bits of the matches. */
static uint64_t count_symbols(const Block *b, uint32_t *lfreq, uint32_t *dfreq)
{
    uint64_t extra_bits = 0;
    for (size_t i = 0; i < b->ntok; ++i) {
        if (b->tok[i].dist == 0) {
            lfreq[b->tok[i].value]++;
        } else {
            int lc = len_code_of[b->tok[i].value];
            int dc = dist_code_of(b->tok[i].dist);
            lfreq[FIRST_LENGTH_SYMBOL + lc]++;
            dfreq[dc]++;
            extra_bits += (uint64_t)k_len_extra[lc] + k_dist_extra[dc];
        }
    }
    lfreq[END_OF_BLOCK] = 1;
    return extra_bits;
}

/** Returns the code length of a literal symbol in the fixed table. */
static uint8_t fixed_length(int symbol)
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

/** Returns the bits a block costs with the fixed tables. */
static uint64_t fixed_cost(const uint32_t *lfreq, const uint32_t *dfreq, const uint8_t *fixed_l)
{
    uint64_t bits = BLOCK_HEADER_BITS;
    for (int i = 0; i < LITERAL_SYMBOLS; ++i) {
        bits += (uint64_t)lfreq[i] * fixed_l[i];
    }
    for (int i = 0; i < DIST_SYMBOLS; ++i) {
        bits += (uint64_t)dfreq[i] * (uint64_t)FIXED_DISTANCE_BITS;
    }
    return bits;
}

/** The tables of a dynamic block and the coded form of their lengths. */
typedef struct {
    uint8_t dyn_l[LITERAL_SLOTS];
    uint8_t dyn_d[DIST_SLOTS];
    ClToken cl[CODE_SLOTS];
    size_t ncl;
    uint8_t cllen[CL_SYMBOLS];
    unsigned hlit;
    unsigned hdist;
    unsigned hclen;
} Dynamic;

/** Returns how many lengths are left once the unused ones at the end are dropped. */
static unsigned trimmed(const uint8_t *len, unsigned count, unsigned least)
{
    while (count > least && len[count - 1] == 0) {
        count--;
    }
    return count;
}

/** Builds the tables of a dynamic block from the counts, which it may raise. */
static void build_dynamic(Dynamic *d, uint32_t *lfreq, uint32_t *dfreq)
{
    ensure_two(lfreq, LITERAL_SYMBOLS);
    ensure_two(dfreq, DIST_SYMBOLS);
    limited_lengths(lfreq, LITERAL_SYMBOLS, MAX_BITS, d->dyn_l);
    limited_lengths(dfreq, DIST_SYMBOLS, MAX_BITS, d->dyn_d);
    d->hlit = trimmed(d->dyn_l, LITERAL_SYMBOLS, FIRST_LENGTH_SYMBOL);
    d->hdist = trimmed(d->dyn_d, DIST_SYMBOLS, 1);
    uint8_t joined[CODE_SLOTS];
    memcpy(joined, d->dyn_l, d->hlit);
    memcpy(joined + d->hlit, d->dyn_d, d->hdist);
    d->ncl = code_length_tokens(joined, d->hlit + d->hdist, d->cl);
    uint32_t clfreq[CL_SYMBOLS] = {0};
    for (size_t i = 0; i < d->ncl; ++i) {
        clfreq[d->cl[i].sym]++;
    }
    ensure_two(clfreq, CL_SYMBOLS);
    limited_lengths(clfreq, CL_SYMBOLS, MAX_CL_BITS, d->cllen);
    d->hclen = CL_SYMBOLS;
    while (d->hclen > HCLEN_MIN && d->cllen[k_cl_order[d->hclen - 1]] == 0) {
        d->hclen--;
    }
}

/** Returns the bits a dynamic block costs, from the counts before any was raised. */
static uint64_t dynamic_cost(const Dynamic *d, const uint32_t *lfreq, const uint32_t *dfreq)
{
    uint64_t bits = BLOCK_HEADER_BITS + HLIT_BITS + HDIST_BITS + HCLEN_BITS;
    bits += (uint64_t)ORDER_LENGTH_BITS * d->hclen;
    for (size_t i = 0; i < d->ncl; ++i) {
        bits += (uint64_t)d->cllen[d->cl[i].sym] + d->cl[i].extra_bits;
    }
    for (int i = 0; i < LITERAL_SYMBOLS; ++i) {
        bits += (uint64_t)lfreq[i] * d->dyn_l[i];
    }
    for (int i = 0; i < DIST_SYMBOLS; ++i) {
        bits += (uint64_t)dfreq[i] * d->dyn_d[i];
    }
    return bits;
}

/** Writes a block with the fixed tables. */
static void put_fixed(BitWriter *w, const Block *b, const uint8_t *fixed_l, const uint8_t *fixed_d)
{
    uint16_t lcode[LITERAL_SLOTS];
    uint16_t dcode[DIST_SLOTS];
    assign_codes(fixed_l, LITERAL_SLOTS, lcode);
    assign_codes(fixed_d, DIST_SYMBOLS, dcode);
    bw_bits(w, BLOCK_FIXED, 2);
    Codes codes = {lcode, fixed_l, dcode, fixed_d};
    put_tokens(w, b->tok, b->ntok, &codes);
}

/** Writes a block with its own tables. */
static void put_dynamic(BitWriter *w, const Block *b, const Dynamic *d)
{
    uint16_t lcode[LITERAL_SLOTS];
    uint16_t dcode[DIST_SLOTS];
    uint16_t clcode[CL_SYMBOLS];
    assign_codes(d->dyn_l, LITERAL_SYMBOLS, lcode);
    assign_codes(d->dyn_d, DIST_SYMBOLS, dcode);
    assign_codes(d->cllen, CL_SYMBOLS, clcode);
    bw_bits(w, BLOCK_DYNAMIC, 2);
    bw_bits(w, (uint32_t)(d->hlit - FIRST_LENGTH_SYMBOL), HLIT_BITS);
    bw_bits(w, (uint32_t)(d->hdist - 1), HDIST_BITS);
    bw_bits(w, (uint32_t)(d->hclen - HCLEN_MIN), HCLEN_BITS);
    for (unsigned i = 0; i < d->hclen; ++i) {
        bw_bits(w, d->cllen[k_cl_order[i]], ORDER_LENGTH_BITS);
    }
    for (size_t i = 0; i < d->ncl; ++i) {
        bw_bits(w, clcode[d->cl[i].sym], d->cllen[d->cl[i].sym]);
        if (d->cl[i].extra_bits) {
            bw_bits(w, d->cl[i].extra, d->cl[i].extra_bits);
        }
    }
    Codes codes = {lcode, d->dyn_l, dcode, d->dyn_d};
    put_tokens(w, b->tok, b->ntok, &codes);
}

/** Writes the cheapest of a stored, fixed or dynamic block for the tokens that cover raw. */
static void write_block(BitWriter *w, const Block *b)
{
    uint32_t lfreq[LITERAL_SLOTS] = {0};
    uint32_t dfreq[DIST_SLOTS] = {0};
    uint64_t extra_bits = count_symbols(b, lfreq, dfreq);

    uint8_t fixed_l[LITERAL_SLOTS];
    uint8_t fixed_d[DIST_SYMBOLS];
    for (int i = 0; i < LITERAL_SLOTS; ++i) {
        fixed_l[i] = fixed_length(i);
    }
    memset(fixed_d, FIXED_DISTANCE_BITS, sizeof fixed_d);
    uint64_t fixed_bits = fixed_cost(lfreq, dfreq, fixed_l) + extra_bits;

    /* Building the tables raises unused counts, and only the real ones cost bits. */
    uint32_t real_l[LITERAL_SLOTS];
    uint32_t real_d[DIST_SLOTS];
    memcpy(real_l, lfreq, sizeof real_l);
    memcpy(real_d, dfreq, sizeof real_d);
    Dynamic d = {0};
    build_dynamic(&d, lfreq, dfreq);
    uint64_t dyn_bits = dynamic_cost(&d, real_l, real_d) + extra_bits;

    uint64_t stored_blocks = (b->rawlen + STORED_MAX - 1u) / STORED_MAX + (b->rawlen == 0);
    uint64_t stored_bits = (uint64_t)b->rawlen * BYTE_BITS + STORED_OVERHEAD_BITS * stored_blocks;
    if (stored_bits <= fixed_bits && stored_bits <= dyn_bits) {
        put_stored(w, b->raw, b->rawlen, b->final);
        return;
    }
    bw_bits(w, b->final ? 1u : 0u, 1);
    if (fixed_bits <= dyn_bits) {
        put_fixed(w, b, fixed_l, fixed_d);
        return;
    }
    put_dynamic(w, b, &d);
}

/* ---- match finder ---- */

/** The hash chains over the input. */
typedef struct {
    const uint8_t *d;
    size_t n;
    uint32_t *head;
    uint32_t *prev;
    size_t ins; /* the next position the hash chains do not hold yet */
} Matcher;

/** Hashes the three bytes a match starts with. */
static uint32_t hash3(const uint8_t *p)
{
    uint32_t v = (uint32_t)p[0] | ((uint32_t)p[1] << BYTE_BITS) | ((uint32_t)p[2] << (2u * BYTE_BITS));
    return (v * HASH_MULTIPLIER) >> (WORD_BITS - (unsigned)HASH_BITS);
}

/** Adds a position to its hash chain. */
static void mf_insert(Matcher *m, size_t p)
{
    if (p + MIN_MATCH <= m->n) {
        uint32_t h = hash3(m->d + p);
        m->prev[p & WMASK] = m->head[h];
        m->head[h] = (uint32_t)p + 1u;
    }
    m->ins = p + 1;
}

/** The longest match found so far. */
typedef struct {
    size_t len;
    size_t dist;
} Match;

/** Keeps a candidate that beats the best match, and answers true when none can be longer. */
static bool take_candidate(const uint8_t *d, size_t c, size_t p, size_t maxl, Match *best)
{
    bool promising = d[c + best->len] == d[p + best->len] && d[c] == d[p] && d[c + 1] == d[p + 1];
    if (!promising) {
        return false;
    }
    size_t l = 2;
    while (l < maxl && d[c + l] == d[p + l]) {
        l++;
    }
    if (l <= best->len) {
        return false;
    }
    best->len = l;
    best->dist = p - c;
    return l >= maxl;
}

/** Walks the hash chain of p from the newest position to the oldest one in the window. */
static void walk_chain(const Matcher *m, size_t p, unsigned chain, Match *best)
{
    size_t maxl = m->n - p < MAX_MATCH ? m->n - p : MAX_MATCH;
    uint32_t cand = m->head[hash3(m->d + p)];
    while (cand && chain--) {
        size_t c = cand - 1u;
        if (p - c > WSIZE || take_candidate(m->d, c, p, maxl, best)) {
            break;
        }
        uint32_t nx = m->prev[c & WMASK];
        if (nx == 0 || (size_t)nx - 1u >= c) {
            break;
        }
        cand = nx;
    }
}

/** Longest match for p among earlier bytes, then p joins the chains. */
static void mf_find(Matcher *m, size_t p, unsigned prev_len, size_t *out_len, size_t *out_dist)
{
    *out_len = 0;
    *out_dist = 0;
    if (p + MIN_MATCH > m->n) {
        mf_insert(m, p);
        return;
    }
    Match best = {MIN_MATCH - 1, 0};
    walk_chain(m, p, prev_len >= GOOD_MATCH ? MAX_CHAIN >> 2 : MAX_CHAIN, &best);
    bool too_far = best.len == MIN_MATCH && best.dist > TOO_FAR;
    if (best.len >= MIN_MATCH && !too_far) {
        *out_len = best.len;
        *out_dist = best.dist;
    }
    mf_insert(m, p);
}

/** The block being filled and the input it covers. */
typedef struct {
    Token *tok;
    size_t ntok;
    BitWriter *w;
    const uint8_t *d;
    size_t block_start;
    size_t cover;
} Encoder;

/** Writes the collected tokens as one block and starts the next. */
static void flush_block(Encoder *e, bool final)
{
    Block b = {e->tok, e->ntok, e->d + e->block_start, e->cover - e->block_start, final};
    write_block(e->w, &b);
    e->ntok = 0;
    e->block_start = e->cover;
}

/** Adds a token and writes the block when it is full. */
static void emit(Encoder *e, uint16_t value, uint16_t dist)
{
    e->tok[e->ntok].value = value;
    e->tok[e->ntok].dist = dist;
    e->ntok++;
    e->cover += dist ? value : 1u;
    if (e->ntok == MAX_TOKENS) {
        flush_block(e, false);
    }
}

/** Turns the input into tokens, taking a longer match at the next byte when there is one. */
static void compress_all(Matcher *m, Encoder *e, const uint8_t *data, size_t n)
{
    size_t p = 0;
    bool have = false;
    size_t len = 0;
    size_t dist = 0;
    while (p < n) {
        if (!have) {
            mf_find(m, p, 0, &len, &dist);
            have = true;
        }
        if (len >= MIN_MATCH && len < MAX_MATCH && p + 1 < n) {
            size_t len2;
            size_t dist2;
            mf_find(m, p + 1, (unsigned)len, &len2, &dist2);
            if (len2 > len) {
                emit(e, data[p], 0);
                p++;
                len = len2;
                dist = dist2;
                continue;
            }
        }
        if (len >= MIN_MATCH) {
            emit(e, (uint16_t)len, (uint16_t)dist);
            size_t q = p + len;
            while (m->ins < q) {
                mf_insert(m, m->ins);
            }
            p = q;
        } else {
            emit(e, data[p], 0);
            p++;
        }
        have = false;
    }
}

/** Appends the deflate stream of the input to the writer. */
static bool deflate_raw(const uint8_t *data, size_t n, BitWriter *w)
{
    Matcher m = {data, n, NULL, NULL, 0};
    Encoder e = {NULL, 0, w, data, 0, 0};
    m.head = (uint32_t *)calloc((size_t)1 << HASH_BITS, sizeof(uint32_t));
    m.prev = (uint32_t *)calloc(WSIZE, sizeof(uint32_t));
    e.tok = (Token *)malloc(MAX_TOKENS * sizeof(Token));
    if (!m.head || !m.prev || !e.tok) {
        free(m.head);
        free(m.prev);
        free(e.tok);
        return false;
    }
    init_tables();

    compress_all(&m, &e, data, n);
    flush_block(&e, true);
    bw_align(w);
    free(m.head);
    free(m.prev);
    free(e.tok);
    return !w->oom;
}

/** Appends a little endian 32 bit number. */
static void put_le32(BitWriter *w, uint32_t value)
{
    for (uint32_t i = 0; i < WORD_BYTES; ++i) {
        bw_byte(w, (uint8_t)(value >> (BYTE_BITS * i)));
    }
}

ShimmyPayloadStatus shimmy_payload_compress(const uint8_t *data, size_t len, uint8_t **out, size_t *out_len)
{
    bool no_data = !data && len;
    bool no_result = !out || !out_len;
    if (no_data || no_result || len > MAX_PAYLOAD_BYTES) {
        return SHIMMY_PAYLOAD_ERR_ARG;
    }
    *out = NULL;
    *out_len = 0;
    BitWriter w = {NULL, 0, 0, 0, 0, false};
    for (size_t i = 0; i < sizeof GZIP_HEADER; ++i) {
        bw_byte(&w, GZIP_HEADER[i]);
    }
    if (!deflate_raw(data, len, &w)) {
        free(w.data);
        return SHIMMY_PAYLOAD_ERR_NOMEM;
    }
    put_le32(&w, shimmy_crc32(0, data, len));
    put_le32(&w, (uint32_t)len);
    if (w.oom) {
        free(w.data);
        return SHIMMY_PAYLOAD_ERR_NOMEM;
    }
    *out = w.data;
    *out_len = w.size;
    return SHIMMY_PAYLOAD_OK;
}
