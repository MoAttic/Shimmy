/* SPDX-License-Identifier: MIT */

#include "shimmy_pack_run.h"
#include "shimmy/payload.h"
#include "shimmy_format.h"

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The size field of a ustar header holds 11 octal digits. */
#define TAR_SIZE_MAX 077777777777ull

/** Sizes and field places of a ustar header, after POSIX.1. */
enum {
    TAR_BLOCK_BYTES = 512,
    TAR_NAME_BYTES = 100,
    TAR_PREFIX_BYTES = 155,
    TAR_MODE_AT = 100,
    TAR_UID_AT = 108,
    TAR_GID_AT = 116,
    TAR_SIZE_AT = 124,
    TAR_MTIME_AT = 136,
    TAR_CHECKSUM_AT = 148,
    TAR_CHECKSUM_TEXT_BYTES = 7,
    TAR_CHECKSUM_NUL_AT = 154,
    TAR_CHECKSUM_SPACE_AT = 155,
    TAR_TYPE_AT = 156,
    TAR_MAGIC_AT = 257,
    TAR_VERSION_AT = 263,
    TAR_PREFIX_AT = 345,
    TAR_ID_BYTES = 8,
    TAR_NUMBER_BYTES = 12,
    TAR_END_BYTES = 1024
};

/** Sizes of the buffers and the file modes the bundle uses. */
enum {
    BUFFER_FIRST_BYTES = 65536,
    CHILD_PATH_BYTES = 1024,
    ENTRY_PATH_BYTES = 512,
    MANIFEST_BYTES = 1024,
    PAYLOAD_MAX_ENTRIES = 64,
    MODE_PROGRAM = 0755,
    MODE_DATA = 0644
};

static const unsigned MODE_FIELD_BITS = 07777u;

/** The table size of the CRC. */
enum { CRC_TABLE_SIZE = 256 };

static const uint32_t BYTE_BITS = 8u;
static const uint32_t CRC_TOP_SHIFT = 24u;
static const uint32_t BYTE_MASK = 0xFFu;

static const char TAR_MAGIC[] = "ustar";
static const uint32_t CRC_TOP_BIT = 0x80000000u;
static const uint32_t CRC_POLYNOMIAL = 0x04C11DB7u;

/** A growing byte buffer. */
typedef struct {
    uint8_t *data;
    size_t size;
    size_t cap;
} ByteBuf;

