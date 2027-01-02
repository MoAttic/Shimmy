/* SPDX-License-Identifier: MIT */
#include "shimmy/release.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

/* ---- output ---------------------------------------------------------------------------------------------- */

/** A bounded text that keeps counting past its end, as snprintf does. */
typedef struct {
    char *buf;
    size_t cap;
    size_t len;
} Out;

/** Appends the bytes that fit and counts all of them. */
static void out_put(Out *o, const char *text, size_t n)
{
    if (o->buf && o->cap > 0 && o->len + 1 < o->cap) {
        size_t room = o->cap - 1 - o->len;
        memcpy(o->buf + o->len, text, n < room ? n : room);
    }
    o->len += n;
}

/** Appends a string. */
static void out_str(Out *o, const char *text)
{
    out_put(o, text, strlen(text));
}

/** Terminates the text and returns the length it needs. */
static size_t out_done(Out *o)
{
    if (o->buf && o->cap > 0) {
        o->buf[o->len < o->cap ? o->len : o->cap - 1] = '\0';
    }
    return o->len;
}

/* ---- tables ---------------------------------------------------------------------------------------------- */

static const char *const k_platform[] = {"Windows", "Linux", "Android"};
static const char *const k_arch[] = {"x86_64", "Universal", "x86", "arm64", "armv7"};
static const char *const k_kind[] = {"Installer", "Portable"};
static const char *const k_ext[] = {"exe", "zip", "run", "tar.gz", "AppImage", "apk", "msi"};

static const char MISSING_INPUT[] = "missing input";
static const char UNKNOWN_ERROR[] = "unknown error";
static const char BAD_FILE[] = "a file has a bad name or SHA-256";

/** Compares a span to a word without regard to ASCII case. */
static bool ci_equal(const char *a, size_t alen, const char *b)
{
    size_t blen = strlen(b);
    if (alen != blen) {
        return false;
    }
    for (size_t i = 0; i < alen; ++i) {
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) {
            return false;
        }
    }
    return true;
}

/** Tells whether a platform ships that kind of file with that extension. */
static bool combo_ok(ShimmyReleasePlatform platform, ShimmyReleaseKind kind, ShimmyReleaseExt ext)
{
    switch (platform) {
    case SHIMMY_REL_WINDOWS:
        if (kind == SHIMMY_REL_INSTALLER) {
            return ext == SHIMMY_REL_EXE || ext == SHIMMY_REL_MSI;
        }
        return ext == SHIMMY_REL_ZIP;
    case SHIMMY_REL_LINUX:
        if (kind == SHIMMY_REL_INSTALLER) {
            return ext == SHIMMY_REL_RUN;
        }
        return ext == SHIMMY_REL_TAR_GZ || ext == SHIMMY_REL_APPIMAGE;
    case SHIMMY_REL_ANDROID:
        return kind == SHIMMY_REL_INSTALLER && ext == SHIMMY_REL_APK;
    }
    return false;
}

/** The arch a name carries: Android is always universal and desktop never is. */
static bool arch_for(ShimmyReleasePlatform platform, ShimmyReleaseArch arch, ShimmyReleaseArch *out)
{
    if (platform == SHIMMY_REL_ANDROID) {
        *out = SHIMMY_REL_UNIVERSAL;
        return true;
    }
    *out = arch;
    if (arch == SHIMMY_REL_X86_64 || arch == SHIMMY_REL_X86) {
        return true;
    }
    return arch == SHIMMY_REL_ARM64 || arch == SHIMMY_REL_ARMV7;
}

/** Checks that the platform, kind and extension of a spec are known and belong together. */
static bool enums_ok(const ShimmyReleaseName *s, ShimmyReleaseError *error)
{
    if ((int)s->platform < 0 || (int)s->platform > SHIMMY_REL_ANDROID) {
        *error = SHIMMY_REL_ERR_PLATFORM;
        return false;
    }
    if ((int)s->kind < 0 || (int)s->kind > SHIMMY_REL_PORTABLE) {
        *error = SHIMMY_REL_ERR_KIND;
        return false;
    }
    if ((int)s->ext < 0 || (int)s->ext > SHIMMY_REL_MSI || !combo_ok(s->platform, s->kind, s->ext)) {
        *error = SHIMMY_REL_ERR_EXT;
        return false;
    }
    return true;
}

/* ---- product and version --------------------------------------------------------------------------------- */

/** Tells whether the hyphen at i joins two words of a product, so no version can start there. */
static bool joins_words(const char *p, size_t n, size_t i)
{
    if (i + 1 >= n) {
        return false;
    }
    return !isdigit((unsigned char)p[i + 1]) && p[i + 1] != '-';
}

/** Tells whether a span is a product name a file name can carry. */
static bool product_span_ok(const char *p, size_t n)
{
    if (!p || n == 0 || !isalnum((unsigned char)p[0])) {
        return false;
    }
    for (size_t i = 0; i < n; ++i) {
        unsigned char c = (unsigned char)p[i];
        if (isalnum(c) || c == '.' || c == '_') {
            continue;
        }
        if (c == '-' && joins_words(p, n, i)) {
            continue;
        }
        return false;
    }
    return true;
}

/** Tells whether a span is a version that starts with a digit. */
static bool version_span_ok(const char *v, size_t n)
{
    if (!v || n == 0 || !isdigit((unsigned char)v[0])) {
        return false;
    }
    for (size_t i = 0; i < n; ++i) {
        unsigned char c = (unsigned char)v[i];
        bool mark = c != '\0' && strchr(".+_-", c);
        if (!isalnum(c) && !mark) {
            return false;
        }
    }
    return true;
}

