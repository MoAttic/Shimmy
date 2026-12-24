/* SPDX-License-Identifier: MIT */
#define _POSIX_C_SOURCE 200809L

#include "shimmy/desktop.h"
#include "shimmy/firstrun.h"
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

static void mkdirs(const char *path)
{
    char err[256];
    check(shimmy_desktop_mkdir_p(path, err, sizeof err), "mkdir -p");
}

static void put(const char *path, const char *text)
{
    char parent[1024];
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

static bool read_text(const char *path, char *out, size_t cap)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return false;
    size_t n = fread(out, 1, cap - 1, f);
    fclose(f);
    out[n] = '\0';
    return true;
}

static bool has_text(const char *path, const char *want)
{
    char buf[256];
    return read_text(path, buf, sizeof buf) && strcmp(buf, want) == 0;
}

static void wipe(const char *path)
{
    shimmy_fs_remove_tree(path, NULL, 0);
}

/* A fresh folder under the scratch root for one test case. */
static void fresh_case(char *out, size_t cap, const char *name)
{
    path_in(out, cap, g_scratch, name);
    wipe(out);
    mkdirs(out);
}

/* ---- the fake game ------------------------------------------------------------------------ */

static int g_extract_calls;
static bool g_extract_fail;
static int g_validate_calls;
static int g_install_binary_calls;
static int g_shortcut_calls;

/* Media files start with "DISC:<edition>" and hold the edition key right after the colon. */
static bool fake_validate(const char *path, char *key, size_t key_cap, char *label, size_t label_cap,
                          char *err, size_t err_cap, void *userdata)
{
    (void)userdata;
    ++g_validate_calls;
    char buf[64];
    if (!read_text(path, buf, sizeof buf) || strncmp(buf, "DISC:", 5) != 0) {
        snprintf(err, err_cap, "not a game disc");
        return false;
    }
    snprintf(key, key_cap, "%s", buf + 5);
    snprintf(label, label_cap, "Edition %s", buf + 5);
    return true;
}

static bool fake_extract(const char *source, const char *stage, const char *edition, ShimmyProgressFn progress,
                         void *progress_data, char *err, size_t err_cap, void *userdata)
{
    (void)progress;
    (void)progress_data;
    (void)userdata;
    ++g_extract_calls;
    if (g_extract_fail) {
        snprintf(err, err_cap, "disk full");
        return false;
    }
    char text[1024];
    char path[1100];
    char src[64];
    read_text(source, src, sizeof src);
    path_in(path, sizeof path, stage, "boot.txt");
    snprintf(text, sizeof text, "boot %s", edition ? edition : "none");
    put(path, text);
    path_in(path, sizeof path, stage, "assets/new.dat");
    put(path, "fresh");
    return true;
}

static bool fake_install_binary(const ShimmyGameDescriptor *d, const char *dir, const char *ed, char *err, size_t cap,
                                void *u)
{
    (void)d;
    (void)dir;
    (void)ed;
    (void)err;
    (void)cap;
    (void)u;
    ++g_install_binary_calls;
    return true;
}

static bool fake_shortcuts(const ShimmyGameDescriptor *d, const char *dir, const char *bin, const char *icon,
                           bool desk, bool menu, char *err, size_t cap, void *u)
{
    (void)d;
    (void)dir;
    (void)bin;
    (void)icon;
    (void)desk;
    (void)menu;
    (void)err;
    (void)cap;
    (void)u;
    ++g_shortcut_calls;
    return true;
}

static const ShimmyEdition k_editions[] = {{"us", "North America"}, {"eu", "Europe"}};
static const char *const k_keep[] = {"saves", "settings.cfg"};

static void make_desc(ShimmyGameDescriptor *d, bool editions)
{
    memset(d, 0, sizeof *d);
    d->id = "fakegame";
    d->title = "Fake Game";
    d->version = "2.0.0";
    d->executable_name = "fakegame";
    d->media_label = "Disc image";
    d->media_filter = "*.iso;*.chd";
    d->validate_media = fake_validate;
    d->extract_media = fake_extract;
    d->install_binary = fake_install_binary;
    d->register_shortcuts = fake_shortcuts;
    d->preserved_user_paths = k_keep;
    d->preserved_user_path_count = 2;
    if (editions) {
        d->editions = k_editions;
        d->edition_count = 2;
    }
}

