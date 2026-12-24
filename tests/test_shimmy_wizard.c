/* SPDX-License-Identifier: MIT */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "shimmy/shimmy.h"
#include "shimmy/desktop.h"
#include "shimmy/wizard.h"
#include "shimmy/paths.h"
#include "shimmy_fs.h"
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

static char g_media_dir[560];

/* Answers the path of a small media file, made on first use. A path stays valid for seven more calls. */
static const char *rom(const char *name)
{
    static char paths[8][640];
    static size_t next;
    char *path = paths[next++ % 8];
    check(shimmy_desktop_mkdir_p(g_media_dir, NULL, 0), "make the media folder");
    check(shimmy_fs_join(path, sizeof paths[0], g_media_dir, name), "media path fits");
    if (!shimmy_fs_exists(path))
        check(shimmy_fs_write(path, name, strlen(name), NULL, 0), "write a media file");
    return path;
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

/* A 1x1 PNG standing in for the descriptor's embedded game icon. */
static const uint8_t game_icon_png[] = {
    0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 'I', 'H', 'D', 'R',
    0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0x1F, 0x15, 0xC4,
    0x89, 0x00, 0x00, 0x00, 0x0D, 'I', 'D', 'A', 'T', 0x78, 0x9C, 0x63, 0xF8, 0xCF, 0xC0, 0xF0,
    0x1F, 0x00, 0x05, 0x00, 0x01, 0xFF, 0x89, 0x99, 0x3D, 0x1D, 0x00, 0x00, 0x00, 0x00, 'I', 'E',
    'N', 'D', 0xAE, 0x42, 0x60, 0x82};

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
    for (int i = 0; i < (int)SHIMMY_STEP_COMPLETE; ++i) {
        st.step = (ShimmyWizardStep)i;
        st.install_succeeded = true;
        check(shimmy_wizard_support_link(&st) == NULL, "no support link before Finish");
        check(!shimmy_wizard_open_support_link(&st, fake_open_url, &o), "no open before Finish");
    }
    st.step = SHIMMY_STEP_COMPLETE;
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
    for (int i = 0; i < (int)SHIMMY_STEP_COMPLETE; ++i) {
        st.step = (ShimmyWizardStep)i;
        st.install_succeeded = true;
        check(!shimmy_wizard_success_text(&st, out, sizeof out) && out[0] == '\0',
              "no success sentence before Finish");
    }
    st.step = SHIMMY_STEP_COMPLETE;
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
    desc.multi_media = true;

    ShimmyWizardState st;
    shimmy_wizard_init(&st, &desc);
    check(st.media_count == 0 && !shimmy_wizard_can_go_next(&st), "empty list keeps Next disabled");

    check(shimmy_wizard_add_media(&st, rom("disc_us.iso")), "first item added");
    check(st.media_count == 1 && st.media_valid && !st.media_error, "one valid item");
    check(strcmp(st.media_items[0].edition_key, "us") == 0, "item carries its edition key");
    check(strcmp(st.media_status, "1 media item verified.") == 0, "status counts one item");
    check(st.edition_key[0] == '\0', "a multi-media state keeps no single edition");
    check(shimmy_wizard_can_go_next(&st), "a valid item enables Next");

    check(!shimmy_wizard_add_media(&st, "/tmp/other_us.iso"), "same edition key is a duplicate");
    check(st.media_count == 1 && st.media_error, "duplicate leaves the list and flags the status");
    check(strcmp(st.media_status, "That media is already in the list.") == 0, "duplicate status");
    check(st.media_valid && shimmy_wizard_can_go_next(&st), "a refused add keeps the list valid");

    check(!shimmy_wizard_add_media(&st, "/tmp/bad_us.iso"), "invalid media refused");
    check(st.media_count == 1 && strcmp(st.media_status, "Unrecognized media image.") == 0,
          "invalid media shows the validator cause");

    check(shimmy_wizard_add_media(&st, rom("disc_pal.iso")), "second edition added");
    check(st.media_count == 2 && strcmp(st.media_path, rom("disc_pal.iso")) == 0, "media_path mirrors the last add");
    check(strcmp(st.media_status, "2 media items verified.") == 0, "status counts two items");

    char row[512];
    shimmy_wizard_media_row_text(&st.media_items[1], row, sizeof row);
    check(strcmp(row, "Europe (PAL): disc_pal.iso") == 0, "row shows label and file name");

    check(!shimmy_wizard_remove_media(&st, 5), "remove out of range refused");
    check(shimmy_wizard_remove_media(&st, 0), "remove first item");
    check(st.media_count == 1 && strcmp(st.media_items[0].edition_key, "eu") == 0, "list shifted down");

    shimmy_wizard_clear_media(&st);
    check(st.media_count == 0 && !st.media_valid && st.media_path[0] == '\0', "clear empties the list");
    check(!shimmy_wizard_can_go_next(&st), "clear disables Next");
    check(shimmy_wizard_choose_media(&st, rom("disc_us.iso")) && st.media_count == 1,
          "choose adds for a multi-media descriptor");
    shimmy_wizard_destroy(&st);

    /* Without edition keys, duplicates are found by normalized path. */
    desc.validate_media = mock_validate_plain;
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
    check(shimmy_wizard_add_media(&st, rom("disc_us.iso")) && shimmy_wizard_add_media(&st, rom("disc_pal.iso")),
          "two editions added");
    shimmy_wizard_set_destination(&st, dir);
    check(shimmy_wizard_execute_install(&st, on_prog, &mctx), "fallback install succeeds");
    check(st.install_succeeded && mctx.extract_calls == 2, "extract_media ran once per item");
    check(mctx.last_progress == 100, "fallback progress reached 100%");
    char path[700];
    join2(path, sizeof path, dir, "packs/us/assets.pak");
    check(file_exists(path), "us item staged into its pack folder");
    join2(path, sizeof path, dir, "packs/eu/assets.pak");
    check(file_exists(path), "eu item staged into its pack folder");
    char ver[64];
    check(shimmy_read_version_file(dir, NULL, ver, sizeof ver) && strcmp(ver, "3.1.0") == 0,
          "multi-media install writes the root version.txt");
    shimmy_wizard_destroy(&st);

    /* extract_media_set wins over extract_media and gets every path in order. */
    memset(&g_set, 0, sizeof g_set);
    desc.extract_media_set = mock_extract_set;
    join2(dir, sizeof dir, tmp_root, "multi_set");
    shimmy_wizard_init(&st, &desc);
    check(shimmy_wizard_add_media(&st, rom("disc_pal.iso")) && shimmy_wizard_add_media(&st, rom("disc_us.iso")),
          "two editions added for the set");
    shimmy_wizard_set_destination(&st, dir);
    int before = mctx.extract_calls;
    check(shimmy_wizard_execute_install(&st, on_prog, &mctx), "set install succeeds");
    check(g_set.calls == 1 && g_set.last_count == 2, "extract_media_set ran once with two paths");
    check(strcmp(g_set.paths[0], rom("disc_pal.iso")) == 0 && strcmp(g_set.paths[1], rom("disc_us.iso")) == 0,
          "set paths keep the add order");
    check(mctx.extract_calls == before, "extract_media did not run beside the set");
    join2(path, sizeof path, dir, "packs/default/set.pak");
    check(file_exists(path), "set output installed as the default pack");
    shimmy_wizard_destroy(&st);

    /* A single-media descriptor with only extract_media_set gets a one-path set. */
    memset(&g_set, 0, sizeof g_set);
    desc.multi_media = false;
    desc.extract_media = NULL;
    join2(dir, sizeof dir, tmp_root, "single_set");
    shimmy_wizard_init(&st, &desc);
    check(shimmy_wizard_set_media(&st, rom("disc_us.iso")), "single media set");
    shimmy_wizard_set_destination(&st, dir);
    check(shimmy_wizard_execute_install(&st, on_prog, &mctx), "single set install succeeds");
    check(g_set.calls == 1 && g_set.last_count == 1 && strcmp(g_set.paths[0], rom("disc_us.iso")) == 0,
          "single media gets a one-path set");
    join2(path, sizeof path, dir, "packs/us/set.pak");
    check(file_exists(path), "single media keeps its edition pack");
    shimmy_wizard_destroy(&st);
}

