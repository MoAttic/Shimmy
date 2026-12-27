/* SPDX-License-Identifier: MIT */
/* Crash report and uninstall dialog models with a fake host. integration_dialog builds this file with
 * SHIMMY_TEST_LINUX_GUI, which adds the RGBA dialog layout in the fonts of the system and a full
 * dialog session on a fake display backend. */
#include "shimmy/crash.h"
#include "shimmy/desktop.h"
#include "shimmy/dialog.h"
#include "shimmy/paths.h"
#include "shimmy/render.h"
#include "shimmy/uninstall.h"
#include "memfs.h"
#include "shimmy_crash_ui.h"
#include "shimmy_fs.h"
#include "shimmy_uninstall_ui.h"
#include "test_shimmy_png_fixtures.h"
#include "must_format.h"
#include "must_alloc.h"

#if defined(SHIMMY_TEST_LINUX_GUI)
#include "shimmy/linux_backend.h"
#include "shimmy_linux_internal.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

static ShimmyGameDescriptor g_desc = {
    .id = "shimmy-test-dialog-game",
    .title = "Dialog Test Game",
    .version = "2.0.1",
    .executable_name = "dialog_test_game",
    .accent_rgb = 0xE11D48u,
    .issue_url = "https://example.org/owner/dialog-test-game/issues/new",
};

static void join(char *out, size_t cap, const char *a, const char *b)
{
    if (!shimmy_fs_join(out, cap, a, b)) {
        (void)fprintf(stderr, "join overflow\n");
        exit(2);
    }
}

/* ---- fake host ---- */

typedef struct {
    bool copy_ok;
    bool open_ok;
    int copies;
    int folders;
    int urls;
    char last_copy[256];
    char last_folder[1024];
    char last_url[8192];
} FakeHost;

static bool fake_copy(ShimmyDialogHost *h, const char *text)
{
    FakeHost *f = (FakeHost *)h->ctx;
    f->copies++;
    must_format(f->last_copy, sizeof f->last_copy, "%s", text);
    return f->copy_ok;
}

static bool fake_folder(ShimmyDialogHost *h, const char *path)
{
    FakeHost *f = (FakeHost *)h->ctx;
    f->folders++;
    must_format(f->last_folder, sizeof f->last_folder, "%s", path);
    return f->open_ok;
}

static bool fake_url(ShimmyDialogHost *h, const char *url)
{
    FakeHost *f = (FakeHost *)h->ctx;
    f->urls++;
    must_format(f->last_url, sizeof f->last_url, "%s", url);
    return f->open_ok;
}

static void sample_bundle(ShimmyCrashBundle *b)
{
    memset(b, 0, sizeof *b);
    must_format(b->dir, sizeof b->dir, "/tmp/crashes/19700102-000000-77");
    must_format(b->report_path, sizeof b->report_path, "/tmp/crashes/19700102-000000-77/report.txt");
    must_format(b->record.format, sizeof b->record.format, "%s", SHIMMY_CRASH_RECORD_FORMAT);
    b->record.pid = 77;
    b->record.signal = 11;
    must_format(b->record.signal_name, sizeof b->record.signal_name, "SIGSEGV");
}

static bool has_library_name(const char *s)
{
    return s && (strstr(s, "Shimmy") || strstr(s, "shimmy") || strstr(s, "SHIMMY"));
}

/* Every user visible string of a dialog model is free of the library name. */
static bool no_library_name(const ShimmyDialogModel *m)
{
    if (has_library_name(m->window_title) || has_library_name(m->caption) || has_library_name(m->heading) ||
        has_library_name(m->summary) || has_library_name(m->status)) {
        return false;
    }
    for (size_t i = 0; i < m->choice_count; ++i) {
        if (has_library_name(m->choices[i])) {
            return false;
        }
    }
    for (size_t i = 0; i < m->button_count; ++i) {
        if (has_library_name(m->buttons[i].label)) {
            return false;
        }
    }
    return true;
}

static int button_index(const ShimmyDialogModel *m, int id)
{
    for (size_t i = 0; i < m->button_count; ++i) {
        if (m->buttons[i].id == id) {
            return (int)i;
        }
    }
    return -1;
}

