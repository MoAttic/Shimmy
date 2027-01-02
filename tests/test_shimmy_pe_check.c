/* SPDX-License-Identifier: MIT */
/* The manifest and icon check and the release gate on PE images made in memory. */
#include "shimmy_pe_check.h"
#include "must_alloc.h"
#include "must_format.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The image: headers, then one section that holds the resource tables, their records and the texts. */
enum {
    PE_AT = 0x40,
    COFF_AT = PE_AT + 4,
    OPTIONAL_AT = COFF_AT + 20,
    OPTIONAL_BYTES = 240,
    SECTION_AT = OPTIONAL_AT + OPTIONAL_BYTES,
    RSRC_AT = 0x200,
    RSRC_ADDRESS = 0x3000,
    MANIFEST_TABLE = 0x40,
    ICON_TABLE = 0x60,
    MANIFEST_LANGUAGES = 0x80,
    ICON_LANGUAGES = 0xA0,
    MANIFEST_RECORD = 0xC0,
    ICON_RECORD = 0xD0,
    TEXT_AT = 0x100,
    IMAGE_BYTES = 0x800
};

static int g_checks;
static int g_failures;

static void check(bool cond, const char *what)
{
    g_checks++;
    if (!cond) {
        g_failures++;
        (void)fprintf(stderr, "FAIL: %s\n", what);
    }
}

static void put(uint8_t *image, size_t at, uint32_t value, size_t bytes)
{
    for (size_t i = 0; i < bytes; ++i) {
        image[at + i] = (uint8_t)(value >> (8u * i));
    }
}

/* One numbered entry of a table in the resource section. */
static void put_entry(uint8_t *image, size_t table, size_t index, uint32_t number, uint32_t place)
{
    size_t at = RSRC_AT + table;
    if (image[at + 14] <= index) {
        image[at + 14] = (uint8_t)(index + 1);
    }
    put(image, at + 16 + index * 8, number, 4);
    put(image, at + 20 + index * 8, place, 4);
}

/* The place of an entry that leads to another table. */
static uint32_t table(uint32_t place)
{
    return place | 0x80000000u;
}

static const char k_manifest[] =
    "<assembly><assemblyIdentity type=\"win32\" name=\"Shimmy.game\" version=\"1.2.3.0\"/>"
    "<requestedExecutionLevel level=\"asInvoker\" uiAccess=\"false\"/>"
    "<assemblyIdentity name=\"Microsoft.Windows.Common-Controls\" version=\"6.0.0.0\"/>"
    "<dpiAware>true/pm</dpiAware></assembly>";

/* Writes a whole image with a manifest and an icon group into IMAGE_BYTES cleared bytes. */
static void make_image(uint8_t *image, bool wide, const char *manifest)
{
    memset(image, 0, IMAGE_BYTES);
    image[0] = 'M';
    image[1] = 'Z';
    put(image, 0x3C, PE_AT, 4);
    image[PE_AT] = 'P';
    image[PE_AT + 1] = 'E';
    put(image, COFF_AT + 2, 1, 2);
    put(image, COFF_AT + 16, OPTIONAL_BYTES, 2);
    put(image, OPTIONAL_AT, wide ? 0x20B : 0x10B, 2);
    put(image, OPTIONAL_AT + (wide ? 112u : 96u) + 16, RSRC_ADDRESS, 4);
    put(image, SECTION_AT + 8, IMAGE_BYTES - RSRC_AT, 4);
    put(image, SECTION_AT + 12, RSRC_ADDRESS, 4);
    put(image, SECTION_AT + 16, IMAGE_BYTES - RSRC_AT, 4);
    put(image, SECTION_AT + 20, RSRC_AT, 4);

    put_entry(image, 0, 0, 14, table(ICON_TABLE));
    put_entry(image, 0, 1, 24, table(MANIFEST_TABLE));
    put_entry(image, MANIFEST_TABLE, 0, 1, table(MANIFEST_LANGUAGES));
    put_entry(image, ICON_TABLE, 0, 1, table(ICON_LANGUAGES));
    put_entry(image, MANIFEST_LANGUAGES, 0, 0x409, MANIFEST_RECORD);
    put_entry(image, ICON_LANGUAGES, 0, 0x409, ICON_RECORD);
    size_t len = strlen(manifest);
    put(image, RSRC_AT + MANIFEST_RECORD, RSRC_ADDRESS + TEXT_AT, 4);
    put(image, RSRC_AT + MANIFEST_RECORD + 4, (uint32_t)len, 4);
    put(image, RSRC_AT + ICON_RECORD, RSRC_ADDRESS + TEXT_AT, 4);
    put(image, RSRC_AT + ICON_RECORD + 4, 4, 4);
    for (size_t i = 0; i < len; ++i) {
        image[RSRC_AT + TEXT_AT + i] = (uint8_t)manifest[i];
    }
}