typedef struct {
    int calls;
    int last_percent;
    bool monotonic;
    char last_stage[256];
} ParseProbe;

static void parse_probe_cb(int percent, const char *stage, void *userdata)
{
    ParseProbe *p = (ParseProbe *)userdata;
    if (percent < p->last_percent)
        p->monotonic = false;
    p->calls++;
    p->last_percent = percent;
    snprintf(p->last_stage, sizeof p->last_stage, "%s", stage ? stage : "");
}

static void init_flow_desc(ShimmyGameDescriptor *desc, MockCtx *mctx, const char *id, bool multi)
{
    static const ShimmyEdition editions[] = {{"us", "North America (US)"}, {"eu", "Europe (PAL)"}};
    memset(desc, 0, sizeof *desc);
    desc->id = id;
    desc->title = "Flow Game";
    desc->version = "1.0.0";
    desc->executable_name = id;
    desc->editions = editions;
    desc->edition_count = 2;
    desc->userdata = mctx;
    desc->validate_media = mock_validate;
    desc->extract_media = mock_extract;
    desc->install_binary = mock_install_bin;
    desc->register_shortcuts = mock_register_shortcuts;
    desc->launch_game = mock_launch;
    desc->multi_media = multi;
}

/* The five steps in order, their titles and the Next label of each. */
static void test_five_step_flow(const char *tmp_root)
{
    MockCtx mctx;
    memset(&mctx, 0, sizeof mctx);
    ShimmyGameDescriptor desc;
    init_flow_desc(&desc, &mctx, "flowgame", false);

    check((int)SHIMMY_STEP_COUNT == 5, "the wizard has five steps");
    check(strcmp(shimmy_wizard_step_title(SHIMMY_STEP_WELCOME), "Welcome") == 0, "step 1 is Welcome");
    check(strcmp(shimmy_wizard_step_title(SHIMMY_STEP_PARSING), "Parsing") == 0, "step 2 is Parsing");
    check(strcmp(shimmy_wizard_step_title(SHIMMY_STEP_OPTIONS), "Install Options") == 0, "step 3 is Install Options");
    check(strcmp(shimmy_wizard_step_title(SHIMMY_STEP_INSTALL), "Installing") == 0, "step 4 is Installing");
    check(strcmp(shimmy_wizard_step_title(SHIMMY_STEP_COMPLETE), "Complete") == 0, "step 5 is Complete");

    char dir[600];
    snprintf(dir, sizeof dir, "%s/flow", tmp_root);
    ShimmyWizardState st;
    shimmy_wizard_init(&st, &desc);
    check(st.step == SHIMMY_STEP_WELCOME && strcmp(shimmy_wizard_next_label(&st), "Next") == 0,
          "Welcome starts with a Next button");
    check(!shimmy_wizard_go_next(&st), "Welcome without media does not advance");
    check(shimmy_wizard_choose_media(&st, "/tmp/flow_us.z64"), "Browse picks a ROM");
    check(shimmy_wizard_go_next(&st) && st.step == SHIMMY_STEP_PARSING, "Next goes to Parsing");
    check(shimmy_wizard_can_go_back(&st) && !shimmy_wizard_can_go_next(&st), "Parsing has Back and a held Next");
    check(strcmp(shimmy_wizard_next_label(&st), "Next") == 0, "Parsing shows Next");
    check(shimmy_wizard_parse_run(&st, NULL, NULL) && st.parse_complete, "Parsing completes");
    check(shimmy_wizard_go_next(&st) && st.step == SHIMMY_STEP_OPTIONS, "Next goes to Install Options");
    check(shimmy_wizard_can_go_back(&st), "Install Options has Back");
    check(strcmp(shimmy_wizard_next_label(&st), "Install") == 0, "Install Options shows Install");
    shimmy_wizard_set_destination(&st, dir);
    check(shimmy_wizard_go_next(&st) && st.step == SHIMMY_STEP_INSTALL, "Install goes to Installing");
    check(!shimmy_wizard_can_go_back(&st) && !shimmy_wizard_can_go_next(&st), "Installing holds Back and Next");
    shimmy_wizard_destroy(&st);

    check(!shimmy_wizard_go_next(NULL) && !shimmy_wizard_parse_step(NULL), "a NULL state advances nothing");
}