static void test_crash_dialog(void)
{
    ShimmyCrashBundle b;
    sample_bundle(&b);
    ShimmyCrashDialog *d = (ShimmyCrashDialog *)must_alloc(sizeof *d);
    ShimmyDialogModel m;
    const char *report = "Dialog Test Game crash report\n\nSignal: SIGSEGV (11), code 1\n";
    shimmy_crash_dialog_init(d, &m, &g_desc, &b, report);

    check(m.button_count == 4, "four buttons with an issue page");
    check(strcmp(m.buttons[0].label, "Copy Report") == 0 && strcmp(m.buttons[1].label, "Open Folder") == 0 &&
              strcmp(m.buttons[2].label, "Report Issue") == 0 && strcmp(m.buttons[3].label, "Close") == 0,
          "buttons in order");
    check(m.buttons[2].primary, "Report Issue is primary");
    check(strstr(m.heading, "Dialog Test Game") != NULL, "heading names the game");
    check(strstr(m.summary, "SIGSEGV") != NULL, "summary names the signal");
    check(strcmp(m.caption, "Crash Report") == 0, "caption");
    check(m.body == d->report, "body is the report");
    check(m.desc == &g_desc, "the dialog carries the descriptor brand");
    check(m.plain, "the crash dialog is plain, with no installer sidebar");
    check(strstr(m.summary, "unless") == NULL && strstr(m.summary, "Nothing is sent") == NULL &&
              strstr(m.summary, "anywhere") == NULL,
          "the summary carries no reassurance filler");
    check(no_library_name(&m), "the crash dialog never names the library");

    FakeHost f;
    memset(&f, 0, sizeof f);
    f.copy_ok = true;
    f.open_ok = true;
    ShimmyDialogHost host = {fake_copy, fake_folder, fake_url, &f};

    check(m.on_button(&m, SHIMMY_CRASH_BTN_COPY, &host) == SHIMMY_DIALOG_KEEP_OPEN, "Copy keeps the dialog open");
    check(f.copies == 1 && strcmp(f.last_copy, report) == 0, "Copy puts the whole report on the clipboard");
    check(strstr(m.status, "copied") != NULL && !m.status_is_error, "Copy reports success");

    check(m.on_button(&m, SHIMMY_CRASH_BTN_OPEN_FOLDER, &host) == SHIMMY_DIALOG_KEEP_OPEN, "Open Folder keeps open");
    check(f.folders == 1 && strcmp(f.last_folder, b.dir) == 0, "Open Folder opens the bundle folder");

    check(m.on_button(&m, SHIMMY_CRASH_BTN_REPORT_ISSUE, &host) == SHIMMY_DIALOG_KEEP_OPEN, "Report Issue keeps open");
    check(f.urls == 1 && strncmp(f.last_url, g_desc.issue_url, strlen(g_desc.issue_url)) == 0,
          "Report Issue opens the descriptor issue page");
    check(strstr(f.last_url, "title=Crash%3A%20SIGSEGV%20in%20Dialog%20Test%20Game%202.0.1") != NULL,
          "the issue title is prefilled");
    check(f.copies == 2, "Report Issue also copies the full report");

    f.copy_ok = false;
    f.open_ok = false;
    m.on_button(&m, SHIMMY_CRASH_BTN_COPY, &host);
    check(m.status_is_error && strstr(m.status, b.report_path) != NULL, "a failed copy names report.txt");
    m.on_button(&m, SHIMMY_CRASH_BTN_OPEN_FOLDER, &host);
    check(m.status_is_error && strstr(m.status, b.dir) != NULL, "a failed open names the folder");
    check(m.on_button(&m, SHIMMY_CRASH_BTN_CLOSE, &host) == SHIMMY_DIALOG_CLOSE, "Close closes");

    ShimmyGameDescriptor no_issue = g_desc;
    no_issue.issue_url = NULL;
    shimmy_crash_dialog_init(d, &m, &no_issue, &b, report);
    check(m.button_count == 3 && button_index(&m, SHIMMY_CRASH_BTN_REPORT_ISSUE) < 0, "no issue page hides Report Issue");
    check(m.buttons[2].id == SHIMMY_CRASH_BTN_CLOSE && m.buttons[2].primary, "Close is primary without an issue page");
    free(d);
}

static void build_portable(char *dir, size_t cap, const char *scratch)
{
    char parent[1024];
    join(parent, sizeof parent, scratch, "dialog-portable");
    shimmy_fs_remove_tree(parent, NULL, 0);
    join(dir, cap, parent, "Dialog Test Game");
    char p[1024];
    check(shimmy_desktop_mkdir_p(dir, NULL, 0), "portable folder created");
    check(shimmy_paths_write_portable_marker(dir, NULL, 0), "portable marker written");
    join(p, sizeof p, dir, "version.txt");
    shimmy_fs_write(p, "2.0.1\n", 6, NULL, 0);
    char user[1024];
    join(user, sizeof user, dir, "user");
    shimmy_desktop_mkdir_p(user, NULL, 0);
    join(p, sizeof p, user, "save.dat");
    shimmy_fs_write(p, "save", 4, NULL, 0);
}