bool shimmy_release_product_ok(const char *product)
{
    return product && product_span_ok(product, strlen(product));
}

bool shimmy_release_version_ok(const char *version)
{
    return version && version_span_ok(version, strlen(version));
}

/* ---- names ----------------------------------------------------------------------------------------------- */

size_t shimmy_release_name(const ShimmyReleaseName *spec, char *out, size_t cap, ShimmyReleaseError *error)
{
    ShimmyReleaseError local;
    ShimmyReleaseArch arch;
    if (!error) {
        error = &local;
    }
    *error = SHIMMY_REL_OK;
    if (!spec) {
        *error = SHIMMY_REL_ERR_ARGUMENT;
        return 0;
    }
    if (!spec->product || !product_span_ok(spec->product, spec->product_len)) {
        *error = SHIMMY_REL_ERR_PRODUCT;
        return 0;
    }
    if (!spec->version || !version_span_ok(spec->version, spec->version_len)) {
        *error = SHIMMY_REL_ERR_VERSION;
        return 0;
    }
    if (!enums_ok(spec, error)) {
        return 0;
    }
    if (!arch_for(spec->platform, spec->arch, &arch)) {
        *error = SHIMMY_REL_ERR_ARCH;
        return 0;
    }
    Out o = {out, cap, 0};
    out_put(&o, spec->product, spec->product_len);
    out_str(&o, "-");
    out_put(&o, spec->version, spec->version_len);
    out_str(&o, "-");
    out_str(&o, k_platform[spec->platform]);
    out_str(&o, "-");
    out_str(&o, k_arch[arch]);
    out_str(&o, "-");
    out_str(&o, k_kind[spec->kind]);
    out_str(&o, ".");
    out_str(&o, k_ext[spec->ext]);
    return out_done(&o);
}

size_t shimmy_release_make(const char *product, const char *version, ShimmyReleasePlatform platform,
                           ShimmyReleaseArch arch, ShimmyReleaseKind kind, ShimmyReleaseExt ext, char *out,
                           size_t cap, ShimmyReleaseError *error)
{
    ShimmyReleaseName spec;
    memset(&spec, 0, sizeof spec);
    spec.product = product;
    spec.product_len = product ? strlen(product) : 0;
    spec.version = version;
    spec.version_len = version ? strlen(version) : 0;
    spec.platform = platform;
    spec.arch = arch;
    spec.kind = kind;
    spec.ext = ext;
    return shimmy_release_name(&spec, out, cap, error);
}

/** A part of a file name. */
typedef struct {
    const char *at;
    size_t len;
} Span;

/** The last hyphen separated token before *end. Moves *end to the hyphen. */
static bool peel(const char *s, size_t *end, Span *token)
{
    size_t i = *end;
    while (i > 0 && s[i - 1] != '-') {
        --i;
    }
    if (i == 0) {
        return false;
    }
    token->at = s + i;
    token->len = *end - i;
    *end = i - 1;
    return true;
}

/** One spelling of an architecture in a file name. */
typedef struct {
    const char *word;
    ShimmyReleaseArch arch;
} ArchWord;

/** Reads an architecture token in any of its spellings. */
static bool arch_token(Span t, ShimmyReleaseArch *arch)
{
    static const ArchWord words[] = {
        {"x86_64", SHIMMY_REL_X86_64}, {"x64", SHIMMY_REL_X86_64},  {"amd64", SHIMMY_REL_X86_64},
        {"x86", SHIMMY_REL_X86},       {"i386", SHIMMY_REL_X86},    {"i686", SHIMMY_REL_X86},
        {"win32", SHIMMY_REL_X86},     {"arm64", SHIMMY_REL_ARM64}, {"aarch64", SHIMMY_REL_ARM64},
        {"armv7", SHIMMY_REL_ARMV7},   {"armhf", SHIMMY_REL_ARMV7}, {"arm", SHIMMY_REL_ARMV7},
        {"universal", SHIMMY_REL_UNIVERSAL},
    };
    for (size_t i = 0; i < sizeof words / sizeof words[0]; ++i) {
        if (ci_equal(t.at, t.len, words[i].word)) {
            *arch = words[i].arch;
            return true;
        }
    }
    return false;
}

/** Reads a platform token. */
static bool platform_token(Span t, ShimmyReleasePlatform *platform)
{
    for (int i = 0; i <= SHIMMY_REL_ANDROID; ++i) {
        if (ci_equal(t.at, t.len, k_platform[i])) {
            *platform = (ShimmyReleasePlatform)i;
            return true;
        }
    }
    return false;
}

/** Reads an extension token. */
static bool ext_token(Span t, ShimmyReleaseExt *ext)
{
    for (int i = 0; i <= SHIMMY_REL_MSI; ++i) {
        if (ci_equal(t.at, t.len, k_ext[i])) {
            *ext = (ShimmyReleaseExt)i;
            return true;
        }
    }
    return false;
}

/** Reads the architecture and platform that stand before a kind moniker. */
static ShimmyReleaseError parse_with_kind(const char *file_name, size_t *end, ShimmyReleaseName *out)
{
    Span token;
    if (!peel(file_name, end, &token) || !arch_token(token, &out->arch)) {
        return SHIMMY_REL_ERR_ARCH;
    }
    if (!peel(file_name, end, &token) || !platform_token(token, &out->platform)) {
        return SHIMMY_REL_ERR_PLATFORM;
    }
    return SHIMMY_REL_OK;
}

