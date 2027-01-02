/* SPDX-License-Identifier: MIT */
/* Reads the resources of a PE image and checks its manifest and icon. */

#include "shimmy_pe_check.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/** The places and sizes of the PE format. */
enum {
    DOS_PE_OFFSET = 0x3C,
    SIGNATURE_BYTES = 4,
    COFF_SECTIONS = 2,
    COFF_OPTIONAL_BYTES = 16,
    COFF_BYTES = 20,
    MAGIC_PE32 = 0x10B,
    MAGIC_PE32_PLUS = 0x20B,
    DIRECTORIES_PE32 = 96,
    DIRECTORIES_PE32_PLUS = 112,
    RESOURCE_DIRECTORY = 16,
    SECTION_BYTES = 40,
    SECTION_VIRTUAL_SIZE = 8,
    SECTION_ADDRESS = 12,
    SECTION_RAW_SIZE = 16,
    SECTION_RAW_PLACE = 20,
    TABLE_NAMED = 12,
    TABLE_NUMBERED = 14,
    TABLE_BYTES = 16,
    ENTRY_BYTES = 8,
    WORD_BYTES = 4
};

/** The resource types and the one number Windows reads a manifest and a program icon from. */
enum { TYPE_ICON_GROUP = 14, TYPE_MANIFEST = 24, FIRST_RESOURCE = 1 };

/** The arguments of the command line. */
enum { ARG_FILE = 1, ARG_LEVEL, ARG_VERSION, ARGC_PLAIN, ARGC_ICON };

static const unsigned BYTE_BITS = 8u;

/* The high bit of an entry marks a folder in its place and a name in its number. */
static const uint32_t HIGH_BIT = 0x80000000u;

/** An image and where its parts lie in the file. */
typedef struct {
    const uint8_t *data;
    size_t len;
    size_t sections;
    size_t section_count;
    size_t resources;
} Image;

/** One entry of a resource table. */
typedef struct {
    uint32_t number;
    uint32_t place;
} Entry;

/** The resources the check asks about. */
typedef struct {
    size_t manifests;
    uint32_t manifest_number;
    const uint8_t *text;
    size_t text_len;
    bool icon;
} Found;

/** True when count bytes lie at a place of the image. */
static bool holds(const Image *image, size_t at, size_t count)
{
    return at <= image->len && count <= image->len - at;
}

/** Reads a little endian number of a few bytes, or 0 past the end of the image. */
static uint32_t number_at(const Image *image, size_t at, size_t bytes)
{
    if (!holds(image, at, bytes)) {
        return 0;
    }
    uint32_t value = 0;
    for (size_t i = bytes; i > 0; --i) {
        value = (value << BYTE_BITS) | image->data[at + i - 1];
    }
    return value;
}

/** Reads two bytes. */
static uint32_t half_at(const Image *image, size_t at)
{
    return number_at(image, at, 2);
}

/** Reads four bytes. */
static uint32_t word_at(const Image *image, size_t at)
{
    return number_at(image, at, WORD_BYTES);
}

/** Finds the place in the file of an address of the loaded image. */
static bool place_of(const Image *image, uint32_t address, size_t *at)
{
    for (size_t i = 0; i < image->section_count; ++i) {
        size_t section = image->sections + i * SECTION_BYTES;
        uint32_t start = word_at(image, section + SECTION_ADDRESS);
        uint32_t loaded = word_at(image, section + SECTION_VIRTUAL_SIZE);
        uint32_t stored = word_at(image, section + SECTION_RAW_SIZE);
        uint32_t span = loaded > stored ? loaded : stored;
        if (address >= start && address - start < span) {
            *at = (size_t)word_at(image, section + SECTION_RAW_PLACE) + (address - start);
            return *at < image->len;
        }
    }
    return false;
}

/** Finds the sections and the resource table of an image. Answers what is wrong, or NULL. */
static const char *open_image(Image *image)
{
    if (!holds(image, 0, DOS_PE_OFFSET + WORD_BYTES) || memcmp(image->data, "MZ", 2) != 0) {
        return "it is no Windows program";
    }
    size_t signature = word_at(image, DOS_PE_OFFSET);
    size_t coff = signature + SIGNATURE_BYTES;
    size_t optional = coff + COFF_BYTES;
    if (!holds(image, signature, SIGNATURE_BYTES + COFF_BYTES + 2) ||
        memcmp(image->data + signature, "PE\0\0", SIGNATURE_BYTES) != 0) {
        return "it has no PE header";
    }
    uint32_t magic = half_at(image, optional);
    if (magic != MAGIC_PE32 && magic != MAGIC_PE32_PLUS) {
        return "its optional header is of an unknown kind";
    }
    size_t directories = optional + (magic == MAGIC_PE32 ? DIRECTORIES_PE32 : DIRECTORIES_PE32_PLUS);
    image->sections = optional + half_at(image, coff + COFF_OPTIONAL_BYTES);
    image->section_count = half_at(image, coff + COFF_SECTIONS);
    if (!holds(image, directories, RESOURCE_DIRECTORY + ENTRY_BYTES) ||
        !holds(image, image->sections, image->section_count * SECTION_BYTES)) {
        return "its headers are cut short";
    }
    uint32_t address = word_at(image, directories + RESOURCE_DIRECTORY);
    if (address == 0) {
        return "it holds no resources";
    }
    if (!place_of(image, address, &image->resources) || !holds(image, image->resources, TABLE_BYTES)) {
        return "its resources lie outside the file";
    }
    return NULL;
}

