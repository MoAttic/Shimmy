/* SPDX-License-Identifier: MIT */
/* The .run packer on files in memory: what it packs, what its script checks and what it refuses.
 * The script itself is read and never run. */
#include "shimmy_pack_run.h"
#include "shimmy/payload.h"
#include "shimmy_fs.h"
#include "memfs.h"
#include "must_format.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { FILE_MAX = 1 << 20, TAR_BLOCK = 512, ENTRIES = 64 };

static int g_failures;
static int g_checks;

static void check(int cond, const char *what)
{
    g_checks++;
    if (!cond) {
        g_failures++;
        (void)fprintf(stderr, "FAIL: %s\n", what);
    }
}

static uint8_t g_scratch[FILE_MAX];
static const char k_installer[] = MEMFS_ROOT "/demo_installer";
static const char k_game[] = MEMFS_ROOT "/demo_game";

static bool file_info(const char *path, ShimmyPackStat *out)
{
    if (shimmy_fs_is_dir(path)) {
        *out = (ShimmyPackStat){true, false, 0, 0755};
        return true;
    }
    int64_t size = shimmy_fs_read_head(path, g_scratch, sizeof g_scratch);
    if (size < 0) {
        errno = ENOENT;
        return false;
    }
    *out = (ShimmyPackStat){false, true, (uint64_t)size, memfs_is_executable(path) ? 0755u : 0644u};
    return true;
}

static bool file_read(const char *path, uint8_t *out, size_t size)
{
    return size == 0 || shimmy_fs_read_head(path, out, size) == (int64_t)size;
}

typedef struct {
    ShimmyPackName each;
    void *ctx;
} Listing;

static bool list_one(const char *name, bool is_dir, void *userdata)
{
    (void)is_dir;
    Listing *l = (Listing *)userdata;
    return l->each(l->ctx, name);
}

static bool file_list(const char *dir, ShimmyPackName each, void *ctx)
{
    Listing l = {each, ctx};
    return shimmy_fs_list(dir, list_one, &l);
}

static bool file_write_program(const char *path, const uint8_t *data, size_t len)
{
    return shimmy_fs_write_executable(path, data, len, NULL, 0);
}

static const ShimmyPackFiles k_files = {file_info, file_read, file_list, file_write_program};

static void put(const char *path, const char *text, bool program)
{
    bool ok = program ? shimmy_fs_write_executable(path, text, strlen(text), NULL, 0)
                      : shimmy_fs_write(path, text, strlen(text), NULL, 0);
    check(ok, "a test file is written");
}

static void folder(const char *path)
{
    check(shimmy_fs_make_dir(path) == 0, "a test folder is made");
}

/* Runs the packer on the words of one command line. */
static int pack(const char *const *given)
{
    static char words[16][1024];
    char *argv[17] = {0};
    int argc = 0;
    for (; argc < 16 && given[argc]; ++argc) {
        must_format(words[argc], sizeof words[argc], "%s", given[argc]);
        argv[argc] = words[argc];
    }
    return shimmy_pack_run(argc, argv, &k_files);
}

static int pack_tree(const char *out, const char *payload, const char *second)
{
    const char *words[] = {"shimmy_pack_run", "--output", out, "--installer", k_installer,
                           "--game-bin", k_game, "--id", "demo", "--version", "1.2.3",
                           "--payload", payload, second ? "--payload" : NULL, second, NULL};
    return pack(words);
}

/* The bytes of a bundle, split into its script and its compressed tar. */
typedef struct {
    uint8_t data[FILE_MAX];
    size_t size;
    size_t script;
} Bundle;

static void load(const char *path, Bundle *b)
{
    static const char marker[] = "\n__SHIMMY_PAYLOAD_BELOW__\n";
    int64_t n = shimmy_fs_read_head(path, b->data, sizeof b->data);
    b->size = n > 0 ? (size_t)n : 0;
    b->script = 0;
    for (size_t i = 0; i + sizeof marker - 1 <= b->size; ++i) {
        if (memcmp(b->data + i, marker, sizeof marker - 1) == 0) {
            b->script = i + sizeof marker - 1;
            return;
        }
    }
}

static bool script_holds(const Bundle *b, const char *text)
{
    size_t len = strlen(text);
    for (size_t i = 0; i + len <= b->script; ++i) {
        if (memcmp(b->data + i, text, len) == 0) {
            return true;
        }
    }
    return false;
}

/* The CRC that cksum prints: MSB first, over the bytes and then their count. */
static uint32_t cksum_of(const uint8_t *data, size_t len)
{
    uint32_t crc = 0;
    size_t total = len;
    for (size_t i = len; i > 0; i >>= 8) {
        total++;
    }
    size_t count = len;
    for (size_t i = 0; i < total; ++i) {
        uint8_t byte = i < len ? data[i] : (uint8_t)(count & 0xFFu);
        if (i >= len) {
            count >>= 8;
        }
        crc ^= (uint32_t)byte << 24;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 0x80000000u) ? (crc << 1) ^ 0x04C11DB7u : crc << 1;
        }
    }
    return ~crc;
}

