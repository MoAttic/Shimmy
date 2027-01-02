/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_RELEASE_H
#define SHIMMY_RELEASE_H

/* Release file naming and the virus scan table.
 *
 * Every release file is named Product-Version-Platform-Arch-Kind.Ext and the kind is always spelled out as
 * Installer or Portable, so a portable launcher glob can never match an installer:
 *
 *   Product-1.2.3-Windows-x86_64-Installer.exe      Product-1.2.3-Windows-x86_64-Portable.zip
 *   Product-1.2.3-Windows-x86_64-Installer.msi
 *   Product-1.2.3-Windows-x86-Installer.exe         Product-1.2.3-Windows-x86-Portable.zip
 *   Product-1.2.3-Linux-x86_64-Installer.run        Product-1.2.3-Linux-x86_64-Portable.tar.gz
 *   Product-1.2.3-Linux-x86-Installer.run           Product-1.2.3-Linux-x86-Portable.tar.gz
 *   Product-1.2.3-Linux-x86_64-Portable.AppImage    Product-1.2.3-Android-Universal-Installer.apk
 *   SHA256SUMS
 *
 * The parser also takes x64/amd64 for x86_64, i386/i686/win32 for x86, aarch64 for arm64, armhf/arm for armv7,
 * any letter case, and the short Android form Product-1.2.3-Android-universal.apk. A desktop name without
 * Installer or Portable is refused.
 *
 * Writers follow snprintf: they return the length the text needs without the terminating NUL, write at most cap
 * bytes including the NUL, and accept cap 0 with a NULL buffer to measure. A writer returns 0 for input it refuses.
 * No call has a size limit of its own. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** The platform a release file is built for. */
typedef enum {
    SHIMMY_REL_WINDOWS = 0,
    SHIMMY_REL_LINUX = 1,
    SHIMMY_REL_ANDROID = 2
} ShimmyReleasePlatform;

/** Desktop builds support 64-bit and 32-bit architectures (x86_64, x86, arm64, armv7). Android is always Universal. */
typedef enum {
    SHIMMY_REL_X86_64 = 0,
    SHIMMY_REL_UNIVERSAL = 1,
    SHIMMY_REL_X86 = 2,
    SHIMMY_REL_ARM64 = 3,
    SHIMMY_REL_ARMV7 = 4
} ShimmyReleaseArch;

/** Whether a release file installs or runs in place. */
typedef enum {
    SHIMMY_REL_INSTALLER = 0,
    SHIMMY_REL_PORTABLE = 1
} ShimmyReleaseKind;

/** The extension of a release file. */
typedef enum {
    SHIMMY_REL_EXE = 0,
    SHIMMY_REL_ZIP = 1,
    SHIMMY_REL_RUN = 2,
    SHIMMY_REL_TAR_GZ = 3,
    SHIMMY_REL_APPIMAGE = 4,
    SHIMMY_REL_APK = 5,
    SHIMMY_REL_MSI = 6
} ShimmyReleaseExt;

/** Why a release name is refused. */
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

/** What a file name says. product and version point into the parsed name, which the caller keeps alive. */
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

/** A product holds letters, digits, dot and underscore, and a hyphen only when no digit follows it, so the version
 * can be found from the left. A version starts with a digit and holds letters, digits, dot, plus, underscore and
 * hyphen. */
bool shimmy_release_product_ok(const char *product);
/** Tells whether a version can stand in a file name. */
bool shimmy_release_version_ok(const char *version);

/** The canonical file name. product and version are NUL terminated. The result is the length, or 0 and *error set
 * (error may be NULL). */
size_t shimmy_release_name(const ShimmyReleaseName *spec, char *out, size_t cap, ShimmyReleaseError *error);
/** The same name from NUL terminated product and version strings, for callers that build the spec by hand. */
size_t shimmy_release_make(const char *product, const char *version, ShimmyReleasePlatform platform,
                           ShimmyReleaseArch arch, ShimmyReleaseKind kind, ShimmyReleaseExt ext, char *out,
                           size_t cap, ShimmyReleaseError *error);

