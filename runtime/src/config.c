/* SPDX-License-Identifier: MIT */

#include "shimmy/runtime/config.h"
#include "shimmy_format.h"

#include <string.h>
#include <stdlib.h>
#include <limits.h>
#include <errno.h>
#include <math.h>
#include <float.h>
#ifdef _WIN32
#include <windows.h>
#endif

/** Fixed sizes and bounds of the settings file format. */
enum {
    DECIMAL_BASE = 10,
    CONFIG_LINE_BYTES = 512,
    SETTING_NAME_MAX_CHARS = 200,
    SETTING_NUMBER_TEXT_BYTES = 64,
    CONFIG_PATH_MAX_CHARS = 500,
    CONFIG_TEMP_PATH_BYTES = 512
};

/** Reads true or false into a boolean setting. */
static bool parse_bool(ShimmySetting *s, const char *text) {
    s->value.boolean = strcmp(text, "true") == 0;
    return s->value.boolean || strcmp(text, "false") == 0;
}

/** Reads a whole decimal number that fits an int. */
static bool parse_int(ShimmySetting *s, const char *text) {
    char *end;
    errno = 0;
    int64_t v = strtoll(text, &end, DECIMAL_BASE);
    if (errno || end == text || *end) {
        return false;
    }
    if (v < INT_MIN || v > INT_MAX) {
        return false;
    }
    s->value.integer = (int)v;
    return true;
}

/** Reads a whole finite number that did not underflow to zero. */
static bool parse_float(ShimmySetting *s, const char *text) {
    char *end;
    errno = 0;
    s->value.number = strtof(text, &end);
    bool whole = end != text && !*end;
    bool underflowed = errno && s->value.number == 0;
    return whole && isfinite(s->value.number) && !underflowed;
}

/** Copies text that fits into a string setting. */
static bool parse_string(ShimmySetting *s, const char *text) {
    size_t len = strlen(text);
    if (len >= sizeof s->value.string) {
        return false;
    }
    memcpy(s->value.string, text, len + 1);
    return true;
}

/** Reads text into a setting according to its kind. */
static bool parse(ShimmySetting *s, const char *text) {
    switch (s->type) {
    case SHIMMY_BOOL:
        return parse_bool(s, text);
    case SHIMMY_INT:
        return parse_int(s, text);
    case SHIMMY_FLOAT:
        return parse_float(s, text);
    case SHIMMY_STRING:
        return parse_string(s, text);
    }
    return false;
}

/** Applies one key=value line to every setting of that name. */
static bool apply_line(char *line, ShimmySetting *settings, size_t count) {
    char *value = strchr(line, '=');
    if (!value || value == line) {
        return false;
    }
    *value++ = 0;
    for (size_t i = 0; i < count; i++) {
        if (!strcmp(settings[i].name, line) && !parse(settings + i, value)) {
            return false;
        }
    }
    return true;
}

/** Applies every line of a stream and fails on a cut line or a read error. */
static bool read_settings(FILE *file, ShimmySetting *settings, size_t count) {
    char line[CONFIG_LINE_BYTES];
    while (fgets(line, sizeof line, file)) {
        size_t n = strcspn(line, "\r\n");
        if (n >= sizeof line) {
            return false;
        }
        bool cut = !line[n] && !feof(file);
        if (cut) {
            return false;
        }
        line[n] = 0;
        if (n && !apply_line(line, settings, count)) {
            return false;
        }
    }
    return !ferror(file);
}

bool shimmy_config_load(FILE *file, ShimmySetting *settings, size_t count) {
    ShimmySetting *copy = calloc(count, sizeof *copy);
    if (!copy) {
        return false;
    }
    memcpy(copy, settings, count * sizeof *copy);
    bool ok = read_settings(file, copy, count);
    if (ok) {
        memcpy(settings, copy, count * sizeof *copy);
    }
    free(copy);
    return ok;
}

/** Tells whether a name can be written as the key of a line. */
static bool setting_name_ok(const char *name) {
    if (!*name || strlen(name) > SETTING_NAME_MAX_CHARS) {
        return false;
    }
    return !strpbrk(name, "=\r\n");
}

/** Returns the value text of a setting, or null when it cannot be written. */
static const char *setting_text(const ShimmySetting *s, char *buf, size_t cap) {
    switch (s->type) {
    case SHIMMY_BOOL:
        return s->value.boolean ? "true" : "false";
    case SHIMMY_INT:
        shimmy_format_clip(buf, cap, "%d", s->value.integer);
        return buf;
    case SHIMMY_FLOAT:
        if (!isfinite(s->value.number)) {
            return NULL;
        }
        shimmy_format_clip(buf, cap, "%.*g", FLT_DECIMAL_DIG, (double)s->value.number);
        return buf;
    case SHIMMY_STRING:
        if (!memchr(s->value.string, 0, sizeof s->value.string) ||
            strpbrk(s->value.string, "\r\n")) {
            return NULL;
        }
        return s->value.string;
    default:
        return NULL;
    }
}

bool shimmy_config_save(FILE *file, const ShimmySetting *settings, size_t count) {
    for (size_t i = 0; i < count; i++) {
        const ShimmySetting *s = settings + i;
        if (!setting_name_ok(s->name)) {
            return false;
        }
        char buf[SETTING_NUMBER_TEXT_BYTES];
        const char *text = setting_text(s, buf, sizeof buf);
        if (!text || fprintf(file, "%s=%s\n", s->name, text) < 0) {
            return false;
        }
    }
    return fflush(file) == 0;
}

bool shimmy_config_load_path(const char *path, ShimmySetting *settings, size_t count) {
    FILE *file = path ? fopen(path, "rb") : NULL;
    if (!file) {
        return false;
    }
    bool ok = shimmy_config_load(file, settings, count);
    ok = fclose(file) == 0 && ok;
    return ok;
}

bool shimmy_config_save_path(const char *path, const ShimmySetting *settings, size_t count) {
    if (!path || strlen(path) > CONFIG_PATH_MAX_CHARS) {
        return false;
    }
    char temp[CONFIG_TEMP_PATH_BYTES];
    if (!shimmy_format(temp, sizeof temp, "%s.tmp", path)) {
        return false;
    }
    FILE *file = fopen(temp, "wb");
    if (!file) {
        return false;
    }
    bool ok = shimmy_config_save(file, settings, count);
    ok = fclose(file) == 0 && ok;
    /* One step puts the new file in place, so path holds the old or the new settings at any time. */
#ifdef _WIN32
    ok = ok && MoveFileExA(temp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
#else
    ok = ok && rename(temp, path) == 0;
#endif
    if (!ok && remove(temp) != 0) {
        (void)fprintf(stderr, "shimmy: cannot remove the unfinished settings file %s\n", temp);
    }
    return ok;
}