/** A name with no kind. Only the short Android form Product-1.2.3-Android-universal.apk is taken. */
static ShimmyReleaseError parse_bare(const char *file_name, size_t *end, Span head, ShimmyReleaseName *out)
{
    ShimmyReleaseArch spare;
    Span token;
    if (!arch_token(head, &spare)) {
        return SHIMMY_REL_ERR_KIND;
    }
    if (!peel(file_name, end, &token) || !platform_token(token, &out->platform)) {
        return SHIMMY_REL_ERR_PLATFORM;
    }
    if (out->platform != SHIMMY_REL_ANDROID || spare != SHIMMY_REL_UNIVERSAL || out->ext != SHIMMY_REL_APK) {
        return SHIMMY_REL_ERR_MISSING_KIND;
    }
    out->kind = SHIMMY_REL_INSTALLER;
    out->arch = SHIMMY_REL_UNIVERSAL;
    return SHIMMY_REL_OK;
}

/** Reads everything after the version and moves *end to where the version ends. */
static ShimmyReleaseError parse_traits(const char *file_name, size_t *end, ShimmyReleaseName *out)
{
    /* Kind and extension: the text after the last hyphen, split at its first dot. */
    Span tail;
    if (!peel(file_name, end, &tail)) {
        return SHIMMY_REL_ERR_FORMAT;
    }
    const char *dot = memchr(tail.at, '.', tail.len);
    if (!dot) {
        return SHIMMY_REL_ERR_FORMAT;
    }
    Span head = {tail.at, (size_t)(dot - tail.at)};
    Span extension = {dot + 1, tail.len - head.len - 1};
    if (!ext_token(extension, &out->ext)) {
        return SHIMMY_REL_ERR_EXT;
    }
    if (ci_equal(head.at, head.len, k_kind[SHIMMY_REL_INSTALLER])) {
        out->kind = SHIMMY_REL_INSTALLER;
        return parse_with_kind(file_name, end, out);
    }
    if (ci_equal(head.at, head.len, k_kind[SHIMMY_REL_PORTABLE])) {
        out->kind = SHIMMY_REL_PORTABLE;
        return parse_with_kind(file_name, end, out);
    }
    return parse_bare(file_name, end, head, out);
}

/** Splits product and version: the version starts at the first hyphen that a digit follows. */
static ShimmyReleaseError parse_product(const char *file_name, size_t end, ShimmyReleaseName *out)
{
    size_t split = 0;
    bool found = false;
    for (size_t i = 0; i + 1 < end; ++i) {
        if (file_name[i] == '-' && isdigit((unsigned char)file_name[i + 1])) {
            split = i;
            found = true;
            break;
        }
    }
    if (!found) {
        return SHIMMY_REL_ERR_VERSION;
    }
    if (!product_span_ok(file_name, split)) {
        return SHIMMY_REL_ERR_PRODUCT;
    }
    if (!version_span_ok(file_name + split + 1, end - split - 1)) {
        return SHIMMY_REL_ERR_VERSION;
    }
    out->product = file_name;
    out->product_len = split;
    out->version = file_name + split + 1;
    out->version_len = end - split - 1;
    return SHIMMY_REL_OK;
}

ShimmyReleaseError shimmy_release_parse(const char *file_name, ShimmyReleaseName *out)
{
    if (!file_name || !*file_name || !out) {
        return SHIMMY_REL_ERR_ARGUMENT;
    }
    memset(out, 0, sizeof *out);
    size_t end = strlen(file_name);
    if (strchr(file_name, '/') || strchr(file_name, '\\')) {
        return SHIMMY_REL_ERR_FORMAT;
    }

    ShimmyReleaseName found;
    memset(&found, 0, sizeof found);
    ShimmyReleaseError error = parse_traits(file_name, &end, &found);
    if (error != SHIMMY_REL_OK) {
        return error;
    }
    ShimmyReleaseArch want;
    if (!arch_for(found.platform, found.arch, &want) || want != found.arch) {
        return SHIMMY_REL_ERR_ARCH;
    }
    if (!combo_ok(found.platform, found.kind, found.ext)) {
        return SHIMMY_REL_ERR_EXT;
    }
    error = parse_product(file_name, end, &found);
    if (error == SHIMMY_REL_OK) {
        *out = found;
    }
    return error;
}

const char *shimmy_release_error_text(ShimmyReleaseError error)
{
    switch (error) {
    case SHIMMY_REL_OK: return "ok";
    case SHIMMY_REL_ERR_ARGUMENT: return MISSING_INPUT;
    case SHIMMY_REL_ERR_PRODUCT: return "bad product name";
    case SHIMMY_REL_ERR_VERSION: return "bad version";
    case SHIMMY_REL_ERR_PLATFORM: return "unknown platform";
    case SHIMMY_REL_ERR_ARCH: return "unknown or wrong architecture";
    case SHIMMY_REL_ERR_MISSING_KIND: return "desktop names need an Installer or Portable moniker";
    case SHIMMY_REL_ERR_KIND: return "unknown kind, expected Installer or Portable";
    case SHIMMY_REL_ERR_EXT: return "extension does not fit the platform and kind";
    case SHIMMY_REL_ERR_FORMAT: return "not Product-Version-Platform-Arch-Kind.Ext";
    }
    return UNKNOWN_ERROR;
}