/* Ready when <root>/<edition>/boot.txt exists, or <root>/boot.txt for a game without editions. */
static bool fake_ready(const char *root, char *ready_dir, size_t cap, void *userdata)
{
    bool editions = userdata != NULL;
    char probe[1100];
    if (!editions) {
        path_in(probe, sizeof probe, root, "packs/default/boot.txt");
        if (!exists(probe))
            return false;
        snprintf(ready_dir, cap, "%s/packs/default", root);
        return true;
    }
    for (size_t i = 0; i < 2; ++i) {
        char dir[1024];
        char rel[128];
        snprintf(rel, sizeof rel, "packs/%s", k_editions[i].key);
        path_in(dir, sizeof dir, root, rel);
        path_in(probe, sizeof probe, dir, "boot.txt");
        if (exists(probe)) {
            snprintf(ready_dir, cap, "%s", dir);
            return true;
        }
    }
    return false;
}

static void reset_counters(void)
{
    g_extract_calls = 0;
    g_extract_fail = false;
    g_validate_calls = 0;
    g_install_binary_calls = 0;
    g_shortcut_calls = 0;
}

static void make_opts(ShimmyFirstRunOptions *o, const char *install_dir, const ShimmyPathEnv *env, bool editions)
{
    memset(o, 0, sizeof *o);
    o->install_dir = install_dir;
    o->env = env;
    o->ready = fake_ready;
    o->ready_userdata = editions ? (void *)k_editions : NULL;
    o->display = SHIMMY_FIRSTRUN_DISPLAY_NO;
}

static void make_env(ShimmyPathEnv *env, const char *home)
{
    memset(env, 0, sizeof *env);
    env->home = home;
    env->xdg_data_home = NULL;
}

/* ---- portable.txt targeting --------------------------------------------------------------- */

static void test_portable_marker_targets_exe_dir(void)
{
    char base[1024], bin[1024], home[1024], disc[1024], probe[1100];
    fresh_case(base, sizeof base, "portable-target");
    path_in(bin, sizeof bin, base, "game");
    path_in(home, sizeof home, base, "home");
    mkdirs(bin);
    mkdirs(home);
    path_in(probe, sizeof probe, bin, "portable.txt");
    put(probe, "x");
    path_in(disc, sizeof disc, bin, "game.iso");
    put(disc, "DISC:us");

    ShimmyGameDescriptor d;
    make_desc(&d, true);
    ShimmyPathEnv env;
    make_env(&env, home);
    ShimmyFirstRunOptions o;
    make_opts(&o, bin, &env, true);
    ShimmyFirstRunResult r;
    reset_counters();
    check(shimmy_firstrun_ensure(&d, &o, &r) == SHIMMY_FIRSTRUN_EXTRACTED, "portable drop in extracts");
    check(strcmp(r.root, bin) == 0, "portable root is the executable folder");
    check(r.paths.mode == SHIMMY_INSTALL_PORTABLE, "portable mode detected");
    path_in(probe, sizeof probe, bin, "packs/us/boot.txt");
    check(has_text(probe, "boot us"), "assets land beside the binary");
    path_in(probe, sizeof probe, home, ".local");
    check(!exists(probe), "nothing is written to the XDG data folder");
    path_in(probe, sizeof probe, bin, "version.txt");
    check(has_text(probe, "2.0.0\n"), "version.txt written");
    check(strcmp(r.ready_dir, probe) != 0 && strstr(r.ready_dir, "/us") != NULL, "ready dir is the edition folder");
    check(r.launch, "extraction asks the game to boot");
}

