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

/* ---- bit writer ---- */

typedef struct {
    uint8_t *data;
    size_t size;
    size_t cap;
    uint64_t acc;
    unsigned nbits;
    bool oom;
} BitWriter;

static void bw_byte(BitWriter *w, uint8_t b)
{
    if (w->oom) {
        return;
    }
    if (w->size == w->cap) {
        size_t ncap = w->cap ? w->cap * 2u : 65536u;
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

static void bw_bits(BitWriter *w, uint32_t value, unsigned count)
{
    w->acc |= (uint64_t)value << w->nbits;
    w->nbits += count;
    while (w->nbits >= 8) {
        bw_byte(w, (uint8_t)w->acc);
        w->acc >>= 8;
        w->nbits -= 8u;
    }
}

static void bw_align(BitWriter *w)
{
    if (w->nbits > 0) {
        bw_bits(w, 0, 8u - w->nbits);
    }
}

/* ---- tables ---- */

static const uint16_t k_len_base[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                        31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const uint8_t k_len_extra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                        2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const uint16_t k_dist_base[30] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
                                         193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const uint8_t k_dist_extra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6,
                                         6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
static const uint8_t k_cl_order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

static uint8_t len_code_of[MAX_MATCH + 1u];

static void init_tables(void)
{
    for (int c = 0; c < 29; ++c) {
        for (unsigned l = k_len_base[c]; l < (unsigned)k_len_base[c] + (1u << k_len_extra[c]) && l <= MAX_MATCH; ++l) {
            len_code_of[l] = (uint8_t)c;
        }
    }
    len_code_of[MAX_MATCH] = 28;
}

static int dist_code_of(unsigned dist)
{
    if (dist <= 4) {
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

/* Plain Huffman lengths for the used symbols, with a depth that may exceed the limit. */
static int huffman_depths(const uint32_t *freq, int n, uint8_t *len)
{
    uint32_t weight[2 * 320];
    int parent[2 * 320];
    int active[320];
    unsigned count = 0;
    memset(len, 0, (size_t)n);
    for (int i = 0; i < n; ++i) {
        parent[i] = -1;
        if (freq[i]) {
            weight[i] = freq[i];
            active[count++] = i;
        }
    }
    if (count == 0) {
        return 0;
    }
    if (count == 1) {
        len[active[0]] = 1;
        return 1;
    }
    unsigned next = (unsigned)n;
    while (count > 1) {
        int a = 0;
        int b = 1;
        if (weight[active[b]] < weight[active[a]]) {
            a = 1;
            b = 0;
        }
        for (unsigned k = 2; k < count; ++k) {
            int i = (int)k;
            if (weight[active[i]] < weight[active[a]]) {
                b = a;
                a = i;
            } else if (weight[active[i]] < weight[active[b]]) {
                b = i;
            }
        }
        weight[next] = weight[active[a]] + weight[active[b]];
        parent[next] = -1;
        parent[active[a]] = (int)next;
        parent[active[b]] = (int)next;
        int hi = a > b ? a : b;
        int lo = a > b ? b : a;
        active[lo] = (int)next;
        active[hi] = active[count - 1];
        count--;
        next++;
    }
    unsigned depth[2 * 320];
    depth[next - 1u] = 0;
    unsigned maxd = 0;
    for (unsigned i = next - 1u; i-- > 0u;) {
        if (i < (unsigned)n && !freq[i]) {
            continue;
        }
        depth[i] = depth[parent[i]] + 1u;
        if (i < (unsigned)n) {
            len[i] = (uint8_t)(depth[i] > 255 ? 255 : depth[i]);
            if (depth[i] > maxd) {
                maxd = depth[i];
            }
        }
    }
    return (int)maxd;
}

/* Code lengths no longer than limit. Too deep a tree halves the weights and builds again. */
static void limited_lengths(const uint32_t *freq, int n, int limit, uint8_t *len)
{
    uint32_t f[320];
    memcpy(f, freq, (size_t)n * sizeof f[0]);
    while (huffman_depths(f, n, len) > limit) {
        for (int i = 0; i < n; ++i) {
            if (f[i]) {
                f[i] = (f[i] + 1u) >> 1;
            }
        }
    }
}

/* At least two used symbols, so every tree is a complete code. */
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

static uint32_t reverse_bits(uint32_t v, int bits)
{
    uint32_t r = 0;
    for (int i = 0; i < bits; ++i) {
        r = (r << 1) | (v & 1u);
        v >>= 1;
    }
    return r;
}

/* Canonical codes, already bit reversed for the LSB first writer. */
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

typedef struct {
    uint16_t value; /* the literal, or the match length */
    uint16_t dist;  /* 0 for a literal */
} Token;

typedef struct {
    uint16_t sym;
    uint8_t extra_bits;
    uint8_t extra;
} ClToken;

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
        if (v == 0) {
            while (run >= 11) {
                size_t r = run > 138 ? 138 : run;
                out[n++] = (ClToken){18, 7, (uint8_t)(r - 11)};
                run -= r;
            }
            if (run >= 3) {
                out[n++] = (ClToken){17, 3, (uint8_t)(run - 3)};
                run = 0;
            }
            while (run-- > 0) {
                out[n++] = (ClToken){0, 0, 0};
            }
        } else {
            out[n++] = (ClToken){(uint16_t)v, 0, 0};
            run--;
            while (run >= 3) {
                size_t r = run > 6 ? 6 : run;
                out[n++] = (ClToken){16, 2, (uint8_t)(r - 3)};
                run -= r;
            }
            while (run-- > 0) {
                out[n++] = (ClToken){(uint16_t)v, 0, 0};
            }
        }
    }
    return n;
}

static void put_stored(BitWriter *w, const uint8_t *raw, size_t rawlen, bool final)
{
    size_t pos = 0;
    do {
        size_t n = rawlen - pos;
        if (n > 65535u) {
            n = 65535u;
        }
        bool last = final && pos + n == rawlen;
        bw_bits(w, last ? 1u : 0u, 1);
        bw_bits(w, 0, 2);
        bw_align(w);
        bw_bits(w, (uint32_t)n, 16);
        bw_bits(w, (uint32_t)(~n & 0xFFFFu), 16);
        for (size_t i = 0; i < n; ++i) {
            bw_byte(w, raw[pos + i]);
        }
        pos += n;
    } while (pos < rawlen);
}

static void put_tokens(BitWriter *w, const Token *tok, size_t ntok, const uint16_t *lcode, const uint8_t *llen,
                       const uint16_t *dcode, const uint8_t *dlen)
{
    for (size_t i = 0; i < ntok; ++i) {
        if (tok[i].dist == 0) {
            bw_bits(w, lcode[tok[i].value], llen[tok[i].value]);
        } else {
            int lc = len_code_of[tok[i].value];
            bw_bits(w, lcode[257 + lc], llen[257 + lc]);
            if (k_len_extra[lc]) {
                bw_bits(w, (uint32_t)(tok[i].value - k_len_base[lc]), k_len_extra[lc]);
            }
            int dc = dist_code_of(tok[i].dist);
            bw_bits(w, dcode[dc], dlen[dc]);
            if (k_dist_extra[dc]) {
                bw_bits(w, (uint32_t)(tok[i].dist - k_dist_base[dc]), k_dist_extra[dc]);
            }
        }
    }
    bw_bits(w, lcode[256], llen[256]);
}

/* Writes the cheapest of a stored, fixed or dynamic block for the tokens that cover raw. */
static void write_block(BitWriter *w, const Token *tok, size_t ntok, const uint8_t *raw, size_t rawlen, bool final)
{
    uint32_t lfreq[288] = {0};
    uint32_t dfreq[32] = {0};
    uint64_t extra_bits = 0;
    for (size_t i = 0; i < ntok; ++i) {
        if (tok[i].dist == 0) {
            lfreq[tok[i].value]++;
        } else {
            int lc = len_code_of[tok[i].value];
            int dc = dist_code_of(tok[i].dist);
            lfreq[257 + lc]++;
            dfreq[dc]++;
            extra_bits += (uint64_t)k_len_extra[lc] + k_dist_extra[dc];
        }
    }
    lfreq[256] = 1;

    uint8_t fixed_l[288];
    uint8_t fixed_d[30];
    for (int i = 0; i < 288; ++i) {
        fixed_l[i] = (uint8_t)(i < 144 ? 8 : (i < 256 ? 9 : (i < 280 ? 7 : 8)));
    }
    memset(fixed_d, 5, sizeof fixed_d);

    uint64_t fixed_bits = 3 + extra_bits;
    for (int i = 0; i < 286; ++i) {
        fixed_bits += (uint64_t)lfreq[i] * fixed_l[i];
    }
    for (int i = 0; i < 30; ++i) {
        fixed_bits += (uint64_t)dfreq[i] * 5u;
    }

    ensure_two(lfreq, 286);
    ensure_two(dfreq, 30);
    uint8_t dyn_l[288] = {0};
    uint8_t dyn_d[32] = {0};
    limited_lengths(lfreq, 286, MAX_BITS, dyn_l);
    limited_lengths(dfreq, 30, MAX_BITS, dyn_d);
    unsigned hlit = 286;
    while (hlit > 257 && dyn_l[hlit - 1] == 0) {
        hlit--;
    }
    unsigned hdist = 30;
    while (hdist > 1 && dyn_d[hdist - 1] == 0) {
        hdist--;
    }
    uint8_t joined[320];
    memcpy(joined, dyn_l, hlit);
    memcpy(joined + hlit, dyn_d, hdist);
    ClToken cl[320];
    size_t ncl = code_length_tokens(joined, hlit + hdist, cl);
    uint32_t clfreq[19] = {0};
    for (size_t i = 0; i < ncl; ++i) {
        clfreq[cl[i].sym]++;
    }
    ensure_two(clfreq, 19);
    uint8_t cllen[19];
    limited_lengths(clfreq, 19, MAX_CL_BITS, cllen);
    unsigned hclen = 19;
    while (hclen > 4 && cllen[k_cl_order[hclen - 1]] == 0) {
        hclen--;
    }

    /* Real counts after the bumps above: only used symbols cost bits. */
    uint64_t dyn_bits = 3 + 5 + 5 + 4 + 3u * (uint64_t)hclen + extra_bits;
    for (size_t i = 0; i < ncl; ++i) {
        dyn_bits += (uint64_t)cllen[cl[i].sym] + cl[i].extra_bits;
    }
    {
        uint32_t realf[288] = {0};
        for (size_t i = 0; i < ntok; ++i) {
            if (tok[i].dist == 0) {
                realf[tok[i].value]++;
            } else {
                realf[257 + len_code_of[tok[i].value]]++;
            }
        }
        realf[256] = 1;
        for (int i = 0; i < 286; ++i) {
            dyn_bits += (uint64_t)realf[i] * dyn_l[i];
        }
        for (size_t i = 0; i < ntok; ++i) {
            if (tok[i].dist) {
                dyn_bits += dyn_d[dist_code_of(tok[i].dist)];
            }
        }
    }

    uint64_t stored_bits = (uint64_t)rawlen * 8u + 40u * ((rawlen + 65534u) / 65535u + (rawlen == 0));
    if (stored_bits <= fixed_bits && stored_bits <= dyn_bits) {
        put_stored(w, raw, rawlen, final);
        return;
    }
    uint16_t lcode[288];
    uint16_t dcode[32];
    bw_bits(w, final ? 1u : 0u, 1);
    if (fixed_bits <= dyn_bits) {
        assign_codes(fixed_l, 288, lcode);
        assign_codes(fixed_d, 30, dcode);
        bw_bits(w, 1, 2);
        put_tokens(w, tok, ntok, lcode, fixed_l, dcode, fixed_d);
        return;
    }
    assign_codes(dyn_l, 286, lcode);
    assign_codes(dyn_d, 30, dcode);
    uint16_t clcode[19];
    assign_codes(cllen, 19, clcode);
    bw_bits(w, 2, 2);
    bw_bits(w, (uint32_t)(hlit - 257), 5);
    bw_bits(w, (uint32_t)(hdist - 1), 5);
    bw_bits(w, (uint32_t)(hclen - 4), 4);
    for (unsigned i = 0; i < hclen; ++i) {
        bw_bits(w, cllen[k_cl_order[i]], 3);
    }
    for (size_t i = 0; i < ncl; ++i) {
        bw_bits(w, clcode[cl[i].sym], cllen[cl[i].sym]);
        if (cl[i].extra_bits) {
            bw_bits(w, cl[i].extra, cl[i].extra_bits);
        }
    }
    put_tokens(w, tok, ntok, lcode, dyn_l, dcode, dyn_d);
}

/* ---- match finder ---- */

typedef struct {
    const uint8_t *d;
    size_t n;
    uint32_t *head;
    uint32_t *prev;
    size_t ins; /* the next position the hash chains do not hold yet */
} Matcher;

static uint32_t hash3(const uint8_t *p)
{
    uint32_t v = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16);
    return (v * 2654435761u) >> (32u - (unsigned)HASH_BITS);
}

static void mf_insert(Matcher *m, size_t p)
{
    if (p + MIN_MATCH <= m->n) {
        uint32_t h = hash3(m->d + p);
        m->prev[p & WMASK] = m->head[h];
        m->head[h] = (uint32_t)p + 1u;
    }
    m->ins = p + 1;
}

/* Longest match for p among earlier bytes, then p joins the chains. */
static void mf_find(Matcher *m, size_t p, unsigned prev_len, size_t *out_len, size_t *out_dist)
{
    const uint8_t *d = m->d;
    *out_len = 0;
    *out_dist = 0;
    if (p + MIN_MATCH > m->n) {
        mf_insert(m, p);
        return;
    }
    size_t maxl = m->n - p < MAX_MATCH ? m->n - p : MAX_MATCH;
    size_t best = MIN_MATCH - 1;
    unsigned chain = prev_len >= GOOD_MATCH ? MAX_CHAIN >> 2 : MAX_CHAIN;
    uint32_t cand = m->head[hash3(d + p)];
    while (cand && chain--) {
        size_t c = cand - 1u;
        if (p - c > WSIZE) {
            break;
        }
        if (d[c + best] == d[p + best] && d[c] == d[p] && d[c + 1] == d[p + 1]) {
            size_t l = 2;
            while (l < maxl && d[c + l] == d[p + l]) {
                l++;
            }
            if (l > best) {
                best = l;
                *out_dist = p - c;
                if (l >= maxl) {
                    break;
                }
            }
        }
        uint32_t nx = m->prev[c & WMASK];
        if (nx == 0 || (size_t)nx - 1u >= c) {
            break;
        }
        cand = nx;
    }
    if (best >= MIN_MATCH && !(best == MIN_MATCH && *out_dist > TOO_FAR)) {
        *out_len = best;
    } else {
        *out_dist = 0;
    }
    mf_insert(m, p);
}

typedef struct {
    Token *tok;
    size_t ntok;
    BitWriter *w;
    const uint8_t *d;
    size_t block_start;
    size_t cover;
} Encoder;

static void flush_block(Encoder *e, bool final)
{
    write_block(e->w, e->tok, e->ntok, e->d + e->block_start, e->cover - e->block_start, final);
    e->ntok = 0;
    e->block_start = e->cover;
}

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

    size_t p = 0;
    bool have = false;
    size_t len = 0;
    size_t dist = 0;
    while (p < n) {
        if (!have) {
            mf_find(&m, p, 0, &len, &dist);
            have = true;
        }
        if (len >= MIN_MATCH && len < MAX_MATCH && p + 1 < n) {
            size_t len2;
            size_t dist2;
            mf_find(&m, p + 1, (unsigned)len, &len2, &dist2);
            if (len2 > len) {
                emit(&e, data[p], 0);
                p++;
                len = len2;
                dist = dist2;
                continue;
            }
        }
        if (len >= MIN_MATCH) {
            emit(&e, (uint16_t)len, (uint16_t)dist);
            size_t q = p + len;
            while (m.ins < q) {
                mf_insert(&m, m.ins);
            }
            p = q;
        } else {
            emit(&e, data[p], 0);
            p++;
        }
        have = false;
    }
    flush_block(&e, true);
    bw_align(w);
    free(m.head);
    free(m.prev);
    free(e.tok);
    return !w->oom;
}

ShimmyPayloadStatus shimmy_payload_compress(const uint8_t *data, size_t len, uint8_t **out, size_t *out_len)
{
    if ((!data && len) || !out || !out_len || len > 0xFFFFFFFEu) {
        return SHIMMY_PAYLOAD_ERR_ARG;
    }
    *out = NULL;
    *out_len = 0;
    BitWriter w = {NULL, 0, 0, 0, 0, false};
    static const uint8_t header[10] = {0x1F, 0x8B, 8, 0, 0, 0, 0, 0, 2, 3};
    for (size_t i = 0; i < sizeof header; ++i) {
        bw_byte(&w, header[i]);
    }
    if (!deflate_raw(data, len, &w)) {
        free(w.data);
        return SHIMMY_PAYLOAD_ERR_NOMEM;
    }
    uint32_t crc = shimmy_crc32(0, data, len);
    for (int i = 0; i < 4; ++i) {
        bw_byte(&w, (uint8_t)(crc >> (8u * (unsigned)i)));
    }
    for (int i = 0; i < 4; ++i) {
        bw_byte(&w, (uint8_t)((uint32_t)len >> (8u * (unsigned)i)));
    }
    if (w.oom) {
        free(w.data);
        return SHIMMY_PAYLOAD_ERR_NOMEM;
    }
    *out = w.data;
    *out_len = w.size;
    return SHIMMY_PAYLOAD_OK;
}