static void test_uninstall_dialog(const char *scratch)
{
    char dir[1024];
    build_portable(dir, sizeof dir, scratch);
    ShimmyUninstallEnv env;
    memset(&env, 0, sizeof env);
    ShimmyPaths paths;
    char err[256];
    check(shimmy_paths_resolve_with(&g_desc, dir, &env.path_env, &paths, err, sizeof err), "dialog portable resolves");
    ShimmyUninstallDialog *d = (ShimmyUninstallDialog *)must_alloc(sizeof *d);
    ShimmyDialogModel m;
    shimmy_uninstall_dialog_init(d, &m, &g_desc, &paths, &env);
    check(m.choice_count == 2 && m.choice == 0, "Keep User Data is the default choice");
    check(strstr(m.choices[0], "Keep User Data") != NULL && strstr(m.choices[1], "Remove Everything") != NULL,
          "choice labels");
    check(m.button_count == 2 && m.buttons[1].primary && m.buttons[1].enabled, "Uninstall is primary and enabled");
    check(m.link_url == NULL, "no support link before the uninstall runs");
    check(!m.plain, "the uninstaller keeps its brand sidebar");
    check(no_library_name(&m), "the uninstall dialog never names the library");
    check(strstr(d->body, "Portable install in") != NULL, "body names the mode and folder");
    check(strstr(d->body, "Keep") != NULL, "keep plan lists kept paths");
    check(d->plan.choice == SHIMMY_UNINSTALL_KEEP_USER_DATA, "plan follows the default choice");

    m.choice = 1;
    m.on_choice(&m);
    check(d->plan.choice == SHIMMY_UNINSTALL_REMOVE_EVERYTHING, "the plan follows the new choice");
    check(strstr(d->body, "Keep") == NULL, "remove everything keeps nothing");

    FakeHost f;
    memset(&f, 0, sizeof f);
    ShimmyDialogHost host = {fake_copy, fake_folder, fake_url, &f};
    check(m.on_button(&m, SHIMMY_UNINSTALL_BTN_UNINSTALL, &host) == SHIMMY_DIALOG_RUN_WORK, "Uninstall runs work");
    m.work(&m);
    m.work_done(&m);
    check(d->ran && d->succeeded, "the work removed the install");
    check(!shimmy_fs_exists(dir), "the portable folder is gone");
    check(strstr(m.heading, "is uninstalled") != NULL, "heading reports success");
    check(m.button_count == 1 && m.buttons[0].id == SHIMMY_UNINSTALL_BTN_CLOSE, "only Close remains");
    check(m.choice_count == 0, "choices are gone after the uninstall");
    check(m.link_url && strcmp(m.link_url, "https://ko-fi.com/moalawi") == 0,
          "the completion screen links the ko-fi page");
    check(no_library_name(&m), "the completion screen never names the library");
    f.open_ok = true;
    check(shimmy_dialog_open_link(&m, &host), "the support link opens");
    check(f.urls == 1 && strcmp(f.last_url, "https://ko-fi.com/moalawi") == 0, "host open_url got the ko-fi page");
    check(!m.status_is_error && strstr(m.status, "Removed") != NULL, "a good open keeps the result status");
    f.open_ok = false;
    check(!shimmy_dialog_open_link(&m, &host), "a failed browser answers false");
    check(m.status_is_error && strstr(m.status, "https://ko-fi.com/moalawi") != NULL,
          "a failed open names the link so the player can type it");
    check(m.on_button(&m, SHIMMY_UNINSTALL_BTN_CLOSE, &host) == SHIMMY_DIALOG_CLOSE, "Close closes");

    /* A descriptor support_url overrides the default page. */
    ShimmyGameDescriptor custom = g_desc;
    custom.support_url = "https://example.org/support-dialog-test-game";
    build_portable(dir, sizeof dir, scratch);
    shimmy_uninstall_dialog_init(d, &m, &custom, &paths, &env);
    check(m.on_button(&m, SHIMMY_UNINSTALL_BTN_UNINSTALL, &host) == SHIMMY_DIALOG_RUN_WORK, "override uninstall runs");
    m.work(&m);
    m.work_done(&m);
    check(d->succeeded && m.link_url && strcmp(m.link_url, custom.support_url) == 0,
          "the completion link follows support_url");

    /* A partial uninstall shows no support link. */
    shimmy_uninstall_dialog_init(d, &m, &g_desc, &paths, &env);
    d->ran = true;
    d->succeeded = false;
    d->result.failed = 1;
    must_format(d->result.first_error, sizeof d->result.first_error, "busy");
    m.work_done(&m);
    check(m.link_url == NULL && m.status_is_error, "a partial uninstall shows no support link");
    check(!shimmy_dialog_open_link(&m, &host), "no link opens nothing");
    check(!shimmy_dialog_open_link(NULL, &host), "NULL model opens nothing");

    /* A refused folder disables Uninstall and says why. */
    char unmarked[1024];
    join(unmarked, sizeof unmarked, scratch, "dialog-unmarked");
    shimmy_desktop_mkdir_p(unmarked, NULL, 0);
    ShimmyPaths bad = paths;
    must_format(bad.install_dir, sizeof bad.install_dir, "%s", unmarked);
    bad.mode = SHIMMY_INSTALL_PORTABLE;
    shimmy_uninstall_dialog_init(d, &m, &g_desc, &bad, &env);
    check(!m.buttons[1].enabled, "Uninstall is disabled for a refused folder");
    check(m.status_is_error && strstr(d->body, "not a game install") != NULL, "the refusal shows in the dialog");
    check(m.on_button(&m, SHIMMY_UNINSTALL_BTN_CANCEL, &host) == SHIMMY_DIALOG_CLOSE, "Cancel closes");
    shimmy_uninstall_dialog_release(d);
    free(d);
}