static const ShimmyPeWanted k_wanted = {"asInvoker", "1.2.3.0", true};

static void expect(const uint8_t *image, const ShimmyPeWanted *wanted, const char *wrong, const char *what)
{
    const char *said = shimmy_pe_check(image, IMAGE_BYTES, wanted);
    check(wrong ? said && strstr(said, wrong) : !said, what);
}

/* Checks the manifest with one piece of its text replaced by another. */
static void expect_text(const char *old, const char *other, const char *wrong)
{
    uint8_t image[IMAGE_BYTES];
    char text[512];
    const char *at = strstr(k_manifest, old);
    check(at != NULL, "the piece stands in the manifest");
    if (!at) {
        return;
    }
    must_format(text, sizeof text, "%.*s%s%s", (int)(at - k_manifest), k_manifest, other, at + strlen(old));
    make_image(image, true, text);
    expect(image, &k_wanted, wrong, wrong);
}

static void test_good(void)
{
    uint8_t image[IMAGE_BYTES];
    make_image(image, true, k_manifest);
    expect(image, &k_wanted, NULL, "a 64 bit program passes");
    make_image(image, false, k_manifest);
    expect(image, &k_wanted, NULL, "a 32 bit program passes");
    const ShimmyPeWanted admin = {"requireAdministrator", "1.2.3.0", false};
    expect(image, &admin, "execution level", "another level is refused");
    const ShimmyPeWanted shorter = {"asInvoker", "1.2.3", false};
    expect(image, &shorter, "another version", "the start of a version is refused");
}

static void test_manifest_text(void)
{
    expect_text("asInvoker", "requireAdministrator", "execution level");
    expect_text("</assembly>", "<requestedExecutionLevel level=\"asInvoker\"/>", "execution level");
    expect_text("1.2.3.0", "1.2.4.0", "another version");
    expect_text("Shimmy.game", "Other.game", "another version");
    expect_text("Common-Controls", "Controls", "common controls");
    expect_text("<dpiAware>true/pm</dpiAware>", "", "DPI");
}

static void test_resources(void)
{
    uint8_t image[IMAGE_BYTES];
    make_image(image, true, k_manifest);
    put_entry(image, MANIFEST_TABLE, 0, 2, table(MANIFEST_LANGUAGES));
    expect(image, &k_wanted, "exactly one manifest", "a manifest with another number is refused");
    make_image(image, true, k_manifest);
    put_entry(image, 0, 0, 24, table(MANIFEST_TABLE));
    expect(image, &k_wanted, "exactly one manifest", "a second manifest is refused");
    make_image(image, true, k_manifest);
    put_entry(image, 0, 1, 16, table(MANIFEST_TABLE));
    expect(image, &k_wanted, "exactly one manifest", "a program with no manifest is refused");
    make_image(image, true, k_manifest);
    put_entry(image, ICON_TABLE, 0, 7, table(ICON_LANGUAGES));
    expect(image, &k_wanted, "no icon", "an icon with another number is refused");
    const ShimmyPeWanted plain = {"asInvoker", "1.2.3.0", false};
    expect(image, &plain, NULL, "an icon that nobody asked for is not missed");
    make_image(image, true, k_manifest);
    put(image, OPTIONAL_AT + 112 + 16, 0, 4);
    expect(image, &k_wanted, "no resources", "a program with no resources is refused");
    put(image, OPTIONAL_AT + 112 + 16, 0x9000, 4);
    expect(image, &k_wanted, "outside the file", "resources outside every section are refused");
}