static void test_standard_targets_data_root(void)
{
    char base[1024], bin[1024], home[1024], disc[1024], probe[1100], root[1100];
    fresh_case(base, sizeof base, "standard-target");
    path_in(bin, sizeof bin, base, "game");
    path_in(home, sizeof home, base, "home");
    mkdirs(bin);
    mkdirs(home);
    snprintf(root, sizeof root, "%s/.local/share/fakegame", home);
    mkdirs(root);
    path_in(disc, sizeof disc, root, "game.chd");
    put(disc, "DISC:eu");

    ShimmyGameDescriptor d;
    make_desc(&d, true);
    ShimmyPathEnv env;
    make_env(&env, home);
    ShimmyFirstRunOptions o;
    make_opts(&o, bin, &env, true);
    ShimmyFirstRunResult r;
    reset_counters();
    check(shimmy_firstrun_ensure(&d, &o, &r) == SHIMMY_FIRSTRUN_EXTRACTED, "standard data root drop in extracts");
    check(strcmp(r.root, root) == 0, "standard root is the XDG data folder");
    path_in(probe, sizeof probe, root, "packs/eu/boot.txt");
    check(has_text(probe, "boot eu"), "assets land in the data root");
    path_in(probe, sizeof probe, bin, "eu");
    check(!exists(probe), "nothing lands beside the binary without portable.txt");

    /* The launcher folder moves the root and never the mode. */
    char launcher[1100];
    path_in(launcher, sizeof launcher, base, "launcher");
    env.launcher_data = launcher;
    ShimmyFirstRunResult r2;
    ShimmyFirstRunOptions o2;
    make_opts(&o2, bin, &env, true);
    reset_counters();
    check(shimmy_firstrun_ensure(&d, &o2, &r2) == SHIMMY_FIRSTRUN_NO_MEDIA, "launcher root has no media");
    check(strcmp(r2.root, launcher) == 0, "launcher data folder is the root");
}

static void test_standard_never_scans_binary_dir(void)
{
    char base[1024], bin[1024], home[1024], probe[1100];
    fresh_case(base, sizeof base, "standard-no-exe-scan");
    path_in(bin, sizeof bin, base, "game");
    path_in(home, sizeof home, base, "home");
    mkdirs(bin);
    mkdirs(home);
    path_in(probe, sizeof probe, bin, "beside.iso");
    put(probe, "DISC:us");

    ShimmyGameDescriptor d;
    make_desc(&d, true);
    ShimmyPathEnv env;
    make_env(&env, home);
    ShimmyFirstRunOptions o;
    make_opts(&o, bin, &env, true);
    ShimmyFirstRunResult r;
    reset_counters();
    check(shimmy_firstrun_ensure(&d, &o, &r) == SHIMMY_FIRSTRUN_NO_MEDIA, "a disc beside a standard binary is ignored");
    check(g_validate_calls == 0, "the binary folder is not scanned without portable.txt");
}

static void test_ready_assets_skip_discovery(void)
{
    char base[1024], bin[1024], probe[1100];
    fresh_case(base, sizeof base, "ready-skip");
    path_in(bin, sizeof bin, base, "game");
    mkdirs(bin);
    path_in(probe, sizeof probe, bin, "portable.txt");
    put(probe, "x");
    path_in(probe, sizeof probe, bin, "packs/us/boot.txt");
    put(probe, "boot us");
    path_in(probe, sizeof probe, bin, "other.iso");
    put(probe, "DISC:eu");

    ShimmyGameDescriptor d;
    make_desc(&d, true);
    ShimmyPathEnv env;
    make_env(&env, base);
    ShimmyFirstRunOptions o;
    make_opts(&o, bin, &env, true);
    ShimmyFirstRunResult r;
    reset_counters();
    check(shimmy_firstrun_ensure(&d, &o, &r) == SHIMMY_FIRSTRUN_READY, "ready assets answer READY");
    check(g_validate_calls == 0 && g_extract_calls == 0, "ready assets are never scanned or extracted");
}

/* ---- media discovery ---------------------------------------------------------------------- */

