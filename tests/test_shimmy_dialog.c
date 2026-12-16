/* SPDX-License-Identifier: MIT */
/* Crash report and uninstall dialog models with a fake host, the RGBA dialog layout, and on Linux
 * a full dialog session on a fake display backend. */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "shimmy/crash.h"
#include "shimmy/desktop.h"
#include "shimmy/dialog.h"
#include "shimmy/paths.h"
#include "shimmy/render.h"
#include "shimmy/uninstall.h"
#include "shimmy_crash_ui.h"
#include "shimmy_fs.h"
#include "shimmy_uninstall_ui.h"

#if defined(SHIMMY_TEST_LINUX_DIALOG)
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
        fprintf(stderr, "FAIL: %s\n", what);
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
        fprintf(stderr, "join overflow\n");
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
    snprintf(f->last_copy, sizeof f->last_copy, "%s", text);
    return f->copy_ok;
}

static bool fake_folder(ShimmyDialogHost *h, const char *path)
{
    FakeHost *f = (FakeHost *)h->ctx;
    f->folders++;
    snprintf(f->last_folder, sizeof f->last_folder, "%s", path);
    return f->open_ok;
}

static bool fake_url(ShimmyDialogHost *h, const char *url)
{
    FakeHost *f = (FakeHost *)h->ctx;
    f->urls++;
    snprintf(f->last_url, sizeof f->last_url, "%s", url);
    return f->open_ok;
}

static void sample_bundle(ShimmyCrashBundle *b)
{
    memset(b, 0, sizeof *b);
    snprintf(b->dir, sizeof b->dir, "/tmp/crashes/19700102-000000-77");
    snprintf(b->report_path, sizeof b->report_path, "/tmp/crashes/19700102-000000-77/report.txt");
    snprintf(b->record.format, sizeof b->record.format, "%s", SHIMMY_CRASH_RECORD_FORMAT);
    b->record.pid = 77;
    b->record.signal = 11;
    snprintf(b->record.signal_name, sizeof b->record.signal_name, "SIGSEGV");
}

static int button_index(const ShimmyDialogModel *m, int id)
{
    for (size_t i = 0; i < m->button_count; ++i)
        if (m->buttons[i].id == id)
            return (int)i;
    return -1;
}

static void test_crash_dialog(void)
{
    ShimmyCrashBundle b;
    sample_bundle(&b);
    ShimmyCrashDialog *d = (ShimmyCrashDialog *)malloc(sizeof *d);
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
    ShimmyUninstallDialog *d = (ShimmyUninstallDialog *)malloc(sizeof *d);
    ShimmyDialogModel m;
    shimmy_uninstall_dialog_init(d, &m, &g_desc, &paths, &env);
    check(m.choice_count == 2 && m.choice == 0, "Keep User Data is the default choice");
    check(strstr(m.choices[0], "Keep User Data") != NULL && strstr(m.choices[1], "Remove Everything") != NULL,
          "choice labels");
    check(m.button_count == 2 && m.buttons[1].primary && m.buttons[1].enabled, "Uninstall is primary and enabled");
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
    check(m.on_button(&m, SHIMMY_UNINSTALL_BTN_CLOSE, &host) == SHIMMY_DIALOG_CLOSE, "Close closes");

    /* A refused folder disables Uninstall and says why. */
    char unmarked[1024];
    join(unmarked, sizeof unmarked, scratch, "dialog-unmarked");
    shimmy_desktop_mkdir_p(unmarked, NULL, 0);
    ShimmyPaths bad = paths;
    snprintf(bad.install_dir, sizeof bad.install_dir, "%s", unmarked);
    bad.mode = SHIMMY_INSTALL_PORTABLE;
    shimmy_uninstall_dialog_init(d, &m, &g_desc, &bad, &env);
    check(!m.buttons[1].enabled, "Uninstall is disabled for a refused folder");
    check(m.status_is_error && strstr(d->body, "not a game install") != NULL, "the refusal shows in the dialog");
    check(m.on_button(&m, SHIMMY_UNINSTALL_BTN_CANCEL, &host) == SHIMMY_DIALOG_CLOSE, "Cancel closes");
    free(d);
}

