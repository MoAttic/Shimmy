/* SPDX-License-Identifier: MIT */
/* Small PNG reader for the brand icons in installer, uninstaller and dialog headers. It reads
 * grayscale, gray with alpha, RGB, RGBA and palette images at every legal bit depth, without
 * interlace, and inflates every deflate block type. */

#include "shimmy/payload.h"
#include "shimmy/render.h"

#include <stdlib.h>
#include <string.h>

/** The PNG and zlib layout, after RFC 2083 and RFC 1950. */
enum {
    PNG_MAX_DIM = 4096,
    PNG_SIGNATURE_BYTES = 8,
    PNG_MIN_BYTES = 33,
    CHUNK_TAG_AT = 4,
    CHUNK_DATA_AT = 8,
    CHUNK_OVERHEAD = 12,
    TAG_BYTES = 4,
    WORD_LAST = 3,
    NIBBLE_DEPTH = 4,
    IHDR_BYTES = 13,
    IHDR_HEIGHT_AT = 4,
    IHDR_DEPTH_AT = 8,
    IHDR_COLOR_AT = 9,
    IHDR_COMPRESSION_AT = 10,
    IHDR_FILTER_AT = 11,
    IHDR_INTERLACE_AT = 12,
    PALETTE_ENTRIES = 256,
    RGB_BYTES = 3,
    RGBA_BYTES = 4,
    BYTE_DEPTH = 8,
    WIDE_DEPTH = 16,
    CHANNEL_MAX = 255,
    ZLIB_HEADER_BYTES = 2,
    ZLIB_METHOD_DEFLATE = 8,
    ZLIB_CHECK = 31,
    BYTE_VALUES = 256,
    HOVER_KEEP = 7,
    HOVER_OF = 8
};

/** The color types a PNG header names. */
enum { COLOR_GRAY = 0, COLOR_RGB = 2, COLOR_PALETTE = 3, COLOR_GRAY_ALPHA = 4, COLOR_RGBA = 6 };

/** The row filters. */
enum { FILTER_NONE = 0, FILTER_SUB = 1, FILTER_UP = 2, FILTER_AVERAGE = 3, FILTER_PAETH = 4 };

static const uint32_t TOP_SHIFT = 24u;
static const uint32_t HIGH_SHIFT = 16u;
static const uint32_t BYTE_SHIFT = 8u;
static const unsigned ZLIB_METHOD_MASK = 0x0Fu;
static const unsigned ZLIB_PRESET_DICTIONARY = 0x20u;
static const uint8_t PNG_SIGNATURE[PNG_SIGNATURE_BYTES] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};

/* ---- inflate ---- */

/* The deflate decoder is shared with the payload reader, in shimmy_inflate.c. */

/** Inflates a zlib stream into out, which must hold exactly out_cap bytes when done. */
static bool zlib_inflate(const uint8_t *src, size_t len, uint8_t *out, size_t out_cap)
{
    if (len < ZLIB_HEADER_BYTES) {
        return false;
    }
    bool deflate = (src[0] & ZLIB_METHOD_MASK) == ZLIB_METHOD_DEFLATE;
    bool checked = ((unsigned)src[0] * BYTE_VALUES + src[1]) % ZLIB_CHECK == 0;
    bool preset = (src[1] & ZLIB_PRESET_DICTIONARY) != 0;
    if (!deflate || !checked || preset) {
        return false;
    }
    size_t got = 0;
    return shimmy_inflate_raw(src + ZLIB_HEADER_BYTES, len - ZLIB_HEADER_BYTES, NULL, out, out_cap, &got) &&
           got == out_cap;
}

/* ---- PNG ---- */

/** Reads a big endian 32 bit number. */
static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << TOP_SHIFT) | ((uint32_t)p[1] << HIGH_SHIFT) | ((uint32_t)p[2] << BYTE_SHIFT) |
           (uint32_t)p[WORD_LAST];
}

/** Reads a big endian 16 bit number. */
static unsigned be16(const uint8_t *p)
{
    return ((unsigned)p[0] << BYTE_SHIFT) | p[1];
}