static void test_scan_order_filter_and_validation(void)
{
    char base[1024], bin[1024], probe[1100];
    fresh_case(base, sizeof base, "scan");
    path_in(bin, sizeof bin, base, "game");
    mkdirs(bin);
    path_in(probe, sizeof probe, bin, "portable.txt");
    put(probe, "x");
    /* a.iso is not a disc, b.txt has the wrong extension, c.ISO is the first valid one, d.chd is later. */
    path_in(probe, sizeof probe, bin, "a.iso");
    put(probe, "junk");
    path_in(probe, sizeof probe, bin, "b.txt");
    put(probe, "DISC:eu");
    path_in(probe, sizeof probe, bin, "c.ISO");
    put(probe, "DISC:us");
    path_in(probe, sizeof probe, bin, "d.chd");
    put(probe, "DISC:eu");

    ShimmyGameDescriptor d;
    make_desc(&d, true);
    ShimmyPathEnv env;
    make_env(&env, base);
    ShimmyFirstRunOptions o;
    make_opts(&o, bin, &env, true);
    ShimmyFirstRunResult r;
    reset_counters();
    check(shimmy_firstrun_ensure(&d, &o, &r) == SHIMMY_FIRSTRUN_EXTRACTED, "scan finds a valid disc");
    check(strstr(r.source, "c.ISO") != NULL, "first valid file in name order wins");
    check(g_validate_calls == 2, "the wrong extension is never validated");
    path_in(probe, sizeof probe, bin, "packs/us/boot.txt");
    check(exists(probe), "the scanned disc extracted into its edition");
}

static void test_scan_extra_dirs_and_none(void)
{
    char base[1024], bin[1024], extra[1024], probe[1100];
    fresh_case(base, sizeof base, "scan-extra");
    path_in(bin, sizeof bin, base, "game");
    path_in(extra, sizeof extra, base, "drop");
    mkdirs(bin);
    mkdirs(extra);
    path_in(probe, sizeof probe, bin, "portable.txt");
    put(probe, "x");

    ShimmyGameDescriptor d;
    make_desc(&d, false);
    ShimmyPathEnv env;
    make_env(&env, base);
    ShimmyFirstRunOptions o;
    make_opts(&o, bin, &env, false);
    ShimmyFirstRunResult r;
    reset_counters();
    check(shimmy_firstrun_ensure(&d, &o, &r) == SHIMMY_FIRSTRUN_NO_MEDIA, "no media and no display answers NO_MEDIA");
    check(r.err[0] != '\0', "NO_MEDIA explains itself");

    path_in(probe, sizeof probe, extra, "x.iso");
    put(probe, "DISC:us");
    const char *dirs[] = {extra};
    o.extra_scan_dirs = dirs;
    o.extra_scan_dir_count = 1;
    check(shimmy_firstrun_ensure(&d, &o, &r) == SHIMMY_FIRSTRUN_EXTRACTED, "extra scan folder is searched");
    path_in(probe, sizeof probe, bin, "packs/default/boot.txt");
    check(has_text(probe, "boot none"), "a game without editions extracts into the default pack");
}

static void test_explicit_and_env_media(void)
{
    char base[1024], bin[1024], good[1024], bad[1024], probe[1100], env_disc[1024];
    fresh_case(base, sizeof base, "explicit");
    path_in(bin, sizeof bin, base, "game");
    mkdirs(bin);
    path_in(probe, sizeof probe, bin, "portable.txt");
    put(probe, "x");
    path_in(good, sizeof good, base, "good.iso");
    put(good, "DISC:us");
    path_in(bad, sizeof bad, base, "bad.iso");
    put(bad, "nope");
    path_in(env_disc, sizeof env_disc, base, "env.iso");
    put(env_disc, "DISC:eu");
    /* A drop in that must lose against the explicit path and the variable. */
    path_in(probe, sizeof probe, bin, "drop.iso");
    put(probe, "DISC:eu");

    ShimmyGameDescriptor d;
    make_desc(&d, true);
    ShimmyPathEnv env;
    make_env(&env, base);
    ShimmyFirstRunOptions o;
    make_opts(&o, bin, &env, true);
    ShimmyFirstRunResult r;

    reset_counters();
    o.media_path = bad;
    check(shimmy_firstrun_ensure(&d, &o, &r) == SHIMMY_FIRSTRUN_ERROR, "an invalid explicit media is an error");
    check(strstr(r.err, "not a game disc") != NULL, "the validator cause reaches the caller");
    check(g_extract_calls == 0, "nothing extracts from an invalid explicit media");

    o.media_path = good;
    check(shimmy_firstrun_ensure(&d, &o, &r) == SHIMMY_FIRSTRUN_EXTRACTED, "explicit media extracts");
    path_in(probe, sizeof probe, bin, "packs/us/boot.txt");
    check(exists(probe), "explicit media beats the drop in");
    wipe(probe);

    path_in(probe, sizeof probe, bin, "packs/us");
    wipe(probe);
    o.media_path = NULL;
    o.media_env = "SHIMMY_TEST_FIRSTRUN_DISC";
    setenv("SHIMMY_TEST_FIRSTRUN_DISC", env_disc, 1);
    check(shimmy_firstrun_ensure(&d, &o, &r) == SHIMMY_FIRSTRUN_EXTRACTED, "env media extracts");
    path_in(probe, sizeof probe, bin, "packs/eu/boot.txt");
    check(exists(probe), "the environment variable names the media");
    unsetenv("SHIMMY_TEST_FIRSTRUN_DISC");

    /* Ready assets win over an explicit media unless it is forced. */
    reset_counters();
    o.media_env = NULL;
    o.media_path = good;
    check(shimmy_firstrun_ensure(&d, &o, &r) == SHIMMY_FIRSTRUN_READY, "ready assets are kept");
    check(g_extract_calls == 0, "no re-extract when ready");
    o.media_force = true;
    check(shimmy_firstrun_ensure(&d, &o, &r) == SHIMMY_FIRSTRUN_EXTRACTED, "a forced media re-extracts");
    check(g_extract_calls == 1, "forced extract runs once");
}

