/* SPDX-License-Identifier: MIT */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "shimmy/shimmy.h"
#include "shimmy/desktop.h"
#include "shimmy/wizard.h"
#include "shimmy/paths.h"
#include "shimmy_wizard_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
#else
#include <unistd.h>
#endif

static void check(bool cond, const char *msg)
{
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", msg);
        exit(1);
    }
}

typedef struct {
    int extract_calls;
    int install_bin_calls;
    int shortcut_calls;
    int launch_calls;
    int last_progress;
    char shortcut_binary[512];
    char shortcut_icon[512];
} MockCtx;

static bool mock_validate(const char *path,
                          char *out_edition_key,
                          size_t out_edition_key_cap,
                          char *out_edition_label,
                          size_t out_edition_label_cap,
                          char *err,
                          size_t err_cap,
                          void *userdata)
{
    (void)userdata;
    if (strstr(path, "bad") != NULL) {
        snprintf(err, err_cap, "Unrecognized media image.");
        return false;
    }
    if (strstr(path, "pal") != NULL) {
        snprintf(out_edition_key, out_edition_key_cap, "eu");
        snprintf(out_edition_label, out_edition_label_cap, "Europe (PAL)");
    } else {
        snprintf(out_edition_key, out_edition_key_cap, "us");
        snprintf(out_edition_label, out_edition_label_cap, "North America (US)");
    }
    return true;
}

static bool mock_extract(const char *source_path,
                         const char *stage_dir,
                         const char *expected_edition,
                         ShimmyProgressFn progress_cb,
                         void *progress_userdata,
                         char *err,
                         size_t err_cap,
                         void *userdata)
{
    (void)source_path;
    MockCtx *ctx = (MockCtx *)userdata;
    ctx->extract_calls++;
    if (progress_cb)
        progress_cb(50, "Unpacking ROM...", progress_userdata);

    char path[1024];
    snprintf(path, sizeof path, "%s/assets.pak", stage_dir);
    FILE *f = fopen(path, "wb");
    if (!f) {
        snprintf(err, err_cap, "cannot write assets.pak");
        return false;
    }
    fprintf(f, "edition=%s\n", expected_edition ? expected_edition : "root");
    fclose(f);

    char saves_dir[1024];
    snprintf(saves_dir, sizeof saves_dir, "%s/saves", stage_dir);
    shimmy_desktop_mkdir_p(saves_dir, NULL, 0);
    snprintf(path, sizeof path, "%s/saves/slot0.sav", stage_dir);
    f = fopen(path, "wb");
    if (f) {
        fputs("DEFAULT_EMPTY_SAVE", f);
        fclose(f);
    }

    if (progress_cb)
        progress_cb(100, "Done unpacking", progress_userdata);
    return true;
}

static bool mock_extract_icon(const char *source_path,
                              uint8_t **out_rgba,
                              int *out_w,
                              int *out_h,
                              void *userdata)
{
    (void)source_path;
    (void)userdata;
    uint8_t *px = (uint8_t *)malloc(16 * 16 * 4);
    if (!px)
        return false;
    memset(px, 0xEE, 16 * 16 * 4);
    *out_rgba = px;
    *out_w = 16;
    *out_h = 16;
    return true;
}

/* The shortcut icon is <id>.ico holding a PNG on Windows and <id>.png on Linux. */
static void check_shortcut_icon(const char *icon_path)
{
    size_t len = strlen(icon_path);
    uint8_t head[30] = {0};
    FILE *f = fopen(icon_path, "rb");
    check(f != NULL, "shortcut icon file exists");
    size_t n = fread(head, 1, sizeof head, f);
    fclose(f);
#if defined(_WIN32)
    check(len > 4 && strcmp(icon_path + len - 4, ".ico") == 0, "Windows shortcut icon is an .ico");
    check(n == sizeof head && head[0] == 0 && head[1] == 0 && head[2] == 1 && head[3] == 0 &&
              head[4] == 1 && head[5] == 0,
          "Windows shortcut icon has an ICONDIR with one image");
    check(head[22] == 137 && head[23] == 'P' && head[24] == 'N' && head[25] == 'G',
          "Windows shortcut icon image is a PNG");
#else
    check(len > 4 && strcmp(icon_path + len - 4, ".png") == 0, "Linux shortcut icon is a .png");
    check(n >= 4 && head[0] == 137 && head[1] == 'P' && head[2] == 'N' && head[3] == 'G',
          "Linux shortcut icon is PNG bytes");
#endif
}

