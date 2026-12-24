/* SPDX-License-Identifier: MIT */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "shimmy/shimmy.h"
#include "shimmy/desktop.h"
#include "memfs.h"
#include "shimmy_fs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

typedef struct {
    const char *input;
    const char *expect_path;
} ExecCase;

/* Raw install paths a consumer resolves on disk. Each is valid as is. */
static const char *const k_valid_raw[] = {
    "/games/sample/sample_game",
    "sample_game",
    "/players/u/My Games/Sample Game/sample_game",
    "/players/u/Games/Tom & Jerry/game",
    "/players/u/Games/Tom&Jerry/game",
    "/players/u/Ann's Games/game",
    "/players/u/Tom & Jerry's Big Adventure/bin/game",
    "/players/u/Games (x86)/PROGRA~1/game#2",
    "/players/u/what?/star*/game",
    "/players/u/back\\slash/game",
    "C:\\Program Files (x86)\\Sample Game\\sample.exe",
    "C:\\Users\\Ann's PC\\AppData\\Local\\Tom & Jerry\\game.exe",
    "/games/100%/game",
    "/games/50%-off/game",
    "/games/a-b/game-x",
    ("/players/u/Gr\xC3\xBC\xC3\x9F" "e/\xE3\x82\xB2\xE3\x83\xBC\xE3\x83\xA0/game"),
    "/players/u/\xF0\x9F\x8E\xAE Games/caf\xC3\xA9 game",
};

/* Desktop Entry Exec values with one quoted argument, as written after "Exec=". */
static const ExecCase k_valid_quoted[] = {
    {"\"/players/u/My Games/game\"", "/players/u/My Games/game"},
    {"\"/players/u/Tom & Jerry's/game\"", "/players/u/Tom & Jerry's/game"},
    {"\"/games/semi;colon|pipe<lt>gt/game\"", "/games/semi;colon|pipe<lt>gt/game"},
    /* Unambiguous file form of an escaped double quote: \\" */
    {"\"/players/u/The \\\\\"Best\\\\\" Game/game\"", "/players/u/The \"Best\" Game/game"},
    /* Quoting rule form straight from the spec text: \" */
    {"\"/players/u/The \\\"Best\\\" Game/game\"", "/players/u/The \"Best\" Game/game"},
    /* A literal backslash is four backslashes in the file. */
    {"\"/games/back\\\\\\\\slash/game\"", "/games/back\\slash/game"},
    {"\"C:\\\\\\\\Games\\\\\\\\Tom & Jerry\\\\\\\\game.exe\"", "C:\\Games\\Tom & Jerry\\game.exe"},
    {"\"/games/\\\\$HOME/game\"", "/games/$HOME/game"},
    {"\"/games/\\\\`tick\\\\`/game\"", "/games/`tick`/game"},
    {"\"/games/100%%/game\"", "/games/100%/game"},
    {"\"/games/100%%free/game\"", "/games/100%free/game"},
    {"\"/games/My\\sGames/game\"", "/games/My Games/game"},
    {"\"/players/u/\xE3\x82\xB2\xE3\x83\xBC\xE3\x83\xA0 & Ann's/game\"",
     "/players/u/\xE3\x82\xB2\xE3\x83\xBC\xE3\x83\xA0 & Ann's/game"},
    {"\"/games/sample/sample_game\"", "/games/sample/sample_game"},
};

static const char *const k_rejected[] = {
    /* Empty */
    "",
    "\"\"",
    /* Extra arguments and flags, raw */
    "/games/sample/sample_game --install",
    "/games/sample/sample_game --user-dir /tmp",
    "/games/sample/sample_game -fullscreen",
    "/games/sample/sample_game ",
    " /games/sample/sample_game",
    /* Extra arguments and flags after a quoted executable */
    "\"/games/sample/sample_game\" --install",
    "\"/games/sample/sample_game\" -x",
    "\"/games/sample/sample_game\" \"--install\"",
    "\"/games/sample/sample_game\"\"--install\"",
    "\"/games/sample/sample_game\" ",
    "\"/games/sample/sample_game\" %u",
    "\"/games/sample/sample_game\" extra",
    "\"/games/sample/sample_game --install\"",
    "\" /games/sample/sample_game\"",
    "\"/games/sample/sample_game\\s\"",
    /* Field codes */
    "/games/sample/sample_game %u",
    "/games/sample/sample_game %F",
    "/games/sample/sample_game%f",
    "/games/%k/game",
    "\"/games/sample/sample_game%u\"",
    "\"/games/%f/game\"",
    "\"/games/100%/game\"",
    "\"/games/sample/sample_game%\"",
    /* Unescaped quotes */
    "/games/My \"Best\" Game/game",
    "/games/sample/sample_game\"",
    "\"/games/sample/sample_game",
    "\"/games/a\"b\"",
    "\"/games/a\" \"b\"",
    "\"/games/sample/sample_game\\\"",
    "\"/games/sample/sample_game\\\\\"",
    /* Unescaped shell reserved characters */
    "/games/game;id",
    "/games/game|id",
    "/games/$(id)/game",
    "/games/`id`/game",
    "/games/game>out",
    "/games/game<in",
    "\"/games/$(id)/game\"",
    "\"/games/`id`/game\"",
    /* Invalid escapes inside the quotes */
    "\"/games/a\\qb/game\"",
    "\"/games/a\\\\qb/game\"",
    /* Control characters, raw and through string escapes */
    "/games/ga\nme",
    "/games/ga\rme",
    "/games/ga\tme",
    "/games/ga\x01me",
    "/games/ga\x1bme",
    "/games/ga\x7fme",
    "\"/games/ga\nme\"",
    "\"/games/ga\\nme\"",
    "\"/games/ga\\tme\"",
    "\"/games/ga\\rme\"",
    "\"/games/game\"\n--install",
    /* Equal sign is not allowed in a Desktop Entry executable path */
    "/games/key=value/game",
    "\"/games/key=value/game\"",
    /* Invalid UTF-8 */
    "/games/\xC3\x28/game",
    "/games/\xC0\xAF/game",
    "/games/\xED\xA0\x80/game",
    "/games/\xF5\x80\x80\x80/game",
    "/games/\xE3\x82/game",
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

    check(!shimmy_desktop_exec_to_path("/games/sample/sample_game", path, 8, err, sizeof err),
          "decode refuses a short buffer", "cap 8");
    check(!shimmy_desktop_exec_to_path("\"/games/sample/sample_game\"", path, 8, err, sizeof err),
          "quoted decode refuses a short buffer", "cap 8");
}