const char *shimmy_release_checksums_name(void)
{
    return "SHA256SUMS";
}

bool shimmy_release_is_checksums(const char *file_name)
{
    return file_name && strcmp(file_name, "SHA256SUMS") == 0;
}

/* ---- globs ----------------------------------------------------------------------------------------------- */

size_t shimmy_release_glob(ShimmyReleasePlatform platform, ShimmyReleaseArch arch, ShimmyReleaseKind kind,
                           ShimmyReleaseExt ext, char *out, size_t cap, ShimmyReleaseError *error)
{
    ShimmyReleaseError local;
    ShimmyReleaseName spec;
    ShimmyReleaseArch real;
    if (!error) {
        error = &local;
    }
    *error = SHIMMY_REL_OK;
    memset(&spec, 0, sizeof spec);
    spec.platform = platform;
    spec.kind = kind;
    spec.ext = ext;
    if (!enums_ok(&spec, error)) {
        return 0;
    }
    if (!arch_for(platform, arch, &real)) {
        *error = SHIMMY_REL_ERR_ARCH;
        return 0;
    }
    Out o = {out, cap, 0};
    out_str(&o, "*-");
    out_str(&o, k_platform[platform]);
    out_str(&o, "-");
    out_str(&o, k_arch[real]);
    out_str(&o, "-");
    out_str(&o, k_kind[kind]);
    out_str(&o, ".");
    out_str(&o, k_ext[ext]);
    return out_done(&o);
}

bool shimmy_release_glob_match(const char *glob, const char *name)
{
    if (!glob || !name) {
        return false;
    }
    const char *star = NULL;
    const char *resume = NULL;
    while (*name) {
        if (*glob == '*') {
            star = glob++;
            resume = name;
        } else if (*glob == '?' || *glob == *name) {
            ++glob;
            ++name;
        } else if (star) {
            glob = star + 1;
            name = ++resume;
        } else {
            return false;
        }
    }
    while (*glob == '*') {
        ++glob;
    }
    return *glob == '\0';
}

/* ---- SHA-256 --------------------------------------------------------------------------------------------- */

/** The sizes of the SHA-256 schedule, state and padding, after FIPS 180-4. */
enum {
    SHA_ROUNDS = 64,
    SHA_INPUT_WORDS = 16,
    SHA_WORD_BYTES = 4,
    SHA_LAG_FAR = 16,
    SHA_LAG_NEAR = 15,
    SHA_LAG_MIDDLE = 7,
    SHA_LENGTH_AT = 56,
    SHA_LENGTH_BYTES = 8
};

/** The places of the eight working variables. */
enum { SHA_A, SHA_B, SHA_C, SHA_D, SHA_E, SHA_F, SHA_G, SHA_H };

static const unsigned WORD_BITS = 32u;
static const unsigned BYTE_BITS = 8u;
static const unsigned NIBBLE_BITS = 4u;
static const unsigned NIBBLE_MASK = 15u;
static const uint8_t SHA_PAD_FIRST = 0x80;
static const unsigned SCHEDULE_NEAR[] = {7u, 18u, 3u};
static const unsigned SCHEDULE_FAR[] = {17u, 19u, 10u};
static const unsigned SUM_E[] = {6u, 11u, 25u};
static const unsigned SUM_A[] = {2u, 13u, 22u};

static const uint32_t k_sha[SHA_ROUNDS] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};

/** Rotates a word right. */
static uint32_t rotr(uint32_t x, unsigned n)
{
    return (x >> n) | (x << (WORD_BITS - n));
}

/** The message schedule mix: two rotations and a shift. */
static uint32_t small_sigma(uint32_t x, const unsigned *by)
{
    return rotr(x, by[0]) ^ rotr(x, by[1]) ^ (x >> by[2]);
}

/** The round mix: three rotations. */
static uint32_t big_sigma(uint32_t x, const unsigned *by)
{
    return rotr(x, by[0]) ^ rotr(x, by[1]) ^ rotr(x, by[2]);
}

/** Runs one compression round over the working variables. */
static void sha_round(uint32_t *v, uint32_t input)
{
    uint32_t choose = (v[SHA_E] & v[SHA_F]) ^ (~v[SHA_E] & v[SHA_G]);
    uint32_t majority = (v[SHA_A] & v[SHA_B]) ^ (v[SHA_A] & v[SHA_C]) ^ (v[SHA_B] & v[SHA_C]);
    uint32_t t1 = v[SHA_H] + big_sigma(v[SHA_E], SUM_E) + choose + input;
    uint32_t t2 = big_sigma(v[SHA_A], SUM_A) + majority;
    memmove(v + 1, v, (SHIMMY_SHA256_STATE_WORDS - 1) * sizeof *v);
    v[SHA_E] += t1;
    v[SHA_A] = t1 + t2;
}

/** Compresses one 64 byte block into the state. */
static void sha_block(ShimmySha256 *ctx, const uint8_t *p)
{
    uint32_t w[SHA_ROUNDS];
    for (size_t i = 0; i < SHA_INPUT_WORDS; ++i) {
        w[i] = 0;
        for (size_t j = 0; j < SHA_WORD_BYTES; ++j) {
            w[i] = (w[i] << BYTE_BITS) | p[SHA_WORD_BYTES * i + j];
        }
    }
    for (int i = SHA_INPUT_WORDS; i < SHA_ROUNDS; ++i) {
        uint32_t s0 = small_sigma(w[i - SHA_LAG_NEAR], SCHEDULE_NEAR);
        uint32_t s1 = small_sigma(w[i - 2], SCHEDULE_FAR);
        w[i] = w[i - SHA_LAG_FAR] + s0 + w[i - SHA_LAG_MIDDLE] + s1;
    }
    uint32_t v[SHIMMY_SHA256_STATE_WORDS];
    memcpy(v, ctx->state, sizeof v);
    for (int i = 0; i < SHA_ROUNDS; ++i) {
        sha_round(v, k_sha[i] + w[i]);
    }
    for (int i = 0; i < SHIMMY_SHA256_STATE_WORDS; ++i) {
        ctx->state[i] += v[i];
    }
}

