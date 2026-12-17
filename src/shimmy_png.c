/* SPDX-License-Identifier: MIT */
/* Small PNG reader for the brand icons in installer, uninstaller and dialog headers. It reads
 * grayscale, gray with alpha, RGB, RGBA and palette images at every legal bit depth, without
 * interlace, and inflates every deflate block type. */

#include "shimmy/render.h"

#include <stdlib.h>
#include <string.h>

#define PNG_MAX_DIM 4096

/* ---- inflate ---- */

typedef struct {
    const uint8_t *src;
    size_t len;
    size_t pos;
    uint32_t bitbuf;
    int bitcnt;
    uint8_t *out;
    size_t out_len;
    size_t out_cap;
    bool err;
} Inflate;

typedef struct {
    short count[16];
    short symbol[288];
} Huff;

static int take_bits(Inflate *s, int need)
{
    uint32_t val = s->bitbuf;
    while (s->bitcnt < need) {
        if (s->pos >= s->len) {
            s->err = true;
            return 0;
        }
        val |= (uint32_t)s->src[s->pos++] << s->bitcnt;
        s->bitcnt += 8;
    }
    s->bitbuf = need < 32 ? val >> need : 0;
    s->bitcnt -= need;
    return (int)(val & ((1u << need) - 1u));
}

static bool inflate_stored(Inflate *s)
{
    s->bitbuf = 0;
    s->bitcnt = 0;
    if (s->pos + 4 > s->len)
        return false;
    size_t n = (size_t)s->src[s->pos] | ((size_t)s->src[s->pos + 1] << 8);
    size_t nn = (size_t)s->src[s->pos + 2] | ((size_t)s->src[s->pos + 3] << 8);
    s->pos += 4;
    if (n != (~nn & 0xFFFFu) || s->pos + n > s->len || s->out_len + n > s->out_cap)
        return false;
    memcpy(s->out + s->out_len, s->src + s->pos, n);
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
        code |= take_bits(s, 1);
        if (s->err)
            return -1;
        int count = h->count[len];
        if (code - count < first)
            return h->symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

/* Builds a canonical Huffman table. Answers 0 for a complete code, more for an incomplete one and
 * less than 0 for an oversubscribed one. */
static int huff_build(Huff *h, const short *length, int n)
{
    for (int len = 0; len < 16; ++len)
        h->count[len] = 0;
    for (int sym = 0; sym < n; ++sym)
        h->count[length[sym]]++;
    if (h->count[0] == n)
        return 0;
    int left = 1;
    for (int len = 1; len < 16; ++len) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0)
            return left;
    }
    short offs[16];
    offs[1] = 0;
    for (int len = 1; len < 15; ++len)
        offs[len + 1] = (short)(offs[len] + h->count[len]);
    for (int sym = 0; sym < n; ++sym)
        if (length[sym] != 0)
            h->symbol[offs[length[sym]]++] = (short)sym;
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
        if (sym < 0)
            return false;
        if (sym < 256) {
            if (s->out_len >= s->out_cap)
                return false;
            s->out[s->out_len++] = (uint8_t)sym;
        } else if (sym == 256) {
            return true;
        } else {
            sym -= 257;
            if (sym >= 29)
                return false;
            size_t len = (size_t)k_len_base[sym] + (size_t)take_bits(s, k_len_extra[sym]);
            int ds = huff_decode(s, dc);
            if (ds < 0 || ds >= 30)
                return false;
            size_t dist = (size_t)k_dist_base[ds] + (size_t)take_bits(s, k_dist_extra[ds]);
            if (s->err || dist > s->out_len || s->out_len + len > s->out_cap)
                return false;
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
    for (int i = 0; i < 288; ++i)
        lengths[i] = (short)(i < 144 ? 8 : (i < 256 ? 9 : (i < 280 ? 7 : 8)));
    huff_build(&lc, lengths, 288);
    for (int i = 0; i < 30; ++i)
        lengths[i] = 5;
    huff_build(&dc, lengths, 30);
    return inflate_codes(s, &lc, &dc);
}