static bool mock_install_bin(const ShimmyGameDescriptor *desc,
                             const char *install_dir,
                             const char *edition_key,
                             char *err,
                             size_t err_cap,
                             void *userdata)
{
    (void)edition_key;
    MockCtx *ctx = (MockCtx *)userdata;
    ctx->install_bin_calls++;
    char bin_path[1024];
    if (!shimmy_desktop_clean_binary_path(desc, install_dir, bin_path, sizeof bin_path)) {
        snprintf(err, err_cap, "bad binary path");
        return false;
    }
    FILE *f = fopen(bin_path, "wb");
    if (!f) {
        snprintf(err, err_cap, "cannot create binary");
        return false;
    }
    fputs("GAMEBIN", f);
    fclose(f);
    return true;
}

static bool mock_register_shortcuts(const ShimmyGameDescriptor *desc,
                                    const char *install_dir,
                                    const char *binary_path,
                                    const char *icon_path,
                                    bool create_desktop_shortcut,
                                    bool create_menu_shortcut,
                                    char *err,
                                    size_t err_cap,
                                    void *userdata)
{
    (void)desc;
    (void)install_dir;
    (void)create_desktop_shortcut;
    (void)create_menu_shortcut;
    MockCtx *ctx = (MockCtx *)userdata;
    ctx->shortcut_calls++;
    snprintf(ctx->shortcut_binary, sizeof ctx->shortcut_binary, "%s", binary_path);
    snprintf(ctx->shortcut_icon, sizeof ctx->shortcut_icon, "%s", icon_path ? icon_path : "");
    return shimmy_desktop_validate_clean_exec(binary_path, err, err_cap);
}

static bool mock_launch(const ShimmyGameDescriptor *desc,
                        const char *install_dir,
                        const char *binary_path,
                        char *err,
                        size_t err_cap,
                        void *userdata)
{
    (void)desc;
    (void)install_dir;
    (void)err;
    (void)err_cap;
    MockCtx *ctx = (MockCtx *)userdata;
    ctx->launch_calls++;
    return binary_path && binary_path[0];
}

typedef struct {
    int calls;
    bool answer;
    char last_url[256];
} FakeOpener;

static bool fake_open_url(const char *url, void *ctx)
{
    FakeOpener *o = (FakeOpener *)ctx;
    o->calls++;
    snprintf(o->last_url, sizeof o->last_url, "%s", url);
    return o->answer;
}

/* The support link shows only on a successful Finish and opens through the platform opener. */
static void test_support_link(void)
{
    ShimmyGameDescriptor desc;
    memset(&desc, 0, sizeof desc);
    desc.id = "linkgame";
    desc.title = "Link Game";
    desc.version = "1.0.0";
    ShimmyWizardState st;
    memset(&st, 0, sizeof st);
    st.desc = &desc;

    FakeOpener o;
    memset(&o, 0, sizeof o);
    o.answer = true;
    for (int i = 0; i < (int)SHIMMY_STEP_FINISH; ++i) {
        st.step = (ShimmyWizardStep)i;
        st.install_succeeded = true;
        check(shimmy_wizard_support_link(&st) == NULL, "no support link before Finish");
        check(!shimmy_wizard_open_support_link(&st, fake_open_url, &o), "no open before Finish");
    }
    st.step = SHIMMY_STEP_FINISH;
    st.install_succeeded = false;
    check(shimmy_wizard_support_link(&st) == NULL, "a failed install shows no support link");
    check(!shimmy_wizard_open_support_link(&st, fake_open_url, &o), "a failed install opens nothing");
    check(o.calls == 0, "the opener never ran without a link");

    st.install_succeeded = true;
    const char *link = shimmy_wizard_support_link(&st);
    check(link && strcmp(link, "https://ko-fi.com/moalawi") == 0, "a successful Finish shows the ko-fi page");
    check(shimmy_wizard_open_support_link(&st, fake_open_url, &o), "the link opens");
    check(o.calls == 1 && strcmp(o.last_url, "https://ko-fi.com/moalawi") == 0, "the opener got the ko-fi page");

    desc.support_url = "https://example.org/support-link-game";
    check(shimmy_wizard_open_support_link(&st, fake_open_url, &o), "an override opens");
    check(o.calls == 2 && strcmp(o.last_url, desc.support_url) == 0, "the opener got the descriptor override");

    o.answer = false;
    check(!shimmy_wizard_open_support_link(&st, fake_open_url, &o), "a failed browser answers false");
    check(!shimmy_wizard_open_support_link(&st, NULL, &o), "no opener answers false");
    check(shimmy_wizard_support_link(NULL) == NULL, "NULL state shows no link");
}

