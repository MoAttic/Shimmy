/* SPDX-License-Identifier: MIT */
#define _POSIX_C_SOURCE 200809L

#include <dirent.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
    uint8_t *data;
    size_t size;
    size_t cap;
} ByteBuf;

static bool buf_reserve(ByteBuf *b, size_t extra)
{
    if (b->size + extra <= b->cap)
        return true;
    size_t ncap = b->cap ? b->cap * 2u : 65536u;
    while (ncap < b->size + extra)
        ncap *= 2u;
    uint8_t *p = (uint8_t *)realloc(b->data, ncap);
    if (!p)
        return false;
    b->data = p;
    b->cap = ncap;
    return true;
}

static bool buf_append(ByteBuf *b, const void *src, size_t n)
{
    if (!buf_reserve(b, n))
        return false;
    if (n > 0)
        memcpy(b->data + b->size, src, n);
    b->size += n;
    return true;
}

static bool buf_append_zeros(ByteBuf *b, size_t n)
{
    if (!buf_reserve(b, n))
        return false;
    if (n > 0)
        memset(b->data + b->size, 0, n);
    b->size += n;
    return true;
}

/* Standard POSIX.1 cksum (MSB-first CRC-32 poly 0x04C11DB7 with length octets). */
static uint32_t posix_cksum(const uint8_t *data, size_t len)
{
    uint32_t table[256];
    for (uint32_t i = 0; i < 256u; ++i) {
        uint32_t c = i << 24;
        for (int bit = 0; bit < 8; ++bit) {
            if (c & 0x80000000u)
                c = (c << 1) ^ 0x04C11DB7u;
            else
                c <<= 1;
        }
        table[i] = c;
    }

    uint32_t crc = 0u;
    for (size_t i = 0; i < len; ++i)
        crc = (crc << 8) ^ table[((crc >> 24) ^ data[i]) & 0xFFu];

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

    size_t name_len = strlen(tar_name);
    if (name_len <= 100) {
        memcpy(hdr, tar_name, name_len);
    } else {
        /* Split into ustar prefix (155) + name (100). */
        const char *split = strrchr(tar_name, '/');
        if (!split || (size_t)(split - tar_name) > 155 || strlen(split + 1) > 100) {
            fprintf(stderr, "shimmy_pack_run: archive path too long: %s\n", tar_name);
            return false;
        }
        memcpy(hdr + 345, tar_name, (size_t)(split - tar_name));
        memcpy(hdr, split + 1, strlen(split + 1));
    }

    snprintf((char *)(hdr + 100), 8, "%07o", mode & 07777u);
    snprintf((char *)(hdr + 108), 8, "%07o", 0u);
    snprintf((char *)(hdr + 116), 8, "%07o", 0u);
    snprintf((char *)(hdr + 124), 12, "%011llo", (unsigned long long)size);
    snprintf((char *)(hdr + 136), 12, "%011o", 0u); /* Deterministic mtime = 0 */
    memset(hdr + 148, ' ', 8);
    hdr[156] = '0'; /* Regular file */
    memcpy(hdr + 257, "ustar", 6);
    hdr[263] = '0';
    hdr[264] = '0';

    unsigned sum = 0;
    for (size_t i = 0; i < 512; ++i)
        sum += hdr[i];
    snprintf((char *)(hdr + 148), 7, "%06o", sum);
    hdr[154] = '\0';
    hdr[155] = ' ';

    if (!buf_append(tar, hdr, 512))
        return false;
    if (size > 0 && !buf_append(tar, data, size))
        return false;
    size_t pad = (512u - (size % 512u)) % 512u;
    if (pad > 0 && !buf_append_zeros(tar, pad))
        return false;
    return true;
}

static bool tar_add_file(ByteBuf *tar, const char *src_path, const char *tar_name, unsigned override_mode)
{
    struct stat st;
    if (stat(src_path, &st) != 0) {
        fprintf(stderr, "shimmy_pack_run: cannot stat '%s': %s\n", src_path, strerror(errno));
        return false;
    }
    if (!S_ISREG(st.st_mode)) {
        fprintf(stderr, "shimmy_pack_run: not a regular file: %s\n", src_path);
        return false;
    }

    FILE *f = fopen(src_path, "rb");
    if (!f) {
        fprintf(stderr, "shimmy_pack_run: cannot open '%s': %s\n", src_path, strerror(errno));
        return false;
    }
    size_t sz = (size_t)st.st_size;
    uint8_t *data = sz > 0 ? (uint8_t *)malloc(sz) : NULL;
    if (sz > 0 && !data) {
        fclose(f);
        fprintf(stderr, "shimmy_pack_run: out of memory reading '%s'\n", src_path);
        return false;
    }
    if (sz > 0 && fread(data, 1, sz, f) != sz) {
        free(data);
        fclose(f);
        fprintf(stderr, "shimmy_pack_run: read failed on '%s'\n", src_path);
        return false;
    }
    fclose(f);

    unsigned mode = override_mode ? override_mode : (unsigned)(st.st_mode & 0777u);
    bool ok = tar_add_bytes(tar, tar_name, data, sz, mode);
    free(data);
    return ok;
}