void shimmy_sha256_init(ShimmySha256 *ctx)
{
    static const uint32_t init[SHIMMY_SHA256_STATE_WORDS] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                                                             0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
    memcpy(ctx->state, init, sizeof init);
    ctx->bytes = 0;
    memset(ctx->block, 0, sizeof ctx->block);
}

/** Returns how many bytes of the current block are filled. */
static size_t sha_used(const ShimmySha256 *ctx)
{
    return (size_t)(ctx->bytes % sizeof ctx->block);
}

void shimmy_sha256_update(ShimmySha256 *ctx, const void *data, size_t size)
{
    const uint8_t *p = (const uint8_t *)data;
    while (size > 0) {
        size_t used = sha_used(ctx);
        size_t take = sizeof ctx->block - used;
        if (take > size) {
            take = size;
        }
        memcpy(ctx->block + used, p, take);
        ctx->bytes += take;
        p += take;
        size -= take;
        if (sha_used(ctx) == 0) {
            sha_block(ctx, ctx->block);
        }
    }
}

void shimmy_sha256_hex(ShimmySha256 *ctx, char hex[SHIMMY_SHA256_HEX_SIZE])
{
    static const char digits[] = "0123456789abcdef";
    uint64_t bits = ctx->bytes * BYTE_BITS;
    uint8_t pad = SHA_PAD_FIRST;
    shimmy_sha256_update(ctx, &pad, 1);
    pad = 0;
    while (sha_used(ctx) != SHA_LENGTH_AT) {
        shimmy_sha256_update(ctx, &pad, 1);
    }
    uint8_t length[SHA_LENGTH_BYTES];
    for (unsigned i = 0; i < SHA_LENGTH_BYTES; ++i) {
        length[i] = (uint8_t)(bits >> (BYTE_BITS * (SHA_LENGTH_BYTES - 1u - i)));
    }
    shimmy_sha256_update(ctx, length, SHA_LENGTH_BYTES);
    for (int i = 0; i < SHIMMY_SHA256_STATE_WORDS; ++i) {
        for (unsigned j = 0; j < SHA_WORD_BYTES; ++j) {
            uint8_t byte = (uint8_t)(ctx->state[i] >> (BYTE_BITS * (SHA_WORD_BYTES - 1u - j)));
            char *pair = hex + (size_t)(SHA_WORD_BYTES * i + (int)j) * 2;
            pair[0] = digits[byte >> NIBBLE_BITS];
            pair[1] = digits[byte & NIBBLE_MASK];
        }
    }
    hex[SHIMMY_SHA256_HEX_SIZE - 1] = '\0';
}

/** Tells whether a character is a lower case hex digit. */
static bool is_lower_hex(char c)
{
    bool digit = c >= '0' && c <= '9';
    bool letter = c >= 'a' && c <= 'f';
    return digit || letter;
}

bool shimmy_sha256_hex_ok(const char *hex)
{
    if (!hex) {
        return false;
    }
    size_t i = 0;
    for (; hex[i]; ++i) {
        if (!is_lower_hex(hex[i])) {
            return false;
        }
    }
    return i == SHIMMY_SHA256_HEX_SIZE - 1;
}

/** The control characters a name may not hold. */
enum { NAME_CONTROL_END = 0x20, NAME_DELETE = 0x7f };

/** Tells whether a file name can stand in a checksum list and a table. */
static bool name_ok(const char *name)
{
    if (!name || !*name) {
        return false;
    }
    for (const unsigned char *p = (const unsigned char *)name; *p; ++p) {
        if (*p < NAME_CONTROL_END || *p == NAME_DELETE) {
            return false;
        }
        if (*p == '`' || *p == '|') {
            return false;
        }
    }
    return true;
}

/** Tells whether every file has a usable name and digest, and which one does not. */
static bool rows_ok(const ShimmyScanFile *files, size_t count, size_t *bad_index)
{
    for (size_t i = 0; i < count; ++i) {
        if (!name_ok(files[i].name) || !shimmy_sha256_hex_ok(files[i].sha256)) {
            if (bad_index) {
                *bad_index = i;
            }
            return false;
        }
    }
    return true;
}

size_t shimmy_release_checksum_line(const char *hex, const char *file_name, char *out, size_t cap)
{
    if (!shimmy_sha256_hex_ok(hex) || !name_ok(file_name)) {
        return 0;
    }
    Out o = {out, cap, 0};
    out_str(&o, hex);
    out_str(&o, "  ");
    out_str(&o, file_name);
    out_str(&o, "\n");
    return out_done(&o);
}

/* ---- attestation receipt --------------------------------------------------------------------------------- */

