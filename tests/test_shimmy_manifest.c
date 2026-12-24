/* SPDX-License-Identifier: MIT */
#define _POSIX_C_SOURCE 200809L

/* The install manifest and what an install may change: a fresh install, a repeat, an update,
 * Portable to Standard and back, a record that cannot be read, and data the install never touches. */

#include "shimmy/desktop.h"
#include "shimmy/manifest.h"
#include "shimmy/paths.h"
#include "shimmy/wizard.h"
#include "shimmy_fs.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

static void put(const char *path, const char *text)
{
    char parent[1300];
    char err[256];
    snprintf(parent, sizeof parent, "%s", path);
    char *slash = strrchr(parent, '/');
    if (slash) {
        *slash = '\0';
        check(shimmy_desktop_mkdir_p(parent, err, sizeof err), "make the parent folder");
    }
    check(shimmy_fs_write(path, text, strlen(text), err, sizeof err), "write a test file");
}

static bool file_is(const char *path, const char *want)
{
    char buf[4096];
    return shimmy_fs_read_text(path, buf, sizeof buf) >= 0 && strcmp(buf, want) == 0;
}

static void case_dir(char *out, size_t cap, const char *name)
{
    char err[256];
    path_in(out, cap, g_scratch, name);
    shimmy_fs_remove_tree(out, err, sizeof err);
    check(shimmy_desktop_mkdir_p(out, err, sizeof err), "make the case folder");
}

/* ---- the fake game ------------------------------------------------------------------------ */

static int g_binary_calls;

static bool fake_install_binary(const ShimmyGameDescriptor *d, const char *dir, char *err, size_t err_cap,
                                void *userdata)
{
    (void)userdata;
    char path[1200];
    char text[96];
    ++g_binary_calls;
    path_in(path, sizeof path, dir, d->executable_name);
    snprintf(text, sizeof text, "binary %s", d->version);
    return shimmy_fs_write(path, text, strlen(text), err, err_cap);
}

static const ShimmyGameDescriptor k_old = {
    .id = "fakegame", .title = "Fake Game", .version = "1.0.0", .executable_name = "fakegame",
    .install_binary = fake_install_binary};
static const ShimmyGameDescriptor k_new = {
    .id = "fakegame", .title = "Fake Game", .version = "1.1.0", .executable_name = "fakegame",
    .install_binary = fake_install_binary};

static bool install(const ShimmyGameDescriptor *desc, const char *dir, bool portable, ShimmyWizardState *st)
{
    shimmy_wizard_init(st, desc);
    st->create_desktop_shortcut = false;
    st->create_menu_shortcut = false;
    shimmy_wizard_set_destination(st, dir);
    st->portable_mode = portable;
    bool ok = shimmy_wizard_execute_install(st, NULL, NULL);
    check(ok == st->install_succeeded, "the answer and the state agree");
    shimmy_wizard_destroy(st);
    return ok;
}

/* Player data, and data the game put beside its binary. An install knows neither. */
static const char *const k_data[][2] = {
    {"user/saves/slot0.sav", "SAVE0"},
    {"user/mods/mod1/readme.txt", "MOD"},
    {"user/settings.ini", "volume=9"},
    {"data/level1.bin", "LEVEL"},
    {"settings.cfg", "legacy settings"},
};

static void seed_data(const char *dir)
{
    char p[1200];
    for (size_t i = 0; i < sizeof k_data / sizeof k_data[0]; ++i) {
        path_in(p, sizeof p, dir, k_data[i][0]);
        put(p, k_data[i][1]);
    }
}

static void check_data(const char *dir, const char *when)
{
    char p[1200];
    char msg[160];
    for (size_t i = 0; i < sizeof k_data / sizeof k_data[0]; ++i) {
        path_in(p, sizeof p, dir, k_data[i][0]);
        snprintf(msg, sizeof msg, "%s survives %s", k_data[i][0], when);
        check(file_is(p, k_data[i][1]), msg);
    }
}

static bool load(const char *dir, ShimmyManifest *m)
{
    char err[256];
    shimmy_manifest_init(m);
    return shimmy_manifest_load(dir, m, err, sizeof err) == SHIMMY_MANIFEST_LOADED;
}

static bool lists(const ShimmyManifest *m, const char *name)
{
    for (size_t i = 0; i < m->binary_count; ++i)
        if (strcmp(m->binary_files[i], name) == 0)
            return true;
    return false;
}

/* ---- the module --------------------------------------------------------------------------- */