/** Reads a file name, with no directory part. */
ShimmyReleaseError shimmy_release_parse(const char *file_name, ShimmyReleaseName *out);
/** Says why a release name was refused. */
const char *shimmy_release_error_text(ShimmyReleaseError error);

/** The file name of the checksum list, and whether a name is it. */
const char *shimmy_release_checksums_name(void);
/** Tells whether a name is the checksum list. */
bool shimmy_release_is_checksums(const char *file_name);

/** The glob a launcher uses to find one kind of release file, such as *-Linux-x86_64-Portable.tar.gz. Every glob
 * ends in the kind moniker and the extension, so a portable glob never matches an installer. */
size_t shimmy_release_glob(ShimmyReleasePlatform platform, ShimmyReleaseArch arch, ShimmyReleaseKind kind,
                           ShimmyReleaseExt ext, char *out, size_t cap, ShimmyReleaseError *error);
/** Matches a glob with * and ? against a name. The match is exact and case sensitive. */
bool shimmy_release_glob_match(const char *glob, const char *name);

#define SHIMMY_SHA256_STATE_WORDS 8
#define SHIMMY_SHA256_BLOCK_BYTES 64
#define SHIMMY_SHA256_HEX_SIZE 65 /* 64 hex digits and a NUL. */

/** SHA-256 over a stream. The context holds the running state, so a file of any size streams through it. */
typedef struct {
    uint32_t state[SHIMMY_SHA256_STATE_WORDS];
    uint64_t bytes;
    uint8_t block[SHIMMY_SHA256_BLOCK_BYTES];
} ShimmySha256;

/** Starts a hash of a new stream. */
void shimmy_sha256_init(ShimmySha256 *ctx);
/** Adds the next bytes of the stream. */
void shimmy_sha256_update(ShimmySha256 *ctx, const void *data, size_t size);
/** Writes 64 lowercase hex digits and a NUL. */
void shimmy_sha256_hex(ShimmySha256 *ctx, char hex[SHIMMY_SHA256_HEX_SIZE]);
/** Tells whether a text is 64 lower case hex digits. */
bool shimmy_sha256_hex_ok(const char *hex);
/** One line of a checksum list: the hash, two spaces, the name, a newline. */
size_t shimmy_release_checksum_line(const char *hex, const char *file_name, char *out, size_t cap);

/** A file of a release with the hash of its bytes. */
typedef struct {
    const char *name;
    const char *sha256;
} ShimmyScanFile;

/** The outcome of verifying a YARA-X receipt. */
typedef enum {
    SHIMMY_YARAX_OK = 0,
    SHIMMY_YARAX_ERR_ARGUMENT,
    SHIMMY_YARAX_ERR_HASH,       /* a file with a bad name or a digest that is not 64 lowercase hex digits, index set */
    SHIMMY_YARAX_ERR_SCANNER,    /* the first line is not the scanner header */
    SHIMMY_YARAX_ERR_ERROR,      /* the receipt holds an error line or an Errors count that is not 0 */
    SHIMMY_YARAX_ERR_MATCH,      /* the receipt holds a match line or a Matches count that is not 0 */
    SHIMMY_YARAX_ERR_FORMAT,     /* a file line that is not digest, name and status */
    SHIMMY_YARAX_ERR_DIGEST,     /* a file listed with another digest, the index is set */
    SHIMMY_YARAX_ERR_STATUS,     /* a file whose status is not clean, the index is set */
    SHIMMY_YARAX_ERR_MISSING,    /* a file the receipt does not list, the index is set */
    SHIMMY_YARAX_ERR_EXTRA,      /* the receipt lists a file that is not in the release */
    SHIMMY_YARAX_ERR_SUMMARY     /* no Matches: 0 line or no Errors: 0 line */
} ShimmyYaraxError;