/** Compares the start of a line to a prefix without regard to ASCII case. */
static bool has_prefix_ci(const char *line, size_t len, const char *prefix)
{
    size_t n = strlen(prefix);
    if (len < n) {
        return false;
    }
    for (size_t i = 0; i < n; ++i) {
        if (tolower((unsigned char)line[i]) != tolower((unsigned char)prefix[i])) {
            return false;
        }
    }
    return true;
}

/** A line of text with no trailing white space. */
static bool next_line(const char **cursor, Span *line)
{
    if (!**cursor) {
        return false;
    }
    const char *nl = strchr(*cursor, '\n');
    size_t n = nl ? (size_t)(nl - *cursor) : strlen(*cursor);
    line->at = *cursor;
    *cursor = nl ? nl + 1 : *cursor + n;
    while (n > 0 && isspace((unsigned char)line->at[n - 1])) {
        --n;
    }
    line->len = n;
    return true;
}

/** Whether a line holds a non empty value after a label such as Attestation: */
static bool has_value(Span line, const char *label)
{
    if (!has_prefix_ci(line.at, line.len, label)) {
        return false;
    }
    for (size_t i = strlen(label); i < line.len; ++i) {
        if (!isspace((unsigned char)line.at[i])) {
            return true;
        }
    }
    return false;
}

/** Whether a line holds exactly the value 0 after a label such as Matches: */
static bool value_is_zero(Span line, const char *label)
{
    size_t i = strlen(label);
    while (i < line.len && isspace((unsigned char)line.at[i])) {
        ++i;
    }
    return line.len - i == 1 && line.at[i] == '0';
}

/** What a receipt check found, shared by both receipt kinds. */
typedef enum {
    RC_OK = 0,
    RC_ARGUMENT,
    RC_HASH,
    RC_HEADER,
    RC_ERROR,
    RC_MATCH,
    RC_FORMAT,
    RC_DIGEST,
    RC_STATUS,
    RC_MISSING,
    RC_EXTRA,
    RC_TRAILER
} ReceiptResult;

/** Where a file line keeps its digest and its name. */
enum { LINE_HEX_CHARS = SHIMMY_SHA256_HEX_SIZE - 1, LINE_NAME_AT = LINE_HEX_CHARS + 2 };

/* What the receipt said about one file. */
static const unsigned char SEEN_GOOD = 1;
static const unsigned char SEEN_OTHER_DIGEST = 2;
static const unsigned char SEEN_OTHER_STATUS = 4;
static const unsigned char SEEN_TWICE = 8;

/** One pass over a receipt. */
typedef struct {
    const ShimmyScanFile *files;
    size_t count;
    unsigned char *state; /* The SEEN bits of each file. */
    bool yarax;
    bool first; /* No line with text has been read yet. */
    bool error_line;
    bool match_line;
    bool malformed;
    bool extra;
    bool bundle;
    bool matches_zero;
    bool errors_zero;
} Receipt;

/** Takes a YARA-X line that reports errors or matches. */
static bool take_scan_line(Receipt *r, Span line)
{
    if (has_prefix_ci(line.at, line.len, "errors:")) {
        if (value_is_zero(line, "errors:")) {
            r->errors_zero = true;
        } else {
            r->error_line = true;
        }
        return true;
    }
    if (has_prefix_ci(line.at, line.len, "match:")) {
        r->match_line = true;
        return true;
    }
    if (has_prefix_ci(line.at, line.len, "matches:")) {
        if (value_is_zero(line, "matches:")) {
            r->matches_zero = true;
        } else {
            r->match_line = true;
        }
        return true;
    }
    return false;
}

/** Takes a line that is about the whole receipt and no single file. */
static bool take_summary(Receipt *r, Span line)
{
    if (has_prefix_ci(line.at, line.len, "error:")) {
        r->error_line = true;
        return true;
    }
    if (r->yarax) {
        return take_scan_line(r, line);
    }
    if (has_value(line, "Attestation:") || has_value(line, "Bundle:")) {
        r->bundle = true;
        return true;
    }
    return false;
}

/** The digest, name and status of one file line. */
typedef struct {
    const char *hex;
    Span name;
    Span status;
} FileLine;

/** Records what a file line says about each file of that name. */
static void mark_files(Receipt *r, const FileLine *said)
{
    const char *ok_status = r->yarax ? "clean" : "verified";
    size_t status_want = strlen(ok_status);
    bool listed = false;
    for (size_t i = 0; i < r->count; ++i) {
        const ShimmyScanFile *file = &r->files[i];
        if (strlen(file->name) != said->name.len || memcmp(file->name, said->name.at, said->name.len) != 0) {
            continue;
        }
        listed = true;
        if (r->state[i] & SEEN_GOOD) {
            r->state[i] |= SEEN_TWICE;
        }
        if (strcmp(file->sha256, said->hex) != 0) {
            r->state[i] |= SEEN_OTHER_DIGEST;
        } else if (said->status.len != status_want || memcmp(said->status.at, ok_status, status_want) != 0) {
            r->state[i] |= SEEN_OTHER_STATUS;
        } else {
            r->state[i] |= SEEN_GOOD;
        }
    }
    if (!listed) {
        r->extra = true;
    }
}

/** Tells whether two spaces stand right before a place of a line. */
static bool two_spaces_before(const char *line, size_t at)
{
    return line[at - 1] == ' ' && line[at - 2] == ' ';
}