/* Steps carry no subtitle. A successful Finish says one sentence, nothing else says it. */
static void test_success_text(void)
{
    ShimmyGameDescriptor desc;
    memset(&desc, 0, sizeof desc);
    desc.id = "okgame";
    desc.title = "OK Game";
    desc.version = "1.0.0";
    ShimmyWizardState st;
    memset(&st, 0, sizeof st);
    st.desc = &desc;
    char out[192];
    for (int i = 0; i < (int)SHIMMY_STEP_FINISH; ++i) {
        st.step = (ShimmyWizardStep)i;
        st.install_succeeded = true;
        check(!shimmy_wizard_success_text(&st, out, sizeof out) && out[0] == '\0',
              "no success sentence before Finish");
    }
    st.step = SHIMMY_STEP_FINISH;
    st.install_succeeded = false;
    check(!shimmy_wizard_success_text(&st, out, sizeof out) && out[0] == '\0', "a failed Finish has no sentence");
    st.install_succeeded = true;
    check(shimmy_wizard_success_text(&st, out, sizeof out) &&
              strcmp(out, "OK Game has been successfully installed.") == 0,
          "a successful Finish says the game has been successfully installed");
    check(strstr(out, "Shimmy") == NULL && strstr(out, "shimmy") == NULL, "the sentence never names the library");
    desc.title = NULL;
    check(shimmy_wizard_success_text(&st, out, sizeof out) && strcmp(out, "Game has been successfully installed.") == 0,
          "an untitled game reads Game");
    check(!shimmy_wizard_success_text(NULL, out, sizeof out) && out[0] == '\0', "NULL state writes nothing");
    check(!shimmy_wizard_success_text(&st, NULL, 0), "no buffer answers false");
}

static void on_prog(int pct, const char *stage, void *userdata)
{
    (void)stage;
    MockCtx *ctx = (MockCtx *)userdata;
    ctx->last_progress = pct;
}

static bool file_exists(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return false;
    fclose(f);
    return true;
}

static void join2(char *out, size_t cap, const char *a, const char *b)
{
    snprintf(out, cap, "%s/%s", a, b);
}

/* Validator that reports no edition, so duplicates are found by normalized path only. */
static bool mock_validate_plain(const char *path,
                                char *out_edition_key,
                                size_t out_edition_key_cap,
                                char *out_edition_label,
                                size_t out_edition_label_cap,
                                char *err,
                                size_t err_cap,
                                void *userdata)
{
    (void)out_edition_key;
    (void)out_edition_key_cap;
    (void)out_edition_label;
    (void)out_edition_label_cap;
    (void)userdata;
    if (strstr(path, "bad") != NULL) {
        snprintf(err, err_cap, "Unrecognized media image.");
        return false;
    }
    return true;
}

typedef struct {
    int calls;
    size_t last_count;
    char paths[SHIMMY_MAX_MEDIA_ITEMS][256];
} SetCtx;

static SetCtx g_set;

