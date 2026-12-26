/* SPDX-License-Identifier: MIT */

#include "shimmy/payload.h"
#include "shimmy_format.h"

#include <dirent.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* The size field of a ustar header holds 11 octal digits. */
#define TAR_SIZE_MAX 077777777777ull

typedef struct {
    uint8_t *data;
    size_t size;
    size_t cap;
} ByteBuf;

static bool buf_reserve(ByteBuf *b, size_t extra)
{
    if (b->size + extra <= b->cap) {
        return true;
    }
    size_t ncap = b->cap ? b->cap * 2u : 65536u;
    while (ncap < b->size + extra) {
        ncap *= 2u;
    }
    uint8_t *p = (uint8_t *)realloc(b->data, ncap);
    if (!p) {
        return false;
    }
    b->data = p;
    b->cap = ncap;
    return true;
}

static bool buf_append(ByteBuf *b, const void *src, size_t n)
{
    if (!buf_reserve(b, n)) {
        return false;
    }
    if (n > 0) {
        memcpy(b->data + b->size, src, n);
    }
    b->size += n;
    return true;
}

static bool buf_append_zeros(ByteBuf *b, size_t n)
{
    if (!buf_reserve(b, n)) {
        return false;
    }
    if (n > 0) {
        memset(b->data + b->size, 0, n);
    }
    b->size += n;
    return true;
}

/* The archive in the making and the payload names it holds. */
typedef struct {
    ByteBuf tar;
    char **names;
    size_t name_count;
} Bundle;

static void bundle_free(Bundle *b)
{
    for (size_t i = 0; i < b->name_count; ++i) {
        free(b->names[i]);
    }
    free((void *)b->names);
    free(b->tar.data);
    *b = (Bundle){0};
}

/* Standard POSIX.1 cksum (MSB-first CRC-32 poly 0x04C11DB7 with length octets). */
static uint32_t posix_cksum(const uint8_t *data, size_t len)
{
    uint32_t table[256];
    for (uint32_t i = 0; i < 256u; ++i) {
        uint32_t c = i << 24;
        for (int bit = 0; bit < 8; ++bit) {
            if (c & 0x80000000u) {
                c = (c << 1) ^ 0x04C11DB7u;
            } else {
                c <<= 1;
            }
        }
        table[i] = c;
    }

    uint32_t crc = 0u;
    for (size_t i = 0; i < len; ++i) {
        crc = (crc << 8) ^ table[((crc >> 24) ^ data[i]) & 0xFFu];
    }

    size_t rem = len;
    while (rem > 0) {
        uint8_t octet = (uint8_t)(rem & 0xFFu);
        crc = (crc << 8) ^ table[((crc >> 24) ^ octet) & 0xFFu];
        rem >>= 8;
    }
    return ~crc;
}