static void test_render_layout(void)
{
    ShimmyCrashBundle b;
    sample_bundle(&b);
    ShimmyCrashDialog *d = (ShimmyCrashDialog *)malloc(sizeof *d);
    ShimmyDialogModel m;
    char report[4096];
    report[0] = '\0';
    for (int i = 0; i < 60; ++i)
        strcat(report, "report line\n");
    shimmy_crash_dialog_init(d, &m, &g_desc, &b, report);

    int w = SHIMMY_DEFAULT_WIDTH;
    int h = SHIMMY_DEFAULT_HEIGHT;
    uint8_t *rgba = (uint8_t *)calloc((size_t)w * (size_t)h * 4u, 1);
    ShimmyRenderContext *ctx = shimmy_render_create();
    ShimmyDialogLayout layout;
    check(shimmy_render_dialog(ctx, &m, NULL, 0, rgba, w, h, &layout), "dialog renders");
    check(layout.body_total_lines == 60, "body counts 60 lines");
    check(layout.body_visible_lines > 5 && layout.body_visible_lines < 60, "body shows part of the report");
    check(rgba[(2 * w + 5) * 4 + 0] == 0xE1 && rgba[(2 * w + 5) * 4 + 1] == 0x1D && rgba[(2 * w + 5) * 4 + 2] == 0x48,
          "the accent stripe uses accent_rgb");

    int found = 0;
    for (size_t i = 0; i < layout.hit_count; ++i) {
        const ShimmyDialogHit *hit = &layout.hits[i];
        if (hit->kind != SHIMMY_DIALOG_HIT_BUTTON)
            continue;
        found++;
        ShimmyDialogHit at = shimmy_dialog_hit_test(&layout, hit->rect.x + hit->rect.w / 2, hit->rect.y + hit->rect.h / 2);
        check(at.kind == SHIMMY_DIALOG_HIT_BUTTON && at.index == hit->index && at.enabled, "a button hit tests to itself");
        check(hit->rect.y + hit->rect.h <= h && hit->rect.x + hit->rect.w <= w, "a button fits in the frame");
    }
    check(found == 4, "four button hits");
    ShimmyDialogHit miss = shimmy_dialog_hit_test(&layout, 5, 5);
    check(miss.kind == 0, "the sidebar is no hit");

    m.busy = true;
    shimmy_render_dialog(ctx, &m, NULL, 0, rgba, w, h, &layout);
    for (size_t i = 0; i < layout.hit_count; ++i)
        if (layout.hits[i].kind == SHIMMY_DIALOG_HIT_BUTTON)
            check(!layout.hits[i].enabled, "busy disables every button");
    m.busy = false;

    check(!shimmy_render_dialog(ctx, &m, NULL, 0, rgba, 100, 100, &layout), "a tiny frame is refused");
    check(shimmy_dialog_count_lines("a\nb\n") == 2 && shimmy_dialog_count_lines("") == 0 &&
              shimmy_dialog_count_lines("one") == 1,
          "line counting");
    shimmy_render_destroy(ctx);
    free(rgba);
    free(d);
}

#if defined(SHIMMY_TEST_LINUX_DIALOG)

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
    ShimmyLinuxWindow *w = (ShimmyLinuxWindow *)calloc(1, sizeof *w);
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
    if (g_script.model && g_script.model->busy)
        return true;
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
    snprintf(g_script.clipboard, sizeof g_script.clipboard, "%s", text);
    return true;
}