static bool mock_extract_set(const char *const *paths,
                             size_t path_count,
                             const char *stage_dir,
                             ShimmyProgressFn progress_cb,
                             void *progress_userdata,
                             char *err,
                             size_t err_cap,
                             void *userdata)
{
    (void)userdata;
    g_set.calls++;
    g_set.last_count = path_count;
    for (size_t i = 0; i < path_count && i < SHIMMY_MAX_MEDIA_ITEMS; ++i)
        snprintf(g_set.paths[i], sizeof g_set.paths[i], "%s", paths[i]);
    if (progress_cb)
        progress_cb(100, "Set extracted.", progress_userdata);
    char out[1024];
    join2(out, sizeof out, stage_dir, "set.pak");
    FILE *f = fopen(out, "wb");
    if (!f) {
        snprintf(err, err_cap, "cannot write set.pak");
        return false;
    }
    fprintf(f, "SET:%zu\n", path_count);
    fclose(f);
    return true;
}

/* Multi-media list: add, deduplicate by edition key, refuse invalid and full, remove and clear. */
static void test_multi_media_list(void)
{
    static const ShimmyEdition editions[] = {{"us", "North America (US)"}, {"eu", "Europe (PAL)"}};
    MockCtx mctx;
    memset(&mctx, 0, sizeof mctx);
    ShimmyGameDescriptor desc;
    memset(&desc, 0, sizeof desc);
    desc.id = "multigame";
    desc.title = "Multi Game";
    desc.version = "1.0.0";
    desc.editions = editions;
    desc.edition_count = 2;
    desc.userdata = &mctx;
    desc.validate_media = mock_validate;
    desc.extract_icon = mock_extract_icon;
    desc.multi_media = true;

    ShimmyWizardState st;
    shimmy_wizard_init(&st, &desc);
    check(st.media_count == 0 && !shimmy_wizard_can_go_next(&st), "empty list keeps Next disabled");

    check(shimmy_wizard_add_media(&st, "/tmp/disc_us.iso"), "first item added");
    check(st.media_count == 1 && st.media_valid && !st.media_error, "one valid item");
    check(strcmp(st.media_items[0].edition_key, "us") == 0, "item carries its edition key");
    check(strcmp(st.media_status, "1 media item verified.") == 0, "status counts one item");
    check(st.edition_key[0] == '\0', "a multi-media state keeps no single edition");
    check(st.extracted_icon_rgba != NULL, "the first item supplies the preview icon");
    check(shimmy_wizard_can_go_next(&st), "a valid item enables Next");

    check(!shimmy_wizard_add_media(&st, "/tmp/other_us.iso"), "same edition key is a duplicate");
    check(st.media_count == 1 && st.media_error, "duplicate leaves the list and flags the status");
    check(strcmp(st.media_status, "That media is already in the list.") == 0, "duplicate status");
    check(st.media_valid && shimmy_wizard_can_go_next(&st), "a refused add keeps the list valid");

    check(!shimmy_wizard_add_media(&st, "/tmp/bad_us.iso"), "invalid media refused");
    check(st.media_count == 1 && strcmp(st.media_status, "Unrecognized media image.") == 0,
          "invalid media shows the validator cause");

    check(shimmy_wizard_add_media(&st, "/tmp/disc_pal.iso"), "second edition added");
    check(st.media_count == 2 && strcmp(st.media_path, "/tmp/disc_pal.iso") == 0, "media_path mirrors the last add");
    check(strcmp(st.media_status, "2 media items verified.") == 0, "status counts two items");

    char row[512];
    shimmy_wizard_media_row_text(&st.media_items[1], row, sizeof row);
    check(strcmp(row, "Europe (PAL): disc_pal.iso") == 0, "row shows label and file name");

    check(!shimmy_wizard_remove_media(&st, 5), "remove out of range refused");
    check(shimmy_wizard_remove_media(&st, 0), "remove first item");
    check(st.media_count == 1 && strcmp(st.media_items[0].edition_key, "eu") == 0, "list shifted down");
    check(st.extracted_icon_rgba != NULL, "icon stays while items remain");

    shimmy_wizard_clear_media(&st);
    check(st.media_count == 0 && !st.media_valid && st.media_path[0] == '\0', "clear empties the list");
    check(st.extracted_icon_rgba == NULL, "clear drops the preview icon");
    check(!shimmy_wizard_can_go_next(&st), "clear disables Next");
    check(shimmy_wizard_choose_media(&st, "/tmp/disc_us.iso") && st.media_count == 1,
          "choose adds for a multi-media descriptor");
    shimmy_wizard_destroy(&st);

    /* Without edition keys, duplicates are found by normalized path. */
    desc.validate_media = mock_validate_plain;
    desc.extract_icon = NULL;
    shimmy_wizard_init(&st, &desc);
    check(shimmy_wizard_add_media(&st, "/tmp/a/./x.iso"), "path item added");
    check(!shimmy_wizard_add_media(&st, "/tmp//a/x.iso"), "doubled slash is the same path");
    check(!shimmy_wizard_add_media(&st, "/tmp/a/b/../x.iso"), "dot dot segment is the same path");
    check(!shimmy_wizard_add_media(&st, "/tmp/a/x.iso/"), "trailing slash is the same path");
    check(shimmy_wizard_add_media(&st, "/tmp/a/y.iso"), "another path added");
    shimmy_wizard_media_row_text(&st.media_items[1], row, sizeof row);
    check(strcmp(row, "y.iso") == 0, "row without a label shows the file name");

    char p[64];
    for (int i = 2; i < SHIMMY_MAX_MEDIA_ITEMS; ++i) {
        snprintf(p, sizeof p, "/tmp/a/disc%02d.iso", i);
        check(shimmy_wizard_add_media(&st, p), "fill the list");
    }
    check(st.media_count == SHIMMY_MAX_MEDIA_ITEMS, "list holds SHIMMY_MAX_MEDIA_ITEMS");
    check(!shimmy_wizard_add_media(&st, "/tmp/a/one_more.iso"), "full list refuses an add");
    check(strcmp(st.media_status, "The media list is full.") == 0, "full status");
    check(st.media_count == SHIMMY_MAX_MEDIA_ITEMS, "full list unchanged");
    shimmy_wizard_destroy(&st);

    /* A single-media descriptor keeps set_media semantics through choose. */
    desc.multi_media = false;
    shimmy_wizard_init(&st, &desc);
    check(shimmy_wizard_choose_media(&st, "/tmp/a/x.iso") && st.media_count == 0 && st.media_valid,
          "choose sets single media");
    check(strcmp(st.media_path, "/tmp/a/x.iso") == 0, "single media path set");
    shimmy_wizard_destroy(&st);
}