static const char *path_basename(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

static bool tar_add_bytes(ByteBuf *tar, const char *tar_name, const uint8_t *data, size_t size, unsigned mode)
{
    uint8_t hdr[512];
    memset(hdr, 0, sizeof hdr);
    if ((unsigned long long)size > TAR_SIZE_MAX) {
        (void)fprintf(stderr, "shimmy_pack_run: %s is over the 8 GiB limit of a tar entry\n", tar_name);
        return false;
    }

    size_t name_len = strlen(tar_name);
    if (name_len <= 100) {
        memcpy(hdr, tar_name, name_len);
    } else {
        /* Split into ustar prefix (155) + name (100). */
        const char *split = strrchr(tar_name, '/');
        if (!split || (size_t)(split - tar_name) > 155 || strlen(split + 1) > 100) {
            (void)fprintf(stderr, "shimmy_pack_run: archive path too long: %s\n", tar_name);
            return false;
        }
        memcpy(hdr + 345, tar_name, (size_t)(split - tar_name));
        memcpy(hdr, split + 1, strlen(split + 1));
    }

    shimmy_format_clip((char *)(hdr + 100), 8, "%07o", mode & 07777u);
    shimmy_format_clip((char *)(hdr + 108), 8, "%07o", 0u);
    shimmy_format_clip((char *)(hdr + 116), 8, "%07o", 0u);
    shimmy_format_clip((char *)(hdr + 124), 12, "%011llo", (unsigned long long)size);
    shimmy_format_clip((char *)(hdr + 136), 12, "%011o", 0u); /* Deterministic mtime = 0 */
    memset(hdr + 148, ' ', 8);
    hdr[156] = '0'; /* Regular file */
    memcpy(hdr + 257, "ustar", 6);
    hdr[263] = '0';
    hdr[264] = '0';

    unsigned sum = 0;
    for (size_t i = 0; i < 512; ++i) {
        sum += hdr[i];
    }
    shimmy_format_clip((char *)(hdr + 148), 7, "%06o", sum);
    hdr[154] = '\0';
    hdr[155] = ' ';

    if (!buf_append(tar, hdr, 512)) {
        return false;
    }
    if (size > 0 && !buf_append(tar, data, size)) {
        return false;
    }
    size_t pad = (512u - (size % 512u)) % 512u;
    if (pad > 0 && !buf_append_zeros(tar, pad)) {
        return false;
    }
    return true;
}

static bool tar_add_file(ByteBuf *tar, const char *src_path, const char *tar_name, unsigned override_mode)
{
    struct stat st;
    if (stat(src_path, &st) != 0) {
        (void)fprintf(stderr, "shimmy_pack_run: cannot stat '%s': %s\n", src_path, strerror(errno));
        return false;
    }
    if (!S_ISREG(st.st_mode)) {
        (void)fprintf(stderr, "shimmy_pack_run: not a regular file: %s\n", src_path);
        return false;
    }

    FILE *f = fopen(src_path, "rb");
    if (!f) {
        (void)fprintf(stderr, "shimmy_pack_run: cannot open '%s': %s\n", src_path, strerror(errno));
        return false;
    }
    size_t sz = (size_t)st.st_size;
    uint8_t *data = sz > 0 ? (uint8_t *)malloc(sz) : NULL;
    if (sz > 0 && !data) {
        if (fclose(f) != 0) {
            (void)fprintf(stderr, "shimmy_pack_run: close failed on '%s'\n", src_path);
        }
        (void)fprintf(stderr, "shimmy_pack_run: out of memory reading '%s'\n", src_path);
        return false;
    }
    bool whole = sz == 0 || fread(data, 1, sz, f) == sz;
    if (fclose(f) != 0 || !whole) {
        free(data);
        (void)fprintf(stderr, "shimmy_pack_run: read failed on '%s'\n", src_path);
        return false;
    }

    unsigned mode = override_mode ? override_mode : (unsigned)(st.st_mode & 0777u);
    bool ok = tar_add_bytes(tar, tar_name, data, sz, mode);
    free(data);
    return ok;
}

/* Adds one payload file. Two payloads that name the same file are refused, since the later one would win. */
static bool add_payload_file(Bundle *b, const char *src_path, const char *entry)
{
    for (size_t i = 0; i < b->name_count; ++i) {
        if (strcmp(b->names[i], entry) == 0) {
            (void)fprintf(stderr, "shimmy_pack_run: two payloads hold %s\n", entry);
            return false;
        }
    }
    char **names = (char **)realloc((void *)b->names, (b->name_count + 1) * sizeof *names);
    char *name = strdup(entry);
    if (names) {
        b->names = names;
    }
    if (!names || !name) {
        free(name);
        (void)fprintf(stderr, "shimmy_pack_run: out of memory\n");
        return false;
    }
    b->names[b->name_count++] = name;
    return tar_add_file(&b->tar, src_path, entry, 0);
}

static bool join_path(char *out, size_t cap, const char *dir, const char *name)
{
    int n = snprintf(out, cap, "%s/%s", dir, name);
    if (n > 0 && (size_t)n < cap) {
        return true;
    }
    (void)fprintf(stderr, "shimmy_pack_run: path too long: %s/%s\n", dir, name);
    return false;
}

static int by_name(const struct dirent **a, const struct dirent **b)
{
    return strcmp((*a)->d_name, (*b)->d_name);
}

/* Adds a file under entry, or the content of a folder below entry. A folder is read in byte order of its
 * names, so the same tree packs to the same bytes on every disk. */
static bool add_payload(Bundle *b, const char *src_path, const char *entry)
{
    struct stat st;
    if (stat(src_path, &st) != 0) {
        (void)fprintf(stderr, "shimmy_pack_run: cannot stat payload '%s': %s\n", src_path, strerror(errno));
        return false;
    }
    if (!S_ISDIR(st.st_mode)) {
        return add_payload_file(b, src_path, entry);
    }

    struct dirent **list = NULL;
    int count = scandir(src_path, &list, NULL, by_name);
    if (count < 0) {
        (void)fprintf(stderr, "shimmy_pack_run: cannot read folder '%s': %s\n", src_path, strerror(errno));
        return false;
    }
    bool ok = true;
    for (int i = 0; i < count; ++i) {
        const char *name = list[i]->d_name;
        if (ok && strcmp(name, ".") != 0 && strcmp(name, "..") != 0) {
            char child[1024];
            char child_entry[512];
            ok = join_path(child, sizeof child, src_path, name) &&
                 join_path(child_entry, sizeof child_entry, entry, name) && add_payload(b, child, child_entry);
        }
        free(list[i]);
    }
    free((void *)list);
    return ok;
}

/* The place of one --payload argument: a folder fills payload/, a file keeps its own name there. */
static bool payload_entry(const char *src_path, char *out, size_t cap)
{
    struct stat st;
    if (stat(src_path, &st) == 0 && S_ISDIR(st.st_mode)) {
        shimmy_format_clip(out, cap, "payload");
        return true;
    }
    return join_path(out, cap, "payload", path_basename(src_path));
}

static bool write_safe_shell_value(const char *s)
{
    for (const char *p = s; *p; ++p) {
        if (*p == '\'' || *p == '\n' || *p == '\r') {
            return false;
        }
    }
    return true;
}

static void print_usage(void)
{
    (void)fprintf(stderr,
                  "Usage: shimmy_pack_run --output <out.run> --installer <bin> --game-bin <bin> "
                  "--id <game-id> --version <ver> [--payload <file-or-dir> ...]\n");
}

int main(int argc, char **argv)
{
    const char *output_path = NULL;
    const char *installer_path = NULL;
    const char *game_bin_path = NULL;
    const char *game_id = NULL;
    const char *version = NULL;
    const char *payloads[64];
    size_t payload_count = 0;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--output") == 0 && i + 1 < argc) {
            output_path = argv[++i];
        } else if (strcmp(argv[i], "--installer") == 0 && i + 1 < argc) {
            installer_path = argv[++i];
        } else if (strcmp(argv[i], "--game-bin") == 0 && i + 1 < argc) {
            game_bin_path = argv[++i];
        } else if (strcmp(argv[i], "--id") == 0 && i + 1 < argc) {
            game_id = argv[++i];
        } else if (strcmp(argv[i], "--version") == 0 && i + 1 < argc) {
            version = argv[++i];
        } else if (strcmp(argv[i], "--payload") == 0 && i + 1 < argc) {
            if (payload_count >= 64) {
                (void)fprintf(stderr, "shimmy_pack_run: more than 64 --payload entries\n");
                return 2;
            }
            payloads[payload_count++] = argv[++i];
        } else {
            print_usage();
            return 2;
        }
    }

    if (!output_path || !installer_path || !game_bin_path || !game_id || !version) {
        print_usage();
        return 2;
    }

    const char *installer_name = path_basename(installer_path);
    const char *game_bin_name = path_basename(game_bin_path);
    if (!write_safe_shell_value(game_id) ||
        !write_safe_shell_value(version) ||
        !write_safe_shell_value(installer_name) ||
        !write_safe_shell_value(game_bin_name)) {
        (void)fprintf(stderr, "shimmy_pack_run: metadata contains invalid characters\n");
        return 1;
    }

    Bundle bundle = {0};
    char inst_entry[512];
    char game_entry[512];
    bool built = join_path(inst_entry, sizeof inst_entry, "installer", installer_name) &&
                 join_path(game_entry, sizeof game_entry, "game", game_bin_name) &&
                 tar_add_file(&bundle.tar, installer_path, inst_entry, 0755) &&
                 tar_add_file(&bundle.tar, game_bin_path, game_entry, 0755);
    for (size_t i = 0; built && i < payload_count; ++i) {
        char entry[512];
        built = payload_entry(payloads[i], entry, sizeof entry) && add_payload(&bundle, payloads[i], entry);
    }

    char manifest[1024];
    int mn = snprintf(manifest, sizeof manifest,
                      "game_id=%s\nversion=%s\ninstaller_bin=%s\ngame_bin=%s\npayload_files=%zu\n",
                      game_id, version, installer_name, game_bin_name, bundle.name_count);
    if (built && (mn <= 0 || (size_t)mn >= sizeof manifest)) {
        (void)fprintf(stderr, "shimmy_pack_run: the id, version and file names are too long\n");
        built = false;
    }
    /* A ustar archive ends with two 512 byte zero blocks. */
    built = built && tar_add_bytes(&bundle.tar, "SHIMMY_MANIFEST", (const uint8_t *)manifest, (size_t)mn, 0644) &&
            buf_append_zeros(&bundle.tar, 1024);
    if (!built) {
        bundle_free(&bundle);
        (void)fprintf(stderr, "shimmy_pack_run: no bundle written\n");
        return 1;
    }

    /* The tar travels as a deterministic gzip stream (mtime 0, OS 3), unpacked by tar -xzf. */
    uint8_t *packed = NULL;
    size_t packed_size = 0;
    ShimmyPayloadStatus pst = shimmy_payload_compress(bundle.tar.data, bundle.tar.size, &packed, &packed_size);
    size_t tar_size = bundle.tar.size;
    bundle_free(&bundle);
    if (pst != SHIMMY_PAYLOAD_OK) {
        (void)fprintf(stderr, "shimmy_pack_run: compression failed: %s\n", shimmy_payload_status_string(pst));
        return 1;
    }
    uint32_t cksum = posix_cksum(packed, packed_size);
    (void)fprintf(stderr, "shimmy_pack_run: payload %zu bytes tar, %zu bytes gzip\n", tar_size, packed_size);

    FILE *out = fopen(output_path, "wb");
    if (!out) {
        (void)fprintf(stderr, "shimmy_pack_run: cannot open output '%s': %s\n", output_path, strerror(errno));
        shimmy_payload_free(packed);
        return 1;
    }

    (void)fprintf(out,
                  "#!/bin/sh\n"
                  "# SPDX-License-Identifier: MIT\n"
                  "# SHIMMY-RUN-INTEGRITY-V1\n"
                  "set -eu\n"
                  "SHIMMY_GAME_ID='%s'\n"
                  "SHIMMY_VERSION='%s'\n"
                  "SHIMMY_INSTALLER_BIN='%s'\n"
                  "SHIMMY_GAME_BIN_NAME='%s'\n"
                  "SHIMMY_PAYLOAD_BYTES=%zu\n"
                  "SHIMMY_PAYLOAD_CKSUM=%u\n"
                  "\n"
                  "verify_payload() {\n"
                  "    if ! grep -q '^__SHIMMY_PAYLOAD_BELOW__$' \"$0\"; then\n"
                  "        echo \"$SHIMMY_GAME_ID: this file is damaged, its integrity marker is missing\" >&2\n"
                  "        return 1\n"
                  "    fi\n"
                  "    actual=\"$(tail -c \"$SHIMMY_PAYLOAD_BYTES\" \"$0\" | cksum | awk '{print $1 \" \" $2}')\"\n"
                  "    expected=\"$SHIMMY_PAYLOAD_CKSUM $SHIMMY_PAYLOAD_BYTES\"\n"
                  "    if [ \"$actual\" != \"$expected\" ]; then\n"
                  "        echo \"$SHIMMY_GAME_ID: this file is damaged (got $actual, expected $expected)\" >&2\n"
                  "        return 1\n"
                  "    fi\n"
                  "    return 0\n"
                  "}\n"
                  "\n"
                  "if [ \"${1:-}\" = '--check' ]; then\n"
                  "    verify_payload\n"
                  "    echo \"OK $SHIMMY_GAME_ID $SHIMMY_VERSION\"\n"
                  "    exit 0\n"
                  "fi\n"
                  "\n"
                  "if [ \"${1:-}\" = '--extract' ]; then\n"
                  "    if [ -z \"${2:-}\" ]; then\n"
                  "        echo \"Usage: $0 --extract <dir>\" >&2\n"
                  "        exit 2\n"
                  "    fi\n"
                  "    verify_payload\n"
                  "    mkdir -p \"$2\"\n"
                  "    tail -c \"$SHIMMY_PAYLOAD_BYTES\" \"$0\" | tar -xzf - -C \"$2\"\n"
                  "    exit 0\n"
                  "fi\n"
                  "\n"
                  "verify_payload\n"
                  "TMPDIR_RUN=\"$(mktemp -d)\"\n"
                  "trap 'rm -rf \"$TMPDIR_RUN\"' EXIT INT TERM\n"
                  "tail -c \"$SHIMMY_PAYLOAD_BYTES\" \"$0\" | tar -xzf - -C \"$TMPDIR_RUN\"\n"
                  "export SHIMMY_BUNDLE_DIR=\"$TMPDIR_RUN\"\n"
                  "export SHIMMY_GAME_BIN=\"$TMPDIR_RUN/game/$SHIMMY_GAME_BIN_NAME\"\n"
                  "export SHIMMY_PAYLOAD_DIR=\"$TMPDIR_RUN/payload\"\n"
                  "status=0\n"
                  "\"$TMPDIR_RUN/installer/$SHIMMY_INSTALLER_BIN\" \"$@\" || status=$?\n"
                  "exit $status\n"
                  "__SHIMMY_PAYLOAD_BELOW__\n",
                  game_id, version, installer_name, game_bin_name, packed_size, cksum);

    bool ok = fwrite(packed, 1, packed_size, out) == packed_size && !ferror(out);
    if (fclose(out) != 0) {
        ok = false;
    }
    shimmy_payload_free(packed);

    if (!ok) {
        (void)fprintf(stderr, "shimmy_pack_run: write failed for '%s'\n", output_path);
        if (remove(output_path) != 0) {
            (void)fprintf(stderr, "shimmy_pack_run: cannot remove '%s': %s\n", output_path, strerror(errno));
        }
        return 1;
    }
    if (chmod(output_path, 0755) != 0) {
        (void)fprintf(stderr, "shimmy_pack_run: chmod failed for '%s': %s\n", output_path, strerror(errno));
        return 1;
    }
    return 0;
}