/* The sidebar shows the icon the install saved as <install_dir>/<id>.png, and falls back to the
 * descriptor's embedded game icon only when that file is absent. */
static void test_uninstall_dialog_icon(const char *scratch)
{
    static const uint8_t embedded[] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 0, 0, 0, 0};
    ShimmyGameDescriptor branded = g_desc;
    branded.game_icon_png = embedded;
    branded.game_icon_png_size = sizeof embedded;

    char dir[1024];
    build_portable(dir, sizeof dir, scratch);
    ShimmyUninstallEnv env;
    memset(&env, 0, sizeof env);
    ShimmyPaths paths;
    char err[256];
    check(shimmy_paths_resolve_with(&branded, dir, &env.path_env, &paths, err, sizeof err), "icon portable resolves");
    ShimmyUninstallDialog *d = (ShimmyUninstallDialog *)must_alloc(sizeof *d);
    ShimmyDialogModel m;

    shimmy_uninstall_dialog_init(d, &m, &branded, &paths, &env);
    size_t got_size = 0;
    const uint8_t *got = shimmy_brand_icon_png(m.desc, true, &got_size);
    check(got == embedded && got_size == sizeof embedded, "no installed icon falls back to the embedded game icon");
    shimmy_uninstall_dialog_release(d);

    char icon_path[1024];
    join(icon_path, sizeof icon_path, dir, "shimmy-test-dialog-game.png");
    check(shimmy_fs_write(icon_path, k_png_teal_icon, sizeof k_png_teal_icon, NULL, 0), "installed icon written");
    shimmy_uninstall_dialog_init(d, &m, &branded, &paths, &env);
    got = shimmy_brand_icon_png(m.desc, true, &got_size);
    check(got != NULL && got_size == sizeof k_png_teal_icon && memcmp(got, k_png_teal_icon, got_size) == 0,
          "the sidebar shows the installed game icon from install_dir");
    check(m.desc && strcmp(m.desc->title, branded.title) == 0 && m.desc->accent_rgb == branded.accent_rgb,
          "the sidebar keeps the game title and accent");
    check(d->desc == &branded, "the plan keeps the caller descriptor");
    uint8_t px[16 * 16 * 4];
    check(shimmy_brand_icon_rgba(m.desc, true, 16, px), "the installed icon decodes for the sidebar");
    shimmy_uninstall_dialog_release(d);

    /* A damaged file is no PNG and the embedded icon shows. */
    check(shimmy_fs_write(icon_path, "not a png", 9, NULL, 0), "damaged icon written");
    shimmy_uninstall_dialog_init(d, &m, &branded, &paths, &env);
    got = shimmy_brand_icon_png(m.desc, true, &got_size);
    check(got == embedded, "a damaged installed icon falls back to the embedded game icon");
    shimmy_uninstall_dialog_release(d);
    free(d);
    shimmy_fs_remove_tree(dir, NULL, 0);
}

#if defined(SHIMMY_TEST_LINUX_GUI)