/** The Paeth predictor of RFC 2083. */
static uint8_t paeth(int a, int b, int c)
{
    int p = a + b - c;
    int pa = abs(p - a);
    int pb = abs(p - b);
    int pc = abs(p - c);
    if (pa <= pb && pa <= pc) {
        return (uint8_t)a;
    }
    return (uint8_t)(pb <= pc ? b : c);
}

/** Returns what a filter adds to a byte from its neighbors, or -1 for an unknown filter. */
static int predict(uint8_t filter, int a, int b, int c)
{
    switch (filter) {
    case FILTER_NONE:
        return 0;
    case FILTER_SUB:
        return a;
    case FILTER_UP:
        return b;
    case FILTER_AVERAGE:
        return (int)(((unsigned)a + (unsigned)b) >> 1u);
    case FILTER_PAETH:
        return paeth(a, b, c);
    default:
        return -1;
    }
}

/** How the rows of an image lie in the inflated bytes. */
typedef struct {
    size_t rowbytes;
    size_t bpp;
    int height;
} Rows;

/** Undoes the filter of one row against the row above, which is null for the first. */
static bool unfilter_row(uint8_t *line, const uint8_t *prev, const Rows *rows)
{
    uint8_t filter = line[0];
    uint8_t *cur = line + 1;
    size_t bpp = rows->bpp;
    for (size_t i = 0; i < rows->rowbytes; ++i) {
        int a = i >= bpp ? cur[i - bpp] : 0;
        int b = prev ? prev[i] : 0;
        int c = (prev && i >= bpp) ? prev[i - bpp] : 0;
        int add = predict(filter, a, b, c);
        if (add < 0) {
            return false;
        }
        cur[i] = (uint8_t)(cur[i] + add);
    }
    return true;
}

/** Undoes the filters of every row. */
static bool unfilter(uint8_t *raw, const Rows *rows)
{
    uint8_t *prev = NULL;
    for (int y = 0; y < rows->height; ++y) {
        uint8_t *line = raw + (size_t)y * (rows->rowbytes + 1);
        if (!unfilter_row(line, prev, rows)) {
            return false;
        }
        prev = line + 1;
    }
    return true;
}

/** Reads sample i of a row at depth bits, scaled to 8 bits for gray and left raw for palette. */
static unsigned sample(const uint8_t *row, size_t rowbytes, size_t i, int depth)
{
    if (depth == BYTE_DEPTH) {
        return row[i];
    }
    if (depth == WIDE_DEPTH) {
        return row[i * 2];
    }
    size_t bit = i * (size_t)depth;
    if (bit / BYTE_DEPTH >= rowbytes) {
        return 0;
    }
    unsigned v = ((unsigned)row[bit / BYTE_DEPTH] >> (unsigned)(BYTE_DEPTH - depth - (int)(bit % BYTE_DEPTH))) &
                 ((1u << (unsigned)depth) - 1u);
    return v;
}

/** What the chunks of a file said. */
typedef struct {
    uint32_t w;
    uint32_t h;
    int depth;
    int ctype;
    uint8_t palette[PALETTE_ENTRIES][RGBA_BYTES];
    int palette_n;
    uint8_t *idat;
    size_t idat_len;
    bool trns_gray;
    bool trns_rgb;
    unsigned trns_key[RGB_BYTES];
    bool ended;
} Png;

/** Reads the image header. Unknown compression or filter, or interlace, is refused. */
static bool read_ihdr(Png *img, const uint8_t *data, uint32_t len)
{
    if (len != IHDR_BYTES) {
        return false;
    }
    img->w = be32(data);
    img->h = be32(data + IHDR_HEIGHT_AT);
    img->depth = data[IHDR_DEPTH_AT];
    img->ctype = data[IHDR_COLOR_AT];
    return data[IHDR_COMPRESSION_AT] == 0 && data[IHDR_FILTER_AT] == 0 && data[IHDR_INTERLACE_AT] == 0;
}