/* The entries of the tar in a bundle. */
typedef struct {
    char name[128];
    unsigned mode;
    size_t size;
    const uint8_t *data;
} Entry;

static uint8_t *g_tar;
static Entry g_entries[ENTRIES];
static size_t g_entry_count;
static size_t g_tar_size;

static const Entry *entry(const char *name)
{
    for (size_t i = 0; i < g_entry_count; ++i) {
        if (strcmp(g_entries[i].name, name) == 0) {
            return &g_entries[i];
        }
    }
    return NULL;
}

/* The mode of an entry, 0 when the bundle holds none of that name. */
static unsigned mode_of(const char *name)
{
    const Entry *e = entry(name);
    return e ? e->mode : 0;
}

/* The size of an entry, 0 when the bundle holds none of that name. */
static size_t size_of(const char *name)
{
    const Entry *e = entry(name);
    return e ? e->size : 0;
}

static void unpack(const Bundle *b)
{
    shimmy_payload_free(g_tar);
    g_tar = NULL;
    g_entry_count = 0;
    ShimmyPayloadStatus st =
        shimmy_payload_decompress(b->data + b->script, b->size - b->script, FILE_MAX, &g_tar, &g_tar_size);
    check(st == SHIMMY_PAYLOAD_OK, "the embedded payload inflates");
    for (size_t at = 0; st == SHIMMY_PAYLOAD_OK && at + TAR_BLOCK <= g_tar_size && g_tar[at] && g_entry_count < ENTRIES;) {
        Entry *e = &g_entries[g_entry_count++];
        must_format(e->name, sizeof e->name, "%.100s", (const char *)g_tar + at);
        e->mode = (unsigned)strtoul((const char *)g_tar + at + 100, NULL, 8);
        e->size = (size_t)strtoull((const char *)g_tar + at + 124, NULL, 8);
        e->data = g_tar + at + TAR_BLOCK;
        at += TAR_BLOCK + (e->size + TAR_BLOCK - 1) / TAR_BLOCK * TAR_BLOCK;
    }
}

static bool holds(const char *name, const char *text)
{
    const Entry *e = entry(name);
    return e && e->size == strlen(text) && memcmp(e->data, text, e->size) == 0;
}

static Bundle g_run;
static Bundle g_other;

static void make_inputs(void)
{
    put(MEMFS_ROOT "/demo_installer", "installer bytes\n", true);
    put(MEMFS_ROOT "/demo_game", "game bytes\n", false);
    folder(MEMFS_ROOT "/payload_src");
    folder(MEMFS_ROOT "/payload_src/assets");
    put(MEMFS_ROOT "/payload_src/assets/readme.txt", "SHIMMY_PAYLOAD_CONTENT_42\n", false);
}

static void test_contents(void)
{
    static char filler[65536];
    for (size_t i = 0; i < sizeof filler - 1; ++i) {
        filler[i] = "repeated text compresses well\n"[i % 30];
    }
    put(MEMFS_ROOT "/payload_src/assets/filler.txt", filler, false);
    check(pack_tree(MEMFS_ROOT "/demo.run", MEMFS_ROOT "/payload_src", NULL) == 0, "the packer exits 0");
    load(MEMFS_ROOT "/demo.run", &g_run);
    check(memfs_is_executable(MEMFS_ROOT "/demo.run"), "the .run bundle is executable");
    check(g_run.size < sizeof filler / 4, "the bundle is far smaller than the raw payload");
    static const uint8_t header[] = {0x1f, 0x8b, 0x08, 0, 0, 0, 0, 0, 0x02, 0x03};
    check(g_run.script > 0 && memcmp(g_run.data + g_run.script, header, sizeof header) == 0,
          "the gzip header holds mtime 0 and OS 3");
    unpack(&g_run);
    check(holds("installer/demo_installer", "installer bytes\n") && mode_of("installer/demo_installer") == 0755,
          "the installer is packed as a program");
    check(holds("game/demo_game", "game bytes\n") && mode_of("game/demo_game") == 0755,
          "the game is packed as a program");
    check(holds("payload/assets/readme.txt", "SHIMMY_PAYLOAD_CONTENT_42\n"), "the payload file matches");
    check(size_of("payload/assets/filler.txt") == strlen(filler),
          "the large payload file is whole");
    check(g_entry_count == 5, "the installer, the game, two payload files and the manifest, nothing else");
    const Entry *m = entry("SHIMMY_MANIFEST");
    char manifest[512] = {0};
    if (m && m->size < sizeof manifest) {
        memcpy(manifest, m->data, m->size);
    }
    check(strstr(manifest, "game_id=demo\n") && strstr(manifest, "version=1.2.3\n") &&
              strstr(manifest, "game_bin=demo_game\n"),
          "SHIMMY_MANIFEST names the game");
}