static bool inflate_dynamic(Inflate *s)
{
    static const short order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    short lengths[320];
    int nlen = take_bits(s, 5) + 257;
    int ndist = take_bits(s, 5) + 1;
    int ncode = take_bits(s, 4) + 4;
    if (s->err || nlen > 286 || ndist > 30)
        return false;
    int i = 0;
    for (; i < ncode; ++i)
        lengths[order[i]] = (short)take_bits(s, 3);
    for (; i < 19; ++i)
        lengths[order[i]] = 0;
    Huff lc;
    Huff dc;
    if (s->err || huff_build(&lc, lengths, 19) != 0)
        return false;
    int index = 0;
    while (index < nlen + ndist) {
        int sym = huff_decode(s, &lc);
        if (sym < 0)
            return false;
        if (sym < 16) {
            lengths[index++] = (short)sym;
            continue;
        }
        short len = 0;
        int rep;
        if (sym == 16) {
            if (index == 0)
                return false;
            len = lengths[index - 1];
            rep = 3 + take_bits(s, 2);
        } else if (sym == 17) {
            rep = 3 + take_bits(s, 3);
        } else {
            rep = 11 + take_bits(s, 7);
        }
        if (s->err || index + rep > nlen + ndist)
            return false;
        while (rep--)
            lengths[index++] = len;
    }
    if (lengths[256] == 0)
        return false;
    int left = huff_build(&lc, lengths, nlen);
    if (left < 0 || (left > 0 && nlen - lc.count[0] != 1))
        return false;
    left = huff_build(&dc, lengths + nlen, ndist);
    if (left < 0 || (left > 0 && ndist - dc.count[0] != 1))
        return false;
    return inflate_codes(s, &lc, &dc);
}

/* Inflates a zlib stream into out, which must hold exactly out_cap bytes when done. */
static bool zlib_inflate(const uint8_t *src, size_t len, uint8_t *out, size_t out_cap)
{
    if (len < 2 || (src[0] & 0x0Fu) != 8 || ((unsigned)src[0] * 256u + src[1]) % 31u != 0 || (src[1] & 0x20u))
        return false;
    Inflate s;
    memset(&s, 0, sizeof s);
    s.src = src;
    s.len = len;
    s.pos = 2;
    s.out = out;
    s.out_cap = out_cap;
    int last = 0;
    while (!last) {
        last = take_bits(&s, 1);
        int type = take_bits(&s, 2);
        if (s.err)
            return false;
        bool ok = type == 0 ? inflate_stored(&s) : type == 1 ? inflate_fixed(&s) : type == 2 ? inflate_dynamic(&s) : false;
        if (!ok || s.err)
            return false;
    }
    return s.out_len == out_cap;
}

/* ---- PNG ---- */

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static uint8_t paeth(int a, int b, int c)
{
    int p = a + b - c;
    int pa = abs(p - a);
    int pb = abs(p - b);
    int pc = abs(p - c);
    if (pa <= pb && pa <= pc)
        return (uint8_t)a;
    return (uint8_t)(pb <= pc ? b : c);
}

static bool unfilter(uint8_t *raw, size_t rowbytes, int height, size_t bpp)
{
    uint8_t *prev = NULL;
    for (int y = 0; y < height; ++y) {
        uint8_t *line = raw + (size_t)y * (rowbytes + 1);
        uint8_t ft = line[0];
        uint8_t *cur = line + 1;
        for (size_t i = 0; i < rowbytes; ++i) {
            int a = i >= bpp ? cur[i - bpp] : 0;
            int b = prev ? prev[i] : 0;
            int c = (prev && i >= bpp) ? prev[i - bpp] : 0;
            switch (ft) {
            case 0:
                break;
            case 1:
                cur[i] = (uint8_t)(cur[i] + a);
                break;
            case 2:
                cur[i] = (uint8_t)(cur[i] + b);
                break;
            case 3:
                cur[i] = (uint8_t)(cur[i] + ((a + b) >> 1));
                break;
            case 4:
                cur[i] = (uint8_t)(cur[i] + paeth(a, b, c));
                break;
            default:
                return false;
            }
        }
        prev = cur;
    }
    return true;
}

