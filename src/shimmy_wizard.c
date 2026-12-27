/* SPDX-License-Identifier: MIT */
#include "shimmy/wizard.h"
#include "shimmy/desktop.h"
#include "shimmy/paths.h"
#include "shimmy/uninstall.h"
#include "shimmy_fs.h"
#include "shimmy_wizard_internal.h"
#include "shimmy_format.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define UNINSTALL_FLAG "--uninstall"

/** Buffer sizes and exit codes of the installer entry. */
enum { LAUNCH_CAUSE_BYTES = 256, EXIT_BAD_ARGUMENTS = 2 };

static const char k_launch_failed[] = "Failed to launch game.";

/** Starts a wizard for a game. */
void shimmy_wizard_init(ShimmyWizardState *state, const ShimmyGameDescriptor *desc)
{
    if (!state) {
        return;
    }
    memset(state, 0, sizeof *state);
    state->desc = desc;
    state->step = SHIMMY_STEP_WELCOME;
    state->create_desktop_shortcut = true;
    state->create_menu_shortcut = true;
    state->launch_on_finish = true;

    if (desc && desc->id) {
        shimmy_desktop_default_install_dir(desc->id, state->install_dir, sizeof state->install_dir);
    }
    shimmy_wizard_refresh_version(state);
}

/** Ends a wizard. */
void shimmy_wizard_destroy(ShimmyWizardState *state)
{
    (void)state;
}

/** Names a step. */
const char *shimmy_wizard_step_title(ShimmyWizardStep step)
{
    switch (step) {
    case SHIMMY_STEP_WELCOME:
        return "Welcome";
    case SHIMMY_STEP_OPTIONS:
        return "Install Options";
    case SHIMMY_STEP_INSTALL:
        return "Installing";
    case SHIMMY_STEP_COMPLETE:
        return "Complete";
    case SHIMMY_STEP_COUNT:
    default:
        return "";
    }
}

void shimmy_wizard_welcome_text(const ShimmyWizardState *state, char *out, size_t out_cap)
{
    if (!out || out_cap == 0) {
        return;
    }
    const ShimmyGameDescriptor *desc = state ? state->desc : NULL;
    const char *version = (desc && desc->version) ? desc->version : "";
    shimmy_format_clip(out, out_cap, "This setup installs %s%s%s on this computer.", shimmy_display_title(desc),
                       version[0] ? " " : "", version);
}

bool shimmy_wizard_success_text(const ShimmyWizardState *state, char *out, size_t out_cap)
{
    if (!out || out_cap == 0) {
        return false;
    }
    out[0] = '\0';
    if (!state || state->step != SHIMMY_STEP_COMPLETE || !state->install_succeeded) {
        return false;
    }
    shimmy_format_clip(out, out_cap, "%s has been successfully installed.", shimmy_display_title(state->desc));
    return true;
}

void shimmy_wizard_version_lines(const ShimmyWizardState *state, char *what, size_t what_cap, char *versions,
                                 size_t versions_cap)
{
    bool has_what = what && what_cap;
    bool has_versions = versions && versions_cap;
    if (!state || !has_what || !has_versions) {
        return;
    }
    const char *label = state->version_summary.label ? state->version_summary.label : "Install";
    const char *target = (state->desc && state->desc->version) ? state->desc->version : "";
    const char *from = state->installed_arch;
    const char *to = shimmy_build_arch();
    if (!from || !to || strcmp(from, to) == 0) {
        shimmy_format_clip(what, what_cap, "%s:", label);
    } else if (state->version_summary.relation == SHIMMY_VER_SAME) {
        shimmy_format_clip(what, what_cap, "Switch from %s to %s:", from, to);
    } else {
        shimmy_format_clip(what, what_cap, "%s and switch from %s to %s:", label, from, to);
    }
    if (state->installed_version[0]) {
        shimmy_format_clip(versions, versions_cap, "%s -> %s", state->installed_version, target);
    } else {
        shimmy_format_clip(versions, versions_cap, "%s", target);
    }
}