/* The Linux renderer draws the shared dialog. Windows draws it with native controls. */
static void test_render_layout(void)
{
    ShimmyCrashBundle b;
    sample_bundle(&b);
    ShimmyCrashDialog *d = (ShimmyCrashDialog *)must_alloc(sizeof *d);
    ShimmyDialogModel m;
    static const char line[] = "report line\n";
    char report[4096];
    for (size_t i = 0; i < 60; ++i) {
        memcpy(report + i * (sizeof line - 1), line, sizeof line);
    }
    shimmy_crash_dialog_init(d, &m, &g_desc, &b, report);

    int w = SHIMMY_DEFAULT_WIDTH;
    int h = SHIMMY_DEFAULT_HEIGHT;
    uint8_t *rgba = (uint8_t *)must_zalloc((size_t)w * (size_t)h * 4u);
    char rerr[256] = {0};
    ShimmyRenderContext *ctx = shimmy_render_create(rerr, sizeof rerr);
    check(ctx != NULL, "the renderer loads the Fontconfig sans-serif face");
    if (!ctx) {
        (void)fprintf(stderr, "%s\n", rerr);
    }
    ShimmyDialogLayout layout;
    check(shimmy_render_dialog(ctx, &m, NULL, 0, rgba, w, h, &layout), "dialog renders");
    check(layout.body_total_lines == 60, "body counts 60 lines");
    check(layout.body_visible_lines > 5 && layout.body_visible_lines < 60, "body shows part of the report");
    /* The crash dialog is plain: the left edge is the light content, never the dark installer pane. */
    const uint8_t *left_top = rgba + ((size_t)2 * (size_t)w + 5) * 4;
    const uint8_t *left_mid = rgba + ((size_t)(h / 2) * (size_t)w + 10) * 4;
    check(left_top[0] == 0xF8 && left_top[1] == 0xFA && left_top[2] == 0xFC && left_mid[0] == 0xF8 &&
              left_mid[2] == 0xFC,
          "the crash dialog has no dark sidebar or accent stripe");
    check(layout.body_rect.x < 60, "the crash content starts at the left edge");

    int found = 0;
    for (size_t i = 0; i < layout.hit_count; ++i) {
        const ShimmyDialogHit *hit = &layout.hits[i];
        if (hit->kind != SHIMMY_DIALOG_HIT_BUTTON) {
            continue;
        }
        found++;
        ShimmyDialogHit at = shimmy_dialog_hit_test(&layout, hit->rect.x + hit->rect.w / 2, hit->rect.y + hit->rect.h / 2);
        check(at.kind == SHIMMY_DIALOG_HIT_BUTTON && at.index == hit->index && at.enabled, "a button hit tests to itself");
        check(hit->rect.y + hit->rect.h <= h && hit->rect.x + hit->rect.w <= w, "a button fits in the frame");
    }
    check(found == 4, "four button hits");
    for (size_t i = 0; i < layout.hit_count; ++i) {
        check(layout.hits[i].kind != SHIMMY_DIALOG_HIT_LINK, "the crash dialog has no link");
    }
    ShimmyDialogHit miss = shimmy_dialog_hit_test(&layout, 5, 5);
    check(miss.kind == 0, "the sidebar is no hit");

    /* A completion screen with a link: the Ko-fi badge image hit tests, sits at the footer left of
     * the buttons and darkens on hover. */
    ShimmyDialogModel done = m;
    done.plain = false;
    done.body = NULL;
    done.button_count = 1;
    done.buttons[0] = (ShimmyDialogButton){"Close", 9, true, true};
    done.link_url = SHIMMY_DEFAULT_SUPPORT_URL;
    check(shimmy_render_dialog(ctx, &done, NULL, 0, rgba, w, h, &layout), "completion dialog renders");
    const ShimmyDialogHit *link = NULL;
    const ShimmyDialogHit *close = NULL;
    for (size_t i = 0; i < layout.hit_count; ++i) {
        if (layout.hits[i].kind == SHIMMY_DIALOG_HIT_LINK) {
            link = &layout.hits[i];
        }
        if (layout.hits[i].kind == SHIMMY_DIALOG_HIT_BUTTON) {
            close = &layout.hits[i];
        }
    }
    check(link != NULL && close != NULL, "the completion screen has a link and a Close button");
    if (link && close) {
        ShimmyDialogHit at = shimmy_dialog_hit_test(&layout, link->rect.x + link->rect.w / 2,
                                                    link->rect.y + link->rect.h / 2);
        check(at.kind == SHIMMY_DIALOG_HIT_LINK && at.enabled, "the badge hit tests to itself");
        check(link->rect.x + link->rect.w < close->rect.x, "the badge sits left of the buttons");
        check(link->rect.y >= h - 68 && link->rect.y + link->rect.h <= h, "the badge sits in the footer");
        check(link->rect.w == SHIMMY_SUPPORT_BADGE_W && link->rect.h == SHIMMY_SUPPORT_BADGE_H,
              "the badge region is exactly the 197 by 28 badge");
        check(link->rect.x == shimmy_dialog_sidebar_width(&done, w) + 32,
              "the badge starts at the content edge with no caption before it");
        check(link->rect.y + link->rect.h / 2 == close->rect.y + close->rect.h / 2,
              "the badge is centered on the button row");
        const uint8_t *px = rgba + ((size_t)link->rect.y * (size_t)w + (size_t)link->rect.x) * 4u;
        check(px[0] == 0xF5 && px[1] == 0x78 && px[2] == 0x73, "the badge draws its f57873 field");
        int white = 0;
        for (int y = link->rect.y; y < link->rect.y + link->rect.h; ++y) {
            for (int x = link->rect.x; x < link->rect.x + link->rect.w; ++x) {
                const uint8_t *q = rgba + ((size_t)y * (size_t)w + (size_t)x) * 4u;
                if (q[0] > 0xF0 && q[1] > 0xF0 && q[2] > 0xF0) {
                    white++;
                }
            }
        }
        check(white > 150, "the badge carries its white logo and lettering");
        int blue = 0;
        for (int y = h - 68; y < h; ++y) {
            for (int x = shimmy_dialog_sidebar_width(&done, w); x < w; ++x) {
                const uint8_t *q = rgba + ((size_t)y * (size_t)w + (size_t)x) * 4u;
                if (q[0] == 0x25 && q[1] == 0x63 && q[2] == 0xEB) {
                    blue++;
                }
            }
        }
        check(blue == 0, "no blue text URL is drawn");
        ShimmyDialogHit hv = *link;
        check(shimmy_render_dialog(ctx, &done, &hv, 0, rgba, w, h, &layout), "hovered badge renders");
        check(px[0] == 0xF5 * 7 / 8 && px[1] == 0x78 * 7 / 8 && px[2] == 0x73 * 7 / 8, "a hovered badge darkens");
    }

    /* The branded sidebar: accent stripe, no library name in its footer, and the game icon. */
    check(rgba[(2 * w + 5) * 4 + 0] == 0xE1 && rgba[(2 * w + 5) * 4 + 1] == 0x1D && rgba[(2 * w + 5) * 4 + 2] == 0x48,
          "the uninstall sidebar stripe uses accent_rgb");
    int footer_ink = 0;
    for (int y = h - 34; y < h - 12; ++y) {
        for (int x = 20; x < 200; ++x) {
            const uint8_t *p = rgba + ((size_t)y * (size_t)w + (size_t)x) * 4u;
            if (p[0] != 0x14 || p[1] != 0x18 || p[2] != 0x21) {
                footer_ink++;
            }
        }
    }
    check(footer_ink == 0, "the sidebar footer shows no library name");
    const uint8_t *icon_px = rgba + ((size_t)70 * (size_t)w + 26) * 4;
    check(icon_px[0] == 0xE1 && icon_px[1] == 0x1D, "no game icon keeps the accent square");
    ShimmyGameDescriptor iconic = g_desc;
    iconic.game_icon_png = k_png_teal_icon;
    iconic.game_icon_png_size = sizeof k_png_teal_icon;
    done.desc = &iconic;
    check(shimmy_render_dialog(ctx, &done, NULL, 0, rgba, w, h, &layout), "dialog with game_icon_png renders");
    check(icon_px[0] == 0x14 && icon_px[1] == 0xB8 && icon_px[2] == 0xA6, "game_icon_png replaces the letter square");
    check(shimmy_dialog_sidebar_width(&done, w) > 0 && shimmy_dialog_sidebar_width(&m, w) == 0,
          "only the plain crash dialog drops the sidebar");

    m.busy = true;
    shimmy_render_dialog(ctx, &m, NULL, 0, rgba, w, h, &layout);
    for (size_t i = 0; i < layout.hit_count; ++i) {
        if (layout.hits[i].kind == SHIMMY_DIALOG_HIT_BUTTON) {
            check(!layout.hits[i].enabled, "busy disables every button");
        }
    }
    m.busy = false;

    check(!shimmy_render_dialog(ctx, &m, NULL, 0, rgba, 100, 100, &layout), "a tiny frame is refused");
    check(shimmy_dialog_count_lines("a\nb\n") == 2 && shimmy_dialog_count_lines("") == 0 &&
              shimmy_dialog_count_lines("one") == 1,
          "line counting");
    shimmy_render_destroy(ctx);
    free(rgba);
    free(d);
}