/* Every selected ROM logs its own entries and one overall bar covers all of them. */
static void test_multi_rom_parse_log(void)
{
    MockCtx mctx;
    memset(&mctx, 0, sizeof mctx);
    ShimmyGameDescriptor desc;
    init_flow_desc(&desc, &mctx, "parselog", true);

    ShimmyWizardState st;
    shimmy_wizard_init(&st, &desc);
    check(shimmy_wizard_add_media(&st, "/tmp/parse_us.iso") && shimmy_wizard_add_media(&st, "/tmp/parse_pal.iso"),
          "two ROMs added");
    check(shimmy_wizard_rom_count(&st) == 2, "two ROMs to parse");
    check(shimmy_wizard_go_next(&st) && st.step == SHIMMY_STEP_PARSING, "Parsing starts");
    check(shimmy_wizard_parse_percent(&st) == 0 && st.parse_log_count == 0, "Parsing starts empty at 0 percent");

    check(shimmy_wizard_parse_step(&st), "first phase runs");
    check(shimmy_wizard_rom_log_count(&st, 0) == 1 && shimmy_wizard_rom_log_count(&st, 1) == 0,
          "the first entry belongs to ROM 1");
    check(strstr(st.parse_log[0].text, "Loading ROM") && strstr(st.parse_log[0].text, "parse_us.iso"),
          "the first entry says Loading ROM with the file name");
    check(shimmy_wizard_parse_percent(&st) == 12, "one of eight phases is 12 percent");
    check(shimmy_wizard_parse_step(&st) && strstr(st.parse_log[1].text, "Finding headers"),
          "second phase finds headers");
    check(shimmy_wizard_parse_step(&st) && strstr(st.parse_log[2].text, "Matching version") &&
              strstr(st.parse_log[2].text, "North America (US)"),
          "third phase matches the edition");
    check(shimmy_wizard_parse_step(&st) && strstr(st.parse_log[3].text, "Mapping blobs"), "fourth phase maps blobs");
    check(shimmy_wizard_parse_percent(&st) == 50 && !st.parse_complete, "ROM 1 done is 50 percent of two");
    check(!shimmy_wizard_can_go_next(&st), "Next stays held until the last ROM ends");

    ParseProbe probe;
    memset(&probe, 0, sizeof probe);
    probe.monotonic = true;
    check(shimmy_wizard_parse_run(&st, parse_probe_cb, &probe), "the rest runs to the end");
    check(probe.calls == 4 && probe.monotonic && probe.last_percent == 100,
          "the callback fires per phase up to 100");
    check(shimmy_wizard_parse_percent(&st) == 100 && st.parse_complete, "the overall bar reaches 100 percent");
    check(!shimmy_wizard_parse_step(&st), "no phase runs after the end");
    check(shimmy_wizard_rom_log_count(&st, 0) == 4 && shimmy_wizard_rom_log_count(&st, 1) == 4,
          "each ROM keeps four entries of its own");
    check(st.parse_log_count == 8, "the log holds eight entries across both ROMs");
    check(strstr(st.parse_log[4].text, "parse_pal.iso") && strstr(st.parse_log[6].text, "Europe (PAL)"),
          "ROM 2 entries name ROM 2 and its edition");
    check(shimmy_wizard_can_go_next(&st), "Next opens once every ROM is parsed");

    char text[2048];
    size_t used = shimmy_wizard_parse_log_text(&st, text, sizeof text);
    check(used > 0 && strstr(text, "parse_us.iso") && strstr(text, "parse_pal.iso") && strchr(text, '\n'),
          "the textarea text carries both ROMs on separate lines");
    char one[512];
    shimmy_wizard_rom_log_text(&st, 1, one, sizeof one);
    check(strstr(one, "parse_pal.iso") && !strstr(one, "parse_us.iso"), "a per ROM text holds only that ROM");

    check(shimmy_wizard_go_back(&st) && st.step == SHIMMY_STEP_WELCOME, "Back returns to Welcome");
    check(st.parse_log_count == 0 && shimmy_wizard_parse_percent(&st) == 0, "Back clears the log and the bar");
    shimmy_wizard_destroy(&st);
}

