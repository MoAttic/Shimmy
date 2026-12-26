/* SPDX-License-Identifier: MIT */
#include "shimmy/shimmy.h"
#include "shimmy/desktop.h"
#include "shimmy/wizard.h"
#include "shimmy/paths.h"
#include "memfs.h"
#include "shimmy_fs.h"
#include "shimmy_wizard_internal.h"
#include "must_format.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void check(bool cond, const char *msg)
{
    if (!cond) {
        (void)fprintf(stderr, "FAIL: %s\n", msg);
        exit(1);
    }
}

typedef struct {
    int install_bin_calls;
    int shortcut_calls;
    int launch_calls;
    int last_progress;
    char shortcut_binary[512];
    char shortcut_icon[512];
} MockCtx;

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
    uint8_t *head = NULL;
    size_t n = 0;
    check(shimmy_fs_read_all(icon_path, 4096, &head, &n), "shortcut icon file exists");
#if defined(_WIN32)
    check(len > 4 && strcmp(icon_path + len - 4, ".ico") == 0, "Windows shortcut icon is an .ico");
    check(n > 30 && head[0] == 0 && head[1] == 0 && head[2] == 1 && head[3] == 0 &&
              head[4] == 1 && head[5] == 0,
          "Windows shortcut icon has an ICONDIR with one image");
    check(head[22] == 137 && head[23] == 'P' && head[24] == 'N' && head[25] == 'G',
          "Windows shortcut icon image is a PNG");
#else
    check(len > 4 && strcmp(icon_path + len - 4, ".png") == 0, "Linux shortcut icon is a .png");
    check(n >= 4 && head[0] == 137 && head[1] == 'P' && head[2] == 'N' && head[3] == 'G',
          "Linux shortcut icon is PNG bytes");
#endif
    free(head);
}

