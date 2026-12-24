/* SPDX-License-Identifier: MIT */
#define _POSIX_C_SOURCE 200809L

/* The install manifest lifecycle across every transition the Installer, the Portable Archive and
 * Android share: fresh, 0 to N, additive 1 to 2, 2 to 1 compatible and with a schema bump, code
 * only update, schema bump with zero zombie files, idempotent repeat, Portable to Standard, the
 * sacred user/ bucket and shimmy_firstrun_ensure. */

#include "shimmy/desktop.h"
#include "shimmy/firstrun.h"
#include "shimmy/manifest.h"
#include "shimmy/paths.h"
#include "shimmy/wizard.h"
#include "shimmy_fs.h"

#include <dirent.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int g_checks;

static void check(bool cond, const char *msg)
{
    ++g_checks;
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", msg);
        exit(1);
    }
}

static char g_scratch[512];

static void path_in(char *out, size_t cap, const char *a, const char *b)
{
    int n = snprintf(out, cap, "%s/%s", a, b);
    check(n > 0 && (size_t)n < cap, "test path fits its buffer");
}

static void mkdirs(const char *path)
{
    char err[256];
    check(shimmy_desktop_mkdir_p(path, err, sizeof err), "mkdir -p");
}

static void put(const char *path, const char *text)
{
    char parent[1100];
    snprintf(parent, sizeof parent, "%s", path);
    char *slash = strrchr(parent, '/');
    if (slash) {
        *slash = '\0';
        mkdirs(parent);
    }
    FILE *f = fopen(path, "wb");
    check(f != NULL, "open for write");
    fputs(text, f);
    fclose(f);
}

static bool exists(const char *path)
{
    return access(path, F_OK) == 0;
}

static size_t read_file(const char *path, char *out, size_t cap)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        out[0] = '\0';
        return 0;
    }
    size_t n = fread(out, 1, cap - 1, f);
    fclose(f);
    out[n] = '\0';
    return n;
}

static bool file_is(const char *path, const char *want)
{
    char buf[4096];
    read_file(path, buf, sizeof buf);
    return exists(path) && strcmp(buf, want) == 0;
}

static void wipe(const char *path)
{
    shimmy_fs_remove_tree(path, NULL, 0);
}

static void case_dir(char *out, size_t cap, const char *name)
{
    path_in(out, cap, g_scratch, name);
    wipe(out);
    mkdirs(out);
}

static size_t count_files(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d)
        return 0;
    size_t n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
            continue;
        char child[1200];
        snprintf(child, sizeof child, "%s/%s", dir, e->d_name);
        struct stat st;
        if (lstat(child, &st) == 0 && S_ISDIR(st.st_mode))
            n += count_files(child);
        else
            ++n;
    }
    closedir(d);
    return n;
}

/* ---- the fake game ------------------------------------------------------------------------ */

static int g_layout = 1;       /* What the extractor writes: a layout change is a schema bump. */
static bool g_extra = false;   /* One more file in the pack. */
static int g_extract_calls;
static int g_validate_calls;
static char g_binary_text[96];

static const ShimmyEdition k_editions[] = {{"us", "North America"}, {"eu", "Europe"}};
static const char *const k_keep[] = {"settings.cfg", "user"};

static bool fake_validate(const char *path, char *key, size_t key_cap, char *label, size_t label_cap, char *err,
                          size_t err_cap, void *userdata)
{
    (void)userdata;
    ++g_validate_calls;
    char buf[128];
    read_file(path, buf, sizeof buf);
    if (strncmp(buf, "DISC:", 5) != 0) {
        snprintf(err, err_cap, "not a game disc");
        return false;
    }
    size_t n = strcspn(buf + 5, "\n");
    snprintf(key, key_cap, "%.*s", (int)n, buf + 5);
    snprintf(label, label_cap, "Edition %.*s", (int)n, buf + 5);
    return true;
}

static bool fake_extract(const char *source, const char *stage, const char *edition, ShimmyProgressFn progress,
                         void *progress_data, char *err, size_t err_cap, void *userdata)
{
    (void)source;
    (void)progress;
    (void)progress_data;
    (void)err;
    (void)err_cap;
    (void)userdata;
    ++g_extract_calls;
    char path[1200];
    char rel[64];
    char text[128];
    snprintf(rel, sizeof rel, "boot_v%d.dat", g_layout);
    snprintf(text, sizeof text, "boot %s layout %d", edition ? edition : "none", g_layout);
    path_in(path, sizeof path, stage, rel);
    put(path, text);
    snprintf(rel, sizeof rel, "data/part%d.bin", g_layout);
    path_in(path, sizeof path, stage, rel);
    put(path, "part");
    if (g_extra) {
        path_in(path, sizeof path, stage, "extra.dat");
        put(path, "extra");
    }
    return true;
}

static bool fake_install_binary(const ShimmyGameDescriptor *d, const char *dir, const char *edition, char *err,
                                size_t err_cap, void *userdata)
{
    (void)edition;
    (void)err;
    (void)err_cap;
    (void)userdata;
    char path[1200];
    char text[96];
    path_in(path, sizeof path, dir, d->executable_name);
    snprintf(text, sizeof text, "binary %s", d->version);
    put(path, text);
    snprintf(g_binary_text, sizeof g_binary_text, "%s", text);
    return true;
}

static bool fake_shortcuts(const ShimmyGameDescriptor *d, const char *dir, const char *bin, const char *icon,
                           bool desktop, bool menu, char *err, size_t cap, void *userdata)
{
    (void)d;
    (void)dir;
    (void)bin;
    (void)icon;
    (void)desktop;
    (void)menu;
    (void)err;
    (void)cap;
    (void)userdata;
    return true;
}

static ShimmyGameDescriptor g_desc;

static void reset_game(void)
{
    memset(&g_desc, 0, sizeof g_desc);
    g_desc.id = "fakegame";
    g_desc.title = "Fake Game";
    g_desc.version = "1.0.0";
    g_desc.executable_name = "fakegame";
    g_desc.media_filter = "*.iso";
    g_desc.validate_media = fake_validate;
    g_desc.extract_media = fake_extract;
    g_desc.install_binary = fake_install_binary;
    g_desc.register_shortcuts = fake_shortcuts;
    g_desc.editions = k_editions;
    g_desc.edition_count = 2;
    g_desc.multi_media = true;
    g_desc.preserved_user_paths = k_keep;
    g_desc.preserved_user_path_count = 2;
    g_desc.pack_schema_version = 1;
    g_layout = 1;
    g_extra = false;
    g_extract_calls = 0;
    g_validate_calls = 0;
}

