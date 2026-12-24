/* SPDX-License-Identifier: MIT */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "shimmy/shimmy.h"
#include "shimmy/desktop.h"
#include "shimmy_fs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define COBJMACROS
#include <windows.h>
#include <objbase.h>
#include <shobjidl.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

static void check(bool cond, const char *msg)
{
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", msg);
        exit(1);
    }
}

static void write_text_file(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");
    check(f != NULL, "open text file for write");
    fputs(text, f);
    fclose(f);
}

static bool read_text_file(const char *path, char *out, size_t cap)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return false;
    size_t n = fread(out, 1, cap - 1, f);
    fclose(f);
    out[n] = '\0';
    return true;
}

static size_t read_bin_file(const char *path, uint8_t *out, size_t cap)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    size_t n = fread(out, 1, cap, f);
    fclose(f);
    return n;
}

static bool ends_with(const char *s, const char *suffix)
{
    size_t a = strlen(s);
    size_t b = strlen(suffix);
    return a >= b && strcmp(s + a - b, suffix) == 0;
}

static unsigned le16(const uint8_t *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8);
}

static unsigned long le32(const uint8_t *p)
{
    return (unsigned long)p[0] | ((unsigned long)p[1] << 8) |
           ((unsigned long)p[2] << 16) | ((unsigned long)p[3] << 24);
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
#endif

/* Checks an .ico file holds exactly one directory entry whose image is the given PNG. */
static void check_png_ico(const char *ico_path, const uint8_t *png, size_t png_sz, unsigned side)
{
    uint8_t buf[4096];
    size_t n = read_bin_file(ico_path, buf, sizeof buf);
    check(n == 22 + png_sz, "ico size is header plus PNG");
    check(le16(buf) == 0 && le16(buf + 2) == 1 && le16(buf + 4) == 1, "ICONDIR reserved 0, type 1, one image");
    check(buf[6] == (side >= 256 ? 0 : side) && buf[7] == (side >= 256 ? 0 : side), "ICONDIRENTRY width and height");
    check(le16(buf + 10) == 1 && le16(buf + 12) == 32, "ICONDIRENTRY planes 1 and 32 bpp");
    check(le32(buf + 14) == png_sz && le32(buf + 18) == 22, "ICONDIRENTRY size and offset");
    check(memcmp(buf + 22, png, png_sz) == 0, "ico image is the PNG bytes");
}

static void test_windows_shortcut_icon(const char *tmp_root, const uint8_t *png, size_t png_sz)
{
    char err[256] = {0};

    check(shimmy_desktop_path_is_png("C:/Games/monkeywars/monkeywars.png"), ".png path is PNG");
    check(shimmy_desktop_path_is_png("C:\\Games\\MW\\ICON.PNG"), ".PNG path is PNG in any case");
    check(!shimmy_desktop_path_is_png("C:/Games/monkeywars/monkeywars.ico"), ".ico path is not PNG");
    check(!shimmy_desktop_path_is_png("png"), "bare png word is not a PNG path");
    check(!shimmy_desktop_path_is_png(NULL), "NULL is not a PNG path");

    const char *bin = "C:/Games/monkeywars/monkeywars.exe";
    int index = -1;
    const char *loc = shimmy_desktop_windows_icon_location("C:/Games/monkeywars/monkeywars.png", bin, &index);
    check(loc == bin && index == 0, "PNG icon falls back to binary resource 0");
    index = -1;
    loc = shimmy_desktop_windows_icon_location("", bin, &index);
    check(loc == bin && index == 0, "empty icon falls back to binary resource 0");
    index = -1;
    loc = shimmy_desktop_windows_icon_location(NULL, bin, &index);
    check(loc == bin && index == 0, "NULL icon falls back to binary resource 0");
    index = -1;
    const char *ico = "C:/Games/monkeywars/monkeywars.ico";
    loc = shimmy_desktop_windows_icon_location(ico, bin, &index);
    check(loc == ico && index == 0, ".ico icon is kept");

    char slashed[64];
    check(shimmy_desktop_windows_backslashes("C:/Games/monkeywars/monkeywars.ico", slashed, sizeof slashed) &&
              strcmp(slashed, "C:\\Games\\monkeywars\\monkeywars.ico") == 0,
          "forward slashes become backslashes");
    check(shimmy_desktop_windows_backslashes("C:\\Games/mw\\mw.ico", slashed, sizeof slashed) &&
              strcmp(slashed, "C:\\Games\\mw\\mw.ico") == 0,
          "mixed separators become backslashes");
    check(!shimmy_desktop_windows_backslashes("C:/a/b.ico", slashed, 4), "short buffer refuses");
    check(!shimmy_desktop_windows_backslashes(NULL, slashed, sizeof slashed), "NULL path refuses");

    char ico_path[640];
    snprintf(ico_path, sizeof ico_path, "%s/direct.ico", tmp_root);
    check(shimmy_write_png_ico(ico_path, png, png_sz, err, sizeof err), "write PNG ico");
    check_png_ico(ico_path, png, png_sz, 4);
    static const uint8_t not_png[16] = {'G', 'I', 'F', '8', '9', 'a'};
    check(!shimmy_write_png_ico(ico_path, not_png, sizeof not_png, err, sizeof err), "ico refuses non-PNG bytes");

    /* Windows install from PNG bytes writes <id>.ico holding that PNG. */
    char out[640];
    check(shimmy_desktop_save_shortcut_icon(tmp_root, "mw", png, png_sz, true,
                                            out, sizeof out, err, sizeof err),
          "save Windows shortcut icon from PNG bytes");
    check(ends_with(out, "/mw.ico"), "Windows shortcut icon is <id>.ico");
    uint8_t ico_buf[4096];
    size_t ico_n = read_bin_file(out, ico_buf, sizeof ico_buf);
    check(ico_n == 22 + png_sz && memcmp(ico_buf + 22, png, png_sz) == 0, "ico holds the PNG bytes");
    check_png_ico(out, png, png_sz, 4);

    /* Windows install from embedded PNG bytes writes <id>.ico too. */
    check(shimmy_desktop_save_shortcut_icon(tmp_root, "mwpng", png, png_sz, true,
                                            out, sizeof out, err, sizeof err),
          "save Windows shortcut icon from PNG bytes");
    check(ends_with(out, "/mwpng.ico"), "Windows PNG shortcut icon is <id>.ico");
    check_png_ico(out, png, png_sz, 4);

    /* Linux keeps writing <id>.png for the .desktop Icon. */
    check(shimmy_desktop_save_shortcut_icon(tmp_root, "mwlin", png, png_sz, false,
                                            out, sizeof out, err, sizeof err),
          "save Linux shortcut icon from PNG bytes");
    check(ends_with(out, "/mwlin.png"), "Linux shortcut icon is <id>.png");
    uint8_t lin_buf[4096];
    size_t lin_n = read_bin_file(out, lin_buf, sizeof lin_buf);
    check(lin_n == png_sz && memcmp(lin_buf, png, png_sz) == 0, "Linux icon is the PNG bytes");

    check(!shimmy_desktop_save_shortcut_icon(tmp_root, "none", NULL, 0, true,
                                             out, sizeof out, err, sizeof err) && out[0] == '\0',
          "no icon source writes nothing");

    /* A Windows install keeps <id>.png beside <id>.ico for the uninstaller, and the shortcut
     * still points strictly at the .ico. */
    char kept_png[640];
    char kept_ico[640];
    snprintf(kept_png, sizeof kept_png, "%s/mwinst.png", tmp_root);
    snprintf(kept_ico, sizeof kept_ico, "%s/mwinst.ico", tmp_root);
    remove(kept_png);
    remove(kept_ico);
    check(shimmy_desktop_save_install_icons(tmp_root, "mwinst", png, png_sz, true,
                                            out, sizeof out, err, sizeof err),
          "save Windows install icons from PNG bytes");
    check(ends_with(out, "/mwinst.ico") && !shimmy_desktop_path_is_png(out), "Windows shortcut icon stays the .ico");
    check_png_ico(kept_ico, png, png_sz, 4);
    lin_n = read_bin_file(kept_png, lin_buf, sizeof lin_buf);
    check(lin_n == png_sz && memcmp(lin_buf, png, png_sz) == 0, "Windows install keeps <id>.png beside the .ico");

    /* A Linux install writes <id>.png only and the shortcut uses it. */
    snprintf(kept_png, sizeof kept_png, "%s/mwinstlin.png", tmp_root);
    snprintf(kept_ico, sizeof kept_ico, "%s/mwinstlin.ico", tmp_root);
    remove(kept_png);
    remove(kept_ico);
    check(shimmy_desktop_save_install_icons(tmp_root, "mwinstlin", png, png_sz, false,
                                            out, sizeof out, err, sizeof err),
          "save Linux install icons from PNG bytes");
    check(ends_with(out, "/mwinstlin.png"), "Linux shortcut icon is <id>.png");
    lin_n = read_bin_file(kept_png, lin_buf, sizeof lin_buf);
    check(lin_n == png_sz && memcmp(lin_buf, png, png_sz) == 0, "Linux install writes <id>.png");
    check(read_bin_file(kept_ico, lin_buf, sizeof lin_buf) == 0, "Linux install writes no .ico");

    check(!shimmy_desktop_save_install_icons(tmp_root, "none", NULL, 0, true,
                                             out, sizeof out, err, sizeof err) && out[0] == '\0',
          "no install icon source writes nothing");

#if defined(_WIN32)
    /* A real .lnk never carries a PNG IconLocation. */
    char slashed_ico[640];
    char self_path[MAX_PATH];
    check(GetModuleFileNameA(NULL, self_path, MAX_PATH) > 0, "own module path");
    char lnk_path[640];
    snprintf(lnk_path, sizeof lnk_path, "%s\\png_icon.lnk", tmp_root);
    char png_icon[640];
    snprintf(png_icon, sizeof png_icon, "%s\\mw.png", tmp_root);
    check(shimmy_desktop_write_windows_lnk(lnk_path, self_path, tmp_root, png_icon, "MW", err, sizeof err),
          "write .lnk with PNG icon path");
    char got[MAX_PATH];
    int got_index = -1;
    check(read_lnk_icon(lnk_path, got, sizeof got, &got_index), "read .lnk icon location");
    check(_stricmp(got, self_path) == 0 && got_index == 0, ".lnk PNG icon falls back to binary resource 0");

    /* A forward slash .ico path (the wizard joins with '/') is stored with backslashes. */
    snprintf(lnk_path, sizeof lnk_path, "%s\\ico_icon.lnk", tmp_root);
    snprintf(ico_path, sizeof ico_path, "%s/mw.ico", tmp_root);
    check(shimmy_desktop_write_windows_lnk(lnk_path, self_path, tmp_root, ico_path, "MW", err, sizeof err),
          "write .lnk with ico icon path");
    check(read_lnk_icon(lnk_path, got, sizeof got, &got_index), "read .lnk ico location");
    check(shimmy_desktop_windows_backslashes(ico_path, slashed_ico, sizeof slashed_ico), "backslash ico path");
    check(strchr(got, '/') == NULL, ".lnk icon location has no forward slash");
    check(_stricmp(got, slashed_ico) == 0 && got_index == 0, ".lnk keeps the .ico icon with backslashes");
#endif
}

int main(void)
{
    char err[256] = {0};
    char tmp_root[512];
#if defined(_WIN32)
    char base[256];
    GetTempPathA(sizeof base, base);
    snprintf(tmp_root, sizeof tmp_root, "%sshimmy_desktop_test_%lu", base, (unsigned long)GetCurrentProcessId());
#else
    snprintf(tmp_root, sizeof tmp_root, "/tmp/shimmy_desktop_test_%lu", (unsigned long)getpid());
#endif
    shimmy_fs_remove_tree(tmp_root, NULL, 0);
    check(shimmy_desktop_mkdir_p(tmp_root, err, sizeof err), "create test tmp root");

    /* 1. Root and per-edition version.txt read/write & detection */
    static const ShimmyEdition editions[] = {
        {"us", "US Edition"},
        {"eu", "EU Edition"}
    };
    ShimmyGameDescriptor single_desc = {
        .id = "sample",
        .title = "Sample Game",
        .version = "1.2.0"
    };
    ShimmyGameDescriptor multi_desc = {
        .id = "sample",
        .title = "Sample Game",
        .version = "1.2.0",
        .editions = editions,
        .edition_count = 2
    };

    char ver[128];
    check(!shimmy_detect_installed_version(&single_desc, tmp_root, NULL, ver, sizeof ver), "no root version yet");
    check(shimmy_write_version_file(tmp_root, NULL, "1.1.0", err, sizeof err), "write root version.txt");
    check(shimmy_detect_installed_version(&single_desc, tmp_root, NULL, ver, sizeof ver), "detect root version");
    check(strcmp(ver, "1.1.0") == 0, "root version value matches");

    check(!shimmy_detect_installed_version(&multi_desc, tmp_root, "us", ver, sizeof ver), "no us edition version yet");
    check(shimmy_write_version_file(tmp_root, "us", "1.0.5", err, sizeof err), "write us edition version.txt");
    check(shimmy_write_version_file(tmp_root, "eu", "1.3.0", err, sizeof err), "write eu edition version.txt");
    check(shimmy_detect_installed_version(&multi_desc, tmp_root, "us", ver, sizeof ver), "detect us version");
    check(strcmp(ver, "1.0.5") == 0, "us version value matches");
    check(shimmy_detect_installed_version(&multi_desc, tmp_root, "eu", ver, sizeof ver), "detect eu version");
    check(strcmp(ver, "1.3.0") == 0, "eu version value matches");

    /* 2. Preserved user paths matching */
    static const char *const preserved[] = {"saves", "memcards", "mods", "settings.ini"};
    check(shimmy_path_is_preserved("saves/slot1.sav", preserved, 4), "saves subdir preserved");
    check(shimmy_path_is_preserved("./memcards/card0.mpk", preserved, 4), "memcards preserved with ./");
    check(shimmy_path_is_preserved("settings.ini", preserved, 4), "settings.ini preserved");
    check(!shimmy_path_is_preserved("assets/textures.pak", preserved, 4), "assets not preserved");
    check(!shimmy_path_is_preserved("saves_backup/foo", preserved, 4), "prefix boundary respected");
    static const char *const nested[] = {"data/saves/", "Mods"};
    check(shimmy_path_is_preserved("data\\saves\\a.sav", nested, 2), "a trailing slash and backslashes still match");
    check(shimmy_path_holds_preserved("data", nested, 2) && !shimmy_path_holds_preserved("dat", nested, 2),
          "a folder above a preserved path is known");
#if defined(_WIN32)
    check(shimmy_path_is_preserved("mods/a", nested, 2), "Windows names ignore case");
#else
    check(!shimmy_path_is_preserved("mods/a", nested, 2), "Linux names keep case");
#endif
    char long_rel[1200];
    memset(long_rel, 'r', sizeof long_rel);
    long_rel[sizeof long_rel - 1] = '\0';
    check(shimmy_path_is_preserved(long_rel, preserved, 4), "a path too long to compare is kept");

    /* 3. Safe in-place upgrade preserving preserved_user_paths */
    char target_dir[640];
    char stage_dir[640];
    snprintf(target_dir, sizeof target_dir, "%s/install", tmp_root);
    snprintf(stage_dir, sizeof stage_dir, "%s/stage", tmp_root);

    char pbuf[768];
    snprintf(pbuf, sizeof pbuf, "%s/saves", target_dir);
    check(shimmy_desktop_mkdir_p(pbuf, err, sizeof err), "mkdir saves");
    snprintf(pbuf, sizeof pbuf, "%s/saves/player1.sav", target_dir);
    write_text_file(pbuf, "ORIGINAL_SAVE_DATA");
    snprintf(pbuf, sizeof pbuf, "%s/settings.ini", target_dir);
    write_text_file(pbuf, "volume=80\n");
    snprintf(pbuf, sizeof pbuf, "%s/game.pak", target_dir);
    write_text_file(pbuf, "OLD_PAK_V1");

    snprintf(pbuf, sizeof pbuf, "%s/saves", stage_dir);
    check(shimmy_desktop_mkdir_p(pbuf, err, sizeof err), "mkdir staged saves");
    snprintf(pbuf, sizeof pbuf, "%s/saves/player1.sav", stage_dir);
    write_text_file(pbuf, "CLOBBERED_SAVE");
    snprintf(pbuf, sizeof pbuf, "%s/settings.ini", stage_dir);
    write_text_file(pbuf, "volume=10\n");
    snprintf(pbuf, sizeof pbuf, "%s/game.pak", stage_dir);
    write_text_file(pbuf, "NEW_PAK_V2");

    check(shimmy_desktop_install_staged(stage_dir, target_dir, preserved, 4, err, sizeof err),
          "in-place staged upgrade");

    char content[128];
    snprintf(pbuf, sizeof pbuf, "%s/saves/player1.sav", target_dir);
    check(read_text_file(pbuf, content, sizeof content) && strcmp(content, "ORIGINAL_SAVE_DATA") == 0,
          "save file untouched by in-place upgrade");
    snprintf(pbuf, sizeof pbuf, "%s/settings.ini", target_dir);
    check(read_text_file(pbuf, content, sizeof content) && strcmp(content, "volume=80\n") == 0,
          "settings.ini untouched by in-place upgrade");
    snprintf(pbuf, sizeof pbuf, "%s/game.pak", target_dir);
    check(read_text_file(pbuf, content, sizeof content) && strcmp(content, "NEW_PAK_V2") == 0,
          "managed game.pak updated by in-place upgrade");

    /* A path that does not fit is refused, never cut to the name of another folder. */
    char deep[1100];
    int deep_n = snprintf(deep, sizeof deep, "%s/", tmp_root);
    memset(deep + deep_n, 'd', sizeof deep - (size_t)deep_n - 1);
    deep[sizeof deep - 1] = '\0';
    check(!shimmy_desktop_mkdir_p(deep, err, sizeof err), "an overlong folder is refused");
    check(!shimmy_write_version_file(deep, NULL, "1.0", err, sizeof err), "an overlong install folder is refused");
    check(!shimmy_desktop_install_staged(deep, target_dir, NULL, 0, err, sizeof err), "an overlong stage is refused");
    snprintf(pbuf, sizeof pbuf, "%s/no-stage", tmp_root);
    check(!shimmy_desktop_install_staged(pbuf, target_dir, NULL, 0, err, sizeof err), "a missing stage is refused");
    char small[4];
    check(!shimmy_read_version_file(target_dir, NULL, small, sizeof small), "no version file yet");
    check(shimmy_write_version_file(target_dir, NULL, "10.20.30", err, sizeof err), "write a longer version");
    check(!shimmy_read_version_file(target_dir, NULL, small, sizeof small), "a version that does not fit is refused");

    char stem[64];
    check(shimmy_desktop_shortcut_stem("Quest: Part 2?", stem, sizeof stem) && strcmp(stem, "Quest- Part 2-") == 0,
          "a shortcut name drops characters Windows refuses");
    check(!shimmy_desktop_shortcut_stem("", stem, sizeof stem), "an empty title names no shortcut");

    /* 4. Argument-free shortcut validation and .desktop generation */
    check(shimmy_desktop_validate_clean_exec("/opt/games/sample/sample_game", err, sizeof err),
          "clean binary path accepted");
    check(!shimmy_desktop_validate_clean_exec("/opt/games/sample/sample_game --user-dir /tmp", err, sizeof err),
          "flag argument rejected");
    check(!shimmy_desktop_validate_clean_exec("/opt/games/sample/sample_game -fullscreen", err, sizeof err),
          "short flag rejected");
    check(!shimmy_desktop_validate_clean_exec("/opt/games/sample/sample_game %u", err, sizeof err),
          "desktop field code rejected");

    char desktop_path[640];
    snprintf(desktop_path, sizeof desktop_path, "%s/sample.desktop", tmp_root);
    check(shimmy_desktop_write_linux_desktop_entry(desktop_path, &single_desc,
                                                   "/opt/games/sample/sample_game",
                                                   "/opt/games/sample",
                                                   "sample", err, sizeof err),
          "write clean .desktop file");
    char desktop_text[1024];
    check(read_text_file(desktop_path, desktop_text, sizeof desktop_text), "read .desktop file");
    check(strstr(desktop_text, "Exec=/opt/games/sample/sample_game\n") != NULL,
          "Exec has exact binary path with zero arguments");
    check(strstr(desktop_text, "--") == NULL, "zero flags in .desktop file");

    /* Reject writing .desktop with flags */
    check(!shimmy_desktop_write_linux_desktop_entry(desktop_path, &single_desc,
                                                    "/opt/games/sample/sample_game --user-dir /home/u",
                                                    "/opt/games/sample",
                                                    "sample", err, sizeof err),
          "refuse .desktop with flags");

    /* 5. Hicolor icon PNG write and media filter matching */
    uint8_t tiny_rgba[4 * 4 * 4];
    memset(tiny_rgba, 0xCC, sizeof tiny_rgba);
    char png_path[640];
    snprintf(png_path, sizeof png_path, "%s/tiny.png", tmp_root);
    check(shimmy_write_rgba_png(png_path, tiny_rgba, 4, 4, err, sizeof err), "write pure-C11 PNG");

    FILE *pf = fopen(png_path, "rb");
    check(pf != NULL, "reopen tiny.png");
    uint8_t png_bytes[512];
    size_t png_sz = fread(png_bytes, 1, sizeof png_bytes, pf);
    fclose(pf);
    check(png_sz > 32 && png_bytes[0] == 137 && png_bytes[1] == 'P' && png_bytes[2] == 'N' && png_bytes[3] == 'G',
          "PNG header valid");

    char hicolor_out[768];
    check(shimmy_desktop_write_hicolor_icon(tmp_root, "sample", png_bytes, png_sz, 256,
                                            hicolor_out, sizeof hicolor_out, err, sizeof err),
          "write hicolor icon");
    check(strstr(hicolor_out, "icons/hicolor/256x256/apps/sample.png") != NULL, "hicolor path layout");

    test_windows_shortcut_icon(tmp_root, png_bytes, png_sz);

    check(shimmy_match_media_filter("game.Z64", "*.z64;*.v64;*.iso"), "case-insensitive media filter match");
    check(shimmy_match_media_filter("/dir/disc.chd", "*.iso;*.bin;*.chd"), "basename media filter match");
    check(!shimmy_match_media_filter("readme.txt", "*.z64;*.iso"), "media filter rejects non-matching");

    /* 6. Default user data path resolution */
    char user_dir[512];
#if !defined(_WIN32)
    setenv("XDG_DATA_HOME", tmp_root, 1);
    check(shimmy_desktop_user_data_dir("sample", user_dir, sizeof user_dir), "resolve XDG_DATA_HOME user dir");
    check(strstr(user_dir, "/sample") != NULL && strncmp(user_dir, tmp_root, strlen(tmp_root)) == 0,
          "XDG_DATA_HOME respected");
#else
    check(shimmy_desktop_user_data_dir("sample", user_dir, sizeof user_dir), "resolve LOCALAPPDATA user dir");
    check(strstr(user_dir, "sample") != NULL, "LOCALAPPDATA includes game id");
#endif

    shimmy_fs_remove_tree(tmp_root, NULL, 0);
    puts("shimmy_desktop tests passed.");
    return 0;
}
