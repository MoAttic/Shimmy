/* SPDX-License-Identifier: MIT */
#include "shimmy/shimmy.h"
#include "shimmy/desktop.h"
#include "memfs.h"
#include "shimmy_fs.h"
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

/* Reads a file of at most cap bytes and answers its size, or 0 when there is none. */
static size_t read_bin_file(const char *path, uint8_t *out, size_t cap)
{
    uint8_t *data = NULL;
    size_t size = 0;
    if (!shimmy_fs_read_all(path, cap, &data, &size)) {
        return 0;
    }
    memcpy(out, data, size);
    free(data);
    return size;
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
    must_format(ico_path, sizeof ico_path, "%s/direct.ico", tmp_root);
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
    must_format(kept_png, sizeof kept_png, "%s/mwinst.png", tmp_root);
    must_format(kept_ico, sizeof kept_ico, "%s/mwinst.ico", tmp_root);
    check(shimmy_desktop_save_install_icons(tmp_root, "mwinst", png, png_sz, true,
                                            out, sizeof out, err, sizeof err),
          "save Windows install icons from PNG bytes");
    check(ends_with(out, "/mwinst.ico") && !shimmy_desktop_path_is_png(out), "Windows shortcut icon stays the .ico");
    check_png_ico(kept_ico, png, png_sz, 4);
    lin_n = read_bin_file(kept_png, lin_buf, sizeof lin_buf);
    check(lin_n == png_sz && memcmp(lin_buf, png, png_sz) == 0, "Windows install keeps <id>.png beside the .ico");

    /* A Linux install writes <id>.png only and the shortcut uses it. */
    must_format(kept_png, sizeof kept_png, "%s/mwinstlin.png", tmp_root);
    must_format(kept_ico, sizeof kept_ico, "%s/mwinstlin.ico", tmp_root);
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
}

int main(void)
{
    char err[256] = {0};
    static const char tmp_root[] = MEMFS_ROOT;
    memfs_start();

    const ShimmyGameDescriptor single_desc = {.id = "sample", .title = "Sample Game", .version = "1.2.0"};

    /* version.txt read and write */
    char ver[128];
    check(!shimmy_read_version_file(tmp_root, ver, sizeof ver), "no version yet");
    check(shimmy_write_version_file(tmp_root, "1.1.0", err, sizeof err), "write version.txt");
    check(shimmy_read_version_file(tmp_root, ver, sizeof ver) && strcmp(ver, "1.1.0") == 0, "read it back");
    check(!shimmy_read_version_file("", ver, sizeof ver), "no folder has no version");

    /* Preserved user paths matching */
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

    char target_dir[640];
    must_format(target_dir, sizeof target_dir, "%s/install", tmp_root);

    /* A path that does not fit is refused, never cut to the name of another folder. */
    char deep[1100];
    int deep_n = snprintf(deep, sizeof deep, "%s/", tmp_root);
    memset(deep + deep_n, 'd', sizeof deep - (size_t)deep_n - 1);
    deep[sizeof deep - 1] = '\0';
    check(!shimmy_desktop_mkdir_p(deep, err, sizeof err), "an overlong folder is refused");
    check(!shimmy_write_version_file(deep, "1.0", err, sizeof err), "an overlong install folder is refused");
    char small[4];
    check(!shimmy_read_version_file(target_dir, small, sizeof small), "no version file yet");
    check(shimmy_write_version_file(target_dir, "10.20.30", err, sizeof err), "write a longer version");
    check(!shimmy_read_version_file(target_dir, small, sizeof small), "a version that does not fit is refused");

    char stem[64];
    check(shimmy_desktop_shortcut_stem("Quest: Part 2?", stem, sizeof stem) && strcmp(stem, "Quest- Part 2-") == 0,
          "a shortcut name drops characters Windows refuses");
    check(!shimmy_desktop_shortcut_stem("", stem, sizeof stem), "an empty title names no shortcut");

    /* 4. Argument-free shortcut validation and .desktop generation */
    check(shimmy_desktop_validate_clean_exec("/games/sample/sample_game", err, sizeof err),
          "clean binary path accepted");
    check(!shimmy_desktop_validate_clean_exec("/games/sample/sample_game --user-dir /tmp", err, sizeof err),
          "flag argument rejected");
    check(!shimmy_desktop_validate_clean_exec("/games/sample/sample_game -fullscreen", err, sizeof err),
          "short flag rejected");
    check(!shimmy_desktop_validate_clean_exec("/games/sample/sample_game %u", err, sizeof err),
          "desktop field code rejected");

    char desktop_path[640];
    must_format(desktop_path, sizeof desktop_path, "%s/sample.desktop", tmp_root);
    check(shimmy_desktop_write_linux_desktop_entry(desktop_path, &single_desc,
                                                   "/games/sample/sample_game",
                                                   "/games/sample",
                                                   "sample", err, sizeof err),
          "write clean .desktop file");
    char desktop_text[1024];
    check(shimmy_fs_read_text(desktop_path, desktop_text, sizeof desktop_text) > 0, "read .desktop file");
    check(memfs_is_executable(desktop_path), "a .desktop file is executable, so a desktop trusts it");
    check(strstr(desktop_text, "Exec=/games/sample/sample_game\n") != NULL,
          "Exec has exact binary path with zero arguments");
    check(strstr(desktop_text, "--") == NULL, "zero flags in .desktop file");

    /* Reject writing .desktop with flags */
    check(!shimmy_desktop_write_linux_desktop_entry(desktop_path, &single_desc,
                                                    "/games/sample/sample_game --user-dir /players/u",
                                                    "/games/sample",
                                                    "sample", err, sizeof err),
          "refuse .desktop with flags");

    /* Hicolor icon PNG write */
    uint8_t tiny_rgba[4 * 4 * 4];
    memset(tiny_rgba, 0xCC, sizeof tiny_rgba);
    char png_path[640];
    must_format(png_path, sizeof png_path, "%s/tiny.png", tmp_root);
    check(shimmy_write_rgba_png(png_path, tiny_rgba, 4, 4, err, sizeof err), "write pure-C11 PNG");

    uint8_t png_bytes[512];
    size_t png_sz = read_bin_file(png_path, png_bytes, sizeof png_bytes);
    check(png_sz > 32 && png_bytes[0] == 137 && png_bytes[1] == 'P' && png_bytes[2] == 'N' && png_bytes[3] == 'G',
          "PNG header valid");

    char hicolor_out[768];
    check(shimmy_desktop_write_hicolor_icon(tmp_root, "sample", png_bytes, png_sz, 256,
                                            hicolor_out, sizeof hicolor_out, err, sizeof err),
          "write hicolor icon");
    check(strstr(hicolor_out, "icons/hicolor/256x256/apps/sample.png") != NULL, "hicolor path layout");

    test_windows_shortcut_icon(tmp_root, png_bytes, png_sz);

    /* Default user data path resolution */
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

    memfs_stop();
    puts("shimmy_desktop tests passed.");
    return 0;
}
