/* SPDX-License-Identifier: MIT */
/* The library on the real files of the operating system: the file contract, an executable .desktop
 * file, an uninstall from a relative folder and on Windows a saved shortcut. */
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
#endif
    test_relative_uninstall(scratch);
    printf("integration_files: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