/* Multi-media install: extract_media per item into edition folders, then extract_media_set. */
static void test_multi_media_install(const char *tmp_root)
{
    static const ShimmyEdition editions[] = {{"us", "North America (US)"}, {"eu", "Europe (PAL)"}};
    MockCtx mctx;
    memset(&mctx, 0, sizeof mctx);
    ShimmyGameDescriptor desc;
    memset(&desc, 0, sizeof desc);
    desc.id = "multigame";
    desc.title = "Multi Game";
    desc.version = "3.1.0";
    desc.executable_name = "multigame";
    desc.editions = editions;
    desc.edition_count = 2;
    desc.userdata = &mctx;
    desc.validate_media = mock_validate;
    desc.extract_media = mock_extract;
    desc.install_binary = mock_install_bin;
    desc.register_shortcuts = mock_register_shortcuts;
    desc.multi_media = true;

    char dir[600];
    join2(dir, sizeof dir, tmp_root, "multi_fallback");
    ShimmyWizardState st;
    shimmy_wizard_init(&st, &desc);
    check(shimmy_wizard_add_media(&st, "/tmp/disc_us.iso") && shimmy_wizard_add_media(&st, "/tmp/disc_pal.iso"),
          "two editions added");
    shimmy_wizard_set_destination(&st, dir);
    check(shimmy_wizard_execute_install(&st, on_prog, &mctx), "fallback install succeeds");
    check(st.install_succeeded && mctx.extract_calls == 2, "extract_media ran once per item");
    check(mctx.last_progress == 100, "fallback progress reached 100%");
    char path[700];
    join2(path, sizeof path, dir, "us/assets.pak");
    check(file_exists(path), "us item staged into its edition folder");
    join2(path, sizeof path, dir, "eu/assets.pak");
    check(file_exists(path), "eu item staged into its edition folder");
    char ver[64];
    check(shimmy_read_version_file(dir, NULL, ver, sizeof ver) && strcmp(ver, "3.1.0") == 0,
          "multi-media install writes the root version.txt");
    shimmy_wizard_destroy(&st);

    /* extract_media_set wins over extract_media and gets every path in order. */
    memset(&g_set, 0, sizeof g_set);
    desc.extract_media_set = mock_extract_set;
    join2(dir, sizeof dir, tmp_root, "multi_set");
    shimmy_wizard_init(&st, &desc);
    check(shimmy_wizard_add_media(&st, "/tmp/disc_pal.iso") && shimmy_wizard_add_media(&st, "/tmp/disc_us.iso"),
          "two editions added for the set");
    shimmy_wizard_set_destination(&st, dir);
    int before = mctx.extract_calls;
    check(shimmy_wizard_execute_install(&st, on_prog, &mctx), "set install succeeds");
    check(g_set.calls == 1 && g_set.last_count == 2, "extract_media_set ran once with two paths");
    check(strcmp(g_set.paths[0], "/tmp/disc_pal.iso") == 0 && strcmp(g_set.paths[1], "/tmp/disc_us.iso") == 0,
          "set paths keep the add order");
    check(mctx.extract_calls == before, "extract_media did not run beside the set");
    join2(path, sizeof path, dir, "set.pak");
    check(file_exists(path), "set output installed at the root");
    shimmy_wizard_destroy(&st);

    /* A single-media descriptor with only extract_media_set gets a one-path set. */
    memset(&g_set, 0, sizeof g_set);
    desc.multi_media = false;
    desc.extract_media = NULL;
    join2(dir, sizeof dir, tmp_root, "single_set");
    shimmy_wizard_init(&st, &desc);
    check(shimmy_wizard_set_media(&st, "/tmp/disc_us.iso"), "single media set");
    shimmy_wizard_set_destination(&st, dir);
    check(shimmy_wizard_execute_install(&st, on_prog, &mctx), "single set install succeeds");
    check(g_set.calls == 1 && g_set.last_count == 1 && strcmp(g_set.paths[0], "/tmp/disc_us.iso") == 0,
          "single media gets a one-path set");
    join2(path, sizeof path, dir, "us/set.pak");
    check(file_exists(path), "single media keeps its edition folder");
    shimmy_wizard_destroy(&st);
}