/** Reads entry number index of a resource table. Answers false after the last one. */
static bool entry_at(const Image *image, size_t table, size_t index, Entry *entry)
{
    size_t count = (size_t)half_at(image, table + TABLE_NAMED) + half_at(image, table + TABLE_NUMBERED);
    size_t at = table + TABLE_BYTES + index * ENTRY_BYTES;
    if (index >= count || !holds(image, at, ENTRY_BYTES)) {
        return false;
    }
    *entry = (Entry){word_at(image, at), word_at(image, at + WORD_BYTES)};
    return true;
}

/** Finds the table an entry leads to. */
static bool table_of(const Image *image, const Entry *entry, size_t *table)
{
    *table = image->resources + (entry->place & ~HIGH_BIT);
    return (entry->place & HIGH_BIT) != 0 && holds(image, *table, TABLE_BYTES);
}

/** Notes every language of one resource. */
static void note_resource(const Image *image, uint32_t type, const Entry *resource, Found *found)
{
    size_t table = 0;
    Entry language;
    if (!table_of(image, resource, &table)) {
        return;
    }
    for (size_t i = 0; entry_at(image, table, i, &language); ++i) {
        size_t record = image->resources + language.place;
        size_t at = 0;
        size_t size = word_at(image, record + WORD_BYTES);
        if ((language.place & HIGH_BIT) != 0 || !place_of(image, word_at(image, record), &at) ||
            !holds(image, at, size)) {
            continue;
        }
        if (type == TYPE_ICON_GROUP) {
            found->icon = found->icon || resource->number == FIRST_RESOURCE;
        } else {
            found->manifests++;
            found->manifest_number = resource->number;
            found->text = image->data + at;
            found->text_len = size;
        }
    }
}

/** Walks the types, then their resources, then the languages. */
static void find_resources(const Image *image, Found *found)
{
    Entry type;
    Entry resource;
    for (size_t i = 0; entry_at(image, image->resources, i, &type); ++i) {
        size_t table = 0;
        bool asked = type.number == TYPE_ICON_GROUP || type.number == TYPE_MANIFEST;
        if (!asked || !table_of(image, &type, &table)) {
            continue;
        }
        for (size_t k = 0; entry_at(image, table, k, &resource); ++k) {
            note_resource(image, type.number, &resource, found);
        }
    }
}

/** Finds a word in a text that no zero ends. Answers the place after it, or 0. */
static size_t after(const Found *found, size_t from, const char *word)
{
    size_t len = strlen(word);
    for (size_t i = from; i <= found->text_len && len <= found->text_len - i; ++i) {
        if (memcmp(found->text + i, word, len) == 0) {
            return i + len;
        }
    }
    return 0;
}

/** True when the text holds the word at a place. */
static bool word_is(const Found *found, size_t at, const char *word)
{
    size_t len = strlen(word);
    return at <= found->text_len && len <= found->text_len - at && memcmp(found->text + at, word, len) == 0;
}

/** True when the assemblyIdentity of the program, which the kit names Shimmy.<target>, has the version. */
static bool version_is(const Found *found, const char *version)
{
    size_t name = after(found, 0, "name=\"Shimmy.");
    size_t value = name ? after(found, name, "version=\"") : 0;
    return value != 0 && word_is(found, value, version) && word_is(found, value + strlen(version), "\"");
}

/** True when the manifest asks for the level and for no other. */
static bool level_is(const Found *found, const char *level)
{
    size_t value = after(found, 0, "requestedExecutionLevel level=\"");
    bool asked = value != 0 && word_is(found, value, level);
    bool whole = asked && word_is(found, value + strlen(level), "\"");
    return whole && after(found, value, "requestedExecutionLevel") == 0;
}

const char *shimmy_pe_check(const uint8_t *data, size_t len, const ShimmyPeWanted *wanted)
{
    Image image = {.data = data, .len = len};
    const char *wrong = open_image(&image);
    if (wrong) {
        return wrong;
    }
    Found found = {0};
    find_resources(&image, &found);
    if (found.manifests != 1 || found.manifest_number != FIRST_RESOURCE) {
        return "it does not hold exactly one manifest with the number 1";
    }
    if (!level_is(&found, wanted->level)) {
        return "its manifest asks for another execution level";
    }
    if (!version_is(&found, wanted->version)) {
        return "its manifest names another version";
    }
    if (!after(&found, 0, "Microsoft.Windows.Common-Controls") || !after(&found, 0, "dpiAware")) {
        return "its manifest lacks the common controls or the DPI setting";
    }
    return wanted->icon && !found.icon ? "it holds no icon group with the number 1" : NULL;
}

/** True for a level that Windows knows and a port may ask for. */
static bool level_known(const char *level)
{
    return strcmp(level, "asInvoker") == 0 || strcmp(level, "requireAdministrator") == 0;
}

int shimmy_pe_check_cli(int argc, char **argv, ShimmyPeRead read_all)
{
    bool icon = argc == ARGC_ICON && strcmp(argv[ARGC_PLAIN], "icon") == 0;
    bool counted = icon || argc == ARGC_PLAIN;
    if (!counted || !level_known(argv[ARG_LEVEL])) {
        (void)fprintf(stderr,
                      "Usage: shimmy_pe_check <program.exe> asInvoker|requireAdministrator <a.b.c.d> [icon]\n");
        return 2;
    }
    uint8_t *data = NULL;
    size_t len = 0;
    if (!read_all(argv[ARG_FILE], &data, &len)) {
        return 1;
    }
    const ShimmyPeWanted wanted = {argv[ARG_LEVEL], argv[ARG_VERSION], icon};
    const char *wrong = shimmy_pe_check(data, len, &wanted);
    free(data);
    if (wrong) {
        (void)fprintf(stderr, "shimmy_pe_check: %s: %s\n", argv[ARG_FILE], wrong);
        return 1;
    }
    return 0;
}
