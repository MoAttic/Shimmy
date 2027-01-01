/* SPDX-License-Identifier: MIT */
/* Activity.setRequestedOrientation, called through JNI for both kinds of game Activity. */
#include "shimmy/runtime/orientation.h"

#include <stddef.h>

#include <SDL3/SDL_system.h>

/** The local references one call may hold. */
enum { ORIENTATION_LOCAL_REFS = 2 };

/** Calls setRequestedOrientation and answers whether Java took it. */
static bool ask(JNIEnv *env, jobject activity, int request)
{
    if ((*env)->PushLocalFrame(env, ORIENTATION_LOCAL_REFS) != JNI_OK) {
        (*env)->ExceptionClear(env);
        return false;
    }
    jclass own = (*env)->GetObjectClass(env, activity);
    jmethodID set = (*env)->GetMethodID(env, own, "setRequestedOrientation", "(I)V");
    if (!(*env)->ExceptionCheck(env) && set) {
        (*env)->CallVoidMethod(env, activity, set, (jint)request);
    }
    const bool taken = !(*env)->ExceptionCheck(env) && set;
    if (!taken) {
        (*env)->ExceptionDescribe(env);
        (*env)->ExceptionClear(env);
    }
    (void)(*env)->PopLocalFrame(env, NULL);
    return taken;
}

bool shimmy_android_set_orientation(JavaVM *vm, jobject activity, int request)
{
    if (!vm || !activity) {
        return false;
    }
    JNIEnv *env = NULL;
    const jint found = (*vm)->GetEnv(vm, (void **)&env, JNI_VERSION_1_6);
    if (found == JNI_OK) {
        return ask(env, activity, request);
    }
    /* The NDK takes a JNIEnv ** here and the jni.h of a JDK takes a void **. */
    if (found != JNI_EDETACHED ||
        (*vm)->AttachCurrentThread(
            vm,
            _Generic((*vm)->AttachCurrentThread,
                jint (*)(JavaVM *, void **, void *): (void **)&env,
                default: &env),
            NULL) != JNI_OK) {
        return false;
    }
    const bool taken = ask(env, activity, request);
    (void)(*vm)->DetachCurrentThread(vm);
    return taken;
}

bool shimmy_android_request_orientation(int request)
{
    JNIEnv *env = (JNIEnv *)SDL_GetAndroidJNIEnv();
    jobject activity = (jobject)SDL_GetAndroidActivity();
    if (!env || !activity) {
        return false;
    }
    const bool taken = ask(env, activity, request);
    (*env)->DeleteLocalRef(env, activity);
    return taken;
}