/* What --check, --extract and a plain start rest on. */
static void test_script(void)
{
    char line[128];
    must_format(line, sizeof line, "SHIMMY_PAYLOAD_BYTES=%zu\n", g_run.size - g_run.script);
    check(script_holds(&g_run, line), "the script knows the size of its payload");
    must_format(line, sizeof line, "SHIMMY_PAYLOAD_CKSUM=%u\n",
                cksum_of(g_run.data + g_run.script, g_run.size - g_run.script));
    check(script_holds(&g_run, line), "the script knows the checksum, so a changed byte fails --check");
    check(cksum_of((const uint8_t *)"123456789", 9) == 930766865u, "the checksum of the test is that of cksum");
    check(script_holds(&g_run, "if [ \"$actual\" != \"$expected\" ]; then\n") && script_holds(&g_run, "return 1\n"),
          "a checksum that differs is refused");
    check(script_holds(&g_run, "    verify_payload\n    mkdir -p \"$2\"\n"), "--extract verifies first");
    check(script_holds(&g_run, "verify_payload\nTMPDIR_RUN="), "a start verifies first");
    check(script_holds(&g_run, "export SHIMMY_GAME_BIN=\"$TMPDIR_RUN/game/$SHIMMY_GAME_BIN_NAME\"\n"),
          "the installer is told where the game is");
    check(script_holds(&g_run, "\"$TMPDIR_RUN/installer/$SHIMMY_INSTALLER_BIN\" \"$@\" || status=$?\nexit $status\n"),
          "the bundle ends with the exit code of its installer");
    check(!script_holds(&g_run, "shimmy: "), "the messages of the bundle name the game, not the library");
}

static void test_same_bytes(void)
{
    check(pack_tree(MEMFS_ROOT "/again.run", MEMFS_ROOT "/payload_src", NULL) == 0, "the same inputs pack again");
    load(MEMFS_ROOT "/again.run", &g_other);
    check(g_other.size == g_run.size && memcmp(g_other.data, g_run.data, g_run.size) == 0,
          "packing twice yields identical bytes");

    folder(MEMFS_ROOT "/order_a");
    folder(MEMFS_ROOT "/order_b");
    for (int i = 0; i < 8; ++i) {
        char path[1024];
        char body[32];
        must_format(path, sizeof path, "%s/order_a/f%02d", MEMFS_ROOT, i);
        must_format(body, sizeof body, "body %d", i);
        put(path, body, false);
        must_format(path, sizeof path, "%s/order_b/f%02d", MEMFS_ROOT, 7 - i);
        must_format(body, sizeof body, "body %d", 7 - i);
        put(path, body, false);
    }
    check(pack_tree(MEMFS_ROOT "/order_a.run", MEMFS_ROOT "/order_a", NULL) == 0 &&
              pack_tree(MEMFS_ROOT "/order_b.run", MEMFS_ROOT "/order_b", NULL) == 0,
          "both trees pack");
    load(MEMFS_ROOT "/order_a.run", &g_run);
    load(MEMFS_ROOT "/order_b.run", &g_other);
    check(g_other.size == g_run.size && memcmp(g_other.data, g_run.data, g_run.size) == 0,
          "a tree packs to the same bytes whatever order its files were made in");
}

static void test_refusals(void)
{
    const char *refused = MEMFS_ROOT "/refused.run";
    folder(MEMFS_ROOT "/broken_src");
    check(memfs_link(MEMFS_ROOT "/no-such-file", MEMFS_ROOT "/broken_src/gone.bin"), "a dangling link is made");
    check(pack_tree(refused, MEMFS_ROOT "/broken_src", NULL) == 1, "a payload file that is gone is refused");
    folder(MEMFS_ROOT "/twin");
    put(MEMFS_ROOT "/twin/f07", "other", false);
    check(pack_tree(refused, MEMFS_ROOT "/order_a", MEMFS_ROOT "/twin") == 1,
          "two payloads with one file name are refused");
    const char *words[] = {"shimmy_pack_run", "--output", refused, "--installer", k_installer,
                           "--game-bin", k_game, NULL};
    check(pack(words) == 2, "a bundle without an id and a version is refused");
    const char *quoted[] = {"shimmy_pack_run", "--output", refused, "--installer", k_installer,
                            "--game-bin", k_game, "--id", "de'mo", "--version", "1", NULL};
    check(pack(quoted) == 1, "an id that would leave its quotes is refused");
    check(!shimmy_fs_exists(refused), "a refused bundle leaves no file");
}

int main(void)
{
    memfs_start();
    make_inputs();
    test_contents();
    test_script();
    test_same_bytes();
    test_refusals();
    shimmy_payload_free(g_tar);
    memfs_stop();
    printf("test_shimmy_run_bundle: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