/* Overall percent is finished phases over four phases per ROM, for any ROM count. */
static void test_overall_progress_math(void)
{
    MockCtx mctx;
    memset(&mctx, 0, sizeof mctx);
    ShimmyGameDescriptor desc;
    init_flow_desc(&desc, &mctx, "mathgame", true);
    ShimmyWizardState st;
    shimmy_wizard_init(&st, &desc);
    check(shimmy_wizard_parse_percent(&st) == 0, "no ROM is 0 percent");

    for (size_t n = 1; n <= 3; ++n) {
        shimmy_wizard_init(&st, &desc);
        for (size_t i = 0; i < n; ++i) {
            snprintf(st.media_items[i].path, sizeof st.media_items[i].path, "/tmp/math_%zu.iso", i);
            snprintf(st.media_items[i].edition_key, sizeof st.media_items[i].edition_key, "k%zu", i);
        }
        st.media_count = n;
        st.media_valid = true;
        st.step = SHIMMY_STEP_PARSING;
        shimmy_wizard_parse_reset(&st);
        int last = 0;
        for (size_t phase = 1; phase <= n * 4; ++phase) {
            check(shimmy_wizard_parse_step(&st), "a phase runs");
            int want = (int)(phase * 100 / (n * 4));
            int got = shimmy_wizard_parse_percent(&st);
            check(got == want && got >= last, "the overall percent is finished phases over all phases");
            last = got;
        }
        check(last == 100 && st.parse_complete, "N ROMs end at exactly 100 percent");
        check(st.parse_log_count == n * 4, "N ROMs log four entries each");
    }
    shimmy_wizard_destroy(&st);
}

