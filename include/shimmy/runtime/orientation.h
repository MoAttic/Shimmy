/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_RUNTIME_ORIENTATION_H
#define SHIMMY_RUNTIME_ORIENTATION_H

/* Asks Android how a game Activity stands, while the game runs. The request is one of the
 * screenOrientation constants of android.content.pm.ActivityInfo, and Android holds it until the
 * next one. The manifest of a game APK starts every game at sensorLandscape.
 *
 *   SDL game               shimmy_android_request_orientation
 *   NativeActivity game    shimmy_android_set_orientation
 *
 * Link shimmy_runtime. Only an Android build has these calls: a PC port turns its own picture. */

#ifdef __ANDROID__
#include <jni.h>
#include <stdbool.h>

/** Asks the Activity for a request. It may come from any thread. A missing VM or Activity and a
 * Java failure answer false.
 *
 *   NativeActivity: app->activity->vm, app->activity->clazz */
bool shimmy_android_set_orientation(JavaVM *vm, jobject activity, int request);

/** Asks the SDL Activity for a request, from a thread SDL knows. Answers false without one. */
bool shimmy_android_request_orientation(int request);
#endif

#endif