/** Reads the colors of the palette. */
static bool read_plte(Png *img, const uint8_t *data, uint32_t len)
{
    if (len % RGB_BYTES != 0 || len / RGB_BYTES > PALETTE_ENTRIES) {
        return false;
    }
    img->palette_n = (int)(len / RGB_BYTES);
    for (size_t i = 0; i < len / RGB_BYTES; ++i) {
        memcpy(img->palette[i], data + i * RGB_BYTES, RGB_BYTES);
    }
    return true;
}

/** Reads which palette entries or which color key are transparent. */
static void read_trns(Png *img, const uint8_t *data, uint32_t len)
{
    if (img->ctype == COLOR_PALETTE) {
        for (uint32_t i = 0; i < len && i < PALETTE_ENTRIES; ++i) {
            img->palette[i][RGB_BYTES] = data[i];
        }
    } else if (img->ctype == COLOR_GRAY && len >= 2) {
        img->trns_gray = true;
        img->trns_key[0] = be16(data);
    } else if (img->ctype == COLOR_RGB && len >= 2 * RGB_BYTES) {
        img->trns_rgb = true;
        for (size_t i = 0; i < RGB_BYTES; ++i) {
            img->trns_key[i] = be16(data + i * 2);
        }
    }
}

/** Appends the compressed bytes of one data chunk. */
static bool append_idat(Png *img, const uint8_t *data, uint32_t len)
{
    uint8_t *grown = (uint8_t *)realloc(img->idat, img->idat_len + len + 1);
    if (!grown) {
        return false;
    }
    img->idat = grown;
    memcpy(img->idat + img->idat_len, data, len);
    img->idat_len += len;
    return true;
}

/** Takes one chunk by its tag. Unknown chunks are skipped. */
static bool read_chunk(Png *img, const uint8_t *type, const uint8_t *data, uint32_t len)
{
    if (memcmp(type, "IHDR", TAG_BYTES) == 0) {
        return read_ihdr(img, data, len);
    }
    if (memcmp(type, "PLTE", TAG_BYTES) == 0) {
        return read_plte(img, data, len);
    }
    if (memcmp(type, "tRNS", TAG_BYTES) == 0) {
        read_trns(img, data, len);
    } else if (memcmp(type, "IDAT", TAG_BYTES) == 0) {
        return append_idat(img, data, len);
    } else if (memcmp(type, "IEND", TAG_BYTES) == 0) {
        img->ended = true;
    }
    return true;
}

/** Reads every chunk. A file cut short of its end chunk is refused. */
static bool read_chunks(Png *img, const uint8_t *png, size_t size)
{
    size_t pos = PNG_SIGNATURE_BYTES;
    while (pos + CHUNK_OVERHEAD <= size && !img->ended) {
        uint32_t len = be32(png + pos);
        if (len > size - pos - CHUNK_OVERHEAD) {
            return false;
        }
        if (!read_chunk(img, png + pos + CHUNK_TAG_AT, png + pos + CHUNK_DATA_AT, len)) {
            return false;
        }
        pos += CHUNK_OVERHEAD + (size_t)len;
    }
    return img->ended;
}

/** Returns how many samples make a pixel, or 0 for an unknown color type. */
static int channels_of(int ctype)
{
    switch (ctype) {
    case COLOR_GRAY:
    case COLOR_PALETTE:
        return 1;
    case COLOR_GRAY_ALPHA:
        return 2;
    case COLOR_RGB:
        return RGB_BYTES;
    case COLOR_RGBA:
        return RGBA_BYTES;
    default:
        return 0;
    }
}

/** Tells whether a bit depth is legal for a color type. */
static bool depth_fits(int ctype, int depth)
{
    bool whole = depth == BYTE_DEPTH || depth == WIDE_DEPTH;
    bool narrow = depth == 1 || depth == 2 || depth == NIBBLE_DEPTH;
    if (ctype == COLOR_PALETTE) {
        return narrow || depth == BYTE_DEPTH;
    }
    if (ctype == COLOR_GRAY) {
        return narrow || whole;
    }
    return whole;
}