/* Reads sample i of a row at depth bits, scaled to 8 bits for gray and left raw for palette. */
static unsigned sample(const uint8_t *row, size_t i, int depth)
{
    if (depth == 8)
        return row[i];
    if (depth == 16)
        return row[i * 2];
    size_t bit = i * (size_t)depth;
    unsigned v = (row[bit / 8] >> (8 - depth - (int)(bit % 8))) & ((1u << depth) - 1u);
    return v;
}

bool shimmy_png_decode(const uint8_t *png, size_t size, uint8_t **out_rgba, int *out_w, int *out_h)
{
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (!out_rgba)
        return false;
    *out_rgba = NULL;
    if (!png || size < 8 + 25 || memcmp(png, sig, 8) != 0)
        return false;

    uint32_t w = 0, h = 0;
    int depth = 0, ctype = -1;
    uint8_t palette[256][4];
    int palette_n = 0;
    uint8_t *idat = NULL;
    size_t idat_len = 0;
    bool trns_gray = false, trns_rgb = false;
    unsigned trns_key[3] = {0, 0, 0};
    bool ended = false;
    memset(palette, 0xFF, sizeof palette);

    size_t pos = 8;
    while (pos + 12 <= size && !ended) {
        uint32_t len = be32(png + pos);
        const uint8_t *type = png + pos + 4;
        const uint8_t *data = png + pos + 8;
        if (len > size - pos - 12)
            goto fail;
        if (memcmp(type, "IHDR", 4) == 0) {
            if (len != 13)
                goto fail;
            w = be32(data);
            h = be32(data + 4);
            depth = data[8];
            ctype = data[9];
            if (data[10] != 0 || data[11] != 0 || data[12] != 0)
                goto fail; /* Unknown compression or filter, or interlace. */
        } else if (memcmp(type, "PLTE", 4) == 0) {
            if (len % 3 != 0 || len / 3 > 256)
                goto fail;
            palette_n = (int)(len / 3);
            for (int i = 0; i < palette_n; ++i) {
                palette[i][0] = data[i * 3];
                palette[i][1] = data[i * 3 + 1];
                palette[i][2] = data[i * 3 + 2];
            }
        } else if (memcmp(type, "tRNS", 4) == 0) {
            if (ctype == 3) {
                for (uint32_t i = 0; i < len && i < 256; ++i)
                    palette[i][3] = data[i];
            } else if (ctype == 0 && len >= 2) {
                trns_gray = true;
                trns_key[0] = ((unsigned)data[0] << 8) | data[1];
            } else if (ctype == 2 && len >= 6) {
                trns_rgb = true;
                for (int i = 0; i < 3; ++i)
                    trns_key[i] = ((unsigned)data[i * 2] << 8) | data[i * 2 + 1];
            }
        } else if (memcmp(type, "IDAT", 4) == 0) {
            uint8_t *grown = (uint8_t *)realloc(idat, idat_len + len + 1);
            if (!grown)
                goto fail;
            idat = grown;
            memcpy(idat + idat_len, data, len);
            idat_len += len;
        } else if (memcmp(type, "IEND", 4) == 0) {
            ended = true;
        }
        pos += 12u + len;
    }

    int channels = ctype == 0 ? 1 : ctype == 2 ? 3 : ctype == 3 ? 1 : ctype == 4 ? 2 : ctype == 6 ? 4 : 0;
    bool depth_ok = (ctype == 3) ? (depth == 1 || depth == 2 || depth == 4 || depth == 8)
                  : (ctype == 0) ? (depth == 1 || depth == 2 || depth == 4 || depth == 8 || depth == 16)
                                 : (depth == 8 || depth == 16);
    if (!channels || !depth_ok || w == 0 || h == 0 || w > PNG_MAX_DIM || h > PNG_MAX_DIM || !idat ||
        (ctype == 3 && palette_n == 0))
        goto fail;

    size_t bits_per_px = (size_t)channels * (size_t)depth;
    size_t rowbytes = ((size_t)w * bits_per_px + 7u) / 8u;
    size_t bpp = bits_per_px >= 8 ? bits_per_px / 8 : 1;
    size_t raw_len = (rowbytes + 1u) * (size_t)h;
    uint8_t *raw = (uint8_t *)malloc(raw_len);
    uint8_t *rgba = (uint8_t *)malloc((size_t)w * (size_t)h * 4u);
    if (!raw || !rgba || !zlib_inflate(idat, idat_len, raw, raw_len) || !unfilter(raw, rowbytes, (int)h, bpp)) {
        free(raw);
        free(rgba);
        goto fail;
    }

    for (uint32_t y = 0; y < h; ++y) {
        const uint8_t *row = raw + (size_t)y * (rowbytes + 1u) + 1u;
        uint8_t *o = rgba + (size_t)y * (size_t)w * 4u;
        for (uint32_t x = 0; x < w; ++x, o += 4) {
            if (ctype == 3) {
                unsigned idx = sample(row, x, depth);
                if ((int)idx >= palette_n) {
                    free(raw);
                    free(rgba);
                    goto fail;
                }
                memcpy(o, palette[idx], 4);
            } else if (ctype == 0) {
                unsigned v = sample(row, x, depth);
                unsigned raw_v = depth == 16 ? (((unsigned)row[x * 2] << 8) | row[x * 2 + 1]) : v;
                unsigned g = depth >= 8 ? v : v * 255u / ((1u << depth) - 1u);
                o[0] = o[1] = o[2] = (uint8_t)g;
                o[3] = (trns_gray && raw_v == trns_key[0]) ? 0 : 255;
            } else {
                size_t step = depth == 16 ? 2 : 1;
                const uint8_t *p = row + (size_t)x * (size_t)channels * step;
                if (ctype == 4) {
                    o[0] = o[1] = o[2] = p[0];
                    o[3] = p[step];
                } else {
                    o[0] = p[0];
                    o[1] = p[step];
                    o[2] = p[2 * step];
                    o[3] = ctype == 6 ? p[3 * step] : 255;
                    if (trns_rgb) {
                        unsigned r = depth == 16 ? (((unsigned)p[0] << 8) | p[1]) : p[0];
                        unsigned g = depth == 16 ? (((unsigned)p[2] << 8) | p[3]) : p[1];
                        unsigned b = depth == 16 ? (((unsigned)p[4] << 8) | p[5]) : p[2];
                        if (r == trns_key[0] && g == trns_key[1] && b == trns_key[2])
                            o[3] = 0;
                    }
                }
            }
        }
    }
    free(raw);
    free(idat);
    *out_rgba = rgba;
    if (out_w)
        *out_w = (int)w;
    if (out_h)
        *out_h = (int)h;
    return true;

fail:
    free(idat);
    return false;
}