typedef struct {
    const char *input;
    const char *expect_exec;
} FormatCase;

static const FormatCase k_format[] = {
    {"/games/sample/sample_game", "/games/sample/sample_game"},
    {"/games/a-b_c.d/game+1", "/games/a-b_c.d/game+1"},
    {"/players/u/My Games/game", "\"/players/u/My Games/game\""},
    {"/players/u/Tom & Jerry's/game", "\"/players/u/Tom & Jerry's/game\""},
    {"/players/u/Games (x86)/game", "\"/players/u/Games (x86)/game\""},
    {"/players/u/back\\slash/game", "\"/players/u/back\\\\\\\\slash/game\""},
    {"/games/100%/game", "\"/games/100%%/game\""},
    {"\"/players/u/The \\\"Best\\\" Game/game\"", "\"/players/u/The \\\\\"Best\\\\\" Game/game\""},
    {"\"/games/\\\\$HOME/\\\\`x\\\\`/game\"", "\"/games/\\\\$HOME/\\\\`x\\\\`/game\""},
    {"\"/games/sample/sample_game\"", "/games/sample/sample_game"},
    {"/players/u/\xE3\x82\xB2\xE3\x83\xBC\xE3\x83\xA0/game", "/players/u/\xE3\x82\xB2\xE3\x83\xBC\xE3\x83\xA0/game"},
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
    check(!shimmy_desktop_format_exec("/players/u/My Games/game", exec, 10, err, sizeof err) && exec[0] == '\0',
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
                                                   "/players/u/Tom & Jerry's Games/back\\slash 100%/game",
                                                   "/players/u/Tom & Jerry's Games/back\\slash 100%",
                                                   "sample", err, sizeof err),
          "write .desktop for a raw path with reserved characters", err);
    check(shimmy_fs_read_text(desktop_path, text, sizeof text) > 0, "read .desktop", desktop_path);
    check(strstr(text, "\nExec=\"/players/u/Tom & Jerry's Games/back\\\\\\\\slash 100%%/game\"\n") != NULL,
          "Exec is one quoted argument with spec escapes", text);
    check(strstr(text, "\nPath=/players/u/Tom & Jerry's Games/back\\\\slash 100%\n") != NULL,
          "Path gets string escapes", text);
    check(strstr(text, "\nName=Sample\\nExec=/bin/false\n") != NULL, "Name newline is escaped", text);
    check(strstr(text, "\nExec=/bin/false") == NULL, "Name cannot inject an Exec key", text);

    check(shimmy_desktop_write_linux_desktop_entry(desktop_path, &desc,
                                                   "\"/players/u/The \\\\\"Best\\\\\" Game/game\"",
                                                   NULL, NULL, err, sizeof err),
          "write .desktop for a quoted Exec value", err);
    check(shimmy_fs_read_text(desktop_path, text, sizeof text) > 0, "read .desktop", desktop_path);
    check(strstr(text, "\nExec=\"/players/u/The \\\\\"Best\\\\\" Game/game\"\n") != NULL,
          "quoted Exec value written in the unambiguous form", text);
    check(strstr(text, "\nIcon=sample\n") != NULL, "Icon falls back to the game id", text);

    check(!shimmy_desktop_write_linux_desktop_entry(desktop_path, &desc,
                                                    "\"/players/u/Tom & Jerry's/game\" --install",
                                                    NULL, NULL, err, sizeof err),
          "refuse .desktop with an argument after the quoted executable", err);
    check(!shimmy_desktop_write_linux_desktop_entry(desktop_path, &desc,
                                                    "/players/u/game %u", NULL, NULL, err, sizeof err),
          "refuse .desktop with a field code", err);
}

int main(void)
{
    memfs_start();
    test_validate_and_decode();
    test_format();
    test_desktop_entry(MEMFS_ROOT);
    memfs_stop();
    if (g_failures) {
        fprintf(stderr, "shimmy_exec_quote: %d of %d checks failed.\n", g_failures, g_checks);
        return 1;
    }
    printf("shimmy_exec_quote tests passed (%d checks).\n", g_checks);
    return 0;
}