/** Tells whether the header describes an image this reader can expand. */
static bool header_ok(const Png *img)
{
    if (!channels_of(img->ctype) || !depth_fits(img->ctype, img->depth)) {
        return false;
    }
    if (img->w == 0 || img->h == 0) {
        return false;
    }
    if (img->w > PNG_MAX_DIM || img->h > PNG_MAX_DIM) {
        return false;
    }
    return img->idat && !(img->ctype == COLOR_PALETTE && img->palette_n == 0);
}

/** One row of the inflated image. */
typedef struct {
    const uint8_t *bytes;
    size_t rowbytes;
} Row;

/** Writes the gray pixel at x, transparent when it is the color key. */
static void gray_pixel(const Png *img, Row row, uint32_t x, uint8_t *o)
{
    int depth = img->depth;
    unsigned v = sample(row.bytes, row.rowbytes, x, depth);
    unsigned raw_v = depth == WIDE_DEPTH ? be16(row.bytes + (size_t)x * 2) : v;
    unsigned g = depth >= BYTE_DEPTH ? v : v * (unsigned)CHANNEL_MAX / ((1u << (unsigned)depth) - 1u);
    o[0] = o[1] = o[2] = (uint8_t)g;
    o[RGB_BYTES] = (img->trns_gray && raw_v == img->trns_key[0]) ? 0 : CHANNEL_MAX;
}

/** Returns a sample of an RGB pixel as the color key spells it. */
static unsigned key_sample(const uint8_t *p, size_t channel, int depth)
{
    if (depth == WIDE_DEPTH) {
        return be16(p + 2 * channel);
    }
    return p[channel];
}

/** Makes an RGB pixel transparent when every sample matches the color key. */
static void apply_key(const Png *img, const uint8_t *p, uint8_t *o)
{
    for (size_t channel = 0; channel < RGB_BYTES; ++channel) {
        if (key_sample(p, channel, img->depth) != img->trns_key[channel]) {
            return;
        }
    }
    o[RGB_BYTES] = 0;
}

/** Writes the gray with alpha, RGB or RGBA pixel at x. A 16 bit sample keeps its high byte. */
static void color_pixel(const Png *img, Row row, uint32_t x, uint8_t *o)
{
    size_t step = img->depth == WIDE_DEPTH ? 2 : 1;
    const uint8_t *p = row.bytes + (size_t)x * (size_t)channels_of(img->ctype) * step;
    if (img->ctype == COLOR_GRAY_ALPHA) {
        o[0] = o[1] = o[2] = p[0];
        o[RGB_BYTES] = p[step];
        return;
    }
    o[0] = p[0];
    o[1] = p[step];
    o[2] = p[2 * step];
    o[RGB_BYTES] = img->ctype == COLOR_RGBA ? p[RGB_BYTES * step] : CHANNEL_MAX;
    if (img->trns_rgb) {
        apply_key(img, p, o);
    }
}

/** Writes one row as RGBA. False for a palette index past the palette. */
static bool expand_row(const Png *img, Row row, uint8_t *o)
{
    for (uint32_t x = 0; x < img->w; ++x, o += RGBA_BYTES) {
        if (img->ctype == COLOR_PALETTE) {
            unsigned idx = sample(row.bytes, row.rowbytes, x, img->depth);
            if ((int)idx >= img->palette_n) {
                return false;
            }
            memcpy(o, img->palette[idx], RGBA_BYTES);
        } else if (img->ctype == COLOR_GRAY) {
            gray_pixel(img, row, x, o);
        } else {
            color_pixel(img, row, x, o);
        }
    }
    return true;
}

/** Writes every row as RGBA. */
static bool expand(const Png *img, const uint8_t *raw, size_t rowbytes, uint8_t *rgba)
{
    for (uint32_t y = 0; y < img->h; ++y) {
        Row row = {raw + (size_t)y * (rowbytes + 1u) + 1u, rowbytes};
        if (!expand_row(img, row, rgba + (size_t)y * (size_t)img->w * RGBA_BYTES)) {
            return false;
        }
    }
    return true;
}