/* The scanner header a YARA-X receipt opens with. */
#define SHIMMY_YARAX_SCANNER "Scanner: YARA-X"

/** Checks a plain text YARA-X scan receipt against the files of a release. The receipt reads:
 *
 *   Scanner: YARA-X
 *   <64 lowercase hex digits>  <file name>  clean         one line for each release file
 *   Matches: 0
 *   Errors: 0
 *
 * Every file needs exactly one clean line with its digest, and the receipt lists no file outside the release.
 * No line may start with Match: or Error:, and the Matches and Errors counts must be 0. Other lines, such as a
 * Ruleset: line, are ignored. bad_index may be NULL. */
ShimmyYaraxError shimmy_yarax_verify(const char *receipt, const ShimmyScanFile *files, size_t count,
                                     size_t *bad_index);
/** Says why a scan receipt was refused. */
const char *shimmy_yarax_error_text(ShimmyYaraxError error);

/** The outcome of verifying an attestation receipt. */
typedef enum {
    SHIMMY_ATTEST_OK = 0,
    SHIMMY_ATTEST_ERR_ARGUMENT,
    SHIMMY_ATTEST_ERR_HASH,      /* a file with a bad name or a digest that is not 64 lowercase hex digits, index set */
    SHIMMY_ATTEST_ERR_PROVIDER,  /* the first line is not the provider header */
    SHIMMY_ATTEST_ERR_ERROR,     /* the receipt holds an error line */
    SHIMMY_ATTEST_ERR_FORMAT,    /* a file line that is not digest, name and status */
    SHIMMY_ATTEST_ERR_DIGEST,    /* a file listed with another digest, the index is set */
    SHIMMY_ATTEST_ERR_STATUS,    /* a file whose status is not verified, the index is set */
    SHIMMY_ATTEST_ERR_MISSING,   /* a file the receipt does not list, the index is set */
    SHIMMY_ATTEST_ERR_BUNDLE     /* no attestation bundle or id, or an empty one */
} ShimmyAttestError;

/* The provider header a receipt opens with. */
#define SHIMMY_ATTEST_PROVIDER "Provider: GitHub Artifact Attestations"

/** Checks a plain text attestation receipt against the files of a release. The receipt reads:
 *
 *   Provider: GitHub Artifact Attestations
 *   <64 lowercase hex digits>  <file name>  verified      one line for each release file
 *   Attestation: <bundle path or id>                      or Bundle: <bundle path or id>
 *
 * Every file needs a line with its exact digest and the status verified. No line may start with Error:, and the
 * bundle or id must not be empty. Other lines are ignored. bad_index may be NULL. */
ShimmyAttestError shimmy_attestation_verify(const char *receipt, const ShimmyScanFile *files, size_t count,
                                            size_t *bad_index);
/** Says why an attestation receipt was refused. */
const char *shimmy_attestation_error_text(ShimmyAttestError error);

/** The outcome of writing the virus scan table. */
typedef enum {
    SHIMMY_SCAN_OK = 0,
    SHIMMY_SCAN_ERR_ARGUMENT,
    SHIMMY_SCAN_ERR_HASH         /* a name or a hash that is refused, the index is set */
} ShimmyScanError;

/** Says why a scan table was refused. */
const char *shimmy_scan_error_text(ShimmyScanError error);

/** The Markdown virus scan table. Each row holds the file name in backticks, a Clean badge image, and the SHA-256 in
 * backticks. Nothing in the table is a link: the badge is a plain image with no link wrapper and the names are
 * plain code spans. badge_url must be https with no space or closing parenthesis. A file name holds no backtick,
 * pipe or control character. Returns 0 when any input is refused, and sets error when it is not NULL. */
size_t shimmy_scan_table(const ShimmyScanFile *files, size_t count, const char *badge_url, char *out, size_t cap,
                         ShimmyScanError *error, size_t *bad_index);

#endif