/* A fake display backend that plays a script of input events into the real dialog session. */
typedef struct {
    ShimmyLinuxEvent events[8];
    int count;
    int next;
    ShimmyDialogModel *model;
    int presents;
    int closes;
    int clipboard_sets;
    char clipboard[256];
    int hand_on;  /* Times the session asked for the pointing hand. */
    int hand_off; /* Times it asked for the arrow back. */
    bool hand;
} Script;

static Script g_script;

struct ShimmyLinuxWindow {
    ShimmyLinuxEventFn on_event;
    void *userdata;
};

static ShimmyLinuxWindow *script_open(const ShimmyLinuxWindowConfig *cfg, char *err, size_t err_cap)
{
    (void)err;
    (void)err_cap;
    ShimmyLinuxWindow *w = (ShimmyLinuxWindow *)must_zalloc(sizeof *w);
    w->on_event = cfg->on_event;
    w->userdata = cfg->userdata;
    return w;
}

static int script_wait_fd(ShimmyLinuxWindow *w)
{
    (void)w;
    return -1;
}

static ShimmyLinuxWait script_prepare(ShimmyLinuxWindow *w)
{
    (void)w;
    return SHIMMY_WAIT_READY;
}

static bool script_dispatch(ShimmyLinuxWindow *w)
{
    if (g_script.model && g_script.model->busy) {
        return true;
    }
    if (g_script.next < g_script.count) {
        w->on_event(w->userdata, &g_script.events[g_script.next++]);
        return true;
    }
    /* Past the script the window closes, so a broken script ends instead of spinning. */
    ShimmyLinuxEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.type = SHIMMY_LEV_CLOSE;
    w->on_event(w->userdata, &ev);
    return true;
}

