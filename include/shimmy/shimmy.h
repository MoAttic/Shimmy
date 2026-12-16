/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_H
#define SHIMMY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SHIMMY_PLATFORM_LINUX = 0,
    SHIMMY_PLATFORM_WINDOWS = 1,
    SHIMMY_PLATFORM_ANDROID = 2
} ShimmyPlatform;

typedef enum {
    SHIMMY_VER_FRESH = 0,
    SHIMMY_VER_UPGRADE = 1,
    SHIMMY_VER_SAME = 2,
    SHIMMY_VER_DOWNGRADE = 3,
    SHIMMY_VER_UNKNOWN = 4
} ShimmyVersionRelation;

typedef enum {
    SHIMMY_TONE_NEUTRAL = 0,
    SHIMMY_TONE_POSITIVE = 1,
    SHIMMY_TONE_WARNING = 2
} ShimmyTone;

typedef struct {
    const char *id;            /* Lowercase package slug, e.g. "monkeywars" */
    const char *title;         /* Display name, e.g. "MonkeyWars" */
    const char *version;       /* Target version string, e.g. "1.0.0" */
    uint32_t accent_rgb;       /* Brand accent color 0xRRGGBB */
    const char *media_label;   /* e.g. "ROM files" or "Disc image" */
    const char *media_filter;  /* Semicolon-delimited patterns, e.g. "*.z64;*.zip" */
    const uint8_t *logo_png;   /* Optional embedded transparent PNG logo */
    size_t logo_png_size;
} ShimmyGameDescriptor;

typedef struct {
    ShimmyVersionRelation relation;
    ShimmyTone tone;
    const char *label;
} ShimmyVersionSummary;

/* Compares an installed version string (NULL or empty for fresh install) against
 * the target version string and returns relation, semantic color tone, and short label. */
ShimmyVersionSummary shimmy_compare_versions(const char *installed, const char *target);

/* Returns the compile-time host platform. */
ShimmyPlatform shimmy_platform_current(void);

#ifdef __cplusplus
}
#endif

#endif
