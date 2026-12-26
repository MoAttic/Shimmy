/* SPDX-License-Identifier: MIT */
#include "shimmy/release.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

/* ---- output ---------------------------------------------------------------------------------------------- */

typedef struct {
    char *buf;
    size_t cap;
    size_t len;
} Out;

static void out_put(Out *o, const char *text, size_t n)
{
    if (o->buf && o->cap > 0 && o->len + 1 < o->cap) {
        size_t room = o->cap - 1 - o->len;
        memcpy(o->buf + o->len, text, n < room ? n : room);
    }
    o->len += n;
}

static void out_str(Out *o, const char *text)
{
    out_put(o, text, strlen(text));
}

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
static const char *const k_ext[] = {"exe", "zip", "run", "tar.gz", "AppImage", "apk"};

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

static bool combo_ok(ShimmyReleasePlatform platform, ShimmyReleaseKind kind, ShimmyReleaseExt ext)
{
    switch (platform) {
    case SHIMMY_REL_WINDOWS:
        return kind == SHIMMY_REL_INSTALLER ? ext == SHIMMY_REL_EXE : ext == SHIMMY_REL_ZIP;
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

/* The arch a name carries: Android is always universal and desktop never is. */
static bool arch_for(ShimmyReleasePlatform platform, ShimmyReleaseArch arch, ShimmyReleaseArch *out)
{
    if (platform == SHIMMY_REL_ANDROID) {
        *out = SHIMMY_REL_UNIVERSAL;
        return true;
    }
    *out = arch;
    return arch == SHIMMY_REL_X86_64 || arch == SHIMMY_REL_X86 || arch == SHIMMY_REL_ARM64 || arch == SHIMMY_REL_ARMV7;
}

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
    if ((int)s->ext < 0 || (int)s->ext > SHIMMY_REL_APK || !combo_ok(s->platform, s->kind, s->ext)) {
        *error = SHIMMY_REL_ERR_EXT;
        return false;
    }
    return true;
}

/* ---- product and version --------------------------------------------------------------------------------- */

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
        if (c == '-' && i + 1 < n && !isdigit((unsigned char)p[i + 1]) && p[i + 1] != '-') {
            continue;
        }
        return false;
    }
    return true;
}

