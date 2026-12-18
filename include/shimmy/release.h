/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_RELEASE_H
#define SHIMMY_RELEASE_H

/* Release file naming and the virus scan table.
 *
 * Every release file is named Product-Version-Platform-Arch-Kind.Ext and the kind is always spelled out as
 * Installer or Portable, so a portable launcher glob can never match an installer:
 *
 *   Product-1.2.3-Windows-x86_64-Installer.exe      Product-1.2.3-Windows-x86_64-Portable.zip
 *   Product-1.2.3-Linux-x86_64-Installer.run        Product-1.2.3-Linux-x86_64-Portable.tar.gz
 *   Product-1.2.3-Linux-x86_64-Portable.AppImage    Product-1.2.3-Android-Universal-Installer.apk
 *   SHA256SUMS
 *
 * The parser also takes x64 for x86_64, any letter case, and the short Android form
 * Product-1.2.3-Android-universal.apk. A desktop name without Installer or Portable is refused.
 *
 * Writers follow snprintf: they return the length the text needs without the terminating NUL, write at most cap
 * bytes including the NUL, and accept cap 0 with a NULL buffer to measure. A writer returns 0 for input it refuses.
 * No call has a size limit of its own. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SHIMMY_REL_WINDOWS = 0,
    SHIMMY_REL_LINUX = 1,
    SHIMMY_REL_ANDROID = 2
} ShimmyReleasePlatform;

/* X86_64 is the default for desktop. Android is always Universal. */
typedef enum {
    SHIMMY_REL_X86_64 = 0,
    SHIMMY_REL_UNIVERSAL = 1
} ShimmyReleaseArch;

typedef enum {
    SHIMMY_REL_INSTALLER = 0,
    SHIMMY_REL_PORTABLE = 1
} ShimmyReleaseKind;

typedef enum {
    SHIMMY_REL_EXE = 0,
    SHIMMY_REL_ZIP = 1,
    SHIMMY_REL_RUN = 2,
    SHIMMY_REL_TAR_GZ = 3,
    SHIMMY_REL_APPIMAGE = 4,
    SHIMMY_REL_APK = 5
} ShimmyReleaseExt;

typedef enum {
    SHIMMY_REL_OK = 0,
    SHIMMY_REL_ERR_ARGUMENT,     /* NULL or empty input */
    SHIMMY_REL_ERR_PRODUCT,      /* empty, or holds a character a file name cannot carry */
    SHIMMY_REL_ERR_VERSION,      /* empty, or does not start with a digit */
    SHIMMY_REL_ERR_PLATFORM,
    SHIMMY_REL_ERR_ARCH,
    SHIMMY_REL_ERR_MISSING_KIND, /* a desktop name without the Installer or Portable moniker */
    SHIMMY_REL_ERR_KIND,
    SHIMMY_REL_ERR_EXT,          /* the extension does not belong to this platform and kind */
    SHIMMY_REL_ERR_FORMAT        /* not shaped Product-Version-Platform-Arch-Kind.Ext */
} ShimmyReleaseError;

/* What a file name says. product and version point into the parsed name, which the caller keeps alive. */
typedef struct {
    const char *product;
    size_t product_len;
    const char *version;
    size_t version_len;
    ShimmyReleasePlatform platform;
    ShimmyReleaseArch arch;
    ShimmyReleaseKind kind;
    ShimmyReleaseExt ext;
} ShimmyReleaseName;

/* A product holds letters, digits, dot and underscore, and a hyphen only when no digit follows it, so the version
 * can be found from the left. A version starts with a digit and holds letters, digits, dot, plus, underscore and
 * hyphen. */
bool shimmy_release_product_ok(const char *product);
bool shimmy_release_version_ok(const char *version);

/* The canonical file name. product and version are NUL terminated. The result is the length, or 0 and *error set
 * (error may be NULL). */
