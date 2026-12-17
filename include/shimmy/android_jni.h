/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_ANDROID_JNI_H
#define SHIMMY_ANDROID_JNI_H

/*
 * Plain C extractor callbacks for the first run setup of an Android game APK, with every JNI entry
 * point of io.shimmy.installer.ShimmyNativeExtractor defined for the port.
 *
 * In exactly one C or C++ file of the extractor native library:
 *
 *   #include <shimmy/android_jni.h>
 *
 *   static int validate(const char *media_path, ShimmyAndroidValidation *out) {
 *       snprintf(out->edition_key, sizeof out->edition_key, "%s", "ntsc");
 *       snprintf(out->edition_label, sizeof out->edition_label, "%s", "NTSC 1.0");
 *       return 1;  // 0 with out->error set refuses the file
 *   }
 *
 *   static int extract(ShimmyAndroidExtractJob *job) {
 *       for (size_t i = 0; i < job->media_count; i++) {
 *           if (!shimmy_android_progress(job->progress, (int)(100 * i / job->media_count), "Copying"))
 *               return 0;  // the setup was closed
 *           ... write files under job->stage_dir ...
 *       }
 *       return 1;  // 0 with job->error set fails the setup
 *   }
 *
 *   SHIMMY_ANDROID_EXTRACTOR(validate, extract)
 *
 * job->stage_dir is a fresh folder in app private storage. When extract returns 1 the setup
 * publishes it as filesDir/<dataDir>, the folder the game reads its data from.
 */

#include <jni.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SHIMMY_ANDROID_TEXT_MAX 1024

typedef struct ShimmyAndroidValidation {
    char edition_key[SHIMMY_ANDROID_TEXT_MAX];
    char edition_label[SHIMMY_ANDROID_TEXT_MAX];
    char error[SHIMMY_ANDROID_TEXT_MAX];
} ShimmyAndroidValidation;

/* Progress sink of one extraction. Callbacks only pass it to shimmy_android_progress. */
typedef struct ShimmyAndroidProgress {
    JNIEnv *env;
    jobject listener;
    jmethodID on_progress;
    int stopped;
} ShimmyAndroidProgress;

typedef struct ShimmyAndroidExtractJob {
    const char *const *media_paths; /* the validated media, in the order the player picked them */
    size_t media_count;
    const char *stage_dir;          /* the game data folder in app private storage */
    const char *expected_edition;   /* edition keys from validation, comma separated */
    ShimmyAndroidProgress *progress;
    char error[SHIMMY_ANDROID_TEXT_MAX];
} ShimmyAndroidExtractJob;

typedef int (*ShimmyAndroidValidateFn)(const char *media_path, ShimmyAndroidValidation *out);
typedef int (*ShimmyAndroidExtractFn)(ShimmyAndroidExtractJob *job);

#ifdef __cplusplus
#define SHIMMY_JNI_(env, fn, ...) ((env)->functions->fn((env), __VA_ARGS__))
#define SHIMMY_JNI0_(env, fn) ((env)->functions->fn((env)))
#define SHIMMY_ANDROID_EXTERN_C_ extern "C"
#else
#define SHIMMY_JNI_(env, fn, ...) ((*(env))->fn((env), __VA_ARGS__))
#define SHIMMY_JNI0_(env, fn) ((*(env))->fn((env)))
#define SHIMMY_ANDROID_EXTERN_C_
#endif

/* Formats an error into a callback's error buffer. */
static inline void shimmy_android_error(char *buf, size_t cap, const char *fmt, ...) {
    va_list ap;
    if (buf == NULL || cap == 0) {
        return;
    }
    va_start(ap, fmt);
    vsnprintf(buf, cap, fmt, ap);
    va_end(ap);
}

/*
 * Reports progress from 0 to 100 with a short stage line. Returns 0 once the setup stopped
 * listening, and the extractor then returns 0 at once.
 */