static void make_disc(char *out, size_t cap, const char *dir, const char *key, const char *variant)
{
    char name[64];
    char text[128];
    snprintf(name, sizeof name, "%s%s.iso", key, variant);
    snprintf(text, sizeof text, "DISC:%s\n%s", key, variant);
    path_in(out, cap, dir, name);
    put(out, text);
}

/* Wizard with the folder, the portable choice and the discs set. */
static void begin(ShimmyWizardState *st, const char *dir, bool portable, const char *const *discs, size_t n)
{
    shimmy_wizard_init(st, &g_desc);
    st->create_desktop_shortcut = false;
    st->create_menu_shortcut = false;
    for (size_t i = 0; i < n; ++i)
        check(shimmy_wizard_add_media(st, discs[i]), "media is accepted");
    shimmy_wizard_set_destination(st, dir);
    st->portable_mode = portable;
}

static void install(const char *dir, bool portable, const char *const *discs, size_t n, ShimmyLifecycle *applied)
{
    ShimmyWizardState st;
    begin(&st, dir, portable, discs, n);
    bool ok = shimmy_wizard_execute_install(&st, NULL, NULL);
    if (!ok)
        fprintf(stderr, "install error: %s\n", st.error_message);
    check(ok && st.install_succeeded, "the install succeeds");
    if (applied)
        *applied = st.applied_lifecycle;
    shimmy_wizard_destroy(&st);
}

static void seed_user(const char *dir)
{
    char p[1200];
    path_in(p, sizeof p, dir, "user/saves/slot0.sav");
    put(p, "SAVE0");
    path_in(p, sizeof p, dir, "user/memcard/card1.mcd");
    put(p, "CARD1");
    path_in(p, sizeof p, dir, "user/controller_pak.bin");
    put(p, "PAK");
    path_in(p, sizeof p, dir, "user/mods/mod1/readme.txt");
    put(p, "MOD");
    path_in(p, sizeof p, dir, "user/settings.ini");
    put(p, "volume=9");
    path_in(p, sizeof p, dir, "settings.cfg");
    put(p, "legacy settings");
}

static void check_user(const char *dir, const char *when)
{
    char p[1200];
    char msg[160];
    snprintf(msg, sizeof msg, "saves survive %s", when);
    path_in(p, sizeof p, dir, "user/saves/slot0.sav");
    check(file_is(p, "SAVE0"), msg);
    path_in(p, sizeof p, dir, "user/memcard/card1.mcd");
    check(file_is(p, "CARD1"), msg);
    path_in(p, sizeof p, dir, "user/controller_pak.bin");
    check(file_is(p, "PAK"), msg);
    path_in(p, sizeof p, dir, "user/mods/mod1/readme.txt");
    check(file_is(p, "MOD"), msg);
    path_in(p, sizeof p, dir, "user/settings.ini");
    check(file_is(p, "volume=9"), msg);
    path_in(p, sizeof p, dir, "settings.cfg");
    check(file_is(p, "legacy settings"), msg);
}

static bool load(const char *dir, ShimmyManifest *m)
{
    char err[256];
    shimmy_manifest_init(m);
    return shimmy_manifest_load(dir, m, err, sizeof err) == SHIMMY_MANIFEST_LOADED;
}

static bool has_owned(const ShimmyManifestPack *p, const char *rel)
{
    for (size_t i = 0; p && i < p->owned_count; ++i) {
        if (strcmp(p->owned_files[i], rel) == 0)
            return true;
    }
    return false;
}

/* Every owned file exists and the pack folder holds nothing else: zero zombie files. */
static void check_pack_exact(const char *dir, const ShimmyManifestPack *p, const char *what)
{
    char pack_dir[1200];
    char msg[160];
    check(p != NULL, "the pack is in the manifest");
    check(shimmy_manifest_pack_dir(dir, p->edition_key, pack_dir, sizeof pack_dir), "pack dir");
    for (size_t i = 0; i < p->owned_count; ++i) {
        char f[1300];
        path_in(f, sizeof f, dir, p->owned_files[i]);
        snprintf(msg, sizeof msg, "%s: every owned file exists", what);
        check(exists(f), msg);
    }
    snprintf(msg, sizeof msg, "%s: the pack folder holds only owned files", what);
    check(count_files(pack_dir) == p->owned_count, msg);
}

/* ---- the module --------------------------------------------------------------------------- */