/* A finished install, good or bad, moves itself to Complete where Launch waits. */
static void test_extraction_auto_forward(const char *tmp_root)
{
    MockCtx mctx;
    memset(&mctx, 0, sizeof mctx);
    ShimmyGameDescriptor desc;
    init_flow_desc(&desc, &mctx, "forwardgame", false);
    char dir[600];
    snprintf(dir, sizeof dir, "%s/forward", tmp_root);

    ShimmyWizardState st;
    shimmy_wizard_init(&st, &desc);
    check(shimmy_wizard_set_media(&st, rom("forward_us.z64")), "ROM chosen");
    check(shimmy_wizard_go_next(&st) && shimmy_wizard_parse_run(&st, NULL, NULL) && shimmy_wizard_go_next(&st),
          "walk to Install Options");
    shimmy_wizard_set_destination(&st, dir);
    check(shimmy_wizard_go_next(&st) && st.step == SHIMMY_STEP_INSTALL, "Install starts the Installing step");
    check(shimmy_wizard_execute_install(&st, on_prog, &mctx), "extraction and install succeed");
    check(st.step == SHIMMY_STEP_COMPLETE && st.install_succeeded && !st.install_running,
          "success forwards to Complete with no click");
    check(mctx.last_progress == 100 && st.progress_percent == 100, "the bar ended at 100 percent");
    check(shimmy_wizard_can_go_next(&st) && !shimmy_wizard_can_go_back(&st), "Complete offers only the last button");
    check(strcmp(shimmy_wizard_next_label(&st), "Launch") == 0, "Complete shows Launch when launch is on");
    st.launch_on_finish = false;
    check(strcmp(shimmy_wizard_next_label(&st), "Finish") == 0, "Complete shows Finish when launch is off");
    check(shimmy_wizard_launch_installed_game(&st) && mctx.launch_calls == 1, "Launch starts the installed game");
    shimmy_wizard_destroy(&st);

    shimmy_wizard_init(&st, &desc);
    st.step = SHIMMY_STEP_INSTALL;
    check(!shimmy_wizard_execute_install(&st, NULL, NULL), "a missing ROM fails the install");
    check(st.step == SHIMMY_STEP_COMPLETE && !st.install_succeeded && st.error_message[0],
          "failure also forwards to Complete with the error");
    check(strcmp(shimmy_wizard_next_label(&st), "Finish") == 0, "a failed Complete shows Finish");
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
    check(shimmy_wizard_set_media(&st, rom("game_us.z64")), "portable media accepted");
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

/* Two ROMs with one file name would land on one file in the inbox. */
static void test_inbox_name_clash(const char *tmp_root)
{
    char dir[700];
    char path[2][800];
    char err[256];
    static const char *const names[2] = {"clash-a/sample_us.z64", "clash-b/Sample_US.z64"};
    for (int i = 0; i < 2; ++i) {
        snprintf(path[i], sizeof path[i], "%s/clash-%c", tmp_root, 'a' + i);
        check(shimmy_desktop_mkdir_p(path[i], err, sizeof err), "make clash folder");
        snprintf(path[i], sizeof path[i], "%s/%s", tmp_root, names[i]);
        check(shimmy_fs_write(path[i], "ROM", 3, err, sizeof err), "make clash rom");
    }
    snprintf(dir, sizeof dir, "%s/clash-install", tmp_root);
    ShimmyGameDescriptor desc = {.id = "clash", .title = "Clash", .version = "1.0.0", .multi_media = true, .roms_inbox = true};
    static ShimmyWizardState st;
    shimmy_wizard_init(&st, &desc);
    shimmy_wizard_set_destination(&st, dir);
    st.portable_mode = true;
    check(shimmy_wizard_add_media(&st, path[0]) && shimmy_wizard_add_media(&st, path[1]), "both roms are listed");
    check(!shimmy_wizard_execute_install(&st, NULL, NULL) && strstr(st.error_message, "two ROMs are named"),
          "a clash of names stops the install");
    shimmy_wizard_destroy(&st);
}

/* A typed path starts unchecked, and a path that does not fit is refused, never cut. */
static void test_typed_paths(const char *tmp_root)
{
    char rom[760];
    snprintf(rom, sizeof rom, "%s/typed_us.z64", tmp_root);
    FILE *f = fopen(rom, "wb");
    check(f != NULL, "create typed rom");
    fputs("ROM", f);
    fclose(f);
    MockCtx mctx;
    memset(&mctx, 0, sizeof mctx);
    ShimmyGameDescriptor desc = {
        .id = "typed", .title = "Typed", .version = "1.0.0", .validate_media = mock_validate, .userdata = &mctx};
    ShimmyWizardState st;
    shimmy_wizard_init(&st, &desc);
    check(shimmy_wizard_set_media(&st, rom) && shimmy_wizard_can_go_next(&st), "a checked file allows Next");
    strcat(st.media_path, "x");
    shimmy_wizard_media_edited(&st);
    check(!st.media_valid && !shimmy_wizard_can_go_next(&st), "typing takes the check away");

    char deep[SHIMMY_PATH_MAX + 8];
    memset(deep, 'd', sizeof deep);
    deep[0] = '/';
    deep[sizeof deep - 1] = '\0';
    check(!shimmy_wizard_set_media(&st, deep) && !st.media_valid, "an overlong media path is refused");
    shimmy_wizard_set_destination(&st, tmp_root);
    shimmy_wizard_set_destination(&st, st.install_dir);
    check(strcmp(st.install_dir, tmp_root) == 0, "the folder field may pass its own text");
    shimmy_wizard_set_destination(&st, deep);
    check(st.install_dir[0] == '\0', "an overlong folder is refused");

    static ShimmyWizardState view;
    static ShimmyWizardState work;
    shimmy_wizard_init(&view, &desc);
    shimmy_wizard_init(&work, &desc);
    view.parse_log_scroll = 3;
    view.launch_on_finish = false;
    work.progress_percent = 40;
    shimmy_wizard_publish(&view, &work);
    check(view.progress_percent == 40 && view.parse_log_scroll == 3 && !view.launch_on_finish,
          "a window takes progress and keeps what the player set");
    shimmy_wizard_destroy(&st);
}

static void test_thin_roms_inbox_install(const char *tmp_root)
{
    char dir[700];
    char rom_src[760];
    char rom_dst[760];
    char err[256];
    snprintf(dir, sizeof dir, "%s/thin-inbox-portable", tmp_root);
    shimmy_fs_remove_tree(dir, NULL, 0);
    check(shimmy_desktop_mkdir_p(dir, err, sizeof err), "mkdir thin inbox test dir");

    snprintf(rom_src, sizeof rom_src, "%s/sample_us.z64", tmp_root);
    FILE *rf = fopen(rom_src, "wb");
    check(rf != NULL, "create sample rom");
    fputs("FAKE_N64_ROM_IMAGE", rf);
    fclose(rf);

    MockCtx mctx;
    memset(&mctx, 0, sizeof mctx);
    ShimmyGameDescriptor desc = {
        .id = "thingame",
        .title = "Thin Game",
        .version = "1.1.0",
        .executable_name = "thingame",
        .media_label = "ROM files",
        .media_filter = "*.z64",
        .userdata = &mctx,
        .validate_media = mock_validate,
        .extract_media = mock_extract,
        .install_binary = mock_install_bin,
        .register_shortcuts = mock_register_shortcuts,
        .launch_game = mock_launch,
        .roms_inbox = true,
    };

    ShimmyWizardState st;
    shimmy_wizard_init(&st, &desc);
    check(shimmy_wizard_set_media(&st, rom_src), "thin inbox accepts valid ROM");
    shimmy_wizard_set_destination(&st, dir);
    st.portable_mode = true;
    check(shimmy_wizard_execute_install(&st, NULL, NULL), "thin inbox install succeeds");
    check(mctx.extract_calls == 0, "thin inbox performs zero heavy extraction in installer");
    check(mctx.install_bin_calls == 1, "thin inbox still installs game binary");

    snprintf(rom_dst, sizeof rom_dst, "%s/user/roms/sample_us.z64", dir);
    FILE *df = fopen(rom_dst, "rb");
    check(df != NULL, "ROM copied into portable <user>/roms/");
    char got[64] = {0};
    size_t n = fread(got, 1, sizeof got - 1, df);
    fclose(df);
    got[n] = '\0';
    check(strcmp(got, "FAKE_N64_ROM_IMAGE") == 0, "copied ROM contents match");

    static const char *const want_dirs[] = {
        "roms", "games", "overrides", "mods", "config", "saves", "cache", "logs", "crashes"
    };
    for (size_t i = 0; i < sizeof want_dirs / sizeof want_dirs[0]; ++i) {
        char sub[760];
        snprintf(sub, sizeof sub, "%s/user/%s", dir, want_dirs[i]);
        check(shimmy_fs_is_dir(sub), "thin inbox created standard user subdir");
    }

    shimmy_wizard_destroy(&st);
    shimmy_fs_remove_tree(dir, NULL, 0);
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
    snprintf(g_media_dir, sizeof g_media_dir, "%s-media", tmp_root);
    shimmy_fs_remove_tree(tmp_root, NULL, 0);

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
        .game_icon_png = game_icon_png,
        .game_icon_png_size = sizeof game_icon_png,
        .install_binary = mock_install_bin,
        .register_shortcuts = mock_register_shortcuts,
        .launch_game = mock_launch
    };

    /* Pre-populate an older US edition install with user save data */
    char err[256];
    check(shimmy_write_version_file(tmp_root, NULL, "1.5.0", err, sizeof err), "seed older version");
    char save_dir[640];
    snprintf(save_dir, sizeof save_dir, "%s/user/saves", tmp_root);
    check(shimmy_desktop_mkdir_p(save_dir, err, sizeof err), "mkdir seeded saves");
    char save_file[700];
    snprintf(save_file, sizeof save_file, "%s/slot0.sav", save_dir);
    FILE *sf = fopen(save_file, "wb");
    check(sf != NULL, "seed save file");
    fputs("PLAYER_PROGRESS_99", sf);
    fclose(sf);

    ShimmyWizardState st;
    shimmy_wizard_init(&st, &desc);
    check(st.step == SHIMMY_STEP_WELCOME, "initial step is Welcome");
    check(!shimmy_wizard_can_go_back(&st), "cannot go back from step 0");
    check(!shimmy_wizard_can_go_next(&st), "cannot advance without valid media");

    /* Invalid media keeps Next disabled */
    check(!shimmy_wizard_set_media(&st, "/tmp/bad_image.iso"), "invalid media rejected");
    check(!shimmy_wizard_can_go_next(&st), "next still disabled on invalid media");

    /* Valid US media enables Next */
    check(shimmy_wizard_set_media(&st, rom("game_us.z64")), "valid media accepted");
    check(strcmp(st.edition_key, "us") == 0, "detected us edition key");
    check(shimmy_wizard_can_go_next(&st), "next enabled after valid media");

    /* Welcome, Parsing, then Install Options */
    check(shimmy_wizard_go_next(&st), "advance to Parsing");
    check(st.step == SHIMMY_STEP_PARSING, "step is Parsing");
    check(!shimmy_wizard_can_go_next(&st), "Parsing holds Next until every ROM is parsed");
    check(shimmy_wizard_parse_run(&st, NULL, NULL), "parse run finishes");
    check(shimmy_wizard_go_next(&st), "advance to Install Options");
    check(st.step == SHIMMY_STEP_OPTIONS, "step is Install Options");
    shimmy_wizard_set_destination(&st, tmp_root);
    check(strcmp(st.installed_version, "1.5.0") == 0, "detected installed us edition 1.5.0");
    check(st.version_summary.relation == SHIMMY_VER_UPGRADE && st.version_summary.tone == SHIMMY_TONE_POSITIVE,
          "1.5.0 -> 2.0.0 is positive Upgrade");

    /* Check Back and Next roundtrip */
    check(shimmy_wizard_go_back(&st) && st.step == SHIMMY_STEP_PARSING, "back to Parsing");
    check(shimmy_wizard_go_back(&st) && st.step == SHIMMY_STEP_WELCOME, "returned to Welcome");
    check(!st.parse_complete && st.parse_log_count == 0, "going back to Welcome clears the parse");
    check(shimmy_wizard_go_next(&st), "forward to Parsing again");
    check(shimmy_wizard_parse_run(&st, NULL, NULL) && shimmy_wizard_go_next(&st), "forward to Install Options");
    check(st.step == SHIMMY_STEP_OPTIONS, "step is Install Options again");

    check(!st.portable_mode, "standard mode by default");
    check(shimmy_wizard_go_next(&st) && st.step == SHIMMY_STEP_INSTALL, "Install moves to the Install step");
    check(shimmy_wizard_execute_install(&st, on_prog, &mctx), "execute install succeeds");
    check(st.step == SHIMMY_STEP_COMPLETE, "the install auto forwards to Complete");
    check(shimmy_paths_detect_mode(tmp_root) == SHIMMY_INSTALL_STANDARD, "standard skips portable.txt");
    check(st.install_succeeded, "install_succeeded is true");
    check(mctx.extract_calls == 1 && mctx.install_bin_calls == 1 && mctx.shortcut_calls == 1,
          "all install callbacks invoked");
    check(mctx.last_progress == 100, "progress reached 100%");
    check(strstr(mctx.shortcut_binary, "wizgame") != NULL, "shortcut points to clean game binary");
    check_shortcut_icon(mctx.shortcut_icon);

    /* Verify version.txt updated and save file preserved */
    char updated_ver[64];
    check(shimmy_read_version_file(tmp_root, NULL, updated_ver, sizeof updated_ver), "read updated version.txt");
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
    test_five_step_flow(tmp_root);
    test_multi_rom_parse_log();
    test_overall_progress_math();
    test_extraction_auto_forward(tmp_root);
    test_installer_main(tmp_root);
    test_typed_paths(tmp_root);
    test_inbox_name_clash(tmp_root);
    test_thin_roms_inbox_install(tmp_root);

    shimmy_wizard_destroy(&st);
    shimmy_fs_remove_tree(g_media_dir, NULL, 0);
    shimmy_fs_remove_tree(tmp_root, NULL, 0);
    puts("shimmy_wizard tests passed.");
    return 0;
}