/** Inflates, unfilters and expands a checked image into memory the caller frees, or null. */
static uint8_t *decode_pixels(const Png *img)
{
    size_t bits_per_px = (size_t)channels_of(img->ctype) * (size_t)img->depth;
    size_t rowbytes = ((size_t)img->w * bits_per_px + BYTE_DEPTH - 1u) / BYTE_DEPTH;
    size_t bpp = bits_per_px >= BYTE_DEPTH ? bits_per_px / BYTE_DEPTH : 1;
    size_t raw_len = (rowbytes + 1u) * (size_t)img->h;
    uint8_t *raw = (uint8_t *)malloc(raw_len);
    uint8_t *rgba = (uint8_t *)malloc((size_t)img->w * (size_t)img->h * RGBA_BYTES);
    Rows rows = {rowbytes, bpp, (int)img->h};
    bool allocated = raw && rgba;
    bool ok = allocated && zlib_inflate(img->idat, img->idat_len, raw, raw_len);
    ok = ok && unfilter(raw, &rows);
    ok = ok && expand(img, raw, rowbytes, rgba);
    free(raw);
    if (!ok) {
        free(rgba);
        return NULL;
    }
    return rgba;
}

bool shimmy_png_decode(const uint8_t *png, size_t size, uint8_t **out_rgba, int *out_w, int *out_h)
{
    if (!out_rgba) {
        return false;
    }
    *out_rgba = NULL;
    if (!png || size < PNG_MIN_BYTES || memcmp(png, PNG_SIGNATURE, PNG_SIGNATURE_BYTES) != 0) {
        return false;
    }

    Png img;
    memset(&img, 0, sizeof img);
    img.ctype = -1;
    memset(img.palette, CHANNEL_MAX, sizeof img.palette);

    uint8_t *rgba = NULL;
    if (read_chunks(&img, png, size) && header_ok(&img)) {
        rgba = decode_pixels(&img);
    }
    free(img.idat);
    if (!rgba) {
        return false;
    }
    *out_rgba = rgba;
    if (out_w) {
        *out_w = (int)img.w;
    }
    if (out_h) {
        *out_h = (int)img.h;
    }
    return true;
}

/** The source pixels that one scaled pixel averages. */
typedef struct {
    int x0;
    int x1;
    int y0;
    int y1;
} Box;

/** Returns the source range behind one destination place, never empty. */
static void source_span(int d, int src, int dst, int *from, int *to)
{
    *from = (int)((long long)d * src / dst);
    *to = (int)((long long)(d + 1) * src / dst);
    if (*to <= *from) {
        *to = *from + 1;
    }
}

/** Writes the average of a box. */
static void box_average(const uint8_t *src, int src_w, Box box, uint8_t *o)
{
    /* Premultiplied sums so transparent pixels never bleed their color into the edge. */
    unsigned long long r = 0;
    unsigned long long g = 0;
    unsigned long long b = 0;
    unsigned long long a = 0;
    unsigned long long n = 0;
    for (int sy = box.y0; sy < box.y1; ++sy) {
        const uint8_t *p = src + ((size_t)sy * (size_t)src_w + (size_t)box.x0) * RGBA_BYTES;
        for (int sx = box.x0; sx < box.x1; ++sx, p += RGBA_BYTES) {
            r += (unsigned long long)p[0] * p[RGB_BYTES];
            g += (unsigned long long)p[1] * p[RGB_BYTES];
            b += (unsigned long long)p[2] * p[RGB_BYTES];
            a += p[RGB_BYTES];
            n++;
        }
    }
    if (a == 0) {
        o[0] = o[1] = o[2] = o[RGB_BYTES] = 0;
    } else {
        o[0] = (uint8_t)(r / a);
        o[1] = (uint8_t)(g / a);
        o[2] = (uint8_t)(b / a);
        o[RGB_BYTES] = (uint8_t)(a / n);
    }
}