static bool mock_install_bin(const ShimmyGameDescriptor *desc,
                             const char *install_dir,
                             char *err,
                             size_t err_cap,
                             void *userdata)
{
    MockCtx *ctx = (MockCtx *)userdata;
    ctx->install_bin_calls++;
    char bin_path[1024];
    if (!shimmy_desktop_clean_binary_path(desc, install_dir, bin_path, sizeof bin_path)) {
        must_format(err, err_cap, "bad binary path");
        return false;
    }
    return shimmy_fs_write(bin_path, "GAMEBIN", 7, err, err_cap);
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
    must_format(ctx->shortcut_binary, sizeof ctx->shortcut_binary, "%s", binary_path);
    must_format(ctx->shortcut_icon, sizeof ctx->shortcut_icon, "%s", icon_path ? icon_path : "");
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
    must_format(o->last_url, sizeof o->last_url, "%s", url);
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

static void join2(char *out, size_t cap, const char *a, const char *b)
{
    must_format(out, cap, "%s/%s", a, b);
}

static void init_flow_desc(ShimmyGameDescriptor *desc, MockCtx *mctx, const char *id)
{
    memset(desc, 0, sizeof *desc);
    desc->id = id;
    desc->title = "Flow Game";
    desc->version = "1.0.0";
    desc->executable_name = id;
    desc->userdata = mctx;
    desc->install_binary = mock_install_bin;
    desc->register_shortcuts = mock_register_shortcuts;
    desc->launch_game = mock_launch;
}

/* The four steps in order, their titles and the Next label of each. */
static void test_step_flow(const char *tmp_root)
{
    MockCtx mctx;
    memset(&mctx, 0, sizeof mctx);
    ShimmyGameDescriptor desc;
    init_flow_desc(&desc, &mctx, "flowgame");

    check((int)SHIMMY_STEP_COUNT == 4, "the wizard has four steps");
    check(strcmp(shimmy_wizard_step_title(SHIMMY_STEP_WELCOME), "Welcome") == 0, "step 1 is Welcome");
    check(strcmp(shimmy_wizard_step_title(SHIMMY_STEP_OPTIONS), "Install Options") == 0, "step 2 is Install Options");
    check(strcmp(shimmy_wizard_step_title(SHIMMY_STEP_INSTALL), "Installing") == 0, "step 3 is Installing");
    check(strcmp(shimmy_wizard_step_title(SHIMMY_STEP_COMPLETE), "Complete") == 0, "step 4 is Complete");

    char dir[600];
    must_format(dir, sizeof dir, "%s/flow", tmp_root);
    ShimmyWizardState st;
    shimmy_wizard_init(&st, &desc);
    char text[128];
    shimmy_wizard_welcome_text(&st, text, sizeof text);
    check(strcmp(text, "This setup installs Flow Game 1.0.0 on this computer.") == 0, "Welcome names the game");
    shimmy_wizard_welcome_text(NULL, text, sizeof text);
    check(strcmp(text, "This setup installs Game on this computer.") == 0, "Welcome reads without a descriptor");
    check(st.step == SHIMMY_STEP_WELCOME && strcmp(shimmy_wizard_next_label(&st), "Next") == 0,
          "Welcome starts with a Next button");
    check(!shimmy_wizard_can_go_back(&st), "Welcome has no Back");
    check(shimmy_wizard_go_next(&st) && st.step == SHIMMY_STEP_OPTIONS, "Next goes to Install Options");
    check(shimmy_wizard_go_back(&st) && st.step == SHIMMY_STEP_WELCOME && shimmy_wizard_go_next(&st),
          "Back returns to Welcome");
    check(strcmp(shimmy_wizard_next_label(&st), "Install") == 0, "Install Options shows Install");
    shimmy_wizard_set_destination(&st, "");
    check(!shimmy_wizard_can_go_next(&st), "an empty folder holds Install");
    shimmy_wizard_set_destination(&st, dir);
    check(shimmy_wizard_go_next(&st) && st.step == SHIMMY_STEP_INSTALL, "Install goes to Installing");
    check(!shimmy_wizard_can_go_back(&st) && !shimmy_wizard_can_go_next(&st), "Installing holds Back and Next");
    shimmy_wizard_destroy(&st);

    ShimmyWizardState none;
    memset(&none, 0, sizeof none);
    check(!shimmy_wizard_go_next(NULL) && !shimmy_wizard_go_next(&none), "a state with no game advances nothing");
}

static void test_install_auto_forward(const char *tmp_root)
{
    MockCtx mctx;
    memset(&mctx, 0, sizeof mctx);
    ShimmyGameDescriptor desc;
    init_flow_desc(&desc, &mctx, "forwardgame");
    char dir[600];
    must_format(dir, sizeof dir, "%s/forward", tmp_root);

    ShimmyWizardState st;
    shimmy_wizard_init(&st, &desc);
    check(shimmy_wizard_go_next(&st), "walk to Install Options");
    shimmy_wizard_set_destination(&st, dir);
    check(shimmy_wizard_go_next(&st) && st.step == SHIMMY_STEP_INSTALL, "Install starts the Installing step");
    check(shimmy_wizard_execute_install(&st, on_prog, &mctx), "the install succeeds");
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
    shimmy_wizard_set_destination(&st, "");
    check(!shimmy_wizard_execute_install(&st, NULL, NULL), "a missing folder fails the install");
    check(st.step == SHIMMY_STEP_COMPLETE && !st.install_succeeded && !st.install_running && st.error_message[0],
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
    desc.install_binary = mock_install_bin;
    desc.register_shortcuts = mock_register_shortcuts;
    ShimmyWizardState st;
    shimmy_wizard_init(&st, &desc);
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
    check(!shimmy_fs_exists(marker),"the portable install was removed");

    check(shimmy_installer_main(NULL, 1, no_args) == 2, "NULL descriptor answers 2");
    shimmy_installer_set_gui_runner(NULL);
}

/* A folder that does not fit is refused, never cut, and a window keeps what the player set. */
static void test_folder_field_and_publish(const char *tmp_root)
{
    ShimmyGameDescriptor desc = {.id = "typed", .title = "Typed", .version = "1.0.0"};
    ShimmyWizardState st;
    shimmy_wizard_init(&st, &desc);
    char deep[SHIMMY_PATH_MAX + 8];
    memset(deep, 'd', sizeof deep);
    deep[0] = '/';
    deep[sizeof deep - 1] = '\0';
    shimmy_wizard_set_destination(&st, tmp_root);
    shimmy_wizard_set_destination(&st, st.install_dir);
    check(strcmp(st.install_dir, tmp_root) == 0, "the folder field may pass its own text");
    shimmy_wizard_set_destination(&st, deep);
    check(st.install_dir[0] == '\0', "an overlong folder is refused");
    shimmy_wizard_destroy(&st);

    ShimmyWizardState view;
    ShimmyWizardState work;
    shimmy_wizard_init(&view, &desc);
    shimmy_wizard_init(&work, &desc);
    view.launch_on_finish = false;
    work.progress_percent = 40;
    shimmy_wizard_publish(&view, &work);
    check(view.progress_percent == 40 && !view.launch_on_finish, "a window takes progress and keeps the launch choice");
}

/* Writes the headers of a PE program for a machine, with the PE header at offset at. */
static void write_pe(const char *path, unsigned machine, uint32_t at)
{
    size_t len = (size_t)at + 6;
    uint8_t *image = (uint8_t *)calloc(len, 1);
    check(image != NULL, "allocate a PE header");
    image[0] = 'M';
    image[1] = 'Z';
    for (int i = 0; i < 4; ++i) {
        image[0x3C + i] = (uint8_t)(at >> (8u * (unsigned)i));
    }
    image[at] = 'P';
    image[at + 1] = 'E';
    image[at + 4] = (uint8_t)(machine & 0xFFu);
    image[at + 5] = (uint8_t)(machine >> 8);
    char err[256];
    check(shimmy_fs_write(path, image, len, err, sizeof err), "write a PE header");
    free(image);
}

static void test_arch_switch_banner(const char *tmp_root)
{
    char dir[640], binary[700], err[256];
    must_format(dir, sizeof dir, "%s/arch", tmp_root);
    check(shimmy_desktop_mkdir_p(dir, err, sizeof err), "mkdir arch switch");
    ShimmyGameDescriptor desc = {.id = "archgame", .title = "Arch Game", .version = "2.0.0"};
    check(shimmy_desktop_clean_binary_path(&desc, dir, binary, sizeof binary), "installed program path");
    check(shimmy_program_arch(binary) == NULL, "no program, no processor");

    const bool is64 = shimmy_build_arch() && strcmp(shimmy_build_arch(), "64-bit") == 0;
    write_pe(binary, is64 ? 0x014Cu : 0x8664u, 0x2000u);
    check(shimmy_program_arch(binary) && strcmp(shimmy_program_arch(binary), is64 ? "32-bit" : "64-bit") == 0,
          "a late PE header is read");
    write_pe(binary, is64 ? 0x014Cu : 0x8664u, 0x40u);
    check(shimmy_program_arch(binary) && strcmp(shimmy_program_arch(binary), is64 ? "32-bit" : "64-bit") == 0,
          "PE machine read");
    check(shimmy_write_version_file(dir, "2.0.0", err, sizeof err), "seed the same version");

    ShimmyWizardState st;
    shimmy_wizard_init(&st, &desc);
    shimmy_wizard_set_destination(&st, dir);
    char what[128], versions[280], want[128];
    shimmy_wizard_version_lines(&st, what, sizeof what, versions, sizeof versions);
    must_format(want, sizeof want, "Switch from %s to %s:", is64 ? "32-bit" : "64-bit", shimmy_build_arch());
    check(strcmp(what, want) == 0, "the same version over another processor says the switch");
    check(strcmp(versions, "2.0.0 -> 2.0.0") == 0, "versions sit on their own line");

    check(shimmy_write_version_file(dir, "1.0.0", err, sizeof err), "seed an older version");
    shimmy_wizard_refresh_version(&st);
    shimmy_wizard_version_lines(&st, what, sizeof what, versions, sizeof versions);
    must_format(want, sizeof want, "Upgrade and switch from %s to %s:", is64 ? "32-bit" : "64-bit", shimmy_build_arch());
    check(strcmp(what, want) == 0, "an upgrade over another processor says both");

    write_pe(binary, is64 ? 0x8664u : 0x014Cu, 0x40u);
    check(shimmy_write_version_file(dir, "2.0.0", err, sizeof err), "seed the same version again");
    shimmy_wizard_refresh_version(&st);
    shimmy_wizard_version_lines(&st, what, sizeof what, versions, sizeof versions);
    check(strcmp(what, "Reinstall same version:") == 0, "the same processor reads as a reinstall");
    shimmy_wizard_destroy(&st);
}

int main(void)
{
    static const char tmp_root[] = MEMFS_ROOT;
    memfs_start();

    static const char *const preserved[] = {"saves", "settings.ini"};

    MockCtx mctx;
    memset(&mctx, 0, sizeof mctx);

    ShimmyGameDescriptor desc = {
        .id = "wizgame",
        .title = "Wizard Game",
        .version = "2.0.0",
        .executable_name = "wizgame",
        .accent_rgb = 0xE11D48u,
        .preserved_user_paths = preserved,
        .preserved_user_path_count = 2,
        .userdata = &mctx,
        .game_icon_png = game_icon_png,
        .game_icon_png_size = sizeof game_icon_png,
        .install_binary = mock_install_bin,
        .register_shortcuts = mock_register_shortcuts,
        .launch_game = mock_launch
    };

    /* An older install with a player's save */
    char err[256];
    check(shimmy_write_version_file(tmp_root, "1.5.0", err, sizeof err), "seed older version");
    char save_dir[640];
    must_format(save_dir, sizeof save_dir, "%s/user/saves", tmp_root);
    check(shimmy_desktop_mkdir_p(save_dir, err, sizeof err), "mkdir seeded saves");
    char save_file[700];
    must_format(save_file, sizeof save_file, "%s/slot0.sav", save_dir);
    static const char progress[] = "PLAYER_PROGRESS_99";
    check(shimmy_fs_write(save_file, progress, sizeof progress - 1, err, sizeof err), "seed save file");

    ShimmyWizardState st;
    shimmy_wizard_init(&st, &desc);
    check(st.step == SHIMMY_STEP_WELCOME, "initial step is Welcome");
    check(!shimmy_wizard_can_go_back(&st), "cannot go back from step 0");
    check(shimmy_wizard_go_next(&st) && st.step == SHIMMY_STEP_OPTIONS, "advance to Install Options");
    shimmy_wizard_set_destination(&st, tmp_root);
    check(strcmp(st.installed_version, "1.5.0") == 0, "detected installed 1.5.0");
    check(st.version_summary.relation == SHIMMY_VER_UPGRADE && st.version_summary.tone == SHIMMY_TONE_POSITIVE,
          "1.5.0 -> 2.0.0 is positive Upgrade");

    check(!st.portable_mode, "standard mode by default");
    check(shimmy_wizard_go_next(&st) && st.step == SHIMMY_STEP_INSTALL, "Install moves to the Install step");
    check(shimmy_wizard_execute_install(&st, on_prog, &mctx), "execute install succeeds");
    check(st.step == SHIMMY_STEP_COMPLETE, "the install auto forwards to Complete");
    check(shimmy_paths_detect_mode(tmp_root) == SHIMMY_INSTALL_STANDARD, "standard skips portable.txt");
    check(st.install_succeeded, "install_succeeded is true");
    check(mctx.install_bin_calls == 1 && mctx.shortcut_calls == 1, "all install callbacks invoked");
    check(mctx.last_progress == 100, "progress reached 100%");
    check(strstr(mctx.shortcut_binary, "wizgame") != NULL, "shortcut points to clean game binary");
    check_shortcut_icon(mctx.shortcut_icon);

    /* Verify version.txt updated and save file preserved */
    char updated_ver[64];
    check(shimmy_read_version_file(tmp_root, updated_ver, sizeof updated_ver), "read updated version.txt");
    check(strcmp(updated_ver, "2.0.0") == 0, "version.txt updated to 2.0.0");

    char save_buf[64];
    check(shimmy_fs_read_text(save_file, save_buf, sizeof save_buf) > 0 && strcmp(save_buf, progress) == 0,
          "player save preserved during upgrade");

    /* Verify launch callback */
    check(shimmy_wizard_launch_installed_game(&st), "launch installed game succeeds");
    check(mctx.launch_calls == 1, "launch callback invoked once");

    /* The real install ends on a Finish that shows the support link. */
    const char *after_install = shimmy_wizard_support_link(&st);
    check(after_install && strcmp(after_install, SHIMMY_DEFAULT_SUPPORT_URL) == 0,
          "a real install ends on the support link");
    test_support_link();
    test_success_text();
    test_step_flow(tmp_root);
    test_install_auto_forward(tmp_root);
    test_installer_main(tmp_root);
    test_folder_field_and_publish(tmp_root);
    test_arch_switch_banner(tmp_root);

    shimmy_wizard_destroy(&st);
    memfs_stop();
    puts("shimmy_wizard tests passed.");
    return 0;
}