static bool script_present(ShimmyLinuxWindow *w, const uint8_t *rgba, int width, int height)
{
    (void)w;
    (void)rgba;
    (void)width;
    (void)height;
    g_script.presents++;
    return true;
}

static void script_close(ShimmyLinuxWindow *w)
{
    g_script.closes++;
    free(w);
}

static bool script_clipboard(ShimmyLinuxWindow *w, const char *text, char *err, size_t err_cap)
{
    (void)w;
    (void)err;
    (void)err_cap;
    g_script.clipboard_sets++;
    must_format(g_script.clipboard, sizeof g_script.clipboard, "%s", text);
    return true;
}

static void script_pointer_hand(ShimmyLinuxWindow *w, bool hand)
{
    (void)w;
    if (hand) {
        g_script.hand_on++;
    } else {
        g_script.hand_off++;
    }
    g_script.hand = hand;
}

static const ShimmyLinuxBackend g_script_backend = {
    .name = "script",
    .open = script_open,
    .wait_fd = script_wait_fd,
    .prepare_wait = script_prepare,
    .dispatch = script_dispatch,
    .present = script_present,
    .close = script_close,
    .set_clipboard = script_clipboard,
    .set_pointer_hand = script_pointer_hand,
};

static const ShimmyLinuxBackend *acquire_script(void *ctx, char *err, size_t err_cap)
{
    (void)ctx;
    (void)err;
    (void)err_cap;
    return &g_script_backend;
}

static const ShimmyLinuxBackend *acquire_none(void *ctx, char *err, size_t err_cap)
{
    (void)ctx;
    must_format(err, err_cap, "no display in this test");
    return NULL;
}

static void release_nothing(void *ctx)
{
    (void)ctx;
}

static ShimmyLinuxEvent click_at(ShimmyRect r)
{
    ShimmyLinuxEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.type = SHIMMY_LEV_POINTER_BUTTON;
    ev.button = SHIMMY_BUTTON_PRIMARY;
    ev.x = r.x + r.w / 2;
    ev.y = r.y + r.h / 2;
    return ev;
}

static ShimmyLinuxEvent key(ShimmyLinuxKey k)
{
    ShimmyLinuxEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.type = SHIMMY_LEV_KEY;
    ev.key = k;
    return ev;
}

static ShimmyLinuxEvent motion_at(int x, int y)
{
    ShimmyLinuxEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.type = SHIMMY_LEV_POINTER_MOTION;
    ev.x = x;
    ev.y = y;
    return ev;
}

/* The fake behind shimmy_linux_open, so a link click starts no browser. */
static int g_opens;
static bool g_open_folder;
static char g_open_target[256];

static bool fake_linux_open(const char *parent, const char *target, bool folder, char *err, size_t err_cap)
{
    (void)parent;
    (void)err;
    (void)err_cap;
    g_opens++;
    g_open_folder = folder;
    must_format(g_open_target, sizeof g_open_target, "%s", target);
    return true;
}

static ShimmyRect hit_rect(const ShimmyDialogModel *m, int kind, int index)
{
    ShimmyDialogLayout layout;
    int w = SHIMMY_DEFAULT_WIDTH;
    int h = SHIMMY_DEFAULT_HEIGHT;
    uint8_t *rgba = (uint8_t *)must_zalloc((size_t)w * (size_t)h * 4u);
    /* The session draws with a real context, so text placed rects match only with one here. */
    ShimmyRenderContext *ctx = shimmy_render_create(NULL, 0);
    shimmy_render_dialog(ctx, m, NULL, 0, rgba, w, h, &layout);
    shimmy_render_destroy(ctx);
    free(rgba);
    for (size_t i = 0; i < layout.hit_count; ++i) {
        if (layout.hits[i].kind == kind && layout.hits[i].index == index) {
            return layout.hits[i].rect;
        }
    }
    ShimmyRect none = {-100, -100, 1, 1};
    return none;
}