/* ---- atomic extraction -------------------------------------------------------------------- */

static void seed_old_install(const char *edition_dir)
{
    char p[1100];
    /* edition_dir is <root>/packs/<key>. The sacred user/ folder sits beside packs/. */
    char root[1100];
    snprintf(root, sizeof root, "%s", edition_dir);
    char *packs = strstr(root, "/packs/");
    check(packs != NULL, "the seeded edition folder lives under packs/");
    *packs = '\0';
    path_in(p, sizeof p, root, "user/saves/slot1.sav");
    put(p, "keepme");
    path_in(p, sizeof p, root, "user/settings.cfg");
    put(p, "volume=7");
    path_in(p, sizeof p, edition_dir, "old.dat");
    put(p, "stale");
    path_in(p, sizeof p, edition_dir, "boot.txt");
    put(p, "boot old");
    path_in(p, sizeof p, root, "version.txt");
    put(p, "1.0.0\n");
}

static void expect_no_leftovers(const char *root)
{
    char p[1100];
    char *names[] = {".shimmy-stage", ".shimmy-previous"};
    for (size_t i = 0; i < 2; ++i) {
        snprintf(p, sizeof p, "%s/%s-%lu", root, names[i], (unsigned long)getpid());
        check(!exists(p), "no staging or backup folder is left behind");
    }
}

static void test_atomic_extract_preserves_saves(void)
{
    char base[1024], bin[1024], edition_dir[1100], disc[1024], p[1100];
    fresh_case(base, sizeof base, "atomic");
    path_in(bin, sizeof bin, base, "game");
    mkdirs(bin);
    path_in(p, sizeof p, bin, "portable.txt");
    put(p, "x");
    path_in(p, sizeof p, bin, "game.bin");
    put(p, "binary");
    path_in(edition_dir, sizeof edition_dir, bin, "packs/us");
    seed_old_install(edition_dir);
    path_in(disc, sizeof disc, base, "new.iso");
    put(disc, "DISC:us");

    ShimmyGameDescriptor d;
    make_desc(&d, true);
    ShimmyPathEnv env;
    make_env(&env, base);
    ShimmyFirstRunOptions o;
    make_opts(&o, bin, &env, true);
    o.media_path = disc;
    o.media_force = true;
    ShimmyFirstRunResult r;

    /* A failing extractor leaves the old install exactly as it was. */
    reset_counters();
    g_extract_fail = true;
    check(shimmy_firstrun_ensure(&d, &o, &r) == SHIMMY_FIRSTRUN_ERROR, "a failed extract is an error");
    check(strstr(r.err, "disk full") != NULL, "the extractor cause is reported");
    path_in(p, sizeof p, edition_dir, "old.dat");
    check(has_text(p, "stale"), "the old install is untouched after a failure");
    path_in(p, sizeof p, bin, "user/saves/slot1.sav");
    check(has_text(p, "keepme"), "saves survive a failure");
    expect_no_leftovers(bin);

    /* A good extract swaps the folder and keeps the preserved paths. */
    g_extract_fail = false;
    check(shimmy_firstrun_ensure(&d, &o, &r) == SHIMMY_FIRSTRUN_EXTRACTED, "the good extract lands");
    path_in(p, sizeof p, edition_dir, "boot.txt");
    check(has_text(p, "boot us"), "new assets replace the old ones");
    path_in(p, sizeof p, edition_dir, "assets/new.dat");
    check(has_text(p, "fresh"), "new files arrive");
    path_in(p, sizeof p, edition_dir, "old.dat");
    check(!exists(p), "stale files of the old install are gone");
    path_in(p, sizeof p, bin, "user/saves/slot1.sav");
    check(has_text(p, "keepme"), "saves are preserved across the swap");
    path_in(p, sizeof p, bin, "user/settings.cfg");
    check(has_text(p, "volume=7"), "settings are preserved across the swap");
    path_in(p, sizeof p, bin, "version.txt");
    check(has_text(p, "2.0.0\n"), "version.txt shows the new version");
    path_in(p, sizeof p, bin, "game.bin");
    check(has_text(p, "binary"), "the binary beside the assets is never touched");
    expect_no_leftovers(bin);
}