/* The sanitizers see a read past the end, since each cut image has memory of its own size. */
static void test_damage(void)
{
    uint8_t image[IMAGE_BYTES];
    make_image(image, true, k_manifest);
    size_t whole = RSRC_AT + TEXT_AT + strlen(k_manifest);
    for (size_t len = 0; len < whole; ++len) {
        uint8_t *cut = (uint8_t *)must_alloc(len ? len : 1);
        memcpy(cut, image, len);
        check(shimmy_pe_check(cut, len, &k_wanted) != NULL, "a program cut short is refused");
        free(cut);
    }
    /* No single wild byte may lead outside the image. */
    for (size_t at = 0; at < RSRC_AT + TEXT_AT; ++at) {
        uint8_t kept = image[at];
        image[at] = 0xFF;
        (void)shimmy_pe_check(image, sizeof image, &k_wanted);
        image[at] = kept;
    }
    expect(image, &k_wanted, NULL, "the image is whole again");
    image[PE_AT] = 'N';
    expect(image, &k_wanted, "no PE header", "a DOS program is refused");
    image[0] = 'E';
    expect(image, &k_wanted, "no Windows program", "an ELF program is refused");
}

/* A release image: no symbols, one section that ends the file, and the manifest and icon. */
static void make_release(uint8_t *image)
{
    make_image(image, true, k_manifest);
    put(image, OPTIONAL_AT + 60, RSRC_AT, 4);
}

static void expect_release(const uint8_t *image, size_t len, bool wants_signature, const char *wrong,
                           const char *what)
{
    ShimmyPeShape shape;
    const char *said = shimmy_pe_release(image, len, wants_signature, &shape);
    check(wrong ? said && strstr(said, wrong) : !said, what);
}

static void test_release_clean(void)
{
    uint8_t image[IMAGE_BYTES];
    make_release(image);
    ShimmyPeShape shape;
    check(shimmy_pe_release(image, IMAGE_BYTES, false, &shape) == NULL, "a stripped program passes");
    check(shape.overlay == 0 && shape.symbols == 0 && shape.debug_sections == 0, "nothing dirty is measured");
    expect_release(image, IMAGE_BYTES, true, "not signed", "a signing provider must have signed");
    put_entry(image, ICON_TABLE, 0, 7, table(ICON_LANGUAGES));
    expect_release(image, IMAGE_BYTES, false, "no icon", "a release without its icon is refused");
    make_release(image);
    put_entry(image, 0, 1, 16, table(MANIFEST_TABLE));
    expect_release(image, IMAGE_BYTES, false, "exactly one manifest", "a release without a manifest is refused");
}

static void test_release_overlay(void)
{
    uint8_t image[IMAGE_BYTES + 64] = {0};
    make_release(image);
    ShimmyPeShape shape;
    check(shimmy_pe_release(image, IMAGE_BYTES + 5, false, &shape) != NULL && shape.overlay == 5,
          "trailing bytes are an overlay");
    put(image, COFF_AT + 8, IMAGE_BYTES, 4);
    put(image, COFF_AT + 12, 2, 4);
    expect_release(image, IMAGE_BYTES + 40, false, "symbol table", "a COFF symbol table is refused");
    check(shimmy_pe_measure(image, IMAGE_BYTES + 40, &shape) == NULL && shape.symbols == 2 && shape.overlay == 40,
          "the symbols and the overlay are measured");
}

/* Writes the eight bytes of the section's name, zeros after a shorter one. */
static void name_section(uint8_t *image, const char *name)
{
    size_t len = strlen(name);
    for (size_t i = 0; i < 8; ++i) {
        image[SECTION_AT + i] = i < len ? (uint8_t)name[i] : 0;
    }
}

static void test_release_debug(void)
{
    uint8_t image[IMAGE_BYTES + 64] = {0};
    make_release(image);
    name_section(image, ".debug_i");
    expect_release(image, IMAGE_BYTES, false, ".debug", "a short debug section name is refused");
    /* A long name: /4 points past the symbols into the string table. */
    name_section(image, "/4");
    put(image, COFF_AT + 8, IMAGE_BYTES, 4);
    memcpy(image + IMAGE_BYTES + 4, ".debug_info", 12);
    expect_release(image, IMAGE_BYTES + 16, false, ".debug", "a long debug section name is refused");
    memcpy(image + IMAGE_BYTES + 4, ".eh_frame\0\0", 12);
    put(image, COFF_AT + 8, 0, 4);
    expect_release(image, IMAGE_BYTES, false, "string table", "a long name without its table is refused");
}