static void test_linux_session(const char *scratch)
{
    ShimmyLinuxBackendCandidate cands[2] = {
        {"wayland", acquire_none, release_nothing, NULL},
        {"script", acquire_script, release_nothing, NULL},
    };
    char chosen[32];
    char err[1024];

    /* Crash dialog: click Copy Report, then Escape. */
    ShimmyCrashBundle b;
    sample_bundle(&b);
    ShimmyCrashDialog *cd = (ShimmyCrashDialog *)must_alloc(sizeof *cd);
    ShimmyDialogModel m;
    shimmy_crash_dialog_init(cd, &m, &g_desc, &b, "the report text\n");
    memset(&g_script, 0, sizeof g_script);
    g_script.events[0] = click_at(hit_rect(&m, SHIMMY_DIALOG_HIT_BUTTON, 0));
    g_script.events[1] = key(SHIMMY_KEY_ESCAPE);
    g_script.count = 2;
    g_script.model = &m;
    int rc = shimmy_linux_dialog_run_with(&m, &(ShimmyLinuxCandidates){cands, 2},
                                      &(ShimmyLinuxOutcome){chosen, sizeof chosen, err, sizeof err});
    check(rc == 0 && strcmp(chosen, "script") == 0, "the crash dialog falls through to the second backend");
    check(g_script.clipboard_sets == 1 && strcmp(g_script.clipboard, "the report text\n") == 0,
          "Copy Report reaches the backend clipboard");
    check(strstr(m.status, "copied") != NULL, "the session shows the copy status");
    check(g_script.presents >= 2 && g_script.closes == 1, "the session presented frames and closed once");
    check(g_script.next == 2, "Escape closed the dialog");
    free(cd);

    /* Uninstall dialog: pick Remove Everything, Return to uninstall, point at and click the support
     * badge on the completion screen, move off it, Return to close. */
    char dir[1024];
    build_portable(dir, sizeof dir, scratch);
    ShimmyUninstallEnv env;
    memset(&env, 0, sizeof env);
    ShimmyPaths paths;
    check(shimmy_paths_resolve_with(&g_desc, dir, &env.path_env, &paths, err, sizeof err), "session portable resolves");
    ShimmyUninstallDialog *ud = (ShimmyUninstallDialog *)must_alloc(sizeof *ud);
    shimmy_uninstall_dialog_init(ud, &m, &g_desc, &paths, &env);
    /* The completion screen keeps only Close, so its link rect is known before the run. */
    ShimmyDialogModel done = m;
    done.choice_count = 0;
    done.button_count = 1;
    done.buttons[0] = (ShimmyDialogButton){"Close", SHIMMY_UNINSTALL_BTN_CLOSE, true, true};
    done.link_url = SHIMMY_DEFAULT_SUPPORT_URL;
    ShimmyRect link = hit_rect(&done, SHIMMY_DIALOG_HIT_LINK, 0);
    check(link.x > 0, "the completion badge rect is known");
    memset(&g_script, 0, sizeof g_script);
    g_script.events[0] = click_at(hit_rect(&m, SHIMMY_DIALOG_HIT_CHOICE, 1));
    g_script.events[1] = key(SHIMMY_KEY_RETURN);
    /* One motion lets the session draw the completion frame before the pointer reaches the badge. */
    g_script.events[2] = motion_at(5, 5);
    g_script.events[3] = motion_at(link.x + link.w / 2, link.y + link.h / 2);
    g_script.events[4] = click_at(link);
    g_script.events[5] = motion_at(5, 5);
    g_script.events[6] = key(SHIMMY_KEY_RETURN);
    g_script.count = 7;
    g_script.model = &m;
    g_opens = 0;
    shimmy_linux_set_opener(fake_linux_open);
    rc = shimmy_linux_dialog_run_with(&m, &(ShimmyLinuxCandidates){cands, 2},
                                      &(ShimmyLinuxOutcome){chosen, sizeof chosen, err, sizeof err});
    shimmy_linux_set_opener(NULL);
    check(rc == 0, "the uninstall session ends cleanly");
    check(ud->plan.choice == SHIMMY_UNINSTALL_REMOVE_EVERYTHING, "the click picked Remove Everything");
    check(ud->ran && ud->succeeded && !shimmy_fs_exists(dir), "the worker removed the portable folder");
    check(g_opens == 1 && !g_open_folder && strcmp(g_open_target, "https://ko-fi.com/moalawi") == 0,
          "clicking the completion badge opens the ko-fi page in the browser");
    check(g_script.hand_on == 1 && g_script.hand_off == 1 && !g_script.hand,
          "the pointer turns into a hand over the badge and back to the arrow off it");
    check(!m.status_is_error, "the badge click keeps the success status");
    check(g_script.next == 7, "the last Return pressed Close");
    shimmy_uninstall_dialog_release(ud);
    free(ud);

    /* No backend at all answers 1 with every cause. */
    ShimmyLinuxBackendCandidate none[1] = {{"wayland", acquire_none, release_nothing, NULL}};
    rc = shimmy_linux_dialog_run_with(&m, &(ShimmyLinuxCandidates){none, 1},
                                      &(ShimmyLinuxOutcome){chosen, sizeof chosen, err, sizeof err});
    check(rc == 1 && strstr(err, "no display in this test") != NULL, "no backend reports its cause");
}
#endif

int main(void)
{
    static const char scratch[] = MEMFS_ROOT;
    memfs_start();
    test_crash_dialog();
    test_uninstall_dialog(scratch);
    test_uninstall_dialog_icon(scratch);
#if defined(SHIMMY_TEST_LINUX_GUI)
    test_render_layout();
    test_linux_session(scratch);
#endif
    memfs_stop();
    printf("test_shimmy_dialog:%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
