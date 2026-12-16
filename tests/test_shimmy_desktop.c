/* SPDX-License-Identifier: MIT */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "shimmy/shimmy.h"
#include "shimmy/desktop.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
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
    shimmy_desktop_uninstall(tmp_root, NULL, 0, true, NULL, 0);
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

    /* 3. Safe in-place upgrade and uninstall preserving preserved_user_paths */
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

    /* Uninstall with remove_user_data=false keeps saves and settings.ini while removing game.pak */
    check(shimmy_desktop_uninstall(target_dir, preserved, 4, false, err, sizeof err), "safe uninstall");
    snprintf(pbuf, sizeof pbuf, "%s/game.pak", target_dir);
    check(!read_text_file(pbuf, content, sizeof content), "game.pak removed by uninstall");
    snprintf(pbuf, sizeof pbuf, "%s/saves/player1.sav", target_dir);
    check(read_text_file(pbuf, content, sizeof content) && strcmp(content, "ORIGINAL_SAVE_DATA") == 0,
          "save file preserved by uninstall");
    snprintf(pbuf, sizeof pbuf, "%s/settings.ini", target_dir);
    check(read_text_file(pbuf, content, sizeof content) && strcmp(content, "volume=80\n") == 0,
          "settings.ini preserved by uninstall");

    /* Uninstall with remove_user_data=true cleans everything */
    check(shimmy_desktop_uninstall(target_dir, preserved, 4, true, err, sizeof err), "full uninstall");
    snprintf(pbuf, sizeof pbuf, "%s/saves/player1.sav", target_dir);
    check(!read_text_file(pbuf, content, sizeof content), "full uninstall removed save");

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

    shimmy_desktop_uninstall(tmp_root, NULL, 0, true, NULL, 0);
    puts("shimmy_desktop tests passed.");
    return 0;
}