static void test_roundtrip_and_refusals(void)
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
    check(shimmy_manifest_set_binary_files(&m, bin, 4), "program files set");
    check(m.binary_count == 3 && strcmp(m.binary_files[0], "a.bin") == 0, "program files are sorted and unique");
    check(shimmy_manifest_save(dir, &m, err, sizeof err), "save");
    path_in(p, sizeof p, dir, SHIMMY_MANIFEST_FILE ".tmp");
    check(!shimmy_fs_exists(p), "the temporary file is renamed away");
    path_in(p, sizeof p, dir, SHIMMY_MANIFEST_FILE);
    check(file_is(p, "{\n  \"manifest_format\": 2,\n  \"game_id\": \"fake\\\"game\\\\x\",\n  \"version\": \"1.2.3\",\n"
                     "  \"portable\": true,\n  \"binary\": [\n    \"a.bin\",\n    \"version.txt\",\n    \"z.png\"\n  ]\n}\n"),
          "the file holds the documented fields and nothing else");

    ShimmyManifest back;
    check(load(dir, &back), "load");
    check(strcmp(back.game_id, "fake\"game\\x") == 0 && strcmp(back.version, "1.2.3") == 0 && back.portable &&
              back.binary_count == 3,
          "fields round trip with escapes");
    size_t len_a = 0, len_b = 0;
    char *a = shimmy_manifest_to_json(&m, &len_a);
    char *b = shimmy_manifest_to_json(&back, &len_b);
    check(a && b && len_a == len_b && strcmp(a, b) == 0, "load then save gives identical bytes");
    free(a);
    free(b);
    shimmy_manifest_free(&back);

    put(p, "{\"manifest_format\": 2, \"future\": {\"a\": [1, 2, {\"b\": null}]}, \"binary\": []}");
    check(shimmy_manifest_load(dir, &m, err, sizeof err) == SHIMMY_MANIFEST_LOADED, "unknown fields are skipped");
    put(p, "{\"manifest_format\": 1, \"packs\": []}");
    check(shimmy_manifest_load(dir, &m, err, sizeof err) == SHIMMY_MANIFEST_INVALID && strstr(err, "older version"),
          "the earlier format is refused by name");
    put(p, "{\"manifest_format\": 99}");
    check(shimmy_manifest_load(dir, &m, err, sizeof err) == SHIMMY_MANIFEST_INVALID && strstr(err, "newer version"),
          "a newer format is refused by name");
    static const char *const refused[] = {
        "{ not json",
        "{}",
        "{\"manifest_format\": 0}",
        "{\"manifest_format\": 2, \"game_id\": \"a\\u0000b\"}",
        "{\"manifest_format\": 2, \"game_id\": \"a\\qb\"}",
        "{\"manifest_format\": 2, \"game_id\": \"\\ud800\"}",
        "{\"manifest_format\": 2, \"future\": oops}",
        "{\"manifest_format\": 2, \"future\": }",
        "{\"manifest_format\": 2, \"binary\": \"game\"}",
        "{\"manifest_format\": 2} trailing",
    };
    for (size_t i = 0; i < sizeof refused / sizeof refused[0]; ++i) {
        put(p, refused[i]);
        check(shimmy_manifest_load(dir, &m, err, sizeof err) == SHIMMY_MANIFEST_INVALID && err[0], refused[i]);
    }
    char long_id[300];
    snprintf(long_id, sizeof long_id, "{\"manifest_format\": 2, \"game_id\": \"%0200d\"}", 0);
    put(p, long_id);
    check(shimmy_manifest_load(dir, &m, err, sizeof err) == SHIMMY_MANIFEST_INVALID, "a name that does not fit is refused");
    char deep[1100];
    memset(deep, 'd', sizeof deep);
    deep[0] = '/';
    deep[sizeof deep - 1] = '\0';
    check(shimmy_manifest_load(deep, &m, err, sizeof err) == SHIMMY_MANIFEST_INVALID,
          "a folder path too long to read is no missing install");
    shimmy_manifest_free(&m);
}

/* ---- installs ----------------------------------------------------------------------------- */