void shimmy_rgba_scale(const uint8_t *src, int src_w, int src_h, uint8_t *dst, int dst_w, int dst_h)
{
    if (!src || !dst || src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0)
        return;
    for (int dy = 0; dy < dst_h; ++dy) {
        int sy0 = (int)((long long)dy * src_h / dst_h);
        int sy1 = (int)((long long)(dy + 1) * src_h / dst_h);
        if (sy1 <= sy0)
            sy1 = sy0 + 1;
        for (int dx = 0; dx < dst_w; ++dx) {
            int sx0 = (int)((long long)dx * src_w / dst_w);
            int sx1 = (int)((long long)(dx + 1) * src_w / dst_w);
            if (sx1 <= sx0)
                sx1 = sx0 + 1;
            /* Premultiplied sums so transparent pixels never bleed their color into the edge. */
            unsigned long long r = 0, g = 0, b = 0, a = 0, n = 0;
            for (int sy = sy0; sy < sy1; ++sy) {
                const uint8_t *p = src + ((size_t)sy * (size_t)src_w + (size_t)sx0) * 4u;
                for (int sx = sx0; sx < sx1; ++sx, p += 4) {
                    r += (unsigned long long)p[0] * p[3];
                    g += (unsigned long long)p[1] * p[3];
                    b += (unsigned long long)p[2] * p[3];
                    a += p[3];
                    n++;
                }
            }
            uint8_t *o = dst + ((size_t)dy * (size_t)dst_w + (size_t)dx) * 4u;
            if (a == 0) {
                o[0] = o[1] = o[2] = o[3] = 0;
            } else {
                o[0] = (uint8_t)(r / a);
                o[1] = (uint8_t)(g / a);
                o[2] = (uint8_t)(b / a);
                o[3] = (uint8_t)(a / n);
            }
        }
    }
}