static void test_extract_without_editions_keeps_saves(void)
{
    char base[1024], bin[1024], disc[1024], p[1100];
    fresh_case(base, sizeof base, "atomic-flat");
    path_in(bin, sizeof bin, base, "game");
    mkdirs(bin);
    path_in(p, sizeof p, bin, "portable.txt");
    put(p, "x");
    path_in(p, sizeof p, bin, "game.bin");
    put(p, "binary");
    path_in(p, sizeof p, bin, "saves/slot1.sav");
    put(p, "keepme");
    path_in(disc, sizeof disc, base, "new.iso");
    put(disc, "DISC:");

    ShimmyGameDescriptor d;
    make_desc(&d, false);
    ShimmyPathEnv env;
    make_env(&env, base);
    ShimmyFirstRunOptions o;
    make_opts(&o, bin, &env, false);
    o.media_path = disc;
    ShimmyFirstRunResult r;
    reset_counters();
    check(shimmy_firstrun_ensure(&d, &o, &r) == SHIMMY_FIRSTRUN_EXTRACTED, "flat extract lands");
    path_in(p, sizeof p, bin, "saves/slot1.sav");
    check(has_text(p, "keepme"), "flat extract keeps saves");
    path_in(p, sizeof p, bin, "game.bin");
    check(has_text(p, "binary"), "flat extract keeps the binary");
    path_in(p, sizeof p, bin, "packs/default/assets/new.dat");
    check(exists(p), "flat extract adds the assets");
    expect_no_leftovers(bin);

    g_extract_fail = true;
    o.media_force = true;
    check(shimmy_firstrun_ensure(&d, &o, &r) == SHIMMY_FIRSTRUN_ERROR, "flat failure is an error");
    expect_no_leftovers(bin);
}

/* ---- the wizard route --------------------------------------------------------------------- */

static const ShimmyGameDescriptor *g_seen_desc;
static char g_seen_dir[1024];
static bool g_seen_hooks_cleared;
static int g_gui_rc;
static bool g_gui_extracts;
static bool g_gui_launches;

static int fake_gui(const ShimmyGameDescriptor *d)
{
    g_seen_desc = d;
    snprintf(g_seen_dir, sizeof g_seen_dir, "%s", d->first_run_dir ? d->first_run_dir : "");
    g_seen_hooks_cleared = d->launch_game != NULL;
    if (g_gui_extracts) {
        char p[1100];
        path_in(p, sizeof p, d->first_run_dir, "packs/us/boot.txt");
        put(p, "boot us");
        if (g_gui_launches) {
            char err[64];
            d->launch_game(d, d->first_run_dir, "bin", err, sizeof err, d->userdata);
        }
    }
    return g_gui_rc;
}