static bool tar_add_payload_recursive(ByteBuf *tar,
                                      const char *src_path,
                                      const char *tar_prefix,
                                      size_t *file_count)
{
    struct stat st;
    if (stat(src_path, &st) != 0) {
        fprintf(stderr, "shimmy_pack_run: cannot stat payload '%s': %s\n", src_path, strerror(errno));
        return false;
    }
    if (S_ISREG(st.st_mode)) {
        char entry[512];
        int n = snprintf(entry, sizeof entry, "%s/%s", tar_prefix, path_basename(src_path));
        if (n <= 0 || (size_t)n >= sizeof entry)
            return false;
        if (!tar_add_file(tar, src_path, entry, 0))
            return false;
        (*file_count)++;
        return true;
    }
    if (!S_ISDIR(st.st_mode))
        return true;

    DIR *d = opendir(src_path);
    if (!d) {
        fprintf(stderr, "shimmy_pack_run: cannot open directory '%s': %s\n", src_path, strerror(errno));
        return false;
    }
    struct dirent *ent;
    bool ok = true;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
            continue;
        char child_src[1024];
        int n = snprintf(child_src, sizeof child_src, "%s/%s", src_path, ent->d_name);
        if (n <= 0 || (size_t)n >= sizeof child_src) {
            ok = false;
            break;
        }
        struct stat cst;
        if (stat(child_src, &cst) != 0)
            continue;
        if (S_ISDIR(cst.st_mode)) {
            char child_prefix[512];
            int pn = snprintf(child_prefix, sizeof child_prefix, "%s/%s", tar_prefix, ent->d_name);
            if (pn <= 0 || (size_t)pn >= sizeof child_prefix) {
                ok = false;
                break;
            }
            if (!tar_add_payload_recursive(tar, child_src, child_prefix, file_count)) {
                ok = false;
                break;
            }
        } else if (S_ISREG(cst.st_mode)) {
            char entry[512];
            int en = snprintf(entry, sizeof entry, "%s/%s", tar_prefix, ent->d_name);
            if (en <= 0 || (size_t)en >= sizeof entry) {
                ok = false;
                break;
            }
            if (!tar_add_file(tar, child_src, entry, 0)) {
                ok = false;
                break;
            }
            (*file_count)++;
        }
    }
    closedir(d);
    return ok;
}

static bool write_safe_shell_value(const char *s)
{
    for (const char *p = s; *p; ++p) {
        if (*p == '\'' || *p == '\n' || *p == '\r')
            return false;
    }
    return true;
}

static void print_usage(void)
{
    fprintf(stderr,
            "Usage: shimmy_pack_run --output <out.run> --installer <bin> --game-bin <bin> "
            "[--plugin <file> ...] [--payload <file-or-dir> ...] [--id <game-id>] [--version <ver>]\n");
}