static void test_fresh_repeat_and_update(void)
{
    char dir[1100], p[1200], first[4096], second[4096];
    case_dir(dir, sizeof dir, "update");
    seed_data(dir);
    ShimmyWizardState st;
    check(install(&k_old, dir, false, &st), "a fresh install");
    check(strstr(st.save_notice, "Saves are kept in") != NULL, "a Standard install says where saves live");
    ShimmyManifest m;
    check(load(dir, &m), "the manifest is written");
    check(strcmp(m.game_id, "fakegame") == 0 && strcmp(m.version, "1.0.0") == 0 && !m.portable, "it names the install");
    check(m.binary_count == 2 && lists(&m, "fakegame") && lists(&m, "version.txt"),
          "it lists the program files and none of the data");
    shimmy_manifest_free(&m);
    check_data(dir, "a fresh install");

    path_in(p, sizeof p, dir, SHIMMY_MANIFEST_FILE);
    check(shimmy_fs_read_text(p, first, sizeof first) > 0, "read the manifest");
    check(install(&k_old, dir, false, &st), "a repeat install");
    check(shimmy_fs_read_text(p, second, sizeof second) > 0 && strcmp(first, second) == 0,
          "a repeat writes the same manifest bytes");

    check(install(&k_new, dir, false, &st), "an update");
    path_in(p, sizeof p, dir, "fakegame");
    check(file_is(p, "binary 1.1.0"), "the update replaced the binary");
    check(load(dir, &m) && strcmp(m.version, "1.1.0") == 0 && m.binary_count == 2, "the manifest follows the update");
    shimmy_manifest_free(&m);
    check_data(dir, "an update");
}

static void test_portable_to_standard(void)
{
    char dir[1100], p[1200];
    case_dir(dir, sizeof dir, "portable");
    seed_data(dir);
    path_in(p, sizeof p, dir, SHIMMY_PORTABLE_MARKER);
    ShimmyWizardState st;
    ShimmyManifest m;
    check(install(&k_old, dir, true, &st) && strstr(st.save_notice, "Portable mode is on") &&
              strstr(st.save_notice, "/user"),
          "turning Portable on names the save folder");
    check(shimmy_fs_exists(p) && load(dir, &m) && m.portable && lists(&m, SHIMMY_PORTABLE_MARKER),
          "the marker is written and recorded");
    shimmy_manifest_free(&m);
    check(install(&k_old, dir, true, &st) && strstr(st.save_notice, "stays on"), "a repeat says it stays on");

    check(install(&k_old, dir, false, &st), "standard over portable");
    check(strstr(st.save_notice, "Portable mode is off") && strstr(st.save_notice, "stay in") &&
              strstr(st.save_notice, "/user"),
          "the notice says where the earlier saves stay");
    check(!shimmy_fs_exists(p) && shimmy_paths_detect_mode(dir) == SHIMMY_INSTALL_STANDARD, "the marker is gone");
    check(load(dir, &m) && !m.portable && !lists(&m, SHIMMY_PORTABLE_MARKER), "the manifest records Standard");
    shimmy_manifest_free(&m);
    check_data(dir, "Portable to Standard");

    check(install(&k_old, dir, true, &st) && shimmy_fs_exists(p), "Standard to Portable adds the marker back");
    check_data(dir, "Standard to Portable");
}

/* A record this build cannot read stops the setup before it writes anything. */
static void test_unreadable_record_is_refused(void)
{
    static const char *const records[][2] = {
        {"{\"manifest_format\": 1, \"game_id\": \"fakegame\", \"binary\": [], \"packs\": []}", "older version"},
        {"{\"manifest_format\": 3}", "newer version"},
        {"{ broken", "corrupt"},
    };
    char dir[1100], p[1200], other[1200];
    for (size_t i = 0; i < sizeof records / sizeof records[0]; ++i) {
        case_dir(dir, sizeof dir, "refused");
        seed_data(dir);
        path_in(p, sizeof p, dir, SHIMMY_MANIFEST_FILE);
        put(p, records[i][0]);
        ShimmyWizardState st;
        int calls = g_binary_calls;
        check(!install(&k_new, dir, false, &st), "the install is refused");
        check(strstr(st.error_message, "Uninstall the earlier version first") && strstr(st.error_message, records[i][1]),
              "the error says what to do and why");
        check(g_binary_calls == calls && file_is(p, records[i][0]), "no binary ran and the record is as it was");
        path_in(other, sizeof other, dir, "version.txt");
        check(!shimmy_fs_exists(other), "nothing was written");
        check_data(dir, "a refused install");
    }
}

int main(int argc, char **argv)
{
    if (argc > 1)
        snprintf(g_scratch, sizeof g_scratch, "%s", argv[1]);
    else
        snprintf(g_scratch, sizeof g_scratch, "/tmp/shimmy_manifest_test_%lu", (unsigned long)getpid());
    char data_home[700];
    snprintf(data_home, sizeof data_home, "%s/xdg", g_scratch);
    setenv("XDG_DATA_HOME", data_home, 1);

    test_roundtrip_and_refusals();
    test_fresh_repeat_and_update();
    test_portable_to_standard();
    test_unreadable_record_is_refused();

    shimmy_fs_remove_tree(g_scratch, NULL, 0);
    printf("shimmy_manifest tests passed (%d checks).\n", g_checks);
    return 0;
}
