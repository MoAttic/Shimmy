/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_PICK_FILE_H
#define SHIMMY_PICK_FILE_H

/*
 * The Android file picker of a game APK. The player picks one file in the system picker and its bytes
 * are copied, unchanged and unread, to a path the port names under the app's filesDir. The kit does
 * not look at the file: the game checks and unpacks its own data.
 *
 * Link shimmy_pick_file. Call shimmy_android_pick_file_open, then poll until the state leaves
 * SHIMMY_PICK_FILE_PENDING. Both calls may come from any thread.
 *
 *   NativeActivity: app->activity->vm, app->activity->clazz
 *   SDL3:           the VM of SDL_GetAndroidJNIEnv(), SDL_GetAndroidActivity()
 *
 * The destination appears only when the whole file is copied, and it replaces an older file there.
 * A cancelled or failed pick leaves an older file as it was. When Android ends the process while the
 * picker is open, the next run reads SHIMMY_PICK_FILE_IDLE and the copy may still arrive, so a game
 * looks for its file before it asks for one.
 */

#ifdef __ANDROID__
#include <jni.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

/** What the call that opens the picker did. */
typedef enum {
    SHIMMY_PICK_FILE_OPENED,
    /* The destination is not a relative path of printable ASCII with no empty, "." or ".." part. */
    SHIMMY_PICK_FILE_BAD_DESTINATION,
    /* An earlier pick is still pending. */
    SHIMMY_PICK_FILE_BUSY,
    /* There is no Activity, or Java refused the call. */
    SHIMMY_PICK_FILE_UNAVAILABLE,
} ShimmyPickFileOpen;

/** Where the last pick stands. ShimmyPickFileActivity.java holds the same numbers. */
typedef enum {
    SHIMMY_PICK_FILE_IDLE,
    SHIMMY_PICK_FILE_PENDING,
    SHIMMY_PICK_FILE_COPIED,
    SHIMMY_PICK_FILE_CANCELLED,
    /* The copy failed, or Java could not be asked. */
    SHIMMY_PICK_FILE_FAILED,
} ShimmyPickFileState;

#ifdef __ANDROID__
/** Opens the picker. The destination is relative to filesDir, such as "media/original.bin". */
ShimmyPickFileOpen shimmy_android_pick_file_open(JavaVM *vm, jobject activity, const char *destination);

/** Answers where the last pick stands. */
ShimmyPickFileState shimmy_android_pick_file_state(JavaVM *vm, jobject activity);
#endif

#ifdef __cplusplus
}
#endif

#endif