static bool version_span_ok(const char *v, size_t n)
{
    if (!v || n == 0 || !isdigit((unsigned char)v[0])) {
        return false;
    }
    for (size_t i = 0; i < n; ++i) {
        unsigned char c = (unsigned char)v[i];
        if (!(isalnum(c) || c == '.' || c == '+' || c == '_' || c == '-')) {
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

/* The last hyphen separated token before *end. Moves *end to the hyphen. */
static bool peel(const char *s, size_t *end, const char **token, size_t *token_len)
{
    size_t i = *end;
    while (i > 0 && s[i - 1] != '-') {
        --i;
    }
    if (i == 0) {
        return false;
    }
    *token = s + i;
    *token_len = *end - i;
    *end = i - 1;
    return true;
}

static bool arch_token(const char *t, size_t n, ShimmyReleaseArch *arch)
{
    if (ci_equal(t, n, "x86_64") || ci_equal(t, n, "x64") || ci_equal(t, n, "amd64")) {
        *arch = SHIMMY_REL_X86_64;
        return true;
    }
    if (ci_equal(t, n, "x86") || ci_equal(t, n, "i386") || ci_equal(t, n, "i686") || ci_equal(t, n, "win32")) {
        *arch = SHIMMY_REL_X86;
        return true;
    }
    if (ci_equal(t, n, "arm64") || ci_equal(t, n, "aarch64")) {
        *arch = SHIMMY_REL_ARM64;
        return true;
    }
    if (ci_equal(t, n, "armv7") || ci_equal(t, n, "armhf") || ci_equal(t, n, "arm")) {
        *arch = SHIMMY_REL_ARMV7;
        return true;
    }
    if (ci_equal(t, n, "universal")) {
        *arch = SHIMMY_REL_UNIVERSAL;
        return true;
    }
    return false;
}

static bool platform_token(const char *t, size_t n, ShimmyReleasePlatform *platform)
{
    for (int i = 0; i <= SHIMMY_REL_ANDROID; ++i) {
        if (ci_equal(t, n, k_platform[i])) {
            *platform = (ShimmyReleasePlatform)i;
            return true;
        }
    }
    return false;
}

static bool ext_token(const char *t, size_t n, ShimmyReleaseExt *ext)
{
    for (int i = 0; i <= SHIMMY_REL_APK; ++i) {
        if (ci_equal(t, n, k_ext[i])) {
            *ext = (ShimmyReleaseExt)i;
            return true;
        }
    }
    return false;
}

ShimmyReleaseError shimmy_release_parse(const char *file_name, ShimmyReleaseName *out)
{
    if (!file_name || !*file_name || !out) {
        return SHIMMY_REL_ERR_ARGUMENT;
    }
    memset(out, 0, sizeof *out);
    size_t len = strlen(file_name);
    if (strchr(file_name, '/') || strchr(file_name, '\\')) {
        return SHIMMY_REL_ERR_FORMAT;
    }

    /* Kind and extension: the text after the last hyphen, split at its first dot. */
    size_t end = len;
    const char *tail;
    size_t tail_len;
    if (!peel(file_name, &end, &tail, &tail_len)) {
        return SHIMMY_REL_ERR_FORMAT;
    }
    const char *dot = memchr(tail, '.', tail_len);
    if (!dot) {
        return SHIMMY_REL_ERR_FORMAT;
    }
    const char *head = tail;
    size_t head_len = (size_t)(dot - tail);
    ShimmyReleaseExt ext;
    if (!ext_token(dot + 1, tail_len - head_len - 1, &ext)) {
        return SHIMMY_REL_ERR_EXT;
    }

    ShimmyReleaseKind kind = SHIMMY_REL_INSTALLER;
    ShimmyReleaseArch arch = SHIMMY_REL_X86_64;
    ShimmyReleasePlatform platform = SHIMMY_REL_WINDOWS;
    const char *token;
    size_t token_len;
    bool has_kind = true;
    if (ci_equal(head, head_len, k_kind[SHIMMY_REL_INSTALLER])) {
        kind = SHIMMY_REL_INSTALLER;
    } else if (ci_equal(head, head_len, k_kind[SHIMMY_REL_PORTABLE])) {
        kind = SHIMMY_REL_PORTABLE;
    } else {
        has_kind = false;
    }

    if (has_kind) {
        if (!peel(file_name, &end, &token, &token_len) || !arch_token(token, token_len, &arch)) {
            return SHIMMY_REL_ERR_ARCH;
        }
        if (!peel(file_name, &end, &token, &token_len) || !platform_token(token, token_len, &platform)) {
            return SHIMMY_REL_ERR_PLATFORM;
        }
    } else {
        /* A name with no kind. Only the short Android form Product-1.2.3-Android-universal.apk is taken. */
        ShimmyReleaseArch spare;
        if (!arch_token(head, head_len, &spare)) {
            return SHIMMY_REL_ERR_KIND;
        }
        if (!peel(file_name, &end, &token, &token_len) || !platform_token(token, token_len, &platform)) {
            return SHIMMY_REL_ERR_PLATFORM;
        }
        if (platform != SHIMMY_REL_ANDROID || spare != SHIMMY_REL_UNIVERSAL || ext != SHIMMY_REL_APK) {
            return SHIMMY_REL_ERR_MISSING_KIND;
        }
        arch = SHIMMY_REL_UNIVERSAL;
    }

    ShimmyReleaseArch want;
    if (!arch_for(platform, arch, &want) || want != arch) {
        return SHIMMY_REL_ERR_ARCH;
    }
    if (!combo_ok(platform, kind, ext)) {
        return SHIMMY_REL_ERR_EXT;
    }

    /* Product and version: the version starts at the first hyphen that a digit follows. */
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
    out->platform = platform;
    out->arch = arch;
    out->kind = kind;
    out->ext = ext;
    return SHIMMY_REL_OK;
}

const char *shimmy_release_error_text(ShimmyReleaseError error)
{
    switch (error) {
    case SHIMMY_REL_OK: return "ok";
    case SHIMMY_REL_ERR_ARGUMENT: return "missing input";
    case SHIMMY_REL_ERR_PRODUCT: return "bad product name";
    case SHIMMY_REL_ERR_VERSION: return "bad version";
    case SHIMMY_REL_ERR_PLATFORM: return "unknown platform";
    case SHIMMY_REL_ERR_ARCH: return "unknown or wrong architecture";
    case SHIMMY_REL_ERR_MISSING_KIND: return "desktop names need an Installer or Portable moniker";
    case SHIMMY_REL_ERR_KIND: return "unknown kind, expected Installer or Portable";
    case SHIMMY_REL_ERR_EXT: return "extension does not fit the platform and kind";
    case SHIMMY_REL_ERR_FORMAT: return "not Product-Version-Platform-Arch-Kind.Ext";
    }
    return "unknown error";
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

static const uint32_t k_sha[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};

static uint32_t rotr(uint32_t x, unsigned n)
{
    return (x >> n) | (x << (32u - n));
}

static void sha_block(ShimmySha256 *ctx, const uint8_t *p)
{
    uint32_t w[64];
    for (size_t i = 0; i < 16; ++i) {
        w[i] = ((uint32_t)p[4 * i] << 24) | ((uint32_t)p[4 * i + 1] << 16) | ((uint32_t)p[4 * i + 2] << 8) |
               (uint32_t)p[4 * i + 3];
    }
    for (int i = 16; i < 64; ++i) {
        uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = ctx->state[0], b = ctx->state[1], c = ctx->state[2], d = ctx->state[3];
    uint32_t e = ctx->state[4], f = ctx->state[5], g = ctx->state[6], h = ctx->state[7];
    for (int i = 0; i < 64; ++i) {
        uint32_t t1 = h + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + k_sha[i] + w[i];
        uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    ctx->state[0] += a;
    ctx->state[1] += b;
    ctx->state[2] += c;
    ctx->state[3] += d;
    ctx->state[4] += e;
    ctx->state[5] += f;
    ctx->state[6] += g;
    ctx->state[7] += h;
}

void shimmy_sha256_init(ShimmySha256 *ctx)
{
    static const uint32_t init[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                                     0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
    memcpy(ctx->state, init, sizeof init);
    ctx->bytes = 0;
    memset(ctx->block, 0, sizeof ctx->block);
}

void shimmy_sha256_update(ShimmySha256 *ctx, const void *data, size_t size)
{
    const uint8_t *p = (const uint8_t *)data;
    while (size > 0) {
        size_t used = (size_t)(ctx->bytes % 64u);
        size_t take = 64u - used;
        if (take > size) {
            take = size;
        }
        memcpy(ctx->block + used, p, take);
        ctx->bytes += take;
        p += take;
        size -= take;
        if ((ctx->bytes % 64u) == 0) {
            sha_block(ctx, ctx->block);
        }
    }
}

void shimmy_sha256_hex(ShimmySha256 *ctx, char hex[65])
{
    static const char digits[] = "0123456789abcdef";
    uint64_t bits = ctx->bytes * 8u;
    uint8_t pad = 0x80;
    shimmy_sha256_update(ctx, &pad, 1);
    pad = 0;
    while ((ctx->bytes % 64u) != 56u) {
        shimmy_sha256_update(ctx, &pad, 1);
    }
    uint8_t length[8];
    for (int i = 0; i < 8; ++i) {
        length[i] = (uint8_t)(bits >> (56u - 8u * (unsigned)i));
    }
    shimmy_sha256_update(ctx, length, 8);
    for (int i = 0; i < 8; ++i) {
        for (int j = 0; j < 4; ++j) {
            uint8_t byte = (uint8_t)(ctx->state[i] >> (24u - 8u * (unsigned)j));
            hex[8 * i + 2 * j] = digits[byte >> 4];
            hex[8 * i + 2 * j + 1] = digits[byte & 15u];
        }
    }
    hex[64] = '\0';
}

bool shimmy_sha256_hex_ok(const char *hex)
{
    if (!hex) {
        return false;
    }
    size_t i = 0;
    for (; hex[i]; ++i) {
        if (!((hex[i] >= '0' && hex[i] <= '9') || (hex[i] >= 'a' && hex[i] <= 'f'))) {
            return false;
        }
    }
    return i == 64;
}

static bool name_ok(const char *name)
{
    if (!name || !*name) {
        return false;
    }
    for (const unsigned char *p = (const unsigned char *)name; *p; ++p) {
        if (*p < 0x20 || *p == 0x7f || *p == '`' || *p == '|') {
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

/* A line of text with no trailing white space. */
static bool next_line(const char **cursor, const char **line, size_t *len)
{
    if (!**cursor) {
        return false;
    }
    const char *nl = strchr(*cursor, '\n');
    size_t n = nl ? (size_t)(nl - *cursor) : strlen(*cursor);
    *line = *cursor;
    *cursor = nl ? nl + 1 : *cursor + n;
    while (n > 0 && isspace((unsigned char)(*line)[n - 1])) {
        --n;
    }
    *len = n;
    return true;
}

/* Whether a line holds a non empty value after a label such as Attestation: */
static bool has_value(const char *line, size_t len, const char *label)
{
    if (!has_prefix_ci(line, len, label)) {
        return false;
    }
    for (size_t i = strlen(label); i < len; ++i) {
        if (!isspace((unsigned char)line[i])) {
            return true;
        }
    }
    return false;
}

/* Whether a line holds exactly the value 0 after a label such as Matches: */
static bool value_is_zero(const char *line, size_t len, const char *label)
{
    size_t i = strlen(label);
    while (i < len && isspace((unsigned char)line[i])) {
        ++i;
    }
    return len - i == 1 && line[i] == '0';
}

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

/* One checker for both receipts. A YARA-X receipt (yarax true) must also close with Matches: 0 and Errors: 0 and
 * list no file outside the release. An attestation receipt must hold a non empty Attestation: or Bundle: line. */
static ReceiptResult receipt_verify(const char *receipt, const ShimmyScanFile *files, size_t count,
                                    size_t *bad_index, bool yarax)
{
    const char *header = yarax ? SHIMMY_YARAX_SCANNER : SHIMMY_ATTEST_PROVIDER;
    const char *ok_status = yarax ? "clean" : "verified";
    if (!receipt || !files || count == 0) {
        return RC_ARGUMENT;
    }
    for (size_t i = 0; i < count; ++i) {
        if (!name_ok(files[i].name) || !shimmy_sha256_hex_ok(files[i].sha256)) {
            if (bad_index) {
                *bad_index = i;
            }
            return RC_HASH;
        }
    }
    /* Per file: 1 listed clean, 2 listed with another digest, 4 listed with another status, 8 listed twice. */
    unsigned char *state = (unsigned char *)calloc(count, 1);
    if (!state) {
        return RC_ARGUMENT;
    }

    const size_t header_len = strlen(header), status_want = strlen(ok_status);
    ReceiptResult result = RC_OK;
    bool first = true, error_line = false, match_line = false, malformed = false, extra = false;
    bool bundle = false, matches_zero = false, errors_zero = false;
    const char *cursor = receipt, *line;
    size_t len;
    while (next_line(&cursor, &line, &len)) {
        if (len == 0) {
            continue;
        }
        if (first) {
            first = false;
            if (len != header_len || memcmp(line, header, header_len) != 0) {
                result = RC_HEADER;
                break;
            }
            continue;
        }
        if (has_prefix_ci(line, len, "error:")) {
            error_line = true;
        } else if (yarax && has_prefix_ci(line, len, "errors:")) {
            if (value_is_zero(line, len, "errors:")) {
                errors_zero = true;
            } else {
                error_line = true;
            }
        } else if (yarax && has_prefix_ci(line, len, "match:")) {
            match_line = true;
        } else if (yarax && has_prefix_ci(line, len, "matches:")) {
            if (value_is_zero(line, len, "matches:")) {
                matches_zero = true;
            } else {
                match_line = true;
            }
        } else if (!yarax && (has_value(line, len, "Attestation:") || has_value(line, len, "Bundle:"))) {
            bundle = true;
        } else if (len > 66 && line[64] == ' ' && line[65] == ' ') {
            char hex[65];
            memcpy(hex, line, 64);
            hex[64] = '\0';
            if (!shimmy_sha256_hex_ok(hex)) {
                continue; /* not a file line */
            }
            /* The name runs to the last two spaces, the status follows them. */
            size_t split = len;
            while (split > 66 && !(line[split - 1] == ' ' && line[split - 2] == ' ')) {
                --split;
            }
            if (split <= 68) {
                malformed = true;
                continue;
            }
            const char *name = line + 66;
            size_t name_len = split - 2 - 66;
            const char *status = line + split;
            size_t status_len = len - split;
            bool listed = false;
            for (size_t i = 0; i < count; ++i) {
                if (strlen(files[i].name) != name_len || memcmp(files[i].name, name, name_len) != 0) {
                    continue;
                }
                listed = true;
                if (state[i] & 1) {
                    state[i] |= 8;
                }
                if (strcmp(files[i].sha256, hex) != 0) {
                    state[i] |= 2;
                } else if (status_len != status_want || memcmp(status, ok_status, status_want) != 0) {
                    state[i] |= 4;
                } else {
                    state[i] |= 1;
                }
            }
            if (!listed) {
                extra = true;
            }
        }
    }
    if (result == RC_OK) {
        if (first) {
            result = RC_HEADER;
        } else if (error_line) {
            result = RC_ERROR;
        } else if (match_line) {
            result = RC_MATCH;
        } else if (malformed) {
            result = RC_FORMAT;
        }
    }
    for (size_t i = 0; result == RC_OK && i < count; ++i) {
        ReceiptResult bad = RC_OK;
        if (state[i] & 2) {
            bad = RC_DIGEST;
        } else if (state[i] & 4) {
            bad = RC_STATUS;
        } else if (!(state[i] & 1)) {
            bad = RC_MISSING;
        } else if (yarax && (state[i] & 8)) {
            bad = RC_FORMAT;
        }
        if (bad != RC_OK) {
            result = bad;
            if (bad_index) {
                *bad_index = i;
            }
        }
    }
    if (result == RC_OK && yarax && extra) {
        result = RC_EXTRA;
    }
    if (result == RC_OK && (yarax ? !(matches_zero && errors_zero) : !bundle)) {
        result = RC_TRAILER;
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
    case SHIMMY_YARAX_ERR_ARGUMENT: return "missing input";
    case SHIMMY_YARAX_ERR_HASH: return "a file has a bad name or SHA-256";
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
    return "unknown error";
}

const char *shimmy_attestation_error_text(ShimmyAttestError error)
{
    switch (error) {
    case SHIMMY_ATTEST_OK: return "ok";
    case SHIMMY_ATTEST_ERR_ARGUMENT: return "missing input";
    case SHIMMY_ATTEST_ERR_HASH: return "a file has a bad name or SHA-256";
    case SHIMMY_ATTEST_ERR_PROVIDER: return "the receipt does not open with the provider header";
    case SHIMMY_ATTEST_ERR_ERROR: return "the receipt holds an error line";
    case SHIMMY_ATTEST_ERR_FORMAT: return "a file line is not digest, name and status";
    case SHIMMY_ATTEST_ERR_DIGEST: return "a file is listed with another digest";
    case SHIMMY_ATTEST_ERR_STATUS: return "a file is not verified";
    case SHIMMY_ATTEST_ERR_MISSING: return "a file is not in the receipt";
    case SHIMMY_ATTEST_ERR_BUNDLE: return "the receipt has no attestation bundle or id";
    }
    return "unknown error";
}

const char *shimmy_scan_error_text(ShimmyScanError error)
{
    switch (error) {
    case SHIMMY_SCAN_OK: return "ok";
    case SHIMMY_SCAN_ERR_ARGUMENT: return "missing or refused input";
    case SHIMMY_SCAN_ERR_HASH: return "a file has a bad name or SHA-256";
    }
    return "unknown error";
}

/* ---- scan table ------------------------------------------------------------------------------------------ */

static bool badge_ok(const char *url)
{
    static const char scheme[] = "https://";
    if (!url || strncmp(url, scheme, sizeof scheme - 1) != 0 || url[sizeof scheme - 1] == '\0') {
        return false;
    }
    for (const unsigned char *p = (const unsigned char *)url; *p; ++p) {
        if (*p <= 0x20 || *p == 0x7f || *p == '(' || *p == ')' || *p == '[' || *p == ']' || *p == '<' ||
            *p == '>' || *p == '"') {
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
    for (size_t i = 0; i < count; ++i) {
        if (!name_ok(files[i].name) || !shimmy_sha256_hex_ok(files[i].sha256)) {
            *error = SHIMMY_SCAN_ERR_HASH;
            if (bad_index) {
                *bad_index = i;
            }
            return 0;
        }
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
