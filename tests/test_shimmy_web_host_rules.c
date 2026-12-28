/* SPDX-License-Identifier: MIT */
/* The rules of the page host that need no page. integration/test_web_host.c runs the rest in a browser. */
#include "host_rules.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { TEXT_BYTES = 1024 };

static void check(bool cond, const char *msg)
{
    if (!cond) {
        (void)fprintf(stderr, "FAIL: %s\n", msg);
        exit(1);
    }
}

static size_t count_lines(const char *text)
{
    size_t lines = text[0] != '\0';
    for (; *text; ++text) {
        lines += *text == '\n';
    }
    return lines;
}

static void test_isolation(void)
{
    char out[TEXT_BYTES];
    check(!host_isolation_problems(&(HostPage){.isolated = true}, out, sizeof out) && out[0] == '\0',
          "an isolated page has no problem");

    HostPage page = {.secure = true};
    check(host_isolation_problems(&page, out, sizeof out) && count_lines(out) == 2, "two missing headers are two lines");
    check(strstr(out, "Cross-Origin-Opener-Policy is missing") != NULL, "the missing opener policy is named");
    check(strstr(out, "Cross-Origin-Embedder-Policy is missing") != NULL, "the missing embedder policy is named");

    page.opener_policy = "same-origin-allow-popups";
    page.embedder_policy = "credentialless";
    host_isolation_problems(&page, out, sizeof out);
    check(strcmp(out, "Cross-Origin-Opener-Policy is same-origin-allow-popups. The server must send same-origin.") == 0,
          "a wrong value is quoted");

    page.opener_policy = " same-origin ; report-to=\"x\"";
    page.embedder_policy = "require-corp";
    host_isolation_problems(&page, out, sizeof out);
    check(strstr(out, "did not isolate") != NULL, "a header with a parameter counts");

    page.framed = true;
    host_isolation_problems(&page, out, sizeof out);
    check(strstr(out, "allow=\"cross-origin-isolated\"") != NULL, "an outer page is named");

    host_isolation_problems(&(HostPage){.secure = false}, out, sizeof out);
    check(strstr(out, "https") != NULL && count_lines(out) == 1, "an insecure address is the only cause named");

    char small[16];
    host_isolation_problems(&(HostPage){.secure = true}, small, sizeof small);
    check(strlen(small) == sizeof small - 1, "a small buffer cuts the text");
}

static void test_inbox_name(void)
{
    char out[TEXT_BYTES];
    check(host_inbox_name("../a:b\\c.SAV", ".sav,.zip", out, sizeof out) && strcmp(out, ".._a_b_c.SAV") == 0,
          "a name stays in the inbox");
    check(host_inbox_name("b.zip", ".sav, .zip", out, sizeof out), "a blank in the list is no part of a type");
    check(!host_inbox_name("notes.txt", ".sav,.zip", out, sizeof out) &&
              strcmp(out, "notes.txt is not a .sav or .zip file.") == 0,
          "another type is refused in words");
    check(!host_inbox_name("sav", ".sav", out, sizeof out), "a type alone is no match without its dot");
    char small[8];
    check(!host_inbox_name("long-name.sav", ".sav", small, sizeof small), "a name that does not fit is refused");
}

static void test_log(void)
{
    HostLog log = {0};
    char *text = host_log_text(&log);
    check(text && text[0] == '\0', "an empty log is an empty text");
    free(text);

    host_log_add(&log, "one");
    host_log_add(&log, "two");
    text = host_log_text(&log);
    check(text && strcmp(text, "one\ntwo") == 0, "the lines keep their order");
    free(text);

    char line[16];
    for (int i = 0; i < HOST_LOG_LINES; ++i) {
        check(snprintf(line, sizeof line, "line %d", i) > 0, "the line is written");
        host_log_add(&log, line);
    }
    text = host_log_text(&log);
    check(text && strncmp(text, "line 0\n", 7) == 0 && count_lines(text) == HOST_LOG_LINES, "old lines go first");
    free(text);
    host_log_clear(&log);
}

static uint32_t read_le(const uint8_t *at, size_t bytes)
{
    uint32_t value = 0;
    for (size_t i = bytes; i > 0; --i) {
        value = value << 8 | at[i - 1];
    }
    return value;
}

static void test_zip(void)
{
    HostZipEntry entry = {.name_bytes = 5, .crc = 0xcbf43926u, .size = 9, .offset = 40};
    entry.changed = (struct tm){.tm_year = 126, .tm_mon = 0, .tm_mday = 2, .tm_hour = 3, .tm_min = 4, .tm_sec = 6};

    uint8_t local[HOST_ZIP_LOCAL_BYTES];
    host_zip_local(&entry, local);
    check(read_le(local, 4) == 0x04034b50u && read_le(local + 4, 2) == 20, "the local record has its magic and version");
    check(read_le(local + 6, 2) == 0x0800 && read_le(local + 8, 2) == 0, "names are UTF-8 and bytes are stored");
    check(read_le(local + 10, 2) == (3u << 11 | 4u << 5 | 3u), "the time is packed");
    check(read_le(local + 12, 2) == (46u << 9 | 1u << 5 | 2u), "the date is packed");
    check(read_le(local + 14, 4) == entry.crc, "the checksum is written");
    check(read_le(local + 18, 4) == 9 && read_le(local + 22, 4) == 9, "both sizes are written");
    check(read_le(local + 26, 2) == 5 && read_le(local + 28, 2) == 0, "the name length is written");

    uint8_t central[HOST_ZIP_CENTRAL_BYTES];
    host_zip_central(&entry, central);
    check(read_le(central, 4) == 0x02014b50u && read_le(central + 4, 2) == 20, "the directory record has its magic");
    check(memcmp(central + 6, local + 4, HOST_ZIP_LOCAL_BYTES - 6) == 0, "both records share their fields");
    check(read_le(central + 42, 4) == 40, "the directory points at the local record");

    uint8_t end[HOST_ZIP_END_BYTES];
    host_zip_end(&(HostZipEnd){.files = 2, .directory_offset = 74, .directory_bytes = 98}, end);
    check(read_le(end, 4) == 0x06054b50u && read_le(end + 8, 2) == 2 && read_le(end + 10, 2) == 2, "the files are counted");
    check(read_le(end + 12, 4) == 98 && read_le(end + 16, 4) == 74, "the directory is placed");

    entry.changed.tm_year = 70;
    host_zip_local(&entry, local);
    check(read_le(local + 12, 2) >> 9 == 0, "a date before 1980 becomes the first year");

    check(host_zip_fits(0xfffe, 1024) && !host_zip_fits(0xffff, 1024), "the file count has a limit");
    check(!host_zip_fits(1, 4294967296.0), "the size has a limit");
}

int main(void)
{
    test_isolation();
    test_inbox_name();
    test_log();
    test_zip();
    printf("All page host rule tests passed.\n");
    return 0;
}
