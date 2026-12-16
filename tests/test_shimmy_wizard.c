/* SPDX-License-Identifier: MIT */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "shimmy/shimmy.h"
#include "shimmy/desktop.h"
#include "shimmy/wizard.h"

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
    (void)icon_path;
    (void)create_desktop_shortcut;
    (void)create_menu_shortcut;
    MockCtx *ctx = (MockCtx *)userdata;
    ctx->shortcut_calls++;
    snprintf(ctx->shortcut_binary, sizeof ctx->shortcut_binary, "%s", binary_path);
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

static void on_prog(int pct, const char *stage, void *userdata)
{
    (void)stage;
    MockCtx *ctx = (MockCtx *)userdata;
    ctx->last_progress = pct;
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

    /* Execute full install */
    check(shimmy_wizard_execute_install(&st, on_prog, &mctx), "execute install succeeds");
    check(st.step == SHIMMY_STEP_FINISH, "step transitioned to Finish");
    check(st.install_succeeded, "install_succeeded is true");
    check(mctx.extract_calls == 1 && mctx.install_bin_calls == 1 && mctx.shortcut_calls == 1,
          "all install callbacks invoked");
    check(mctx.last_progress == 100, "progress reached 100%");
    check(strstr(mctx.shortcut_binary, "wizgame") != NULL, "shortcut points to clean game binary");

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

    shimmy_wizard_destroy(&st);
    shimmy_desktop_uninstall(tmp_root, NULL, 0, true, NULL, 0);
    puts("shimmy_wizard tests passed.");
    return 0;
}
