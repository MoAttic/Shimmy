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
#include <windows.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#endif

static int g_failures;
static int g_checks;

static void check(bool cond, const char *what, const char *subject)
{
    ++g_checks;
    if (!cond) {
        ++g_failures;
        fprintf(stderr, "FAIL: %s [%s]\n", what, subject ? subject : "(null)");
    }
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

typedef struct {
    const char *input;
    const char *expect_path;
} ExecCase;

/* Raw install paths a consumer resolves on disk. Each is valid as is. */
static const char *const k_valid_raw[] = {
    "/opt/games/sample/sample_game",
    "sample_game",
    "/home/u/My Games/Sample Game/sample_game",
    "/home/u/Games/Tom & Jerry/game",
    "/home/u/Games/Tom&Jerry/game",
    "/home/u/Ann's Games/game",
    "/home/u/Tom & Jerry's Big Adventure/bin/game",
    "/home/u/Games (x86)/PROGRA~1/game#2",
    "/home/u/what?/star*/game",
    "/home/u/back\\slash/game",
    "C:\\Program Files (x86)\\Sample Game\\sample.exe",
    "C:\\Users\\Ann's PC\\AppData\\Local\\Tom & Jerry\\game.exe",
    "/opt/100%/game",
    "/opt/50%-off/game",
    "/opt/a-b/game-x",
    "/home/u/Gr\xC3\xBC\xC3\x9F" "e/\xE3\x82\xB2\xE3\x83\xBC\xE3\x83\xA0/game",
    "/home/u/\xF0\x9F\x8E\xAE Games/caf\xC3\xA9 game",
};

/* Desktop Entry Exec values with one quoted argument, as written after "Exec=". */
static const ExecCase k_valid_quoted[] = {
    {"\"/home/u/My Games/game\"", "/home/u/My Games/game"},
    {"\"/home/u/Tom & Jerry's/game\"", "/home/u/Tom & Jerry's/game"},
    {"\"/opt/semi;colon|pipe<lt>gt/game\"", "/opt/semi;colon|pipe<lt>gt/game"},
    /* Unambiguous file form of an escaped double quote: \\" */
    {"\"/home/u/The \\\\\"Best\\\\\" Game/game\"", "/home/u/The \"Best\" Game/game"},
    /* Quoting rule form straight from the spec text: \" */
    {"\"/home/u/The \\\"Best\\\" Game/game\"", "/home/u/The \"Best\" Game/game"},
    /* A literal backslash is four backslashes in the file. */
    {"\"/opt/back\\\\\\\\slash/game\"", "/opt/back\\slash/game"},
    {"\"C:\\\\\\\\Games\\\\\\\\Tom & Jerry\\\\\\\\game.exe\"", "C:\\Games\\Tom & Jerry\\game.exe"},
    {"\"/opt/\\\\$HOME/game\"", "/opt/$HOME/game"},
    {"\"/opt/\\\\`tick\\\\`/game\"", "/opt/`tick`/game"},
    {"\"/opt/100%%/game\"", "/opt/100%/game"},
    {"\"/opt/100%%free/game\"", "/opt/100%free/game"},
    {"\"/opt/My\\sGames/game\"", "/opt/My Games/game"},
    {"\"/home/u/\xE3\x82\xB2\xE3\x83\xBC\xE3\x83\xA0 & Ann's/game\"",
     "/home/u/\xE3\x82\xB2\xE3\x83\xBC\xE3\x83\xA0 & Ann's/game"},
    {"\"/opt/games/sample/sample_game\"", "/opt/games/sample/sample_game"},
};

static const char *const k_rejected[] = {
    /* Empty */
    "",
    "\"\"",
    /* Extra arguments and flags, raw */
    "/opt/games/sample/sample_game --install",
    "/opt/games/sample/sample_game --user-dir /tmp",
    "/opt/games/sample/sample_game -fullscreen",
    "/opt/games/sample/sample_game ",
    " /opt/games/sample/sample_game",
    /* Extra arguments and flags after a quoted executable */
    "\"/opt/games/sample/sample_game\" --install",
    "\"/opt/games/sample/sample_game\" -x",
    "\"/opt/games/sample/sample_game\" \"--install\"",
    "\"/opt/games/sample/sample_game\"\"--install\"",
    "\"/opt/games/sample/sample_game\" ",
    "\"/opt/games/sample/sample_game\" %u",
    "\"/opt/games/sample/sample_game\" extra",
    "\"/opt/games/sample/sample_game --install\"",
    "\" /opt/games/sample/sample_game\"",
    "\"/opt/games/sample/sample_game\\s\"",
    /* Field codes */
    "/opt/games/sample/sample_game %u",
    "/opt/games/sample/sample_game %F",
    "/opt/games/sample/sample_game%f",
    "/opt/%k/game",
    "\"/opt/games/sample/sample_game%u\"",
    "\"/opt/%f/game\"",
    "\"/opt/100%/game\"",
    "\"/opt/games/sample/sample_game%\"",
    /* Unescaped quotes */
    "/opt/My \"Best\" Game/game",
    "/opt/games/sample/sample_game\"",
    "\"/opt/games/sample/sample_game",
    "\"/opt/a\"b\"",
    "\"/opt/a\" \"b\"",
    "\"/opt/games/sample/sample_game\\\"",
    "\"/opt/games/sample/sample_game\\\\\"",
    /* Unescaped shell reserved characters */
    "/opt/game;id",
    "/opt/game|id",
    "/opt/$(id)/game",
    "/opt/`id`/game",
    "/opt/game>out",
    "/opt/game<in",
    "\"/opt/$(id)/game\"",
    "\"/opt/`id`/game\"",
    /* Invalid escapes inside the quotes */
    "\"/opt/a\\qb/game\"",
    "\"/opt/a\\\\qb/game\"",
    /* Control characters, raw and through string escapes */
    "/opt/ga\nme",
    "/opt/ga\rme",
    "/opt/ga\tme",
    "/opt/ga\x01me",
    "/opt/ga\x1bme",
    "/opt/ga\x7fme",
    "\"/opt/ga\nme\"",
    "\"/opt/ga\\nme\"",
    "\"/opt/ga\\tme\"",
    "\"/opt/ga\\rme\"",
    "\"/opt/game\"\n--install",
    /* Equal sign is not allowed in a Desktop Entry executable path */
    "/opt/key=value/game",
    "\"/opt/key=value/game\"",
    /* Invalid UTF-8 */
    "/opt/\xC3\x28/game",
    "/opt/\xC0\xAF/game",
    "/opt/\xED\xA0\x80/game",
    "/opt/\xF5\x80\x80\x80/game",
    "/opt/\xE3\x82/game",
};

static void test_validate_and_decode(void)
{
    char err[256] = {0};
    char path[1024];

    check(!shimmy_desktop_validate_clean_exec(NULL, err, sizeof err), "NULL rejected", "NULL");
    check(!shimmy_desktop_exec_to_path(NULL, path, sizeof path, err, sizeof err), "NULL decode rejected", "NULL");

    for (size_t i = 0; i < sizeof k_valid_raw / sizeof k_valid_raw[0]; ++i) {
        const char *in = k_valid_raw[i];
        err[0] = '\0';
        check(shimmy_desktop_validate_clean_exec(in, err, sizeof err), "raw path accepted", in);
        check(shimmy_desktop_exec_to_path(in, path, sizeof path, err, sizeof err) && strcmp(path, in) == 0,
              "raw path decodes to itself", in);
    }
    for (size_t i = 0; i < sizeof k_valid_quoted / sizeof k_valid_quoted[0]; ++i) {
        const ExecCase *c = &k_valid_quoted[i];
        err[0] = '\0';
        check(shimmy_desktop_validate_clean_exec(c->input, err, sizeof err), "quoted Exec accepted", c->input);
        check(shimmy_desktop_exec_to_path(c->input, path, sizeof path, err, sizeof err) &&
                  strcmp(path, c->expect_path) == 0,
              "quoted Exec decodes to the raw path", c->input);
    }
    for (size_t i = 0; i < sizeof k_rejected / sizeof k_rejected[0]; ++i) {
        const char *in = k_rejected[i];
        err[0] = '\0';
        check(!shimmy_desktop_validate_clean_exec(in, err, sizeof err), "rejected", in);
        check(err[0] != '\0', "rejection names a reason", in);
        snprintf(path, sizeof path, "stale");
        check(!shimmy_desktop_exec_to_path(in, path, sizeof path, err, sizeof err) && path[0] == '\0',
              "rejected decode leaves an empty path", in);
    }

    check(!shimmy_desktop_exec_to_path("/opt/games/sample/sample_game", path, 8, err, sizeof err),
          "decode refuses a short buffer", "cap 8");
    check(!shimmy_desktop_exec_to_path("\"/opt/games/sample/sample_game\"", path, 8, err, sizeof err),
          "quoted decode refuses a short buffer", "cap 8");
}

typedef struct {
    const char *input;
    const char *expect_exec;
} FormatCase;

static const FormatCase k_format[] = {
    {"/opt/games/sample/sample_game", "/opt/games/sample/sample_game"},
    {"/opt/a-b_c.d/game+1", "/opt/a-b_c.d/game+1"},
    {"/home/u/My Games/game", "\"/home/u/My Games/game\""},
    {"/home/u/Tom & Jerry's/game", "\"/home/u/Tom & Jerry's/game\""},
    {"/home/u/Games (x86)/game", "\"/home/u/Games (x86)/game\""},
    {"/home/u/back\\slash/game", "\"/home/u/back\\\\\\\\slash/game\""},
    {"/opt/100%/game", "\"/opt/100%%/game\""},
    {"\"/home/u/The \\\"Best\\\" Game/game\"", "\"/home/u/The \\\\\"Best\\\\\" Game/game\""},
    {"\"/opt/\\\\$HOME/\\\\`x\\\\`/game\"", "\"/opt/\\\\$HOME/\\\\`x\\\\`/game\""},
    {"\"/opt/games/sample/sample_game\"", "/opt/games/sample/sample_game"},
    {"/home/u/\xE3\x82\xB2\xE3\x83\xBC\xE3\x83\xA0/game", "/home/u/\xE3\x82\xB2\xE3\x83\xBC\xE3\x83\xA0/game"},
};

static void test_format(void)
{
    char err[256] = {0};
    char exec[2048];
    char again[2048];
    char path_a[1024];
    char path_b[1024];

    for (size_t i = 0; i < sizeof k_format / sizeof k_format[0]; ++i) {
        const FormatCase *c = &k_format[i];
        check(shimmy_desktop_format_exec(c->input, exec, sizeof exec, err, sizeof err) &&
                  strcmp(exec, c->expect_exec) == 0,
              "format writes the expected Exec value", c->input);
    }

    /* Every accepted input formats to an Exec value that validates and decodes to the same path,
     * and formatting is stable when fed its own output. */
    for (size_t i = 0; i < sizeof k_valid_raw / sizeof k_valid_raw[0]; ++i) {
        const char *in = k_valid_raw[i];
        check(shimmy_desktop_format_exec(in, exec, sizeof exec, err, sizeof err), "format raw path", in);
        check(shimmy_desktop_exec_to_path(exec, path_a, sizeof path_a, err, sizeof err) && strcmp(path_a, in) == 0,
              "formatted raw path round trips", in);
        check(shimmy_desktop_format_exec(exec, again, sizeof again, err, sizeof err) && strcmp(again, exec) == 0,
              "format is stable on its own output", in);
    }
    for (size_t i = 0; i < sizeof k_valid_quoted / sizeof k_valid_quoted[0]; ++i) {
        const char *in = k_valid_quoted[i].input;
        check(shimmy_desktop_format_exec(in, exec, sizeof exec, err, sizeof err), "format quoted Exec", in);
        check(shimmy_desktop_exec_to_path(in, path_a, sizeof path_a, err, sizeof err) &&
                  shimmy_desktop_exec_to_path(exec, path_b, sizeof path_b, err, sizeof err) &&
                  strcmp(path_a, path_b) == 0,
              "formatted quoted Exec round trips", in);
    }
    for (size_t i = 0; i < sizeof k_rejected / sizeof k_rejected[0]; ++i) {
        const char *in = k_rejected[i];
        snprintf(exec, sizeof exec, "stale");
        check(!shimmy_desktop_format_exec(in, exec, sizeof exec, err, sizeof err) && exec[0] == '\0',
              "format refuses a rejected input", in);
    }
    check(!shimmy_desktop_format_exec("/home/u/My Games/game", exec, 10, err, sizeof err) && exec[0] == '\0',
          "format refuses a short buffer", "cap 10");
}

static void test_desktop_entry(const char *tmp_root)
{
    char err[256] = {0};
    char desktop_path[1024];
    char text[4096];
    ShimmyGameDescriptor desc = {
        .id = "sample",
        .title = "Sample\nExec=/bin/false",
        .version = "1.0.0",
    };
    snprintf(desktop_path, sizeof desktop_path, "%s/quoted.desktop", tmp_root);

    check(shimmy_desktop_write_linux_desktop_entry(desktop_path, &desc,
                                                   "/home/u/Tom & Jerry's Games/back\\slash 100%/game",
                                                   "/home/u/Tom & Jerry's Games/back\\slash 100%",
                                                   "sample", err, sizeof err),
          "write .desktop for a raw path with reserved characters", err);
    check(read_text_file(desktop_path, text, sizeof text), "read .desktop", desktop_path);
    check(strstr(text, "\nExec=\"/home/u/Tom & Jerry's Games/back\\\\\\\\slash 100%%/game\"\n") != NULL,
          "Exec is one quoted argument with spec escapes", text);
    check(strstr(text, "\nPath=/home/u/Tom & Jerry's Games/back\\\\slash 100%\n") != NULL,
          "Path gets string escapes", text);
    check(strstr(text, "\nName=Sample\\nExec=/bin/false\n") != NULL, "Name newline is escaped", text);
    check(strstr(text, "\nExec=/bin/false") == NULL, "Name cannot inject an Exec key", text);

    check(shimmy_desktop_write_linux_desktop_entry(desktop_path, &desc,
                                                   "\"/home/u/The \\\\\"Best\\\\\" Game/game\"",
                                                   NULL, NULL, err, sizeof err),
          "write .desktop for a quoted Exec value", err);
    check(read_text_file(desktop_path, text, sizeof text), "read .desktop", desktop_path);
    check(strstr(text, "\nExec=\"/home/u/The \\\\\"Best\\\\\" Game/game\"\n") != NULL,
          "quoted Exec value written in the unambiguous form", text);
    check(strstr(text, "\nIcon=sample\n") != NULL, "Icon falls back to the game id", text);

    check(!shimmy_desktop_write_linux_desktop_entry(desktop_path, &desc,
                                                    "\"/home/u/Tom & Jerry's/game\" --install",
                                                    NULL, NULL, err, sizeof err),
          "refuse .desktop with an argument after the quoted executable", err);
    check(!shimmy_desktop_write_linux_desktop_entry(desktop_path, &desc,
                                                    "/home/u/game %u", NULL, NULL, err, sizeof err),
          "refuse .desktop with a field code", err);
}

#if !defined(_WIN32)
/* Launches a real script from a folder holding spaces, an ampersand, an apostrophe and a double
 * quote, named through a quoted Exec value, and proves it ran with zero arguments. */
static void test_launch_quoted(const char *tmp_root)
{
    char err[256] = {0};
    char dir[1024];
    char script[1200];
    char marker[1200];
    char exec[2400];
    char text[256];

    snprintf(dir, sizeof dir, "%s/Tom & Jerry's \"Best\" Game", tmp_root);
    check(shimmy_desktop_mkdir_p(dir, err, sizeof err), "create quoted launch dir", dir);
    snprintf(script, sizeof script, "%s/run game", dir);
    snprintf(marker, sizeof marker, "%s/marker.txt", dir);
    FILE *f = fopen(script, "wb");
    check(f != NULL, "write launch script", script);
    if (!f)
        return;
    fputs("#!/bin/sh\necho \"argc=$#\" > marker.txt\n", f);
    fclose(f);
    chmod(script, 0755);

    /* Build the quoted Exec value from the raw path through a validated quoted input. */
    snprintf(exec, sizeof exec, "\"%s/Tom & Jerry's \\\\\"Best\\\\\" Game/run game\"", tmp_root);
    char decoded[1200];
    check(shimmy_desktop_exec_to_path(exec, decoded, sizeof decoded, err, sizeof err) &&
              strcmp(decoded, script) == 0,
          "quoted launch Exec decodes to the script path", exec);

    check(!shimmy_desktop_launch_binary("/bin/true --install", dir, err, sizeof err),
          "launch refuses an argument", err);
    check(shimmy_desktop_launch_binary(exec, dir, err, sizeof err), "launch quoted Exec", err);
    check(waitpid(-1, NULL, WNOHANG) < 0, "the launch leaves no child to reap", script);
    text[0] = '\0';
    for (int i = 0; i < 500 && strcmp(text, "argc=0\n") != 0; ++i) {
        struct timespec pause = {0, 10 * 1000 * 1000};
        nanosleep(&pause, NULL);
        if (!read_text_file(marker, text, sizeof text))
            text[0] = '\0';
    }
    check(strcmp(text, "argc=0\n") == 0, "launched script ran with zero arguments", text);

    char missing[1200];
    snprintf(missing, sizeof missing, "%s/no such game", dir);
    err[0] = '\0';
    check(!shimmy_desktop_launch_binary(missing, dir, err, sizeof err) && err[0], "a missing game is reported", err);
    char plain[1200];
    snprintf(plain, sizeof plain, "%s/plain", dir);
    f = fopen(plain, "wb");
    if (f)
        fclose(f);
    check(!shimmy_desktop_launch_binary(plain, dir, err, sizeof err), "a file that cannot run is reported", err);
    check(!shimmy_desktop_launch_binary(exec, missing, err, sizeof err), "a missing working folder is reported", err);
}
#endif

int main(void)
{
    char tmp_root[512];
#if defined(_WIN32)
    char base[256];
    GetTempPathA(sizeof base, base);
    snprintf(tmp_root, sizeof tmp_root, "%sshimmy_exec_quote_test_%lu", base, (unsigned long)GetCurrentProcessId());
#else
    snprintf(tmp_root, sizeof tmp_root, "/tmp/shimmy_exec_quote_test_%lu", (unsigned long)getpid());
#endif
    char err[256] = {0};
    shimmy_fs_remove_tree(tmp_root, NULL, 0);
    check(shimmy_desktop_mkdir_p(tmp_root, err, sizeof err), "create test tmp root", tmp_root);

    test_validate_and_decode();
    test_format();
    test_desktop_entry(tmp_root);
#if !defined(_WIN32)
    test_launch_quoted(tmp_root);
#endif

    shimmy_fs_remove_tree(tmp_root, NULL, 0);
    if (g_failures) {
        fprintf(stderr, "shimmy_exec_quote: %d of %d checks failed.\n", g_failures, g_checks);
        return 1;
    }
    printf("shimmy_exec_quote tests passed (%d checks).\n", g_checks);
    return 0;
}