const uint8_t *shimmy_brand_icon_png(const ShimmyGameDescriptor *desc, bool prefer_game, size_t *out_size)
{
    if (out_size)
        *out_size = 0;
    if (!desc)
        return NULL;
    const uint8_t *first = prefer_game ? desc->game_icon_png : desc->installer_icon_png;
    size_t first_size = prefer_game ? desc->game_icon_png_size : desc->installer_icon_png_size;
    const uint8_t *second = prefer_game ? desc->installer_icon_png : desc->game_icon_png;
    size_t second_size = prefer_game ? desc->installer_icon_png_size : desc->game_icon_png_size;
    if (first && first_size >= 8) {
        if (out_size)
            *out_size = first_size;
        return first;
    }
    if (second && second_size >= 8) {
        if (out_size)
            *out_size = second_size;
        return second;
    }
    return NULL;
}

/* Generated from assets/kofi-badge.png by cmake/ShimmyEmbedFile.cmake. */
extern const unsigned char shimmy_support_badge_png_bytes[];
extern const unsigned long shimmy_support_badge_png_bytes_size;

const uint8_t *shimmy_support_badge_png(size_t *out_size)
{
    if (out_size)
        *out_size = (size_t)shimmy_support_badge_png_bytes_size;
    return shimmy_support_badge_png_bytes;
}

bool shimmy_support_badge_rgba(bool hovered, uint8_t *out_rgba)
{
    size_t png_size = 0;
    const uint8_t *png = shimmy_support_badge_png(&png_size);
    uint8_t *full = NULL;
    int w = 0, h = 0;
    if (!out_rgba || !shimmy_png_decode(png, png_size, &full, &w, &h))
        return false;
    if (w == SHIMMY_SUPPORT_BADGE_W && h == SHIMMY_SUPPORT_BADGE_H)
        memcpy(out_rgba, full, (size_t)w * (size_t)h * 4u);
    else
        shimmy_rgba_scale(full, w, h, out_rgba, SHIMMY_SUPPORT_BADGE_W, SHIMMY_SUPPORT_BADGE_H);
    free(full);
    if (hovered) {
        /* Hover darkens the badge by an eighth, the way a pressed web badge reads. */
        size_t n = (size_t)SHIMMY_SUPPORT_BADGE_W * (size_t)SHIMMY_SUPPORT_BADGE_H;
        for (size_t i = 0; i < n; ++i) {
            uint8_t *p = out_rgba + i * 4u;
            p[0] = (uint8_t)(p[0] * 7u / 8u);
            p[1] = (uint8_t)(p[1] * 7u / 8u);
            p[2] = (uint8_t)(p[2] * 7u / 8u);
        }
    }
    return true;
}

bool shimmy_brand_icon_rgba(const ShimmyGameDescriptor *desc, bool prefer_game, int size, uint8_t *out_rgba)
{
    size_t png_size = 0;
    const uint8_t *png = shimmy_brand_icon_png(desc, prefer_game, &png_size);
    uint8_t *full = NULL;
    int w = 0, h = 0;
    if (!png || !out_rgba || size <= 0 || !shimmy_png_decode(png, png_size, &full, &w, &h))
        return false;
    shimmy_rgba_scale(full, w, h, out_rgba, size, size);
    free(full);
    return true;
}