static void test_wizard_route(void)
{
    char base[1024], bin[1024];
    fresh_case(base, sizeof base, "wizard-route");
    path_in(bin, sizeof bin, base, "game");
    mkdirs(bin);
    char marker[1100];
    path_in(marker, sizeof marker, bin, "portable.txt");
    put(marker, "x");

    ShimmyGameDescriptor d;
    make_desc(&d, true);
    ShimmyPathEnv env;
    make_env(&env, base);
    ShimmyFirstRunOptions o;
    make_opts(&o, bin, &env, true);
    ShimmyFirstRunResult r;

    /* No display: the wizard never runs. */
    o.gui_runner = fake_gui;
    g_seen_desc = NULL;
    check(shimmy_firstrun_ensure(&d, &o, &r) == SHIMMY_FIRSTRUN_NO_MEDIA, "no display skips the wizard");
    check(g_seen_desc == NULL, "the GUI runner is not called without a display");

    /* Display and the player cancels. */
    o.display = SHIMMY_FIRSTRUN_DISPLAY_YES;
    g_gui_rc = 0;
    g_gui_extracts = false;
    check(shimmy_firstrun_ensure(&d, &o, &r) == SHIMMY_FIRSTRUN_CANCELLED, "a cancelled wizard answers CANCELLED");
    check(strcmp(g_seen_dir, bin) == 0, "the wizard targets the portable folder in place");
    check(g_seen_hooks_cleared, "the launch hook is set on the wizard copy");
    check(d.first_run_dir == NULL, "the caller descriptor is never modified");

    /* The player extracts and launches. */
    g_gui_extracts = true;
    g_gui_launches = true;
    check(shimmy_firstrun_ensure(&d, &o, &r) == SHIMMY_FIRSTRUN_WIZARD, "an extracting wizard answers WIZARD");
    check(r.launch, "launch is requested when the player kept Launch");
    check(strstr(r.ready_dir, "/us") != NULL, "the ready dir comes from the ready callback");

    /* The player extracts and clears Launch. */
    char us[1100];
    path_in(us, sizeof us, bin, "packs/us");
    wipe(us);
    g_gui_launches = false;
    check(shimmy_firstrun_ensure(&d, &o, &r) == SHIMMY_FIRSTRUN_WIZARD, "wizard without launch still answers WIZARD");
    check(!r.launch, "launch is off when the player cleared it");

    /* The window fails to open. */
    wipe(us);
    g_gui_extracts = false;
    g_gui_rc = 1;
    check(shimmy_firstrun_ensure(&d, &o, &r) == SHIMMY_FIRSTRUN_NO_MEDIA, "a failing wizard answers NO_MEDIA");
    g_gui_rc = 0;
}

/* ---- in place portable wizard mode -------------------------------------------------------- */

static bool g_launch_hook_called;

static bool inplace_launch(const ShimmyGameDescriptor *d, const char *dir, const char *bin, char *err, size_t cap,
                           void *u)
{
    (void)d;
    (void)dir;
    (void)bin;
    (void)err;
    (void)cap;
    (void)u;
    g_launch_hook_called = true;
    return true;
}