static void test_module_basics(void)
{
    char sha[SHIMMY_SHA256_HEX_LEN + 1];
    shimmy_manifest_sha256_bytes("abc", 3, sha, sizeof sha);
    check(strcmp(sha, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0, "SHA-256 of abc");
    shimmy_manifest_sha256_bytes("", 0, sha, sizeof sha);
    check(strcmp(sha, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") == 0, "SHA-256 of empty");
    char big[1000];
    memset(big, 'a', sizeof big);
    shimmy_manifest_sha256_bytes(big, sizeof big, sha, sizeof sha);
    check(strcmp(sha, "41edece42d63e8d9bf515a9ba6932e1c20cbc9f5a5d134645adb5db1b9737ea3") == 0, "SHA-256 over blocks");

    check(shimmy_manifest_key_valid("us") && shimmy_manifest_key_valid("pal-2_b.1"), "plain keys are valid");
    check(!shimmy_manifest_key_valid("") && !shimmy_manifest_key_valid("..") && !shimmy_manifest_key_valid("a/b") &&
              !shimmy_manifest_key_valid(".hidden") && !shimmy_manifest_key_valid("a b"),
          "path like keys are refused");

    ShimmyManifest m;
    shimmy_manifest_init(&m);
    ShimmyManifestPack *none = shimmy_manifest_find_pack(&m, "us");
    check(none == NULL, "an empty manifest has no pack");
    check(shimmy_manifest_classify(&m, NULL, 0, 1) == SHIMMY_LIFECYCLE_FRESH, "empty classifies as fresh");
    shimmy_manifest_free(&m);
}

static void test_manifest_roundtrip_and_refusals(void)
{
    char dir[1100], p[1200], err[256];
    case_dir(dir, sizeof dir, "roundtrip");
    ShimmyManifest m;
    shimmy_manifest_init(&m);
    check(shimmy_manifest_load(dir, &m, err, sizeof err) == SHIMMY_MANIFEST_MISSING, "no manifest is MISSING");

    snprintf(m.game_id, sizeof m.game_id, "%s", "fake\"game\\x");
    snprintf(m.version, sizeof m.version, "%s", "1.2.3");
    m.portable = true;
    const char *bin[] = {"z.png", "a.bin", "a.bin", "version.txt"};
    check(shimmy_manifest_set_binary_files(&m, bin, 4), "binary files set");
    check(m.binary_count == 3 && strcmp(m.binary_files[0], "a.bin") == 0, "binary files are sorted and unique");
    check(shimmy_manifest_save(dir, &m, err, sizeof err), "save");
    char first[8192], second[8192];
    path_in(p, sizeof p, dir, SHIMMY_MANIFEST_FILE);
    read_file(p, first, sizeof first);
    path_in(p, sizeof p, dir, SHIMMY_MANIFEST_FILE ".tmp");
    check(!exists(p), "the temporary file is renamed away");

    ShimmyManifest back;
    shimmy_manifest_init(&back);
    check(shimmy_manifest_load(dir, &back, err, sizeof err) == SHIMMY_MANIFEST_LOADED, "load");
    check(strcmp(back.game_id, "fake\"game\\x") == 0 && strcmp(back.version, "1.2.3") == 0 && back.portable,
          "fields round trip with escapes");
    check(shimmy_manifest_save(dir, &back, err, sizeof err), "save again");
    path_in(p, sizeof p, dir, SHIMMY_MANIFEST_FILE);
    read_file(p, second, sizeof second);
    check(strcmp(first, second) == 0, "load then save gives identical bytes");
    shimmy_manifest_free(&back);
    shimmy_manifest_free(&m);

    put(p, "{ not json");
    shimmy_manifest_init(&m);
    check(shimmy_manifest_load(dir, &m, err, sizeof err) == SHIMMY_MANIFEST_INVALID && err[0], "corrupt is INVALID");
    put(p, "{\"manifest_format\": 99, \"packs\": []}");
    check(shimmy_manifest_load(dir, &m, err, sizeof err) == SHIMMY_MANIFEST_INVALID, "a newer format is INVALID");
    put(p, "{\"manifest_format\": 1, \"packs\": [{\"edition_key\": \"../x\"}]}");
    check(shimmy_manifest_load(dir, &m, err, sizeof err) == SHIMMY_MANIFEST_INVALID, "an unsafe key is INVALID");
    put(p, "{\"manifest_format\": 1, \"future\": {\"a\": [1, 2, {\"b\": null}]}, \"packs\": []}");
    check(shimmy_manifest_load(dir, &m, err, sizeof err) == SHIMMY_MANIFEST_LOADED, "unknown fields are skipped");
    static const char *const refused[] = {
        "{\"manifest_format\": 0, \"packs\": []}",
        "{\"manifest_format\": 1, \"game_id\": \"a\\u0000b\"}",
        "{\"manifest_format\": 1, \"game_id\": \"a\\qb\"}",
        "{\"manifest_format\": 1, \"game_id\": \"\\ud800\"}",
        "{\"manifest_format\": 1, \"future\": oops}",
        "{\"manifest_format\": 1, \"future\": }",
        ("{\"manifest_format\": 1, \"packs\": [{\"edition_key\": "
         "\"kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk\"}]}"),
    };
    for (size_t i = 0; i < sizeof refused / sizeof refused[0]; ++i) {
        put(p, refused[i]);
        check(shimmy_manifest_load(dir, &m, err, sizeof err) == SHIMMY_MANIFEST_INVALID, refused[i]);
    }
    char deep[1100];
    memset(deep, 'd', sizeof deep);
    deep[0] = '/';
    deep[sizeof deep - 1] = '\0';
    check(shimmy_manifest_load(deep, &m, err, sizeof err) == SHIMMY_MANIFEST_INVALID,
          "a folder path too long to read is no missing install");
    shimmy_manifest_free(&m);
}

/* ---- the wizard matrix -------------------------------------------------------------------- */

static void test_fresh_one_and_n(void)
{
    char base[1100], dir[1200], us[1200], eu[1200], p[1300];
    case_dir(base, sizeof base, "fresh");
    make_disc(us, sizeof us, base, "us", "");
    make_disc(eu, sizeof eu, base, "eu", "");

    /* 0 -> 1 */
    path_in(dir, sizeof dir, base, "one");
    seed_user(dir);
    ShimmyWizardState st;
    const char *one[] = {us};
    begin(&st, dir, false, one, 1);
    check(st.lifecycle == SHIMMY_LIFECYCLE_FRESH, "nothing installed is a fresh lifecycle");
    check(st.edition_count == 2 && st.editions[0].action == SHIMMY_EDITION_ADD &&
              st.editions[1].action == SHIMMY_EDITION_ADD,
          "every edition offers Add before the first install");
    check(st.editions[0].supplied && !st.editions[1].supplied, "the supplied edition is marked");
    check(!st.code_only, "a fresh install is never code only");
    check(shimmy_wizard_execute_install(&st, NULL, NULL), "fresh install");
    check(st.applied_lifecycle == SHIMMY_LIFECYCLE_FRESH, "the install applied FRESH");
    shimmy_wizard_destroy(&st);
    ShimmyManifest m;
    check(load(dir, &m), "the manifest was written");
    check(m.pack_count == 1 && strcmp(m.packs[0].edition_key, "us") == 0, "one pack, us");
    char want[SHIMMY_SHA256_HEX_LEN + 1];
    check(shimmy_manifest_sha256_file(us, want, sizeof want), "hash the media");
    check(strcmp(m.packs[0].media_sha256, want) == 0, "the pack records the media sha256");
    check(m.packs[0].pack_schema_version == 1, "the pack records the schema version");
    check(has_owned(&m.packs[0], "packs/us/boot_v1.dat") && has_owned(&m.packs[0], "packs/us/data/part1.bin"),
          "the pack lists the files it owns");
    check_pack_exact(dir, &m.packs[0], "fresh 0->1");
    check(strcmp(m.version, "1.0.0") == 0 && strcmp(m.game_id, "fakegame") == 0 && !m.portable,
          "metadata is recorded");
    size_t bin_ok = 0;
    for (size_t i = 0; i < m.binary_count; ++i)
        bin_ok += strcmp(m.binary_files[i], "fakegame") == 0 || strcmp(m.binary_files[i], "version.txt") == 0;
    check(bin_ok == 2, "bucket (a) lists the executable and version.txt");
    shimmy_manifest_free(&m);
    path_in(p, sizeof p, dir, "version.txt");
    check(file_is(p, "1.0.0\n"), "version.txt sits at the root");
    check_user(dir, "a fresh install");
    path_in(p, sizeof p, dir, ".shimmy-stage-0");
    check(count_files(dir) > 0, "folder populated");

    /* 0 -> N */
    path_in(dir, sizeof dir, base, "many");
    seed_user(dir);
    const char *two[] = {us, eu};
    begin(&st, dir, false, two, 2);
    check(shimmy_wizard_execute_install(&st, NULL, NULL) && st.applied_lifecycle == SHIMMY_LIFECYCLE_FRESH,
          "0 -> 2 installs both editions");
    shimmy_wizard_destroy(&st);
    check(load(dir, &m) && m.pack_count == 2, "two packs recorded");
    check(shimmy_manifest_find_pack(&m, "us") && shimmy_manifest_find_pack(&m, "eu"), "both editions are tracked");
    check_pack_exact(dir, shimmy_manifest_find_pack(&m, "us"), "0->2 us");
    check_pack_exact(dir, shimmy_manifest_find_pack(&m, "eu"), "0->2 eu");
    shimmy_manifest_free(&m);
    check_user(dir, "0 -> 2");
}

static void test_additive_and_removals(void)
{
    char base[1100], dir[1200], us[1200], eu[1200], p[1300], before[256], after[256];
    case_dir(base, sizeof base, "additive");
    make_disc(us, sizeof us, base, "us", "");
    make_disc(eu, sizeof eu, base, "eu", "");
    path_in(dir, sizeof dir, base, "game");
    seed_user(dir);
    ShimmyLifecycle applied;
    const char *just_us[] = {us};
    install(dir, false, just_us, 1, &applied);
    path_in(p, sizeof p, dir, "packs/us/boot_v1.dat");
    read_file(p, before, sizeof before);
    ShimmyManifest m;
    check(load(dir, &m), "manifest");
    char us_sha[SHIMMY_SHA256_HEX_LEN + 1];
    snprintf(us_sha, sizeof us_sha, "%s", m.packs[0].media_sha256);
    shimmy_manifest_free(&m);

    /* 1 -> 2 is additive. */
    ShimmyWizardState st;
    const char *just_eu[] = {eu};
    begin(&st, dir, false, just_eu, 1);
    check(st.lifecycle == SHIMMY_LIFECYCLE_ADD_EDITION, "a new edition is an additive transition");
    const ShimmyInstalledEdition *e_us = shimmy_wizard_find_edition(&st, "us");
    const ShimmyInstalledEdition *e_eu = shimmy_wizard_find_edition(&st, "eu");
    check(e_us && e_us->installed && e_us->compatible && e_us->action == SHIMMY_EDITION_REMOVE,
          "the installed edition offers Remove");
    check(e_eu && !e_eu->installed && e_eu->action == SHIMMY_EDITION_ADD, "the new edition offers Add");
    check(strcmp(e_us->media_sha256, us_sha) == 0, "the row shows the installed media sha256");
    check(shimmy_wizard_execute_install(&st, NULL, NULL) && st.applied_lifecycle == SHIMMY_LIFECYCLE_ADD_EDITION,
          "1 -> 2 install");
    shimmy_wizard_destroy(&st);
    check(load(dir, &m) && m.pack_count == 2, "both editions are installed");
    check(strcmp(shimmy_manifest_find_pack(&m, "us")->media_sha256, us_sha) == 0, "the first pack is unchanged");
    check_pack_exact(dir, shimmy_manifest_find_pack(&m, "us"), "1->2 us");
    check_pack_exact(dir, shimmy_manifest_find_pack(&m, "eu"), "1->2 eu");
    shimmy_manifest_free(&m);
    path_in(p, sizeof p, dir, "packs/us/boot_v1.dat");
    read_file(p, after, sizeof after);
    check(strcmp(before, after) == 0, "the first edition bytes are untouched by the add");
    check_user(dir, "1 -> 2");

    /* 2 -> 1 compatible: the supplied edition is replaced, the other stays. */
    char us2[1200];
    make_disc(us2, sizeof us2, base, "us", "b");
    g_extra = true;
    install(dir, false, (const char *[]){us2}, 1, &applied);
    check(applied == SHIMMY_LIFECYCLE_REINSTALL, "supplying an installed edition is a reinstall");
    check(load(dir, &m) && m.pack_count == 2, "the other edition is kept");
    const ShimmyManifestPack *pu = shimmy_manifest_find_pack(&m, "us");
    check(strcmp(pu->media_sha256, us_sha) != 0, "the replaced edition records the new media");
    check(has_owned(pu, "packs/us/extra.dat"), "the new file is tracked");
    check_pack_exact(dir, pu, "2->1 us");
    check_pack_exact(dir, shimmy_manifest_find_pack(&m, "eu"), "2->1 eu kept");
    shimmy_manifest_free(&m);
    path_in(p, sizeof p, dir, "packs/eu/boot_v1.dat");
    check(exists(p), "the other edition files remain");
    check_user(dir, "2 -> 1 compatible");

    /* Without the extra file the stale file leaves with the swap. */
    g_extra = false;
    install(dir, false, just_us, 1, &applied);
    path_in(p, sizeof p, dir, "packs/us/extra.dat");
    check(!exists(p), "a file the new pack does not own is gone");

    /* Remove an edition on request. */
    begin(&st, dir, false, just_us, 1);
    check(shimmy_wizard_set_edition_removal(&st, "eu", true), "an installed edition can be marked");
    check(!shimmy_wizard_set_edition_removal(&st, "zz", true), "an unknown edition cannot");
    check(shimmy_wizard_find_edition(&st, "eu")->remove_requested, "the mark shows in the row");
    check(shimmy_wizard_set_edition_removal(&st, "eu", false) && !shimmy_wizard_find_edition(&st, "eu")->remove_requested,
          "the mark clears");
    shimmy_wizard_set_edition_removal(&st, "eu", true);
    check(shimmy_wizard_execute_install(&st, NULL, NULL), "install with a removal");
    check(!shimmy_wizard_find_edition(&st, "eu")->installed &&
              shimmy_wizard_find_edition(&st, "eu")->action == SHIMMY_EDITION_ADD,
          "a removed edition offers Add again");
    shimmy_wizard_destroy(&st);
    path_in(p, sizeof p, dir, "packs/eu");
    check(!exists(p), "the removed edition folder is gone");
    check(load(dir, &m) && m.pack_count == 1 && !shimmy_manifest_find_pack(&m, "eu"), "the manifest dropped it");
    shimmy_manifest_free(&m);
    check_user(dir, "an edition removal");

    /* Clean Reinstall removes the other editions and still keeps user/. */
    install(dir, false, just_eu, 1, &applied);
    begin(&st, dir, false, just_us, 1);
    shimmy_wizard_set_clean_reinstall(&st, true);
    check(shimmy_wizard_execute_install(&st, NULL, NULL), "clean reinstall");
    check(!st.clean_reinstall, "clean reinstall resets after it ran");
    shimmy_wizard_destroy(&st);
    check(load(dir, &m) && m.pack_count == 1 && shimmy_manifest_find_pack(&m, "us"), "only the supplied edition is left");
    shimmy_manifest_free(&m);
    path_in(p, sizeof p, dir, "packs/eu");
    check(!exists(p), "clean reinstall removed the other edition");
    check_user(dir, "a clean reinstall");
}

static void test_schema_bump(void)
{
    char base[1100], dir[1200], us[1200], eu[1200], p[1300];
    case_dir(base, sizeof base, "bump");
    make_disc(us, sizeof us, base, "us", "");
    make_disc(eu, sizeof eu, base, "eu", "");
    path_in(dir, sizeof dir, base, "game");
    seed_user(dir);
    const char *both[] = {us, eu};
    const char *just_us[] = {us};
    install(dir, false, both, 2, NULL);
    ShimmyManifest m;
    check(load(dir, &m), "manifest");
    check(has_owned(shimmy_manifest_find_pack(&m, "us"), "packs/us/boot_v1.dat"), "layout 1 files are tracked");
    shimmy_manifest_free(&m);

    /* The game ships a new pack layout. */
    g_desc.pack_schema_version = 2;
    g_desc.version = "2.0.0";
    g_layout = 2;
    ShimmyWizardState st;
    shimmy_wizard_init(&st, &g_desc);
    shimmy_wizard_set_destination(&st, dir);
    check(st.lifecycle == SHIMMY_LIFECYCLE_SCHEMA_BUMP, "an older pack is a schema bump");
    check(!st.code_only && !shimmy_wizard_can_go_next(&st), "a schema bump needs the media again");
    check(strstr(st.notice, "North America") != NULL && strstr(st.notice, "Europe") != NULL &&
              strstr(st.notice, "cannot run") != NULL && strstr(st.notice, "saves are kept") != NULL,
          "the notice warns about both older editions and keeps saves");
    check(!shimmy_wizard_find_edition(&st, "us")->compatible, "the older pack is flagged incompatible");
    shimmy_wizard_destroy(&st);

    /* 2 -> 1 with a schema bump: us is upgraded, eu is warned about, saves stay. */
    begin(&st, dir, false, just_us, 1);
    check(st.lifecycle == SHIMMY_LIFECYCLE_SCHEMA_BUMP, "supplying one edition is still a schema bump");
    check(strstr(st.notice, "Europe") != NULL && strstr(st.notice, "North America") == NULL,
          "only the edition that is not supplied is warned about");
    check(strstr(st.notice, "upgrade it or remove it") != NULL, "the notice says to upgrade or remove");
    check(shimmy_wizard_execute_install(&st, NULL, NULL) && st.applied_lifecycle == SHIMMY_LIFECYCLE_SCHEMA_BUMP,
          "schema bump install");
    check(strstr(st.notice, "Europe") != NULL, "the warning remains for the old edition");
    shimmy_wizard_destroy(&st);
    check(load(dir, &m), "manifest");
    const ShimmyManifestPack *pu = shimmy_manifest_find_pack(&m, "us");
    const ShimmyManifestPack *pe = shimmy_manifest_find_pack(&m, "eu");
    check(pu && pu->pack_schema_version == 2 && has_owned(pu, "packs/us/boot_v2.dat"), "us was replaced at schema 2");
    check(!has_owned(pu, "packs/us/boot_v1.dat") && !has_owned(pu, "packs/us/data/part1.bin"),
          "no layout 1 file is tracked any more");
    path_in(p, sizeof p, dir, "packs/us/boot_v1.dat");
    check(!exists(p), "zero zombie files: the old boot file is gone");
    path_in(p, sizeof p, dir, "packs/us/data/part1.bin");
    check(!exists(p), "zero zombie files: the old data file is gone");
    check_pack_exact(dir, pu, "schema bump us");
    check(pe && pe->pack_schema_version == 1, "the unsupplied edition keeps its old schema");
    check_pack_exact(dir, pe, "schema bump eu kept");
    shimmy_manifest_free(&m);
    path_in(p, sizeof p, dir, "version.txt");
    check(file_is(p, "2.0.0\n"), "version.txt moved to the new version");
    check_user(dir, "a schema bump");

    /* Removing the old edition clears the warning. */
    shimmy_wizard_init(&st, &g_desc);
    shimmy_wizard_set_destination(&st, dir);
    check(st.notice[0] != '\0', "the warning shows when the wizard opens again");
    check(shimmy_wizard_set_edition_removal(&st, "eu", true), "mark the old edition");
    check(st.notice[0] == '\0', "a marked removal clears the warning");
    shimmy_wizard_destroy(&st);
    begin(&st, dir, false, just_us, 1);
    shimmy_wizard_set_edition_removal(&st, "eu", true);
    check(shimmy_wizard_execute_install(&st, NULL, NULL), "install removing the old edition");
    check(st.notice[0] == '\0', "no warning is left");
    shimmy_wizard_destroy(&st);
    path_in(p, sizeof p, dir, "packs/eu");
    check(!exists(p), "the old edition is gone");
    check_user(dir, "removing the old edition");
}

static void test_code_only_update(void)
{
    char base[1100], dir[1200], us[1200], p[1300], before[256];
    case_dir(base, sizeof base, "code-only");
    make_disc(us, sizeof us, base, "us", "");
    path_in(dir, sizeof dir, base, "game");
    seed_user(dir);
    const char *just_us[] = {us};
    install(dir, false, just_us, 1, NULL);
    path_in(p, sizeof p, dir, "packs/us/boot_v1.dat");
    read_file(p, before, sizeof before);
    ShimmyManifest m;
    check(load(dir, &m), "manifest");
    char first_pack[8192];
    char *json = shimmy_manifest_to_json(&m, NULL);
    snprintf(first_pack, sizeof first_pack, "%s", json);
    free(json);
    shimmy_manifest_free(&m);

    g_desc.version = "1.1.0";
    g_extract_calls = 0;
    ShimmyWizardState st;
    shimmy_wizard_init(&st, &g_desc);
    shimmy_wizard_set_destination(&st, dir);
    check(st.lifecycle == SHIMMY_LIFECYCLE_CODE_ONLY && st.code_only, "same schema and no media is code only");
    check(shimmy_wizard_code_only_available(&st), "code only is available");
    check(shimmy_wizard_can_go_next(&st), "Welcome offers Next with no ROM");
    check(shimmy_wizard_go_next(&st) && st.step == SHIMMY_STEP_OPTIONS, "Parsing is skipped");
    check(shimmy_wizard_can_go_next(&st), "Install Options can run");
    check(shimmy_wizard_execute_install(&st, NULL, NULL) && st.install_succeeded, "code only install");
    check(st.applied_lifecycle == SHIMMY_LIFECYCLE_CODE_ONLY, "the install applied CODE_ONLY");
    shimmy_wizard_destroy(&st);
    check(g_extract_calls == 0, "no ROM is extracted for a code only update");
    path_in(p, sizeof p, dir, "fakegame");
    check(file_is(p, "binary 1.1.0"), "the binary is replaced");
    path_in(p, sizeof p, dir, "version.txt");
    check(file_is(p, "1.1.0\n"), "version.txt is replaced");
    path_in(p, sizeof p, dir, "packs/us/boot_v1.dat");
    char after[256];
    read_file(p, after, sizeof after);
    check(strcmp(before, after) == 0, "the pack is untouched");
    check(load(dir, &m), "manifest");
    check(strcmp(m.version, "1.1.0") == 0 && m.pack_count == 1, "the manifest names the new version");
    json = shimmy_manifest_to_json(&m, NULL);
    check(strcmp(json, first_pack) != 0, "the manifest changed");
    free(json);
    check_pack_exact(dir, &m.packs[0], "code only");
    shimmy_manifest_free(&m);
    check_user(dir, "a code only update");

    /* An empty install folder with no pack is not code only. */
    char empty[1200];
    path_in(empty, sizeof empty, base, "empty");
    mkdirs(empty);
    shimmy_wizard_init(&st, &g_desc);
    shimmy_wizard_set_destination(&st, empty);
    check(!st.code_only && !shimmy_wizard_can_go_next(&st), "nothing installed needs the media");
    check(!shimmy_wizard_execute_install(&st, NULL, NULL), "executing with no media and no pack fails");
    shimmy_wizard_destroy(&st);
}

static void test_idempotent_reinstall(void)
{
    char base[1100], dir[1200], us[1200], eu[1200], p[1300];
    case_dir(base, sizeof base, "idempotent");
    make_disc(us, sizeof us, base, "us", "");
    make_disc(eu, sizeof eu, base, "eu", "");
    path_in(dir, sizeof dir, base, "game");
    seed_user(dir);
    const char *both[] = {us, eu};
    install(dir, false, both, 2, NULL);
    char m1[8192], m2[8192], b1[256], b2[256], v1[64], v2[64];
    path_in(p, sizeof p, dir, SHIMMY_MANIFEST_FILE);
    read_file(p, m1, sizeof m1);
    path_in(p, sizeof p, dir, "packs/eu/boot_v1.dat");
    read_file(p, b1, sizeof b1);
    path_in(p, sizeof p, dir, "version.txt");
    read_file(p, v1, sizeof v1);

    ShimmyLifecycle applied;
    install(dir, false, both, 2, &applied);
    check(applied == SHIMMY_LIFECYCLE_REINSTALL, "the same media is a reinstall");
    path_in(p, sizeof p, dir, SHIMMY_MANIFEST_FILE);
    read_file(p, m2, sizeof m2);
    check(strcmp(m1, m2) == 0, "the manifest is byte identical after a repeat");
    path_in(p, sizeof p, dir, "packs/eu/boot_v1.dat");
    read_file(p, b2, sizeof b2);
    check(strcmp(b1, b2) == 0, "the pack bytes are identical after a repeat");
    path_in(p, sizeof p, dir, "version.txt");
    read_file(p, v2, sizeof v2);
    check(strcmp(v1, v2) == 0, "version.txt is identical after a repeat");
    ShimmyManifest m;
    check(load(dir, &m) && m.pack_count == 2, "no pack was added or lost");
    check_pack_exact(dir, shimmy_manifest_find_pack(&m, "us"), "repeat us");
    check_pack_exact(dir, shimmy_manifest_find_pack(&m, "eu"), "repeat eu");
    shimmy_manifest_free(&m);
    path_in(p, sizeof p, dir, "packs/.us.new");
    check(!exists(p), "no staging folder is left in packs");
    path_in(p, sizeof p, dir, "packs/.us.old");
    check(!exists(p), "no backup folder is left in packs");
    check_user(dir, "a repeat reinstall");
}

static void test_portable_to_standard(void)
{
    char base[1100], dir[1200], us[1200], p[1300];
    case_dir(base, sizeof base, "portable");
    make_disc(us, sizeof us, base, "us", "");
    path_in(dir, sizeof dir, base, "game");
    seed_user(dir);
    const char *just_us[] = {us};

    ShimmyWizardState st;
    begin(&st, dir, true, just_us, 1);
    check(shimmy_wizard_execute_install(&st, NULL, NULL), "portable install");
    check(strstr(st.save_notice, "Portable mode is on") != NULL && strstr(st.save_notice, "/user") != NULL,
          "turning Portable on names the save folder");
    shimmy_wizard_destroy(&st);
    path_in(p, sizeof p, dir, SHIMMY_PORTABLE_MARKER);
    check(exists(p), "portable.txt is written");
    ShimmyManifest m;
    check(load(dir, &m) && m.portable, "the manifest records Portable");
    bool listed = false;
    for (size_t i = 0; i < m.binary_count; ++i)
        listed = listed || strcmp(m.binary_files[i], SHIMMY_PORTABLE_MARKER) == 0;
    check(listed, "portable.txt is a bucket (a) file");
    shimmy_manifest_free(&m);

    begin(&st, dir, true, just_us, 1);
    check(shimmy_wizard_execute_install(&st, NULL, NULL) && strstr(st.save_notice, "stays on") != NULL,
          "a repeat Portable install says it stays on");
    shimmy_wizard_destroy(&st);

    /* Switching Portable off removes the stale marker and says where saves go now. */
    begin(&st, dir, false, just_us, 1);
    check(shimmy_wizard_execute_install(&st, NULL, NULL), "standard reinstall over portable");
    check(strstr(st.save_notice, "Portable mode is off") != NULL, "the notice says Portable is off");
    check(strstr(st.save_notice, "stay in") != NULL && strstr(st.save_notice, "/user") != NULL,
          "the notice says the earlier saves stay in the install folder");
    shimmy_wizard_destroy(&st);
    path_in(p, sizeof p, dir, SHIMMY_PORTABLE_MARKER);
    check(!exists(p), "portable.txt is removed");
    check(shimmy_paths_detect_mode(dir) == SHIMMY_INSTALL_STANDARD, "the folder is Standard now");
    check(load(dir, &m) && !m.portable, "the manifest records Standard");
    for (size_t i = 0; i < m.binary_count; ++i)
        check(strcmp(m.binary_files[i], SHIMMY_PORTABLE_MARKER) != 0, "portable.txt is no longer listed");
    check_pack_exact(dir, &m.packs[0], "portable to standard");
    shimmy_manifest_free(&m);
    check_user(dir, "Portable to Standard");

    /* Standard to Portable adds the marker back. */
    begin(&st, dir, true, just_us, 1);
    check(shimmy_wizard_execute_install(&st, NULL, NULL) && strstr(st.save_notice, "Portable mode is on") != NULL,
          "Standard to Portable");
    shimmy_wizard_destroy(&st);
    path_in(p, sizeof p, dir, SHIMMY_PORTABLE_MARKER);
    check(exists(p), "portable.txt returns");
    check_user(dir, "Standard to Portable");
}

static void test_module_user_untouched_by_pack_ops(void)
{
    char base[1100], root[1200], stage[1200], p[1300], err[256];
    case_dir(base, sizeof base, "module-user");
    path_in(root, sizeof root, base, "root");
    path_in(stage, sizeof stage, base, "stage");
    seed_user(root);
    path_in(p, sizeof p, stage, "a.bin");
    put(p, "A");
    ShimmyManifest m;
    shimmy_manifest_init(&m);
    check(shimmy_manifest_install_pack(root, &m, stage, "k1", "", 3, err, sizeof err), "install pack");
    check(!shimmy_manifest_install_pack(root, &m, stage, "../up", "", 3, err, sizeof err), "an unsafe key is refused");
    check(shimmy_manifest_install_pack(root, &m, stage, "k2", "", 3, err, sizeof err), "install second pack");
    check(m.pack_count == 2, "two packs");

    /* An install that stopped between its two moves left k2 aside and a half made new folder. */
    char aside[1300];
    path_in(p, sizeof p, root, "packs/k2");
    path_in(aside, sizeof aside, root, "packs/.k2.old");
    check(rename(p, aside) == 0, "k2 is moved aside");
    path_in(p, sizeof p, root, "packs/.k2.new/leftover.bin");
    put(p, "L");
    path_in(p, sizeof p, base, "no-such-stage");
    check(!shimmy_manifest_install_pack(root, &m, p, "k2", "", 3, err, sizeof err), "a missing stage fails");
    path_in(p, sizeof p, root, "packs/k2/a.bin");
    check(exists(p), "the earlier pack is back after the failure");
    check(shimmy_manifest_install_pack(root, &m, stage, "k2", "", 3, err, sizeof err), "k2 installs again");
    path_in(p, sizeof p, root, "packs/k2/leftover.bin");
    check(!exists(p), "a leftover never joins the new pack");
    check(shimmy_manifest_remove_pack(root, &m, "k1", err, sizeof err), "remove one");
    check(shimmy_manifest_remove_pack(root, &m, "nope", err, sizeof err), "removing an absent pack is fine");
    check(shimmy_manifest_remove_all_packs(root, &m, err, sizeof err) && m.pack_count == 0, "remove all");
    path_in(p, sizeof p, root, "packs/k2");
    check(!exists(p), "pack folders are gone");
    check_user(root, "install and remove of packs");
    check(shimmy_manifest_ready(root, 3, NULL) == false, "an empty manifest is not ready");
    shimmy_manifest_free(&m);
}

/* ---- shimmy_firstrun_ensure --------------------------------------------------------------- */

static bool fake_ready(const char *root, char *ready_dir, size_t cap, void *userdata)
{
    (void)userdata;
    const char *keys[] = {"us", "eu", "default"};
    for (size_t i = 0; i < 3; ++i) {
        for (int layout = 1; layout <= 2; ++layout) {
            char rel[128], probe[1300];
            snprintf(rel, sizeof rel, "packs/%s/boot_v%d.dat", keys[i], layout);
            path_in(probe, sizeof probe, root, rel);
            if (exists(probe)) {
                snprintf(ready_dir, cap, "%s/packs/%s", root, keys[i]);
                return true;
            }
        }
    }
    return false;
}

static int g_gui_calls;
static char g_gui_dir[1200];

static int fake_gui(const ShimmyGameDescriptor *d)
{
    ++g_gui_calls;
    snprintf(g_gui_dir, sizeof g_gui_dir, "%s", d->first_run_dir ? d->first_run_dir : "");
    return 0;
}

static void test_firstrun_contract(void)
{
    char base[1100], bin[1200], disc[1200], p[1300], home[1200];
    case_dir(base, sizeof base, "firstrun");
    path_in(bin, sizeof bin, base, "game");
    path_in(home, sizeof home, base, "home");
    mkdirs(bin);
    mkdirs(home);
    path_in(p, sizeof p, bin, SHIMMY_PORTABLE_MARKER);
    put(p, "x");
    make_disc(disc, sizeof disc, base, "us", "");
    seed_user(bin);

    ShimmyPathEnv env;
    memset(&env, 0, sizeof env);
    env.home = home;
    ShimmyFirstRunOptions o;
    memset(&o, 0, sizeof o);
    o.install_dir = bin;
    o.env = &env;
    o.ready = fake_ready;
    o.display = SHIMMY_FIRSTRUN_DISPLAY_NO;
    ShimmyFirstRunResult r;

    /* Missing packs: the media is extracted and the manifest records it. */
    o.media_path = disc;
    check(shimmy_firstrun_ensure(&g_desc, &o, &r) == SHIMMY_FIRSTRUN_EXTRACTED, "missing packs auto extract");
    o.media_path = NULL;
    ShimmyManifest m;
    check(load(bin, &m) && m.pack_count == 1 && m.packs[0].pack_schema_version == 1, "the manifest was written");
    check(strlen(m.packs[0].media_sha256) == SHIMMY_SHA256_HEX_LEN, "the media sha256 is recorded");
    check_pack_exact(bin, &m.packs[0], "firstrun extract");
    shimmy_manifest_free(&m);
    path_in(p, sizeof p, bin, "version.txt");
    check(file_is(p, "1.0.0\n"), "version.txt written at the root");
    check_user(bin, "the first extraction");

    /* A matching pack_schema_version boots straight in with no wizard and no scan. */
    g_extract_calls = 0;
    g_validate_calls = 0;
    g_gui_calls = 0;
    o.display = SHIMMY_FIRSTRUN_DISPLAY_YES;
    o.gui_runner = fake_gui;
    check(shimmy_firstrun_ensure(&g_desc, &o, &r) == SHIMMY_FIRSTRUN_READY && r.launch, "a matching schema is READY");
    check(g_extract_calls == 0 && g_validate_calls == 0 && g_gui_calls == 0, "zero extraction, scan and wizard");
    check(shimmy_manifest_ready(bin, 1, NULL) && !shimmy_manifest_ready(bin, 2, NULL), "the shared readiness check");

    /* Schema bump with media beside the binary: auto extraction, zero zombies, user/ kept. */
    g_desc.pack_schema_version = 2;
    g_desc.version = "2.0.0";
    g_layout = 2;
    make_disc(disc, sizeof disc, bin, "us", "");
    g_gui_calls = 0;
    check(shimmy_firstrun_ensure(&g_desc, &o, &r) == SHIMMY_FIRSTRUN_EXTRACTED, "a schema bump re-extracts");
    check(g_gui_calls == 0, "the drop in media needs no wizard");
    check(load(bin, &m) && m.packs[0].pack_schema_version == 2 && has_owned(&m.packs[0], "packs/us/boot_v2.dat"),
          "the manifest moved to schema 2");
    check_pack_exact(bin, &m.packs[0], "firstrun schema bump");
    shimmy_manifest_free(&m);
    path_in(p, sizeof p, bin, "packs/us/boot_v1.dat");
    check(!exists(p), "no zombie from the old layout");
    check_user(bin, "a first run schema bump");
    check(unlink(disc) == 0, "remove the drop in media");

    /* A second schema bump with no media and a display opens the wizard in place. */
    g_desc.pack_schema_version = 3;
    g_layout = 3;
    g_gui_calls = 0;
    ShimmyFirstRunStatus s = shimmy_firstrun_ensure(&g_desc, &o, &r);
    check(g_gui_calls == 1 && strcmp(g_gui_dir, bin) == 0, "a schema bump with no media opens the in place wizard");
    check(s == SHIMMY_FIRSTRUN_CANCELLED && !r.launch, "an old pack is never READY after a bump");
    check_user(bin, "the in place wizard");

    /* No display: NO_MEDIA, never READY, and nothing is destroyed. */
    o.display = SHIMMY_FIRSTRUN_DISPLAY_NO;
    check(shimmy_firstrun_ensure(&g_desc, &o, &r) == SHIMMY_FIRSTRUN_NO_MEDIA, "a bump with no media and no display");
    path_in(p, sizeof p, bin, "packs/us/boot_v2.dat");
    check(exists(p), "the old pack stays until media arrives");
    check_user(bin, "a refused first run");

    /* A pack folder deleted by hand with the manifest left behind is extracted again. */
    g_desc.pack_schema_version = 2;
    g_layout = 2;
    path_in(p, sizeof p, bin, "packs");
    wipe(p);
    check(shimmy_firstrun_ensure(&g_desc, &o, &r) == SHIMMY_FIRSTRUN_NO_MEDIA, "missing pack files are not READY");
    make_disc(disc, sizeof disc, bin, "us", "");
    check(shimmy_firstrun_ensure(&g_desc, &o, &r) == SHIMMY_FIRSTRUN_EXTRACTED, "missing pack files extract again");
    check(shimmy_firstrun_ensure(&g_desc, &o, &r) == SHIMMY_FIRSTRUN_READY, "and then boot straight in");
    check_user(bin, "a missing pack");

    /* A corrupt manifest is rebuilt. */
    path_in(p, sizeof p, bin, SHIMMY_MANIFEST_FILE);
    put(p, "garbage");
    check(shimmy_firstrun_ensure(&g_desc, &o, &r) == SHIMMY_FIRSTRUN_EXTRACTED, "a corrupt manifest re-extracts");
    check(load(bin, &m) && m.pack_count == 1, "the manifest is rebuilt");
    shimmy_manifest_free(&m);
    check_user(bin, "a corrupt manifest");
}

int main(int argc, char **argv)
{
    check(argc >= 2, "expected a scratch folder as argv[1]");
    snprintf(g_scratch, sizeof g_scratch, "%s", argv[1]);
    wipe(g_scratch);
    mkdirs(g_scratch);

    test_module_basics();
    test_manifest_roundtrip_and_refusals();
    reset_game();
    test_fresh_one_and_n();
    reset_game();
    test_additive_and_removals();
    reset_game();
    test_schema_bump();
    reset_game();
    test_code_only_update();
    reset_game();
    test_idempotent_reinstall();
    reset_game();
    test_portable_to_standard();
    reset_game();
    test_module_user_untouched_by_pack_ops();
    reset_game();
    test_firstrun_contract();

    printf("test_shimmy_manifest: %d checks passed\n", g_checks);
    return 0;
}