/** Makes room for more bytes. */
static bool buf_reserve(ByteBuf *b, size_t extra)
{
    if (b->size + extra <= b->cap) {
        return true;
    }
    size_t ncap = b->cap ? b->cap * 2u : (size_t)BUFFER_FIRST_BYTES;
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

/** Appends bytes to the buffer. */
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

/** Appends zero bytes to the buffer. */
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

/** The archive in the making and the payload names it holds. */
typedef struct {
    ByteBuf tar;
    char **names;
    size_t name_count;
} Bundle;

/** Frees the archive and its names. */
static void bundle_free(Bundle *b)
{
    for (size_t i = 0; i < b->name_count; ++i) {
        free(b->names[i]);
    }
    free((void *)b->names);
    free(b->tar.data);
    *b = (Bundle){0};
}

/** Computes the POSIX cksum of a buffer, an MSB first CRC-32 that also covers the length. */
static uint32_t posix_cksum(const uint8_t *data, size_t len)
{
    uint32_t table[CRC_TABLE_SIZE];
    for (uint32_t i = 0; i < CRC_TABLE_SIZE; ++i) {
        uint32_t c = i << CRC_TOP_SHIFT;
        for (uint32_t bit = 0; bit < BYTE_BITS; ++bit) {
            if (c & CRC_TOP_BIT) {
                c = (c << 1) ^ CRC_POLYNOMIAL;
            } else {
                c <<= 1;
            }
        }
        table[i] = c;
    }

    uint32_t crc = 0u;
    for (size_t i = 0; i < len; ++i) {
        crc = (crc << BYTE_BITS) ^ table[((crc >> CRC_TOP_SHIFT) ^ data[i]) & BYTE_MASK];
    }

    size_t rem = len;
    while (rem > 0) {
        uint8_t octet = (uint8_t)(rem & BYTE_MASK);
        crc = (crc << BYTE_BITS) ^ table[((crc >> CRC_TOP_SHIFT) ^ octet) & BYTE_MASK];
        rem >>= BYTE_BITS;
    }
    return ~crc;
}

/** Returns the part of a path after its last slash. */
static const char *path_basename(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

/** Writes one of the short octal fields of a header. */
static void put_octal_field(uint8_t *field, unsigned value)
{
    shimmy_format_clip((char *)field, TAR_ID_BYTES, "%07o", value);
}

/** Copies the bytes of a name into a header field, which ends in a NUL only when the name leaves room. */
static void put_bytes(uint8_t *field, const char *text, size_t len)
{
    memcpy(field, text, len);
}

/** Puts an entry name into a header, split into prefix and name when it is long. */
static bool put_name(uint8_t *hdr, const char *tar_name)
{
    size_t name_len = strlen(tar_name);
    if (name_len <= TAR_NAME_BYTES) {
        put_bytes(hdr, tar_name, name_len);
        return true;
    }
    const char *split = strrchr(tar_name, '/');
    bool fits = split && (size_t)(split - tar_name) <= TAR_PREFIX_BYTES;
    if (!fits || strlen(split + 1) > TAR_NAME_BYTES) {
        (void)fprintf(stderr, "shimmy_pack_run: archive path too long: %s\n", tar_name);
        return false;
    }
    memcpy(hdr + TAR_PREFIX_AT, tar_name, (size_t)(split - tar_name));
    memcpy(hdr, split + 1, strlen(split + 1));
    return true;
}

/** Appends one regular file entry with a fixed owner and time, so the same input gives the same bytes. */
static bool tar_add_bytes(ByteBuf *tar, const char *tar_name, const uint8_t *data, size_t size, unsigned mode)
{
    uint8_t hdr[TAR_BLOCK_BYTES];
    memset(hdr, 0, sizeof hdr);
    if ((unsigned long long)size > TAR_SIZE_MAX) {
        (void)fprintf(stderr, "shimmy_pack_run: %s is over the 8 GiB limit of a tar entry\n", tar_name);
        return false;
    }
    if (!put_name(hdr, tar_name)) {
        return false;
    }

    put_octal_field(hdr + TAR_MODE_AT, mode & MODE_FIELD_BITS);
    put_octal_field(hdr + TAR_UID_AT, 0u);
    put_octal_field(hdr + TAR_GID_AT, 0u);
    shimmy_format_clip((char *)(hdr + TAR_SIZE_AT), TAR_NUMBER_BYTES, "%011llo", (unsigned long long)size);
    shimmy_format_clip((char *)(hdr + TAR_MTIME_AT), TAR_NUMBER_BYTES, "%011o", 0u); /* Deterministic mtime = 0 */
    memset(hdr + TAR_CHECKSUM_AT, ' ', TAR_ID_BYTES);
    hdr[TAR_TYPE_AT] = '0'; /* Regular file */
    memcpy(hdr + TAR_MAGIC_AT, TAR_MAGIC, sizeof TAR_MAGIC);
    hdr[TAR_VERSION_AT] = '0';
    hdr[TAR_VERSION_AT + 1] = '0';

    unsigned sum = 0;
    for (size_t i = 0; i < TAR_BLOCK_BYTES; ++i) {
        sum += hdr[i];
    }
    shimmy_format_clip((char *)(hdr + TAR_CHECKSUM_AT), TAR_CHECKSUM_TEXT_BYTES, "%06o", sum);
    hdr[TAR_CHECKSUM_NUL_AT] = '\0';
    hdr[TAR_CHECKSUM_SPACE_AT] = ' ';

    if (!buf_append(tar, hdr, TAR_BLOCK_BYTES)) {
        return false;
    }
    if (size > 0 && !buf_append(tar, data, size)) {
        return false;
    }
    size_t pad = (TAR_BLOCK_BYTES - (size % TAR_BLOCK_BYTES)) % TAR_BLOCK_BYTES;
    return pad == 0 || buf_append_zeros(tar, pad);
}

/** Appends a regular file under an entry name, with its own mode unless one is given. */
static bool tar_add_file(const ShimmyPackFiles *files, ByteBuf *tar, const char *src_path, const char *tar_name,
                         unsigned override_mode)
{
    ShimmyPackStat st;
    if (!files->info(src_path, &st)) {
        (void)fprintf(stderr, "shimmy_pack_run: cannot stat '%s': %s\n", src_path, strerror(errno));
        return false;
    }
    if (!st.is_file) {
        (void)fprintf(stderr, "shimmy_pack_run: not a regular file: %s\n", src_path);
        return false;
    }
    size_t sz = (size_t)st.size;
    uint8_t *data = sz > 0 ? (uint8_t *)malloc(sz) : NULL;
    if (sz > 0 && !data) {
        (void)fprintf(stderr, "shimmy_pack_run: out of memory reading '%s'\n", src_path);
        return false;
    }
    if (!files->read(src_path, data, sz)) {
        free(data);
        (void)fprintf(stderr, "shimmy_pack_run: read failed on '%s'\n", src_path);
        return false;
    }
    bool ok = tar_add_bytes(tar, tar_name, data, sz, override_mode ? override_mode : st.mode);
    free(data);
    return ok;
}

/** Adds one payload file. Two payloads that name the same file are refused, since the later one would win. */
static bool add_payload_file(const ShimmyPackFiles *files, Bundle *b, const char *src_path, const char *entry)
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
    return tar_add_file(files, &b->tar, src_path, entry, 0);
}

/** Joins a folder and a name, refusing a result that does not fit. */
static bool join_path(char *out, size_t cap, const char *dir, const char *name)
{
    int n = snprintf(out, cap, "%s/%s", dir, name);
    if (n > 0 && (size_t)n < cap) {
        return true;
    }
    (void)fprintf(stderr, "shimmy_pack_run: path too long: %s/%s\n", dir, name);
    return false;
}

/** The names of one folder, gathered before they are ordered. */
typedef struct {
    char **names;
    size_t count;
} Names;

/** Keeps one name of a listing. */
static bool keep_name(void *ctx, const char *name)
{
    Names *n = (Names *)ctx;
    char **grown = (char **)realloc((void *)n->names, (n->count + 1) * sizeof *grown);
    if (!grown) {
        return false;
    }
    n->names = grown;
    n->names[n->count] = strdup(name);
    if (!n->names[n->count]) {
        return false;
    }
    n->count++;
    return true;
}

/** Orders names by their bytes. */
static int by_bytes(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

/** Adds a file under entry, or the content of a folder below entry. A folder is taken in byte order of its
 * names, so the same tree packs to the same bytes on every disk. */
static bool add_payload(const ShimmyPackFiles *files, Bundle *b, const char *src_path, const char *entry)
{
    ShimmyPackStat st;
    if (!files->info(src_path, &st)) {
        (void)fprintf(stderr, "shimmy_pack_run: cannot stat payload '%s': %s\n", src_path, strerror(errno));
        return false;
    }
    if (!st.is_dir) {
        return add_payload_file(files, b, src_path, entry);
    }

    Names list = {0};
    bool ok = files->list(src_path, keep_name, &list);
    if (!ok) {
        (void)fprintf(stderr, "shimmy_pack_run: cannot read folder '%s': %s\n", src_path, strerror(errno));
    }
    if (ok && list.count > 1) {
        qsort((void *)list.names, list.count, sizeof *list.names, by_bytes);
    }
    for (size_t i = 0; i < list.count; ++i) {
        if (ok) {
            char child[CHILD_PATH_BYTES];
            char child_entry[ENTRY_PATH_BYTES];
            ok = join_path(child, sizeof child, src_path, list.names[i]) &&
                 join_path(child_entry, sizeof child_entry, entry, list.names[i]) &&
                 add_payload(files, b, child, child_entry);
        }
        free(list.names[i]);
    }
    free((void *)list.names);
    return ok;
}

/** The place of one --payload argument: a folder fills payload/, a file keeps its own name there. */
static bool payload_entry(const ShimmyPackFiles *files, const char *src_path, char *out, size_t cap)
{
    ShimmyPackStat st;
    if (files->info(src_path, &st) && st.is_dir) {
        shimmy_format_clip(out, cap, "payload");
        return true;
    }
    return join_path(out, cap, "payload", path_basename(src_path));
}

/** Tells whether a value can stand between single quotes in the script. */
static bool write_safe_shell_value(const char *s)
{
    for (const char *p = s; *p; ++p) {
        if (*p == '\'' || *p == '\n' || *p == '\r') {
            return false;
        }
    }
    return true;
}

/** Prints how to call the packer. */
static void print_usage(void)
{
    (void)fprintf(stderr,
                  "Usage: shimmy_pack_run --output <out.run> --installer <bin> --game-bin <bin> "
                  "--id <game-id> --version <ver> [--payload <file-or-dir> ...]\n");
}

/** The command line of the packer. */
typedef struct {
    const char *output_path;
    const char *installer_path;
    const char *game_bin_path;
    const char *game_id;
    const char *version;
    const char *payloads[PAYLOAD_MAX_ENTRIES];
    size_t payload_count;
} Options;

/** Returns the place of a flag that takes one value, or null. */
static const char **option_slot(Options *o, const char *flag)
{
    if (strcmp(flag, "--output") == 0) {
        return &o->output_path;
    }
    if (strcmp(flag, "--installer") == 0) {
        return &o->installer_path;
    }
    if (strcmp(flag, "--game-bin") == 0) {
        return &o->game_bin_path;
    }
    if (strcmp(flag, "--id") == 0) {
        return &o->game_id;
    }
    if (strcmp(flag, "--version") == 0) {
        return &o->version;
    }
    return NULL;
}

/** Reads the command line, or prints why it is refused. */
static bool parse_options(int argc, char **argv, Options *o)
{
    for (int i = 1; i < argc; ++i) {
        const char **slot = option_slot(o, argv[i]);
        bool has_value = i + 1 < argc;
        if (slot && has_value) {
            *slot = argv[++i];
        } else if (strcmp(argv[i], "--payload") == 0 && has_value) {
            if (o->payload_count >= PAYLOAD_MAX_ENTRIES) {
                (void)fprintf(stderr, "shimmy_pack_run: more than 64 --payload entries\n");
                return false;
            }
            o->payloads[o->payload_count++] = argv[++i];
        } else {
            print_usage();
            return false;
        }
    }

    bool paths = o->output_path && o->installer_path && o->game_bin_path;
    bool names = o->game_id && o->version;
    if (!paths || !names) {
        print_usage();
        return false;
    }
    return true;
}

/** Packs the installer, the game, the payloads and the manifest into a tar. */
static bool build_bundle(const ShimmyPackFiles *files, const Options *o, Bundle *bundle)
{
    const char *installer_name = path_basename(o->installer_path);
    const char *game_bin_name = path_basename(o->game_bin_path);
    char inst_entry[ENTRY_PATH_BYTES];
    char game_entry[ENTRY_PATH_BYTES];
    bool built = join_path(inst_entry, sizeof inst_entry, "installer", installer_name) &&
                 join_path(game_entry, sizeof game_entry, "game", game_bin_name);
    built = built && tar_add_file(files, &bundle->tar, o->installer_path, inst_entry, MODE_PROGRAM) &&
            tar_add_file(files, &bundle->tar, o->game_bin_path, game_entry, MODE_PROGRAM);
    for (size_t i = 0; built && i < o->payload_count; ++i) {
        char entry[ENTRY_PATH_BYTES];
        built = payload_entry(files, o->payloads[i], entry, sizeof entry) &&
                add_payload(files, bundle, o->payloads[i], entry);
    }

    char manifest[MANIFEST_BYTES];
    int mn = snprintf(manifest, sizeof manifest,
                      "game_id=%s\nversion=%s\ninstaller_bin=%s\ngame_bin=%s\npayload_files=%zu\n",
                      o->game_id, o->version, installer_name, game_bin_name, bundle->name_count);
    bool cut = mn <= 0 || (size_t)mn >= sizeof manifest;
    if (built && cut) {
        (void)fprintf(stderr, "shimmy_pack_run: the id, version and file names are too long\n");
        built = false;
    }
    /* A ustar archive ends with two 512 byte zero blocks. */
    return built && tar_add_bytes(&bundle->tar, "SHIMMY_MANIFEST", (const uint8_t *)manifest, (size_t)mn, MODE_DATA) &&
           buf_append_zeros(&bundle->tar, TAR_END_BYTES);
}

/* The part of the self extracting script that no option changes. */
static const char RUN_SCRIPT_BODY[] =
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
    "    fi\n    return 0\n"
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
    "__SHIMMY_PAYLOAD_BELOW__\n";

/** Room for the lines of the script that the options change. */
enum { RUN_HEAD_BYTES = 2048 };

/** Writes the script and the compressed tar behind it as one program file. */
static bool write_run(const ShimmyPackFiles *files, const Options *o, const uint8_t *packed, size_t packed_size)
{
    char head[RUN_HEAD_BYTES];
    int n = snprintf(head, sizeof head,
                     "#!/bin/sh\n"
                     "# SPDX-License-Identifier: MIT\n"
                     "# SHIMMY-RUN-INTEGRITY-V1\n"
                     "set -eu\n"
                     "SHIMMY_GAME_ID='%s'\n"
                     "SHIMMY_VERSION='%s'\n"
                     "SHIMMY_INSTALLER_BIN='%s'\n"
                     "SHIMMY_GAME_BIN_NAME='%s'\n"
                     "SHIMMY_PAYLOAD_BYTES=%zu\n"
                     "SHIMMY_PAYLOAD_CKSUM=%u\n",
                     o->game_id, o->version, path_basename(o->installer_path), path_basename(o->game_bin_path),
                     packed_size, posix_cksum(packed, packed_size));
    ByteBuf run = {0};
    bool fits = n > 0 && (size_t)n < sizeof head;
    bool scripted = fits && buf_append(&run, head, (size_t)n) &&
                    buf_append(&run, RUN_SCRIPT_BODY, sizeof RUN_SCRIPT_BODY - 1);
    bool ok = scripted && buf_append(&run, packed, packed_size);
    if (!ok) {
        (void)fprintf(stderr, "shimmy_pack_run: the bundle of '%s' does not fit\n", o->output_path);
    } else if (!files->write_program(o->output_path, run.data, run.size)) {
        (void)fprintf(stderr, "shimmy_pack_run: cannot write '%s': %s\n", o->output_path, strerror(errno));
        ok = false;
    }
    free(run.data);
    return ok;
}

int shimmy_pack_run(int argc, char **argv, const ShimmyPackFiles *files)
{
    Options options = {0};
    if (!parse_options(argc, argv, &options)) {
        return 2;
    }
    bool safe_ids = write_safe_shell_value(options.game_id) && write_safe_shell_value(options.version);
    bool safe_names = write_safe_shell_value(path_basename(options.installer_path)) &&
                      write_safe_shell_value(path_basename(options.game_bin_path));
    if (!safe_ids || !safe_names) {
        (void)fprintf(stderr, "shimmy_pack_run: metadata contains invalid characters\n");
        return 1;
    }

    Bundle bundle = {0};
    if (!build_bundle(files, &options, &bundle)) {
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
    (void)fprintf(stderr, "shimmy_pack_run: payload %zu bytes tar, %zu bytes gzip\n", tar_size, packed_size);

    bool written = write_run(files, &options, packed, packed_size);
    shimmy_payload_free(packed);
    return written ? 0 : 1;
}
