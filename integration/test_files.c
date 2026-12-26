/* SPDX-License-Identifier: MIT */
/* The library on the real files of the operating system: the file contract, an executable .desktop
 * file, an uninstall from a relative folder, a started game and on Windows a saved shortcut. */
#include "fs_contract.h"
#include "shimmy/desktop.h"
#include "shimmy/paths.h"
#include "shimmy/uninstall.h"
#include "must_format.h"

#if defined(_WIN32)
#define COBJMACROS
#include <windows.h>
#include <direct.h>
#include <objbase.h>
#include <shobjidl.h>
#else
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#endif

static char s_arg_game[] = "game";
static char s_arg_uninstall[] = "--uninstall";
static char s_arg_silent[] = "--silent";
static char s_arg_remove_everything[] = "--remove-everything";
static char s_arg_install_dir[] = "--install-dir";
static char s_arg_sample_game[] = "Sample Game";

static int g_failures;
static int g_checks;

static void check(int cond, const char *what)
{
    ++g_checks;
    if (!cond) {
        ++g_failures;
        (void)fprintf(stderr, "FAIL: %s\n", what);
    }
}

static const ShimmyGameDescriptor k_desc = {.id = "sample", .title = "Sample Game", .version = "1.2.0"};

static void join(char out[1024], const char *a, const char *b)
{
    fs_contract_path(out, a, b);
}

static int change_dir(const char *dir)
{
#if defined(_WIN32)
    return _chdir(dir);
#else
    return chdir(dir);
#endif
}

/* A relative --install-dir resolves against the current folder. */
static void test_relative_uninstall(const char *scratch)
{
    char dir[1024];
    char file[1024];
    char beside[1024];
    join(dir, scratch, "Sample Game");
    join(file, dir, "version.txt");
    join(beside, scratch, "sibling.txt");
    check(shimmy_write_version_file(dir, "1.2.0", NULL, 0) && shimmy_paths_write_portable_marker(dir, NULL, 0) &&
              shimmy_fs_write(beside, "keep", 4, NULL, 0),
          "a portable install is made");
    check(change_dir(scratch) == 0, "the test moves into the scratch folder");
    char *args[] = {s_arg_game, s_arg_uninstall, s_arg_silent, s_arg_remove_everything,
                    s_arg_install_dir, s_arg_sample_game, NULL};
    check(shimmy_uninstall_main(&k_desc, 6, args) == 0, "silent uninstall of a relative folder answers 0");
    check(!shimmy_fs_exists(dir), "the relative folder resolved and was removed");
    check(shimmy_fs_exists(beside), "the file beside it stays");
}

#if defined(_WIN32)

/* Loads a saved .lnk and answers its IconLocation path and index. */
static bool read_lnk_icon(const char *lnk_path, char *out, size_t out_cap, int *out_index)
{
    wchar_t w_lnk[MAX_PATH];
    wchar_t w_ico[MAX_PATH];
    if (MultiByteToWideChar(CP_UTF8, 0, lnk_path, -1, w_lnk, MAX_PATH) <= 0)
        return false;
    HRESULT hr_init = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    bool uninit = (hr_init == S_OK || hr_init == S_FALSE);
    IShellLinkW *link = NULL;
    IPersistFile *pf = NULL;
    bool ok = false;
    w_ico[0] = L'\0';
    if (SUCCEEDED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER,
                                   &IID_IShellLinkW, (void **)&link)) && link) {
        if (SUCCEEDED(IShellLinkW_QueryInterface(link, &IID_IPersistFile, (void **)&pf)) && pf) {
            if (SUCCEEDED(IPersistFile_Load(pf, w_lnk, STGM_READ)) &&
                SUCCEEDED(IShellLinkW_GetIconLocation(link, w_ico, MAX_PATH, out_index)))
                ok = WideCharToMultiByte(CP_UTF8, 0, w_ico, -1, out, (int)out_cap, NULL, NULL) > 0;
            IPersistFile_Release(pf);
        }
        IShellLinkW_Release(link);
    }
    if (uninit)
        CoUninitialize();
    return ok;
}