/** Takes a line that lists one file. Any other line is left alone. */
static void take_file_line(Receipt *r, Span line)
{
    if (!(line.len > LINE_NAME_AT && line.at[LINE_HEX_CHARS] == ' ' && line.at[LINE_HEX_CHARS + 1] == ' ')) {
        return;
    }
    char hex[SHIMMY_SHA256_HEX_SIZE];
    memcpy(hex, line.at, LINE_HEX_CHARS);
    hex[LINE_HEX_CHARS] = '\0';
    if (!shimmy_sha256_hex_ok(hex)) {
        return; /* not a file line */
    }
    /* The name runs to the last two spaces, the status follows them. */
    size_t split = line.len;
    while (split > LINE_NAME_AT && !two_spaces_before(line.at, split)) {
        --split;
    }
    if (split <= LINE_NAME_AT + 2) {
        r->malformed = true;
        return;
    }
    FileLine said = {hex, {line.at + LINE_NAME_AT, split - 2 - LINE_NAME_AT}, {line.at + split, line.len - split}};
    mark_files(r, &said);
}

/** Reads every line. False when the first line with text is not the header. */
static bool read_receipt(Receipt *r, const char *receipt)
{
    const char *header = r->yarax ? SHIMMY_YARAX_SCANNER : SHIMMY_ATTEST_PROVIDER;
    size_t header_len = strlen(header);
    const char *cursor = receipt;
    Span line;
    while (next_line(&cursor, &line)) {
        if (line.len == 0) {
            continue;
        }
        if (r->first) {
            r->first = false;
            if (line.len != header_len || memcmp(line.at, header, header_len) != 0) {
                return false;
            }
            continue;
        }
        if (!take_summary(r, line)) {
            take_file_line(r, line);
        }
    }
    return true;
}

/** What the lines say about the receipt as a whole. */
static ReceiptResult line_result(const Receipt *r)
{
    if (r->first) {
        return RC_HEADER;
    }
    if (r->error_line) {
        return RC_ERROR;
    }
    if (r->match_line) {
        return RC_MATCH;
    }
    return r->malformed ? RC_FORMAT : RC_OK;
}

/** What the receipt says about one file. */
static ReceiptResult file_result(unsigned char state, bool yarax)
{
    if (state & SEEN_OTHER_DIGEST) {
        return RC_DIGEST;
    }
    if (state & SEEN_OTHER_STATUS) {
        return RC_STATUS;
    }
    if (!(state & SEEN_GOOD)) {
        return RC_MISSING;
    }
    if (yarax && (state & SEEN_TWICE)) {
        return RC_FORMAT;
    }
    return RC_OK;
}

/** Judges a read receipt: its lines first, then each file, then what closes it. */
static ReceiptResult judge_receipt(const Receipt *r, size_t *bad_index)
{
    ReceiptResult result = line_result(r);
    for (size_t i = 0; result == RC_OK && i < r->count; ++i) {
        result = file_result(r->state[i], r->yarax);
        if (result != RC_OK && bad_index) {
            *bad_index = i;
        }
    }
    if (result != RC_OK) {
        return result;
    }
    if (r->yarax && r->extra) {
        return RC_EXTRA;
    }
    bool closed = r->bundle;
    if (r->yarax) {
        closed = r->matches_zero && r->errors_zero;
    }
    return closed ? RC_OK : RC_TRAILER;
}

/** One checker for both receipts. A YARA-X receipt (yarax true) must also close with Matches: 0 and Errors: 0 and
 * list no file outside the release. An attestation receipt must hold a non empty Attestation: or Bundle: line. */
static ReceiptResult receipt_verify(const char *receipt, const ShimmyScanFile *files, size_t count,
                                    size_t *bad_index, bool yarax)
{
    if (!receipt || !files || count == 0) {
        return RC_ARGUMENT;
    }
    if (!rows_ok(files, count, bad_index)) {
        return RC_HASH;
    }
    unsigned char *state = (unsigned char *)calloc(count, 1);
    if (!state) {
        return RC_ARGUMENT;
    }
    Receipt r = {.files = files, .count = count, .state = state, .yarax = yarax, .first = true};
    ReceiptResult result = RC_HEADER;
    if (read_receipt(&r, receipt)) {
        result = judge_receipt(&r, bad_index);
    }
    free(state);
    return result;
}

ShimmyYaraxError shimmy_yarax_verify(const char *receipt, const ShimmyScanFile *files, size_t count,
                                     size_t *bad_index)
{
    switch (receipt_verify(receipt, files, count, bad_index, true)) {
    case RC_OK: return SHIMMY_YARAX_OK;
    case RC_HASH: return SHIMMY_YARAX_ERR_HASH;
    case RC_HEADER: return SHIMMY_YARAX_ERR_SCANNER;
    case RC_ERROR: return SHIMMY_YARAX_ERR_ERROR;
    case RC_MATCH: return SHIMMY_YARAX_ERR_MATCH;
    case RC_FORMAT: return SHIMMY_YARAX_ERR_FORMAT;
    case RC_DIGEST: return SHIMMY_YARAX_ERR_DIGEST;
    case RC_STATUS: return SHIMMY_YARAX_ERR_STATUS;
    case RC_MISSING: return SHIMMY_YARAX_ERR_MISSING;
    case RC_EXTRA: return SHIMMY_YARAX_ERR_EXTRA;
    case RC_TRAILER: return SHIMMY_YARAX_ERR_SUMMARY;
    case RC_ARGUMENT: break;
    }
    return SHIMMY_YARAX_ERR_ARGUMENT;
}