void shimmy_wizard_refresh_version(ShimmyWizardState *state)
{
    if (!state || !state->desc) {
        return;
    }
    state->installed_version[0] = '\0';
    state->installed_arch = NULL;
    char binary[SHIMMY_PATH_MAX];
    if (shimmy_desktop_clean_binary_path(state->desc, state->install_dir, binary, sizeof binary)) {
        state->installed_arch = shimmy_program_arch(binary);
    }
    shimmy_read_version_file(state->install_dir, state->installed_version, sizeof state->installed_version);
    state->version_summary = shimmy_compare_versions(
        state->installed_version[0] ? state->installed_version : NULL,
        state->desc->version);
}

void shimmy_wizard_publish(ShimmyWizardState *view, const ShimmyWizardState *work)
{
    bool launch = view->launch_on_finish;
    *view = *work;
    view->launch_on_finish = launch;
}

/** Sets the install folder. */
void shimmy_wizard_set_destination(ShimmyWizardState *state, const char *install_dir)
{
    if (!state) {
        return;
    }
    /* A folder that does not fit leaves the field empty, which holds Install. */
    if (!install_dir || !shimmy_fs_copy_path(state->install_dir, sizeof state->install_dir, install_dir)) {
        state->install_dir[0] = '\0';
    }
    shimmy_wizard_refresh_version(state);
}

/** Tells whether Back applies. */
bool shimmy_wizard_can_go_back(const ShimmyWizardState *state)
{
    return state && state->step == SHIMMY_STEP_OPTIONS;
}

const char *shimmy_wizard_next_label(const ShimmyWizardState *state)
{
    if (!state) {
        return "Next";
    }
    switch (state->step) {
    case SHIMMY_STEP_OPTIONS:
        return "Install";
    case SHIMMY_STEP_COMPLETE:
        return (state->install_succeeded && state->launch_on_finish) ? "Launch" : "Finish";
    case SHIMMY_STEP_WELCOME:
    case SHIMMY_STEP_INSTALL:
    case SHIMMY_STEP_COUNT:
    default:
        return "Next";
    }
}

/** Tells whether Next applies. */
bool shimmy_wizard_can_go_next(const ShimmyWizardState *state)
{
    if (!state) {
        return false;
    }
    switch (state->step) {
    case SHIMMY_STEP_WELCOME:
        return state->desc != NULL;
    case SHIMMY_STEP_OPTIONS:
        return state->install_dir[0] != '\0';
    case SHIMMY_STEP_INSTALL:
        return false;
    case SHIMMY_STEP_COMPLETE:
        return true;
    case SHIMMY_STEP_COUNT:
    default:
        return false;
    }
}

/** Goes one step back. */
bool shimmy_wizard_go_back(ShimmyWizardState *state)
{
    if (!shimmy_wizard_can_go_back(state)) {
        return false;
    }
    state->step = (ShimmyWizardStep)((int)state->step - 1);
    return true;
}

/** Goes one step on. */
bool shimmy_wizard_go_next(ShimmyWizardState *state)
{
    if (!shimmy_wizard_can_go_next(state)) {
        return false;
    }
    if (state->step < SHIMMY_STEP_COMPLETE) {
        state->step = (ShimmyWizardStep)((int)state->step + 1);
        if (state->step == SHIMMY_STEP_OPTIONS) {
            shimmy_wizard_refresh_version(state);
        }
    }
    return true;
}

const char *shimmy_wizard_support_link(const ShimmyWizardState *state)
{
    if (!state || state->step != SHIMMY_STEP_COMPLETE || !state->install_succeeded) {
        return NULL;
    }
    return shimmy_support_url(state->desc);
}

bool shimmy_wizard_open_support_link(const ShimmyWizardState *state, ShimmyOpenUrlFn open_url, void *ctx)
{
    const char *url = shimmy_wizard_support_link(state);
    if (!url || !open_url) {
        return false;
    }
    return open_url(url, ctx);
}

#if defined(SHIMMY_HAS_GUI)
/** Runs the desktop wizard. */
static int default_run_gui(const ShimmyGameDescriptor *desc)
{
    return shimmy_run_gui(desc);
}
#else
/** Says that this build has no window. */
static int default_run_gui(const ShimmyGameDescriptor *desc)
{
    (void)desc;
    (void)fprintf(stderr, "installer: this build has no desktop GUI. Rebuild Shimmy with SHIMMY_BUILD_GUI=ON.\n");
    return 1;
}
#endif

