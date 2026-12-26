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

static bool parse(ShimmySetting *s, const char *text) {
    char *end;
    errno = 0;
    switch (s->type) {
    case SHIMMY_BOOL:
        s->value.boolean = strcmp(text, "true") == 0;
        return s->value.boolean || strcmp(text, "false") == 0;
    case SHIMMY_INT: {
        long v = strtol(text, &end, 10);
        if (errno || end == text || *end || v < INT_MIN || v > INT_MAX) {
            return false;
        }
        s->value.integer = (int)v;
        return true;
    }
    case SHIMMY_FLOAT:
        s->value.number = strtof(text, &end);
        return end != text && !*end && isfinite(s->value.number) &&
               !(errno && s->value.number == 0);
    case SHIMMY_STRING: {
        size_t len = strlen(text);
        if (len >= sizeof s->value.string) {
            return false;
        }
        memcpy(s->value.string, text, len + 1);
        return true;
    }
    }
    return false;
}

bool shimmy_config_load(FILE *file, ShimmySetting *settings, size_t count) {
    ShimmySetting *copy = calloc(count, sizeof *copy);
    if (!copy) {
        return false;
    }
    memcpy(copy, settings, count * sizeof *copy);
    char line[512];
    bool ok = false;
    while (fgets(line, sizeof line, file)) {
        size_t n = strcspn(line, "\r\n");
        if (n >= sizeof line || (!line[n] && !feof(file))) {
            goto done;
        }
        line[n] = 0;
        if (!n) {
            continue;
        }
        char *value = strchr(line, '=');
        if (!value || value == line) {
            goto done;
        }
        *value++ = 0;
        for (size_t i = 0; i < count; i++) {
            if (!strcmp(copy[i].name, line) && !parse(copy + i, value)) {
                goto done;
            }
        }
    }
    ok = !ferror(file);
    if (ok) {
        memcpy(settings, copy, count * sizeof *copy);
    }
done:
    free(copy);
    return ok;
}

bool shimmy_config_save(FILE *file, const ShimmySetting *settings, size_t count) {
    for (size_t i = 0; i < count; i++) {
        const ShimmySetting *s = settings + i;
        if (!*s->name || strlen(s->name) > 200 || strpbrk(s->name, "=\r\n")) {
            return false;
        }
        const char *text = s->value.string;
        char buf[64];
        switch (s->type) {
        case SHIMMY_BOOL:
            text = s->value.boolean ? "true" : "false";
            break;
        case SHIMMY_INT:
            shimmy_format_clip(buf, sizeof buf, "%d", s->value.integer);
            text = buf;
            break;
        case SHIMMY_FLOAT:
            if (!isfinite(s->value.number)) {
                return false;
            }
            shimmy_format_clip(buf, sizeof buf, "%.*g", FLT_DECIMAL_DIG, (double)s->value.number);
            text = buf;
            break;
        case SHIMMY_STRING:
            if (!memchr(text, 0, sizeof s->value.string) || strpbrk(text, "\r\n")) {
                return false;
            }
            break;
        default:
            return false;
        }
        if (fprintf(file, "%s=%s\n", s->name, text) < 0) {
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
    if (!path || strlen(path) > 500) {
        return false;
    }
    char temp[512];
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