static inline int shimmy_android_progress(ShimmyAndroidProgress *p, int percent, const char *stage) {
    jstring text;
    if (p == NULL) {
        return 1;
    }
    if (p->stopped) {
        return 0;
    }
    if (p->listener == NULL || p->on_progress == NULL) {
        return 1;
    }
    percent = percent < 0 ? 0 : (percent > 100 ? 100 : percent);
    text = SHIMMY_JNI_(p->env, NewStringUTF, stage ? stage : "");
    if (text == NULL) {
        p->stopped = 1;
        return 0;
    }
    SHIMMY_JNI_(p->env, CallVoidMethod, p->listener, p->on_progress, (jint)percent, text);
    SHIMMY_JNI_(p->env, DeleteLocalRef, text);
    if (SHIMMY_JNI0_(p->env, ExceptionCheck)) {
        p->stopped = 1;
        return 0;
    }
    return 1;
}

static inline char *shimmy_android_jni_dup_(JNIEnv *env, jstring s) {
    const char *raw;
    char *copy;
    size_t n;
    if (s == NULL) {
        copy = (char *)malloc(1);
        if (copy != NULL) {
            copy[0] = '\0';
        }
        return copy;
    }
    raw = SHIMMY_JNI_(env, GetStringUTFChars, s, NULL);
    if (raw == NULL) {
        return NULL;
    }
    n = strlen(raw);
    copy = (char *)malloc(n + 1);
    if (copy != NULL) {
        memcpy(copy, raw, n + 1);
    }
    SHIMMY_JNI_(env, ReleaseStringUTFChars, s, raw);
    return copy;
}

static inline void shimmy_android_jni_free_paths_(char **paths, size_t count) {
    size_t i;
    if (paths == NULL) {
        return;
    }
    for (i = 0; i < count; i++) {
        free(paths[i]);
    }
    free(paths);
}

static inline char **shimmy_android_jni_paths_(JNIEnv *env, jobjectArray array, size_t *count) {
    jsize n;
    jsize i;
    char **paths;
    *count = 0;
    if (array == NULL) {
        return NULL;
    }
    n = SHIMMY_JNI_(env, GetArrayLength, array);
    paths = (char **)calloc((size_t)n + 1, sizeof(char *));
    if (paths == NULL) {
        return NULL;
    }
    for (i = 0; i < n; i++) {
        jstring item = (jstring)SHIMMY_JNI_(env, GetObjectArrayElement, array, i);
        paths[i] = shimmy_android_jni_dup_(env, item);
        if (item != NULL) {
            SHIMMY_JNI_(env, DeleteLocalRef, item);
        }
        if (paths[i] == NULL) {
            shimmy_android_jni_free_paths_(paths, (size_t)i);
            return NULL;
        }
    }
    *count = (size_t)n;
    return paths;
}

static inline void shimmy_android_jni_set_(JNIEnv *env, jobjectArray meta, jsize index, char *text) {
    jstring s;
    if (meta == NULL || SHIMMY_JNI_(env, GetArrayLength, meta) <= index) {
        return;
    }
    text[SHIMMY_ANDROID_TEXT_MAX - 1] = '\0';
    s = SHIMMY_JNI_(env, NewStringUTF, text);
    if (s != NULL) {
        SHIMMY_JNI_(env, SetObjectArrayElement, meta, index, s);
        SHIMMY_JNI_(env, DeleteLocalRef, s);
    }
}

static inline jboolean shimmy_android_jni_validate_(JNIEnv *env, jstring path, jobjectArray meta,
                                                    ShimmyAndroidValidateFn fn) {
    ShimmyAndroidValidation v;
    char *media;
    int ok;
    memset(&v, 0, sizeof v);
    media = shimmy_android_jni_dup_(env, path);
    if (media == NULL) {
        return JNI_FALSE;
    }
    ok = fn(media, &v);
    free(media);
    if (SHIMMY_JNI0_(env, ExceptionCheck)) {
        return JNI_FALSE;
    }
    if (ok) {
        shimmy_android_jni_set_(env, meta, 0, v.edition_key);
        shimmy_android_jni_set_(env, meta, 1, v.edition_label);
        return JNI_TRUE;
    }
    if (v.error[0] == '\0') {
        shimmy_android_error(v.error, sizeof v.error, "%s", "Media validation failed.");
    }
    shimmy_android_jni_set_(env, meta, 2, v.error);
    return JNI_FALSE;
}