int main(int argc, char **argv)
{
    const char *output_path = NULL;
    const char *installer_path = NULL;
    const char *game_bin_path = NULL;
    const char *game_id = "game";
    const char *version = "0.0.0";
    const char *payloads[64];
    size_t payload_count = 0;
    /* Installer plugins (such as shimmy_backend_x11.so) land beside the installer binary. */
    const char *plugins[16];
    size_t plugin_count = 0;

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
                fprintf(stderr, "shimmy_pack_run: more than 64 --payload entries\n");
                return 2;
            }
            payloads[payload_count++] = argv[++i];
        } else if (strcmp(argv[i], "--plugin") == 0 && i + 1 < argc) {
            if (plugin_count >= 16) {
                fprintf(stderr, "shimmy_pack_run: more than 16 --plugin entries\n");
                return 2;
            }
            plugins[plugin_count++] = argv[++i];
        } else {
            print_usage();
            return 2;
        }
    }

    if (!output_path || !installer_path || !game_bin_path) {
        print_usage();
        return 2;
    }

    const char *installer_name = path_basename(installer_path);
    const char *game_bin_name = path_basename(game_bin_path);
    if (!write_safe_shell_value(game_id) ||
        !write_safe_shell_value(version) ||
        !write_safe_shell_value(installer_name) ||
        !write_safe_shell_value(game_bin_name)) {
        fprintf(stderr, "shimmy_pack_run: metadata contains invalid characters\n");
        return 1;
    }

    ByteBuf tar = {NULL, 0, 0};

    char inst_entry[256];
    snprintf(inst_entry, sizeof inst_entry, "installer/%s", installer_name);
    if (!tar_add_file(&tar, installer_path, inst_entry, 0755)) {
        free(tar.data);
        return 1;
    }

    for (size_t i = 0; i < plugin_count; ++i) {
        const char *plugin_name = path_basename(plugins[i]);
        char plugin_entry[256];
        int pn = snprintf(plugin_entry, sizeof plugin_entry, "installer/%s", plugin_name);
        if (pn <= 0 || (size_t)pn >= sizeof plugin_entry || strcmp(plugin_name, installer_name) == 0) {
            fprintf(stderr, "shimmy_pack_run: invalid plugin name '%s'\n", plugin_name);
            free(tar.data);
            return 1;
        }
        if (!tar_add_file(&tar, plugins[i], plugin_entry, 0644)) {
            free(tar.data);
            return 1;
        }
    }

    char game_entry[256];
    snprintf(game_entry, sizeof game_entry, "game/%s", game_bin_name);
    if (!tar_add_file(&tar, game_bin_path, game_entry, 0755)) {
        free(tar.data);
        return 1;
    }

    size_t payload_files = 0;
    for (size_t i = 0; i < payload_count; ++i) {
        if (!tar_add_payload_recursive(&tar, payloads[i], "payload", &payload_files)) {
            free(tar.data);
            return 1;
        }
    }

    char manifest[512];
    int mn = snprintf(manifest, sizeof manifest,
                      "game_id=%s\nversion=%s\ninstaller_bin=%s\ngame_bin=%s\npayload_files=%zu\n",
                      game_id, version, installer_name, game_bin_name, payload_files);
    if (mn <= 0 || (size_t)mn >= sizeof manifest ||
        !tar_add_bytes(&tar, "SHIMMY_MANIFEST", (const uint8_t *)manifest, (size_t)mn, 0644)) {
        free(tar.data);
        return 1;
    }

    /* End-of-archive two 512-byte zero blocks per POSIX ustar. */
    if (!buf_append_zeros(&tar, 1024)) {
        free(tar.data);
        return 1;
    }

    uint32_t cksum = posix_cksum(tar.data, tar.size);

    FILE *out = fopen(output_path, "wb");
    if (!out) {
        fprintf(stderr, "shimmy_pack_run: cannot open output '%s': %s\n", output_path, strerror(errno));
        free(tar.data);
        return 1;
    }

    fprintf(out,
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
            "        echo 'shimmy: missing integrity marker' >&2\n"
            "        return 1\n"
            "    fi\n"
            "    actual=\"$(tail -c \"$SHIMMY_PAYLOAD_BYTES\" \"$0\" | cksum | awk '{print $1 \" \" $2}')\"\n"
            "    expected=\"$SHIMMY_PAYLOAD_CKSUM $SHIMMY_PAYLOAD_BYTES\"\n"
            "    if [ \"$actual\" != \"$expected\" ]; then\n"
            "        echo \"shimmy: integrity check failed (got $actual, expected $expected)\" >&2\n"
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
            "        echo 'Usage: $0 --extract <dir>' >&2\n"
            "        exit 2\n"
            "    fi\n"
            "    verify_payload\n"
            "    mkdir -p \"$2\"\n"
            "    tail -c \"$SHIMMY_PAYLOAD_BYTES\" \"$0\" | tar -xf - -C \"$2\"\n"
            "    exit 0\n"
            "fi\n"
            "\n"
            "verify_payload\n"
            "TMPDIR_RUN=\"$(mktemp -d)\"\n"
            "trap 'rm -rf \"$TMPDIR_RUN\"' EXIT INT TERM\n"
            "tail -c \"$SHIMMY_PAYLOAD_BYTES\" \"$0\" | tar -xf - -C \"$TMPDIR_RUN\"\n"
            "export SHIMMY_BUNDLE_DIR=\"$TMPDIR_RUN\"\n"
            "export SHIMMY_GAME_BIN=\"$TMPDIR_RUN/game/$SHIMMY_GAME_BIN_NAME\"\n"
            "export SHIMMY_PAYLOAD_DIR=\"$TMPDIR_RUN/payload\"\n"
            "\"$TMPDIR_RUN/installer/$SHIMMY_INSTALLER_BIN\" \"$@\"\n"
            "exit $?\n"
            "__SHIMMY_PAYLOAD_BELOW__\n",
            game_id, version, installer_name, game_bin_name, tar.size, cksum);

    bool ok = (fwrite(tar.data, 1, tar.size, out) == tar.size);
    if (fclose(out) != 0)
        ok = false;
    free(tar.data);

    if (!ok) {
        fprintf(stderr, "shimmy_pack_run: write failed for '%s'\n", output_path);
        return 1;
    }
    if (chmod(output_path, 0755) != 0) {
        fprintf(stderr, "shimmy_pack_run: chmod failed for '%s': %s\n", output_path, strerror(errno));
        return 1;
    }
    return 0;
}