static void test_windows_shortcut(const char *scratch)
{
    char err[256] = {0};
    char self[MAX_PATH];
    check(GetModuleFileNameA(NULL, self, MAX_PATH) > 0, "own module path");
    char lnk[1024];
    char icon[1100];
    char got[MAX_PATH];
    int index = -1;

    /* A .lnk never carries a PNG IconLocation. */
    join(lnk, scratch, "png_icon.lnk");
    must_format(icon, sizeof icon, "%s\\sample.png", scratch);
    check(shimmy_desktop_write_windows_lnk(lnk, self, scratch, icon, "Sample", err, sizeof err),
          "write .lnk with PNG icon path");
    check(read_lnk_icon(lnk, got, sizeof got, &index), "read .lnk icon location");
    check(_stricmp(got, self) == 0 && index == 0, ".lnk PNG icon falls back to binary resource 0");

    /* A forward slash .ico path (the wizard joins with '/') is stored with backslashes. */
    char slashed[1100];
    join(lnk, scratch, "ico_icon.lnk");
    must_format(icon, sizeof icon, "%s/sample.ico", scratch);
    check(shimmy_desktop_write_windows_lnk(lnk, self, scratch, icon, "Sample", err, sizeof err),
          "write .lnk with ico icon path");
    check(read_lnk_icon(lnk, got, sizeof got, &index), "read .lnk ico location");
    check(shimmy_desktop_windows_backslashes(icon, slashed, sizeof slashed), "backslash ico path");
    check(_stricmp(got, slashed) == 0 && index == 0, ".lnk keeps the .ico icon with backslashes");
}

#else

static bool make_link(const char *target, const char *path)
{
    return symlink(target, path) == 0;
}

static void test_desktop_entry_mode(const char *scratch)
{
    char path[1024];
    struct stat st;
    join(path, scratch, "sample.desktop");
    check(shimmy_desktop_write_linux_desktop_entry(path, &k_desc, "/games/sample/game", NULL, NULL, NULL, 0),
          "write a .desktop file");
    check(stat(path, &st) == 0 && (st.st_mode & 0777) == 0755, "a .desktop file has mode 0755");
}

/* Launches a real script from a folder holding spaces, an ampersand, an apostrophe and a double
 * quote, named through a quoted Exec value, and proves it ran with zero arguments. */
static void test_launch_quoted(const char *scratch)
{
    static const char text[] = "#!/bin/sh\necho \"argc=$#\" > marker.txt\n";
    char err[256] = {0};
    char dir[1024];
    char script[1024];
    char marker[1024];
    join(dir, scratch, "Tom & Jerry's \"Best\" Game");
    join(script, dir, "run game");
    join(marker, dir, "marker.txt");
    check(shimmy_desktop_mkdir_p(dir, err, sizeof err), "create quoted launch dir");
    check(shimmy_fs_write_executable(script, text, sizeof text - 1, err, sizeof err), "write launch script");

    /* Build the quoted Exec value from the raw path through a validated quoted input. */
    char exec[2400];
    char decoded[1200];
    must_format(exec, sizeof exec, "\"%s/Tom & Jerry's \\\\\"Best\\\\\" Game/run game\"", scratch);
    check(shimmy_desktop_exec_to_path(exec, decoded, sizeof decoded, err, sizeof err) && strcmp(decoded, script) == 0,
          "quoted launch Exec decodes to the script path");

    check(!shimmy_desktop_launch_binary("/bin/true --install", dir, err, sizeof err), "launch refuses an argument");
    check(shimmy_desktop_launch_binary(exec, dir, err, sizeof err), "launch quoted Exec");
    check(waitpid(-1, NULL, WNOHANG) < 0, "the launch leaves no child to reap");
    char got[256] = {0};
    for (int i = 0; i < 500 && strcmp(got, "argc=0\n") != 0; ++i) {
        static const struct timespec pause = {0, 10000000};
        nanosleep(&pause, NULL);
        shimmy_fs_read_text(marker, got, sizeof got);
    }
    check(strcmp(got, "argc=0\n") == 0, "launched script ran with zero arguments");

    char missing[1024];
    char plain[1024];
    join(missing, dir, "no such game");
    join(plain, dir, "plain");
    err[0] = '\0';
    check(!shimmy_desktop_launch_binary(missing, dir, err, sizeof err) && err[0], "a missing game is reported");
    check(shimmy_fs_write(plain, "", 0, NULL, 0) && !shimmy_desktop_launch_binary(plain, dir, err, sizeof err),
          "a file that cannot run is reported");
    check(!shimmy_desktop_launch_binary(exec, missing, err, sizeof err), "a missing working folder is reported");
}

#endif

int main(int argc, char **argv)
{
    if (argc < 2) {
        (void)fprintf(stderr, "usage: integration_files <scratch folder>\n");
        return 2;
    }
    const char *scratch = argv[1];
    if (!shimmy_fs_remove_tree(scratch, NULL, 0) || !shimmy_desktop_mkdir_p(scratch, NULL, 0)) {
        (void)fprintf(stderr, "cannot create %s\n", scratch);
        return 2;
    }
#if defined(_WIN32)
    fs_contract(scratch, check, NULL);
    test_windows_shortcut(scratch);
#else
    fs_contract(scratch, check, make_link);
    test_desktop_entry_mode(scratch);
    test_launch_quoted(scratch);
#endif
    test_relative_uninstall(scratch);
    printf("integration_files: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