static inline jstring shimmy_android_jni_extract_(JNIEnv *env, jobjectArray paths, jstring stage,
                                                  jstring edition, jobject listener,
                                                  ShimmyAndroidExtractFn fn) {
    ShimmyAndroidExtractJob job;
    ShimmyAndroidProgress progress;
    char **media;
    size_t count = 0;
    char *stage_dir;
    char *expected;
    int ok;
    memset(&job, 0, sizeof job);
    memset(&progress, 0, sizeof progress);
    progress.env = env;
    progress.listener = listener;
    if (listener != NULL) {
        jclass type = SHIMMY_JNI_(env, GetObjectClass, listener);
        progress.on_progress = SHIMMY_JNI_(env, GetMethodID, type, "onProgress", "(ILjava/lang/String;)V");
        SHIMMY_JNI_(env, DeleteLocalRef, type);
        if (progress.on_progress == NULL) {
            return NULL;
        }
    }
    media = shimmy_android_jni_paths_(env, paths, &count);
    stage_dir = shimmy_android_jni_dup_(env, stage);
    expected = shimmy_android_jni_dup_(env, edition);
    if (media == NULL || stage_dir == NULL || expected == NULL) {
        shimmy_android_jni_free_paths_(media, count);
        free(stage_dir);
        free(expected);
        return SHIMMY_JNI0_(env, ExceptionCheck) ? NULL : SHIMMY_JNI_(env, NewStringUTF, "Out of memory.");
    }
    job.media_paths = (const char *const *)media;
    job.media_count = count;
    job.stage_dir = stage_dir;
    job.expected_edition = expected;
    job.progress = &progress;
    ok = fn(&job);
    shimmy_android_jni_free_paths_(media, count);
    free(stage_dir);
    free(expected);
    if (SHIMMY_JNI0_(env, ExceptionCheck)) {
        return NULL;
    }
    if (ok && !progress.stopped) {
        return NULL;
    }
    job.error[SHIMMY_ANDROID_TEXT_MAX - 1] = '\0';
    return SHIMMY_JNI_(env, NewStringUTF, job.error[0] ? job.error : "Media extraction failed.");
}

/*
 * Defines the JNI entry points of io.shimmy.installer.ShimmyNativeExtractor over two callbacks.
 * Use it once per native library.
 */
#define SHIMMY_ANDROID_EXTRACTOR(validate_fn, extract_fn)                                                \
    SHIMMY_ANDROID_EXTERN_C_ JNIEXPORT jboolean JNICALL                                                  \
    Java_io_shimmy_installer_ShimmyNativeExtractor_nativeValidateMedia(JNIEnv *env, jclass type,         \
                                                                       jstring path, jobjectArray meta)  \
    {                                                                                                    \
        (void)type;                                                                                      \
        return shimmy_android_jni_validate_(env, path, meta, (validate_fn));                             \
    }                                                                                                    \
    SHIMMY_ANDROID_EXTERN_C_ JNIEXPORT jstring JNICALL                                                   \
    Java_io_shimmy_installer_ShimmyNativeExtractor_nativeExtractMediaSet(                                \
        JNIEnv *env, jclass type, jobjectArray paths, jstring stage, jstring edition, jobject listener)  \
    {                                                                                                    \
        (void)type;                                                                                      \
        return shimmy_android_jni_extract_(env, paths, stage, edition, listener, (extract_fn));          \
    }

#endif /* SHIMMY_ANDROID_JNI_H */