static const ShimmyLinuxBackend g_script_backend = {
    SHIMMY_LINUX_BACKEND_ABI, "script", script_open, script_wait_fd, script_prepare, script_dispatch, script_present,
    NULL, NULL, script_close, script_clipboard,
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
    snprintf(err, err_cap, "no display in this test");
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

static ShimmyRect hit_rect(const ShimmyDialogModel *m, int kind, int index)
{
    ShimmyDialogLayout layout;
    int w = SHIMMY_DEFAULT_WIDTH;
    int h = SHIMMY_DEFAULT_HEIGHT;
    uint8_t *rgba = (uint8_t *)calloc((size_t)w * (size_t)h * 4u, 1);
    shimmy_render_dialog(NULL, m, NULL, 0, rgba, w, h, &layout);
    free(rgba);
    for (size_t i = 0; i < layout.hit_count; ++i)
        if (layout.hits[i].kind == kind && layout.hits[i].index == index)
            return layout.hits[i].rect;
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
    ShimmyCrashDialog *cd = (ShimmyCrashDialog *)malloc(sizeof *cd);
    ShimmyDialogModel m;
    shimmy_crash_dialog_init(cd, &m, &g_desc, &b, "the report text\n");
    memset(&g_script, 0, sizeof g_script);
    g_script.events[0] = click_at(hit_rect(&m, SHIMMY_DIALOG_HIT_BUTTON, 0));
    g_script.events[1] = key(SHIMMY_KEY_ESCAPE);
    g_script.count = 2;
    g_script.model = &m;
    int rc = shimmy_linux_dialog_run_with(&m, cands, 2, chosen, sizeof chosen, err, sizeof err);
    check(rc == 0 && strcmp(chosen, "script") == 0, "the crash dialog falls through to the second backend");
    check(g_script.clipboard_sets == 1 && strcmp(g_script.clipboard, "the report text\n") == 0,
          "Copy Report reaches the backend clipboard");
    check(strstr(m.status, "copied") != NULL, "the session shows the copy status");
    check(g_script.presents >= 2 && g_script.closes == 1, "the session presented frames and closed once");
    check(g_script.next == 2, "Escape closed the dialog");
    free(cd);

    /* Uninstall dialog: pick Remove Everything, Return to uninstall, Return to close. */
    char dir[1024];
    build_portable(dir, sizeof dir, scratch);
    ShimmyUninstallEnv env;
    memset(&env, 0, sizeof env);
    ShimmyPaths paths;
    check(shimmy_paths_resolve_with(&g_desc, dir, &env.path_env, &paths, err, sizeof err), "session portable resolves");
    ShimmyUninstallDialog *ud = (ShimmyUninstallDialog *)malloc(sizeof *ud);
    shimmy_uninstall_dialog_init(ud, &m, &g_desc, &paths, &env);
    memset(&g_script, 0, sizeof g_script);
    g_script.events[0] = click_at(hit_rect(&m, SHIMMY_DIALOG_HIT_CHOICE, 1));
    g_script.events[1] = key(SHIMMY_KEY_RETURN);
    g_script.events[2] = key(SHIMMY_KEY_RETURN);
    g_script.count = 3;
    g_script.model = &m;
    rc = shimmy_linux_dialog_run_with(&m, cands, 2, chosen, sizeof chosen, err, sizeof err);
    check(rc == 0, "the uninstall session ends cleanly");
    check(ud->plan.choice == SHIMMY_UNINSTALL_REMOVE_EVERYTHING, "the click picked Remove Everything");
    check(ud->ran && ud->succeeded && !shimmy_fs_exists(dir), "the worker removed the portable folder");
    check(g_script.next == 3, "the second Return pressed Close");
    free(ud);

    /* No backend at all answers 1 with every cause. */
    ShimmyLinuxBackendCandidate none[1] = {{"wayland", acquire_none, release_nothing, NULL}};
    rc = shimmy_linux_dialog_run_with(&m, none, 1, chosen, sizeof chosen, err, sizeof err);
    check(rc == 1 && strstr(err, "no display in this test") != NULL, "no backend reports its cause");
}
#endif

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: test_shimmy_dialog <scratch folder>\n");
        return 2;
    }
    const char *scratch = argv[1];
    if (!shimmy_desktop_mkdir_p(scratch, NULL, 0)) {
        fprintf(stderr, "cannot create %s\n", scratch);
        return 2;
    }
    test_crash_dialog();
    test_uninstall_dialog(scratch);
    test_render_layout();
#if defined(SHIMMY_TEST_LINUX_DIALOG)
    test_linux_session(scratch);
#endif
    printf("test_shimmy_dialog: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