void shimmy_rgba_scale(const uint8_t *src, int src_w, int src_h, uint8_t *dst, int dst_w, int dst_h)
{
    bool no_buffer = !src || !dst;
    bool no_source = src_w <= 0 || src_h <= 0;
    bool no_target = dst_w <= 0 || dst_h <= 0;
    if (no_buffer || no_source || no_target) {
        return;
    }
    for (int dy = 0; dy < dst_h; ++dy) {
        Box box;
        source_span(dy, src_h, dst_h, &box.y0, &box.y1);
        for (int dx = 0; dx < dst_w; ++dx) {
            source_span(dx, src_w, dst_w, &box.x0, &box.x1);
            box_average(src, src_w, box, dst + ((size_t)dy * (size_t)dst_w + (size_t)dx) * RGBA_BYTES);
        }
    }
}

const uint8_t *shimmy_brand_icon_png(const ShimmyGameDescriptor *desc, bool prefer_game, size_t *out_size)
{
    if (out_size) {
        *out_size = 0;
    }
    if (!desc) {
        return NULL;
    }
    const uint8_t *first = prefer_game ? desc->game_icon_png : desc->installer_icon_png;
    size_t first_size = prefer_game ? desc->game_icon_png_size : desc->installer_icon_png_size;
    const uint8_t *second = prefer_game ? desc->installer_icon_png : desc->game_icon_png;
    size_t second_size = prefer_game ? desc->installer_icon_png_size : desc->game_icon_png_size;
    if (first && first_size >= PNG_SIGNATURE_BYTES) {
        if (out_size) {
            *out_size = first_size;
        }
        return first;
    }
    if (second && second_size >= PNG_SIGNATURE_BYTES) {
        if (out_size) {
            *out_size = second_size;
        }
        return second;
    }
    return NULL;
}

/* Generated from assets/kofi-badge.png by cmake/ShimmyEmbedFile.cmake. */
extern const unsigned char shimmy_support_badge_png_bytes[];
extern const size_t shimmy_support_badge_png_bytes_size;

const uint8_t *shimmy_support_badge_png(size_t *out_size)
{
    if (out_size) {
        *out_size = shimmy_support_badge_png_bytes_size;
    }
    return shimmy_support_badge_png_bytes;
}

/** Darkens the badge by an eighth, the way a pressed web badge reads. */
static void darken_badge(uint8_t *rgba)
{
    size_t n = (size_t)SHIMMY_SUPPORT_BADGE_W * (size_t)SHIMMY_SUPPORT_BADGE_H;
    for (size_t i = 0; i < n; ++i) {
        uint8_t *p = rgba + i * RGBA_BYTES;
        for (size_t channel = 0; channel < RGB_BYTES; ++channel) {
            p[channel] = (uint8_t)(p[channel] * (unsigned)HOVER_KEEP / (unsigned)HOVER_OF);
        }
    }
}

bool shimmy_support_badge_rgba(bool hovered, uint8_t *out_rgba)
{
    size_t png_size = 0;
    const uint8_t *png = shimmy_support_badge_png(&png_size);
    uint8_t *full = NULL;
    int w = 0;
    int h = 0;
    if (!out_rgba || !shimmy_png_decode(png, png_size, &full, &w, &h)) {
        return false;
    }
    if (w == SHIMMY_SUPPORT_BADGE_W && h == SHIMMY_SUPPORT_BADGE_H) {
        memcpy(out_rgba, full, (size_t)w * (size_t)h * RGBA_BYTES);
    } else {
        shimmy_rgba_scale(full, w, h, out_rgba, SHIMMY_SUPPORT_BADGE_W, SHIMMY_SUPPORT_BADGE_H);
    }
    free(full);
    if (hovered) {
        darken_badge(out_rgba);
    }
    return true;
}

bool shimmy_brand_icon_rgba(const ShimmyGameDescriptor *desc, bool prefer_game, int size, uint8_t *out_rgba)
{
    size_t png_size = 0;
    const uint8_t *png = shimmy_brand_icon_png(desc, prefer_game, &png_size);
    uint8_t *full = NULL;
    int w = 0;
    int h = 0;
    if (!png || !out_rgba || size <= 0) {
        return false;
    }
    if (!shimmy_png_decode(png, png_size, &full, &w, &h)) {
        return false;
    }
    shimmy_rgba_scale(full, w, h, out_rgba, size, size);
    free(full);
    return true;
}
