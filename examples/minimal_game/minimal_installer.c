/* SPDX-License-Identifier: MIT */
#include "shimmy/shimmy.h"
#include "shimmy/desktop.h"
#include "shimmy/wizard.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const ShimmyEdition k_editions[] = {
    {"us", "North America (US)"},
    {"eu", "Europe (PAL)"}
};

static const char *const k_preserved_paths[] = {
    "saves",
    "memcards",
    "mods",
    "settings.ini"
};

static bool example_validate_media(const char *path,
                                   char *out_edition_key,
                                   size_t out_edition_key_cap,
                                   char *out_edition_label,
                                   size_t out_edition_label_cap,
                                   char *err,
                                   size_t err_cap,
                                   void *userdata)
{
    (void)userdata;
    FILE *f = fopen(path, "rb");
    if (!f) {
        snprintf(err, err_cap, "Cannot open selected media file.");
        return false;
    }
    char hdr[16] = {0};
    size_t n = fread(hdr, 1, sizeof hdr - 1, f);
    fclose(f);
    if (n < 4) {
        snprintf(err, err_cap, "Media file is too small.");
        return false;
    }
    if (strstr(path, "eu") != NULL || strstr(path, "EU") != NULL) {
        snprintf(out_edition_key, out_edition_key_cap, "eu");
        snprintf(out_edition_label, out_edition_label_cap, "Europe (PAL)");
    } else {
        snprintf(out_edition_key, out_edition_key_cap, "us");
        snprintf(out_edition_label, out_edition_label_cap, "North America (US)");
    }
    return true;
}

static bool example_extract_media(const char *source_path,
                                  const char *stage_dir,
                                  const char *expected_edition,
                                  ShimmyProgressFn progress_cb,
                                  void *progress_userdata,
                                  char *err,
                                  size_t err_cap,
                                  void *userdata)
{
    (void)source_path;
    (void)userdata;
    if (progress_cb)
        progress_cb(30, "Reading media archive...", progress_userdata);

    char out_file[1024];
    int n = snprintf(out_file, sizeof out_file, "%s/game.pak", stage_dir);
    if (n <= 0 || (size_t)n >= sizeof out_file) {
        snprintf(err, err_cap, "Output path too long.");
        return false;
    }
    FILE *f = fopen(out_file, "wb");
    if (!f) {
        snprintf(err, err_cap, "Failed to write extracted game.pak.");
        return false;
    }
    fprintf(f, "PAK:%s\n", expected_edition ? expected_edition : "default");
    fclose(f);

    if (progress_cb)
        progress_cb(100, "Assets extracted.", progress_userdata);
    return true;
}

static bool example_extract_icon(const char *source_path,
                                 uint8_t **out_rgba,
                                 int *out_w,
                                 int *out_h,
                                 void *userdata)
{
    (void)source_path;
    (void)userdata;
    const int size = 32;
    uint8_t *buf = (uint8_t *)malloc((size_t)size * (size_t)size * 4u);
    if (!buf)
        return false;
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            uint8_t *p = buf + ((size_t)y * (size_t)size + (size_t)x) * 4u;
            p[0] = (uint8_t)(40 + x * 6);
            p[1] = (uint8_t)(120 + y * 3);
            p[2] = 220;
            p[3] = 255;
        }
    }
    *out_rgba = buf;
    *out_w = size;
    *out_h = size;
    return true;
}

static bool example_install_binary(const ShimmyGameDescriptor *desc,
                                   const char *install_dir,
                                   const char *edition_key,
                                   char *err,
                                   size_t err_cap,
                                   void *userdata)
{
    (void)edition_key;
    (void)userdata;
    const char *bundled = getenv("SHIMMY_GAME_BIN");
    char dst[1024];
    if (!shimmy_desktop_clean_binary_path(desc, install_dir, dst, sizeof dst)) {
        snprintf(err, err_cap, "Invalid target binary path.");
        return false;
    }
    if (!bundled || !bundled[0])
        return true;

    FILE *in = fopen(bundled, "rb");
    if (!in) {
        snprintf(err, err_cap, "Bundled game binary missing.");
        return false;
    }
    FILE *out = fopen(dst, "wb");
    if (!out) {
        fclose(in);
        snprintf(err, err_cap, "Cannot write target game binary.");
        return false;
    }
    uint8_t buf[16384];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, in)) > 0)
        fwrite(buf, 1, n, out);
    fclose(in);
    fclose(out);
    return true;
}

int main(int argc, char **argv)
{
    static const ShimmyGameDescriptor game = {
        .id = "minimal-game",
        .title = "Minimal Game",
        .version = "1.0.0",
        .executable_name = "minimal_game",
        .accent_rgb = 0x2563EBu,
        .media_label = "Game ROM or disc image",
        .media_filter = "*.rom;*.iso;*.bin;*.chd",
        .editions = k_editions,
        .edition_count = sizeof k_editions / sizeof k_editions[0],
        .preserved_user_paths = k_preserved_paths,
        .preserved_user_path_count = sizeof k_preserved_paths / sizeof k_preserved_paths[0],
        .validate_media = example_validate_media,
        .extract_media = example_extract_media,
        .extract_icon = example_extract_icon,
        .install_binary = example_install_binary
    };

    if (argc >= 2 && strcmp(argv[1], "--version") == 0) {
        printf("%s installer %s\n", game.title, game.version);
        return 0;
    }

    return shimmy_run_gui(&game);
}
