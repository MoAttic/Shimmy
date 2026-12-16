/* SPDX-License-Identifier: MIT */
/*
 * Test extractor built on include/shimmy/android_jni.h. ShimmyAndroidTests loads it through
 * ShimmyNativeExtractor on the host JVM, so the header's JNI entry points run for real.
 *
 * A media file validates when it starts with "GOOD:<key>:<label>". Extraction writes
 * <stage>/packs/<index>.bin copies and <stage>/packs/ROMS, and fails on a file holding "FAIL".
 * The icon is PNG bytes for one file and 2x2 pixels for several.
 */
#include <shimmy/android_jni.h>

#ifdef _WIN32
#include <direct.h>
#define fixture_mkdir(p) _mkdir(p)
#else
#include <sys/stat.h>
#define fixture_mkdir(p) mkdir((p), 0755)
#endif

static size_t fixture_read(const char *path, char *buf, size_t cap) {
    FILE *f = fopen(path, "rb");
    size_t n;
    if (f == NULL) {
        buf[0] = '\0';
        return 0;
    }
    n = fread(buf, 1, cap - 1, f);
    fclose(f);
    buf[n] = '\0';
    return n;
}

static const char *fixture_base(const char *path) {
    const char *slash = strrchr(path, '/');
    const char *back = strrchr(path, '\\');
    if (back != NULL && (slash == NULL || back > slash)) {
        slash = back;
    }
    return slash ? slash + 1 : path;
}

static int fixture_validate(const char *media_path, ShimmyAndroidValidation *out) {
    char head[256];
    char *key;
    char *label;
    fixture_read(media_path, head, sizeof head);
    if (strncmp(head, "GOOD:", 5) != 0) {
        shimmy_android_error(out->error, sizeof out->error, "Not a fixture dump: %s", fixture_base(media_path));
        return 0;
    }
    key = head + 5;
    label = strchr(key, ':');
    if (label == NULL) {
        shimmy_android_error(out->error, sizeof out->error, "%s", "Fixture dump has no label.");
        return 0;
    }
    *label++ = '\0';
    label[strcspn(label, "\r\n")] = '\0';
    snprintf(out->edition_key, sizeof out->edition_key, "%s", key);
    snprintf(out->edition_label, sizeof out->edition_label, "%s", label);
    return 1;
}

static int fixture_extract(ShimmyAndroidExtractJob *job) {
    char path[4096];
    char head[256];
    FILE *roms;
    size_t i;
    snprintf(path, sizeof path, "%s/packs", job->stage_dir);
    fixture_mkdir(path);
    snprintf(path, sizeof path, "%s/packs/ROMS", job->stage_dir);
    roms = fopen(path, "wb");
    if (roms == NULL) {
        shimmy_android_error(job->error, sizeof job->error, "Cannot write %s", path);
        return 0;
    }
    fprintf(roms, "edition=%s\n", job->expected_edition);
    for (i = 0; i < job->media_count; i++) {
        size_t n = fixture_read(job->media_paths[i], head, sizeof head);
        FILE *copy;
        if (strstr(head, "FAIL") != NULL) {
            fclose(roms);
            shimmy_android_error(job->error, sizeof job->error, "Dump %s is damaged.",
                                 fixture_base(job->media_paths[i]));
            return 0;
        }
        if (!shimmy_android_progress(job->progress, (int)(100 * i / job->media_count), "Copying dump")) {
            fclose(roms);
            return 0;
        }
        snprintf(path, sizeof path, "%s/packs/%u.bin", job->stage_dir, (unsigned)i);
        copy = fopen(path, "wb");
        if (copy == NULL || fwrite(head, 1, n, copy) != n) {
            if (copy != NULL) {
                fclose(copy);
            }
            fclose(roms);
            shimmy_android_error(job->error, sizeof job->error, "Cannot write %s", path);
            return 0;
        }
        fclose(copy);
        fprintf(roms, "%s\n", fixture_base(job->media_paths[i]));
    }
    fclose(roms);
    return shimmy_android_progress(job->progress, 100, "Dumps copied");
}

static int fixture_icon(ShimmyAndroidIcon *icon) {
    static const unsigned char png[] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n', 'F', 'I', 'X'};
    if (icon->media_count >= 2) {
        icon->argb = (uint32_t *)malloc(4 * sizeof(uint32_t));
        if (icon->argb == NULL) {
            return 0;
        }
        icon->argb[0] = 0xFFC76B12u;
        icon->argb[1] = 0xFF000000u;
        icon->argb[2] = 0x80FFFFFFu;
        icon->argb[3] = 0x00000000u;
        icon->width = 2;
        icon->height = 2;
        return 1;
    }
    icon->png = (unsigned char *)malloc(sizeof png);
    if (icon->png == NULL) {
        return 0;
    }
    memcpy(icon->png, png, sizeof png);
    icon->png_size = sizeof png;
    return 1;
}

SHIMMY_ANDROID_EXTRACTOR(fixture_validate, fixture_extract, fixture_icon)