static int g_gui_calls;

static int fake_run_gui(const ShimmyGameDescriptor *desc)
{
    (void)desc;
    g_gui_calls++;
    return 7;
}

/* shimmy_installer_main routes uninstall flags to the uninstaller and everything else to the GUI. */
static void test_installer_main(const char *tmp_root)
{
    ShimmyGameDescriptor desc;
    memset(&desc, 0, sizeof desc);
    desc.id = "routegame";
    desc.title = "Route Game";
    desc.version = "4.0.0";
    desc.executable_name = "routegame";
    shimmy_installer_set_gui_runner(fake_run_gui);
    g_gui_calls = 0;

    char prog[] = "installer";
    char *no_args[] = {prog, NULL};
    check(shimmy_installer_main(&desc, 1, no_args) == 7 && g_gui_calls == 1, "no arguments run the GUI");

    char version[] = "--version";
    char *ver_args[] = {prog, version, NULL};
    check(shimmy_installer_main(&desc, 2, ver_args) == 0 && g_gui_calls == 1, "--version answers 0 without the GUI");

    char silent[] = "--silent";
    char *silent_args[] = {prog, silent, NULL};
    check(shimmy_installer_main(&desc, 2, silent_args) == 2 && g_gui_calls == 1,
          "--silent alone is a bad uninstall command line");

    char dir[600];
    join2(dir, sizeof dir, tmp_root, "route_refused");
    char err[256];
    check(shimmy_desktop_mkdir_p(dir, err, sizeof err), "mkdir refused folder");
    char uninstall[] = "--uninstall";
    char keep[] = "--keep-user-data";
    char install_dir[] = "--install-dir";
    char *refused_args[] = {prog, uninstall, silent, keep, install_dir, dir, NULL};
    check(shimmy_installer_main(&desc, 6, refused_args) == 1 && g_gui_calls == 1,
          "a folder with no install marker is refused");

    /* A portable folder uninstalls with --uninstall implied by the silent flags. */
    join2(dir, sizeof dir, tmp_root, "route_portable");
    MockCtx ctx = {0};
    desc.userdata = &ctx;
    desc.validate_media = mock_validate;
    desc.extract_media = mock_extract;
    desc.install_binary = mock_install_bin;
    desc.register_shortcuts = mock_register_shortcuts;
    ShimmyWizardState st;
    shimmy_wizard_init(&st, &desc);
    check(shimmy_wizard_set_media(&st, "/tmp/game_us.z64"), "portable media accepted");
    shimmy_wizard_set_destination(&st, dir);
    st.portable_mode = true;
    check(shimmy_wizard_execute_install(&st, NULL, NULL), "portable install succeeds");
    check(shimmy_paths_detect_mode(dir) == SHIMMY_INSTALL_PORTABLE, "wizard wrote portable.txt");
    check(st.create_desktop_shortcut && st.create_menu_shortcut && ctx.shortcut_calls == 0,
          "portable ignores both default shortcut requests");
    shimmy_wizard_destroy(&st);
    char everything[] = "--remove-everything";
    char *implied_args[] = {prog, silent, everything, install_dir, dir, NULL};
    check(shimmy_installer_main(&desc, 5, implied_args) == 0 && g_gui_calls == 1,
          "silent flags without --uninstall still uninstall");
    char marker[700];
    join2(marker, sizeof marker, dir, SHIMMY_PORTABLE_MARKER);
    check(!file_exists(marker), "the portable install was removed");

    check(shimmy_installer_main(NULL, 1, no_args) == 2, "NULL descriptor answers 2");
    shimmy_installer_set_gui_runner(NULL);
}