ShimmyAttestError shimmy_attestation_verify(const char *receipt, const ShimmyScanFile *files, size_t count,
                                            size_t *bad_index)
{
    switch (receipt_verify(receipt, files, count, bad_index, false)) {
    case RC_OK: return SHIMMY_ATTEST_OK;
    case RC_HASH: return SHIMMY_ATTEST_ERR_HASH;
    case RC_HEADER: return SHIMMY_ATTEST_ERR_PROVIDER;
    case RC_ERROR: return SHIMMY_ATTEST_ERR_ERROR;
    case RC_FORMAT: return SHIMMY_ATTEST_ERR_FORMAT;
    case RC_DIGEST: return SHIMMY_ATTEST_ERR_DIGEST;
    case RC_STATUS: return SHIMMY_ATTEST_ERR_STATUS;
    case RC_MISSING: return SHIMMY_ATTEST_ERR_MISSING;
    case RC_TRAILER: return SHIMMY_ATTEST_ERR_BUNDLE;
    case RC_MATCH:
    case RC_EXTRA:
    case RC_ARGUMENT: break;
    }
    return SHIMMY_ATTEST_ERR_ARGUMENT;
}

const char *shimmy_yarax_error_text(ShimmyYaraxError error)
{
    switch (error) {
    case SHIMMY_YARAX_OK: return "ok";
    case SHIMMY_YARAX_ERR_ARGUMENT: return MISSING_INPUT;
    case SHIMMY_YARAX_ERR_HASH: return BAD_FILE;
    case SHIMMY_YARAX_ERR_SCANNER: return "the receipt does not open with the scanner header";
    case SHIMMY_YARAX_ERR_ERROR: return "the scan reported an error";
    case SHIMMY_YARAX_ERR_MATCH: return "a rule matched";
    case SHIMMY_YARAX_ERR_FORMAT: return "a file line is not digest, name and status, or a file is listed twice";
    case SHIMMY_YARAX_ERR_DIGEST: return "a file is listed with another digest";
    case SHIMMY_YARAX_ERR_STATUS: return "a file is not clean";
    case SHIMMY_YARAX_ERR_MISSING: return "a file is not in the receipt";
    case SHIMMY_YARAX_ERR_EXTRA: return "the receipt lists a file that is not in the release";
    case SHIMMY_YARAX_ERR_SUMMARY: return "the receipt lacks Matches: 0 or Errors: 0";
    }
    return UNKNOWN_ERROR;
}

const char *shimmy_attestation_error_text(ShimmyAttestError error)
{
    switch (error) {
    case SHIMMY_ATTEST_OK: return "ok";
    case SHIMMY_ATTEST_ERR_ARGUMENT: return MISSING_INPUT;
    case SHIMMY_ATTEST_ERR_HASH: return BAD_FILE;
    case SHIMMY_ATTEST_ERR_PROVIDER: return "the receipt does not open with the provider header";
    case SHIMMY_ATTEST_ERR_ERROR: return "the receipt holds an error line";
    case SHIMMY_ATTEST_ERR_FORMAT: return "a file line is not digest, name and status";
    case SHIMMY_ATTEST_ERR_DIGEST: return "a file is listed with another digest";
    case SHIMMY_ATTEST_ERR_STATUS: return "a file is not verified";
    case SHIMMY_ATTEST_ERR_MISSING: return "a file is not in the receipt";
    case SHIMMY_ATTEST_ERR_BUNDLE: return "the receipt has no attestation bundle or id";
    }
    return UNKNOWN_ERROR;
}

const char *shimmy_scan_error_text(ShimmyScanError error)
{
    switch (error) {
    case SHIMMY_SCAN_OK: return "ok";
    case SHIMMY_SCAN_ERR_ARGUMENT: return "missing or refused input";
    case SHIMMY_SCAN_ERR_HASH: return BAD_FILE;
    }
    return UNKNOWN_ERROR;
}

/* ---- scan table ------------------------------------------------------------------------------------------ */

/** Tells whether a badge image address can stand bare in Markdown. */
static bool badge_ok(const char *url)
{
    static const char scheme[] = "https://";
    if (!url || strncmp(url, scheme, sizeof scheme - 1) != 0 || url[sizeof scheme - 1] == '\0') {
        return false;
    }
    for (const unsigned char *p = (const unsigned char *)url; *p; ++p) {
        if (*p <= NAME_CONTROL_END || *p == NAME_DELETE || strchr("()[]<>\"", *p)) {
            return false;
        }
    }
    return true;
}

size_t shimmy_scan_table(const ShimmyScanFile *files, size_t count, const char *badge_url, char *out, size_t cap,
                         ShimmyScanError *error, size_t *bad_index)
{
    ShimmyScanError local;
    if (!error) {
        error = &local;
    }
    *error = SHIMMY_SCAN_OK;
    if (!files || count == 0 || !badge_ok(badge_url)) {
        *error = SHIMMY_SCAN_ERR_ARGUMENT;
        return 0;
    }
    if (!rows_ok(files, count, bad_index)) {
        *error = SHIMMY_SCAN_ERR_HASH;
        return 0;
    }
    Out o = {out, cap, 0};
    out_str(&o, "| File | Result | SHA-256 |\n| --- | --- | --- |\n");
    for (size_t i = 0; i < count; ++i) {
        out_str(&o, "| `");
        out_str(&o, files[i].name);
        out_str(&o, "` | ![Clean](");
        out_str(&o, badge_url);
        out_str(&o, ") | `");
        out_str(&o, files[i].sha256);
        out_str(&o, "` |\n");
    }
    return out_done(&o);
}