size_t shimmy_release_name(const ShimmyReleaseName *spec, char *out, size_t cap, ShimmyReleaseError *error);
/* The same name from NUL terminated product and version strings, for callers that build the spec by hand. */
size_t shimmy_release_make(const char *product, const char *version, ShimmyReleasePlatform platform,
                           ShimmyReleaseArch arch, ShimmyReleaseKind kind, ShimmyReleaseExt ext, char *out,
                           size_t cap, ShimmyReleaseError *error);

/* Reads a file name, with no directory part. */
ShimmyReleaseError shimmy_release_parse(const char *file_name, ShimmyReleaseName *out);
const char *shimmy_release_error_text(ShimmyReleaseError error);

/* The file name of the checksum list, and whether a name is it. */
const char *shimmy_release_checksums_name(void);
bool shimmy_release_is_checksums(const char *file_name);

/* The glob a launcher uses to find one kind of release file, such as *-Linux-x86_64-Portable.tar.gz. Every glob
 * ends in the kind moniker and the extension, so a portable glob never matches an installer. */
size_t shimmy_release_glob(ShimmyReleasePlatform platform, ShimmyReleaseArch arch, ShimmyReleaseKind kind,
                           ShimmyReleaseExt ext, char *out, size_t cap, ShimmyReleaseError *error);
/* Matches a glob with * and ? against a name. The match is exact and case sensitive. */
bool shimmy_release_glob_match(const char *glob, const char *name);

/* SHA-256. The context holds the running state, so a file of any size streams through it. */
typedef struct {
    uint32_t state[8];
    uint64_t bytes;
    uint8_t block[64];
} ShimmySha256;

void shimmy_sha256_init(ShimmySha256 *ctx);
void shimmy_sha256_update(ShimmySha256 *ctx, const void *data, size_t size);
/* Writes 64 lowercase hex digits and a NUL. */
void shimmy_sha256_hex(ShimmySha256 *ctx, char hex[65]);
bool shimmy_sha256_hex_ok(const char *hex);
/* One line of a checksum list: the hash, two spaces, the name, a newline. */
size_t shimmy_release_checksum_line(const char *hex, const char *file_name, char *out, size_t cap);

/* A file of a release with the hash of its bytes. */
typedef struct {
    const char *name;
    const char *sha256;
} ShimmyScanFile;

typedef enum {
    SHIMMY_SCAN_OK = 0,
    SHIMMY_SCAN_ERR_ARGUMENT,
    SHIMMY_SCAN_ERR_MISSING,     /* a file the receipt does not list as OK, the index is set */
    SHIMMY_SCAN_ERR_INFECTED,    /* the receipt lists a FOUND line */
    SHIMMY_SCAN_ERR_SUMMARY,     /* no Infected files line, or one that is not 0 */
    SHIMMY_SCAN_ERR_HASH         /* a hash that is not 64 lowercase hex digits, the index is set */
} ShimmyScanError;

/* Checks a ClamAV receipt, the text clamscan prints, against the files of a release. Each file needs a line
 * name: OK, where name is the file name or a path that ends in it. No line may end in FOUND, and the summary must
 * say Infected files: 0. bad_index may be NULL. */
ShimmyScanError shimmy_clamav_verify(const char *receipt, const ShimmyScanFile *files, size_t count,
                                     size_t *bad_index);
const char *shimmy_scan_error_text(ShimmyScanError error);

/* The Markdown virus scan table. Each row holds the file name in backticks, a Clean badge image, and the SHA-256 in
 * backticks. Nothing in the table is a link: the badge is a plain image with no link wrapper and the names are
 * plain code spans. badge_url must be https with no space or closing parenthesis. A file name holds no backtick,
 * pipe or control character. Returns 0 when any input is refused, and sets error when it is not NULL. */
size_t shimmy_scan_table(const ShimmyScanFile *files, size_t count, const char *badge_url, char *out, size_t cap,
                         ShimmyScanError *error, size_t *bad_index);

#ifdef __cplusplus
}
#endif

#endif