int main(void)
{
    char tmp_root[512];
#if defined(_WIN32)
    char base[256];
    GetTempPathA(sizeof base, base);
    snprintf(tmp_root, sizeof tmp_root, "%sshimmy_wizard_test_%lu", base, (unsigned long)GetCurrentProcessId());
#else
    snprintf(tmp_root, sizeof tmp_root, "/tmp/shimmy_wizard_test_%lu", (unsigned long)getpid());
#endif
    shimmy_desktop_uninstall(tmp_root, NULL, 0, true, NULL, 0);

    static const ShimmyEdition editions[] = {
        {"us", "North America (US)"},
        {"eu", "Europe (PAL)"}
    };
    static const char *const preserved[] = {"saves", "settings.ini"};

    MockCtx mctx;
    memset(&mctx, 0, sizeof mctx);

    ShimmyGameDescriptor desc = {
        .id = "wizgame",
        .title = "Wizard Game",
        .version = "2.0.0",
        .executable_name = "wizgame",
        .accent_rgb = 0xE11D48u,
        .media_label = "ROM file",
        .media_filter = "*.z64;*.iso",
        .editions = editions,
        .edition_count = 2,
        .preserved_user_paths = preserved,
        .preserved_user_path_count = 2,
        .userdata = &mctx,
        .validate_media = mock_validate,
        .extract_media = mock_extract,
        .extract_icon = mock_extract_icon,
        .install_binary = mock_install_bin,
        .register_shortcuts = mock_register_shortcuts,
        .launch_game = mock_launch
    };

    /* Pre-populate an older US edition install with user save data */
    char err[256];
    check(shimmy_write_version_file(tmp_root, "us", "1.5.0", err, sizeof err), "seed older us version");
    char save_dir[640];
    snprintf(save_dir, sizeof save_dir, "%s/us/saves", tmp_root);
    check(shimmy_desktop_mkdir_p(save_dir, err, sizeof err), "mkdir seeded saves");
    char save_file[700];
    snprintf(save_file, sizeof save_file, "%s/slot0.sav", save_dir);
    FILE *sf = fopen(save_file, "wb");
    check(sf != NULL, "seed save file");
    fputs("PLAYER_PROGRESS_99", sf);
    fclose(sf);

    ShimmyWizardState st;
    shimmy_wizard_init(&st, &desc);
    check(st.step == SHIMMY_STEP_SELECT_MEDIA, "initial step is Select Media");
    check(!shimmy_wizard_can_go_back(&st), "cannot go back from step 0");
    check(!shimmy_wizard_can_go_next(&st), "cannot advance without valid media");

    /* Invalid media keeps Next disabled */
    check(!shimmy_wizard_set_media(&st, "/tmp/bad_image.iso"), "invalid media rejected");
    check(!shimmy_wizard_can_go_next(&st), "next still disabled on invalid media");

    /* Valid US media enables Next and extracts preview icon */
    check(shimmy_wizard_set_media(&st, "/tmp/game_us.z64"), "valid media accepted");
    check(strcmp(st.edition_key, "us") == 0, "detected us edition key");
    check(st.extracted_icon_rgba != NULL && st.extracted_icon_w == 16, "extracted preview icon");
    check(shimmy_wizard_can_go_next(&st), "next enabled after valid media");

    /* Advance to Destination and Options */
    check(shimmy_wizard_go_next(&st), "advance to Destination");
    check(st.step == SHIMMY_STEP_DESTINATION, "step is Destination");
    shimmy_wizard_set_destination(&st, tmp_root);
    check(strcmp(st.installed_version, "1.5.0") == 0, "detected installed us edition 1.5.0");
    check(st.version_summary.relation == SHIMMY_VER_UPGRADE && st.version_summary.tone == SHIMMY_TONE_POSITIVE,
          "1.5.0 -> 2.0.0 is positive Upgrade");

    /* Check Back and Next roundtrip */
    check(shimmy_wizard_go_back(&st), "back to Select Media");
    check(st.step == SHIMMY_STEP_SELECT_MEDIA, "returned to Select Media");
    check(shimmy_wizard_go_next(&st), "forward to Destination again");
    check(shimmy_wizard_go_next(&st), "advance to Ready");
    check(st.step == SHIMMY_STEP_READY, "step is Ready");

    check(!st.portable_mode, "standard mode by default");
    check(shimmy_wizard_execute_install(&st, on_prog, &mctx), "execute install succeeds");
    check(st.step == SHIMMY_STEP_FINISH, "step transitioned to Finish");
    check(shimmy_paths_detect_mode(tmp_root) == SHIMMY_INSTALL_STANDARD, "standard skips portable.txt");
    check(st.install_succeeded, "install_succeeded is true");
    check(mctx.extract_calls == 1 && mctx.install_bin_calls == 1 && mctx.shortcut_calls == 1,
          "all install callbacks invoked");
    check(mctx.last_progress == 100, "progress reached 100%");
    check(strstr(mctx.shortcut_binary, "wizgame") != NULL, "shortcut points to clean game binary");
    check_shortcut_icon(mctx.shortcut_icon);

    /* Verify version.txt updated and save file preserved */
    char updated_ver[64];
    check(shimmy_read_version_file(tmp_root, "us", updated_ver, sizeof updated_ver), "read updated version.txt");
    check(strcmp(updated_ver, "2.0.0") == 0, "version.txt updated to 2.0.0");

    char save_buf[64] = {0};
    sf = fopen(save_file, "rb");
    check(sf != NULL, "reopen preserved save file");
    size_t n = fread(save_buf, 1, sizeof save_buf - 1, sf);
    fclose(sf);
    save_buf[n] = '\0';
    check(strcmp(save_buf, "PLAYER_PROGRESS_99") == 0, "player save preserved during upgrade");

    /* Verify launch callback */
    check(shimmy_wizard_launch_installed_game(&st), "launch installed game succeeds");
    check(mctx.launch_calls == 1, "launch callback invoked once");

    /* The real install ends on a Finish that shows the support link. */
    const char *after_install = shimmy_wizard_support_link(&st);
    check(after_install && strcmp(after_install, SHIMMY_DEFAULT_SUPPORT_URL) == 0,
          "a real install ends on the support link");
    test_support_link();
    test_success_text();
    test_multi_media_list();
    test_multi_media_install(tmp_root);
    test_installer_main(tmp_root);

    shimmy_wizard_destroy(&st);
    shimmy_desktop_uninstall(tmp_root, NULL, 0, true, NULL, 0);
    puts("shimmy_wizard tests passed.");
    return 0;
}