static void test_release_signature(void)
{
    uint8_t image[IMAGE_BYTES + 64] = {0};
    make_release(image);
    put(image, OPTIONAL_AT + 112 + 32, IMAGE_BYTES, 4);
    put(image, OPTIONAL_AT + 112 + 36, 24, 4);
    expect_release(image, IMAGE_BYTES + 24, true, NULL, "a signature at the end is no overlay");
    expect_release(image, IMAGE_BYTES + 24, false, "is signed", "an unasked signature is refused");
    expect_release(image, IMAGE_BYTES + 32, true, "does not end the file", "bytes after a signature are refused");
    put(image, OPTIONAL_AT + 112 + 32, IMAGE_BYTES + 16, 4);
    expect_release(image, IMAGE_BYTES + 40, true, "after its last section", "a gap before a signature is an overlay");
}

static void test_release_damage(void)
{
    uint8_t image[IMAGE_BYTES];
    make_release(image);
    ShimmyPeShape shape;
    for (size_t len = 0; len < IMAGE_BYTES; ++len) {
        uint8_t *cut = (uint8_t *)must_alloc(len ? len : 1);
        memcpy(cut, image, len);
        check(shimmy_pe_release(cut, len, false, &shape) != NULL, "a release cut short is refused");
        free(cut);
    }
    for (size_t at = 0; at < RSRC_AT; ++at) {
        uint8_t kept = image[at];
        image[at] = 0xFF;
        (void)shimmy_pe_release(image, sizeof image, false, &shape);
        image[at] = kept;
    }
}

static bool g_readable;

static bool read_image(const char *path, uint8_t **data, size_t *len)
{
    check(strcmp(path, "game.exe") == 0, "the named file is read");
    if (!g_readable) {
        return false;
    }
    *data = (uint8_t *)must_alloc(IMAGE_BYTES);
    make_release(*data);
    *len = IMAGE_BYTES;
    return true;
}

static int run(const char *level, const char *version, const char *icon)
{
    char words[5][32] = {"shimmy_pe_check", "game.exe"};
    char *argv[6] = {words[0], words[1]};
    const char *given[] = {level, version, icon};
    int argc = 2;
    for (int i = 0; i < 3 && given[i]; ++i) {
        must_format(words[argc], sizeof words[argc], "%s", given[i]);
        argv[argc] = words[argc];
        argc++;
    }
    return shimmy_pe_check_cli(argc, argv, read_image);
}

static int release(const char *signing)
{
    char words[4][32] = {"shimmy_pe_check", "release", "game.exe"};
    must_format(words[3], sizeof words[3], "%s", signing);
    char *argv[4] = {words[0], words[1], words[2], words[3]};
    return shimmy_pe_check_cli(4, argv, read_image);
}

static void test_command_line(void)
{
    g_readable = true;
    check(run("asInvoker", "1.2.3.0", "icon") == 0, "a good program answers 0");
    check(run("asInvoker", "1.2.3.0", NULL) == 0, "the icon is optional");
    check(run("asInvoker", "9.9.9.9", NULL) == 1, "a wrong program answers 1");
    check(run("highestAvailable", "1.2.3.0", NULL) == 2, "an unknown level is refused");
    check(run("asInvoker", "1.2.3.0", "picture") == 2, "an unknown word is refused");
    check(run("asInvoker", NULL, NULL) == 2, "a missing version is refused");
    check(release("unsigned") == 0, "a clean release answers 0");
    check(release("signed") == 1, "a missing signature answers 1");
    check(release("maybe") == 2, "an unknown signing word is refused");
    g_readable = false;
    check(run("asInvoker", "1.2.3.0", NULL) == 1, "an unreadable file answers 1");
    check(release("unsigned") == 1, "an unreadable release answers 1");
}

int main(void)
{
    test_good();
    test_manifest_text();
    test_resources();
    test_damage();
    test_release_clean();
    test_release_overlay();
    test_release_debug();
    test_release_signature();
    test_release_damage();
    test_command_line();
    printf("test_shimmy_pe_check: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