static void test_in_place_wizard_mode(void)
{
    char base[1024], bin[1024], disc[1024], p[1100];
    fresh_case(base, sizeof base, "wizard-inplace");
    path_in(bin, sizeof bin, base, "game");
    mkdirs(bin);
    path_in(p, sizeof p, bin, "portable.txt");
    put(p, "x");
    path_in(disc, sizeof disc, base, "disc.iso");
    put(disc, "DISC:eu");
    path_in(p, sizeof p, bin, "user/saves/slot1.sav");
    put(p, "keepme");

    ShimmyGameDescriptor d;
    make_desc(&d, true);
    d.launch_game = inplace_launch;
    d.first_run_dir = bin;

    ShimmyWizardState st;
    shimmy_wizard_init(&st, &d);
    check(st.in_place, "first_run_dir switches the wizard to in place mode");
    check(strcmp(st.install_dir, bin) == 0, "the install folder is the portable folder");
    check(st.portable_mode, "portable.txt beside the binary marks portable mode");
    check(!st.create_desktop_shortcut && !st.create_menu_shortcut, "shortcut options are off");
    shimmy_wizard_set_destination(&st, "/somewhere/else");
    check(strcmp(st.install_dir, bin) == 0, "the destination cannot be changed");

    check(shimmy_wizard_set_media(&st, disc), "media validates");
    check(strcmp(shimmy_wizard_next_label(&st), "Next") == 0, "Welcome says Next");
    check(shimmy_wizard_go_next(&st) && st.step == SHIMMY_STEP_PARSING, "Welcome leads to Parsing");
    check(shimmy_wizard_parse_run(&st, NULL, NULL), "parsing completes");
    check(strcmp(shimmy_wizard_next_label(&st), "Extract") == 0, "Parsing says Extract in place");
    check(shimmy_wizard_go_next(&st), "Parsing advances");
    check(st.step == SHIMMY_STEP_INSTALL, "the options page is skipped");

    reset_counters();
    g_launch_hook_called = false;
    check(shimmy_wizard_execute_install(&st, NULL, NULL), "the in place install succeeds");
    check(g_install_binary_calls == 0, "no binary is copied");
    check(g_shortcut_calls == 0, "no shortcut is registered");
    path_in(p, sizeof p, bin, "packs/eu/boot.txt");
    check(has_text(p, "boot eu"), "assets extract directly into the portable folder");
    path_in(p, sizeof p, bin, "user/saves/slot1.sav");
    check(has_text(p, "keepme"), "saves are preserved by the wizard install");
    path_in(p, sizeof p, bin, "version.txt");
    check(has_text(p, "2.0.0\n"), "version.txt is written");
    path_in(p, sizeof p, bin, "portable.txt");
    check(exists(p), "portable.txt stays");
    check(st.step == SHIMMY_STEP_COMPLETE && st.install_succeeded, "the wizard reaches Complete");
    check(st.installed_binary_path[0] != '\0', "the running binary is the launch target");
    char text[192];
    check(shimmy_wizard_success_text(&st, text, sizeof text) && strstr(text, "extracted") != NULL,
          "the success text says extracted");
    check(shimmy_wizard_launch_installed_game(&st), "Launch runs the launch hook in process");
    check(g_launch_hook_called, "the descriptor launch hook ran");
    shimmy_wizard_destroy(&st);

    /* An in place folder without portable.txt still skips options and writes no marker. */
    char flat[1100];
    path_in(flat, sizeof flat, base, "standard-root");
    mkdirs(flat);
    d.first_run_dir = flat;
    shimmy_wizard_init(&st, &d);
    check(st.in_place && !st.portable_mode, "a folder without the marker is not portable");
    check(shimmy_wizard_set_media(&st, disc), "media validates again");
    shimmy_wizard_go_next(&st);
    shimmy_wizard_parse_run(&st, NULL, NULL);
    shimmy_wizard_go_next(&st);
    check(st.step == SHIMMY_STEP_INSTALL, "options are skipped here too");
    check(shimmy_wizard_execute_install(&st, NULL, NULL), "extract into the folder");
    path_in(p, sizeof p, flat, "portable.txt");
    check(!exists(p), "no portable.txt is invented");
    shimmy_wizard_destroy(&st);

    /* The normal wizard keeps its options page. */
    d.first_run_dir = NULL;
    shimmy_wizard_init(&st, &d);
    check(!st.in_place, "no first_run_dir keeps the normal wizard");
    shimmy_wizard_set_media(&st, disc);
    shimmy_wizard_go_next(&st);
    shimmy_wizard_parse_run(&st, NULL, NULL);
    shimmy_wizard_go_next(&st);
    check(st.step == SHIMMY_STEP_OPTIONS, "the normal wizard still shows Install Options");
    check(strcmp(shimmy_wizard_next_label(&st), "Install") == 0, "Install Options keeps its Install label");
    shimmy_wizard_destroy(&st);
}

int main(int argc, char **argv)
{
    check(argc >= 2, "expected a scratch folder as argv[1]");
    snprintf(g_scratch, sizeof g_scratch, "%s", argv[1]);
    wipe(g_scratch);
    mkdirs(g_scratch);

    test_portable_marker_targets_exe_dir();
    test_standard_targets_data_root();
    test_standard_never_scans_binary_dir();
    test_ready_assets_skip_discovery();
    test_scan_order_filter_and_validation();
    test_scan_extra_dirs_and_none();
    test_explicit_and_env_media();
    test_atomic_extract_preserves_saves();
    test_extract_without_editions_keeps_saves();
    test_wizard_route();
    test_in_place_wizard_mode();

    printf("test_shimmy_firstrun: %d checks passed\n", g_checks);
    return 0;
}