static ShimmyRunGuiFn g_run_gui = NULL;

void shimmy_installer_set_gui_runner(ShimmyRunGuiFn run_gui)
{
    g_run_gui = run_gui;
}

/** Tells whether an argument belongs to the uninstaller. */
static bool is_uninstall_flag(const char *a)
{
    static const char *const flags[] = {UNINSTALL_FLAG, "--keep-user-data", "--remove-everything", "--silent"};
    for (size_t i = 0; i < sizeof flags / sizeof flags[0]; ++i) {
        if (strcmp(a, flags[i]) == 0) {
            return true;
        }
    }
    return false;
}

/** What the installer command line asks for. */
typedef struct {
    bool version;
    bool uninstall;
    bool explicit_uninstall;
} InstallerArgs;

/** Reads the command line up to --version, which ends it. */
static InstallerArgs read_args(int argc, char **argv)
{
    InstallerArgs args = {false, false, false};
    for (int i = 1; i < argc && argv; ++i) {
        if (!argv[i]) {
            continue;
        }
        if (strcmp(argv[i], "--version") == 0) {
            args.version = true;
            break;
        }
        if (strcmp(argv[i], UNINSTALL_FLAG) == 0) {
            args.explicit_uninstall = true;
        }
        if (is_uninstall_flag(argv[i])) {
            args.uninstall = true;
        }
    }
    return args;
}

/** A silent or choice flag alone still means uninstall, so --uninstall is implied. */
static int uninstall_implied(const ShimmyGameDescriptor *desc, int argc, char **argv)
{
    char **with_flag = (char **)calloc((size_t)argc + 2u, sizeof *with_flag);
    if (!with_flag) {
        (void)fprintf(stderr, "installer: out of memory\n");
        return 1;
    }
    char flag[] = UNINSTALL_FLAG;
    with_flag[0] = (argc > 0 && argv[0]) ? argv[0] : flag;
    with_flag[1] = flag;
    for (int i = 1; i < argc; ++i) {
        with_flag[i + 1] = argv[i];
    }
    int rc = shimmy_uninstall_main(desc, argc + 1, with_flag);
    free((void *)with_flag);
    return rc;
}

int shimmy_installer_main(const ShimmyGameDescriptor *desc, int argc, char **argv)
{
    if (!desc) {
        (void)fprintf(stderr, "installer: missing game descriptor\n");
        return EXIT_BAD_ARGUMENTS;
    }
    InstallerArgs args = read_args(argc, argv);
    if (args.version) {
        printf("%s installer %s\n", shimmy_display_title(desc), desc->version ? desc->version : "");
        return 0;
    }
    if (!args.uninstall) {
        return (g_run_gui ? g_run_gui : default_run_gui)(desc);
    }
    if (args.explicit_uninstall) {
        return shimmy_uninstall_main(desc, argc, argv);
    }
    return uninstall_implied(desc, argc, argv);
}

/** Records why the game did not start. */
static bool launch_failed(ShimmyWizardState *state, const char *cause)
{
    shimmy_format_clip(state->error_message, sizeof state->error_message, "%s", cause[0] ? cause : k_launch_failed);
    return false;
}

bool shimmy_wizard_launch_installed_game(ShimmyWizardState *state)
{
    bool installed = state && state->desc && state->install_succeeded;
    if (!installed || !state->installed_binary_path[0]) {
        return false;
    }
    char err[LAUNCH_CAUSE_BYTES] = {0};
    if (state->desc->launch_game) {
        if (!state->desc->launch_game(state->desc,
                                      state->install_dir,
                                      state->installed_binary_path,
                                      err,
                                      sizeof err,
                                      state->desc->userdata)) {
            return launch_failed(state, err);
        }
        return true;
    }
    if (!shimmy_desktop_launch_binary(state->installed_binary_path, state->install_dir,
                                      err, sizeof err)) {
        return launch_failed(state, err);
    }
    return true;
}
