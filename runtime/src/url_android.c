/* SPDX-License-Identifier: MIT */
/* The link opener of a NativeActivity game, which holds no SDL activity: an ACTION_VIEW intent
 * started through JNI. */
#include "shimmy/runtime/url.h"

#include "host/host_env.h"
#include "url_rules.h"

#include <stddef.h>

/** The local references one call may hold. */
enum { URL_LOCAL_REFS = 8 };

/** Clears a Java exception and answers whether there was one. */
static bool threw(JNIEnv *env)
{
    if (!(*env)->ExceptionCheck(env)) {
        return false;
    }
    (*env)->ExceptionDescribe(env);
    (*env)->ExceptionClear(env);
    return true;
}

/** Answers android.net.Uri.parse(url), or NULL when Java fails. */
static jobject parsed_uri(JNIEnv *env, const char *url)
{
    jclass uri = (*env)->FindClass(env, "android/net/Uri");
    if (threw(env) || !uri) {
        return NULL;
    }
    jmethodID parse =
        (*env)->GetStaticMethodID(env, uri, "parse", "(Ljava/lang/String;)Landroid/net/Uri;");
    if (threw(env) || !parse) {
        return NULL;
    }
    jstring text = (*env)->NewStringUTF(env, url);
    if (threw(env) || !text) {
        return NULL;
    }
    jobject parsed = (*env)->CallStaticObjectMethod(env, uri, parse, text);
    return threw(env) ? NULL : parsed;
}

/** Answers a new ACTION_VIEW intent of url, or NULL when Java fails. */
static jobject view_intent(JNIEnv *env, const char *url)
{
    jobject parsed = parsed_uri(env, url);
    if (!parsed) {
        return NULL;
    }
    jclass intent = (*env)->FindClass(env, "android/content/Intent");
    if (threw(env) || !intent) {
        return NULL;
    }
    jmethodID make =
        (*env)->GetMethodID(env, intent, "<init>", "(Ljava/lang/String;Landroid/net/Uri;)V");
    if (threw(env) || !make) {
        return NULL;
    }
    jstring action = (*env)->NewStringUTF(env, "android.intent.action.VIEW");
    if (threw(env) || !action) {
        return NULL;
    }
    jobject view = (*env)->NewObject(env, intent, make, action, parsed);
    return threw(env) ? NULL : view;
}

/** Starts the intent of url on the Activity and answers whether Java took it. A phone without a
 * browser throws here. */
static bool start_view(JNIEnv *env, jobject activity, const char *url)
{
    jobject view = view_intent(env, url);
    if (!view) {
        return false;
    }
    jclass own = (*env)->GetObjectClass(env, activity);
    jmethodID start =
        (*env)->GetMethodID(env, own, "startActivity", "(Landroid/content/Intent;)V");
    if (threw(env) || !start) {
        return false;
    }
    (*env)->CallVoidMethod(env, activity, start, view);
    return !threw(env);
}

/** Runs start_view inside a local frame. */
static bool framed_view(JNIEnv *env, jobject activity, const char *url)
{
    if ((*env)->PushLocalFrame(env, URL_LOCAL_REFS) != JNI_OK) {
        (*env)->ExceptionClear(env);
        return false;
    }
    const bool started = start_view(env, activity, url);
    (void)(*env)->PopLocalFrame(env, NULL);
    return started;
}

/** Attaches the thread when Java does not know it, opens the link and detaches what it attached. */
static bool open_from_thread(JavaVM *vm, jobject activity, const char *url)
{
    JNIEnv *env = NULL;
    const jint found = (*vm)->GetEnv(vm, (void **)&env, JNI_VERSION_1_6);
    if (found == JNI_OK) {
        return framed_view(env, activity, url);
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
    const bool started = framed_view(env, activity, url);
    (void)(*vm)->DetachCurrentThread(vm);
    return started;
}

ShimmyOpenUrl shimmy_android_open_url(JavaVM *vm, jobject activity, const char *url)
{
    if (!shimmy_runtime_url_allowed(url)) {
        return SHIMMY_OPEN_URL_REFUSED;
    }
    if (shimmy_runtime_host_env_get(SHIMMY_RUNTIME_TESTBENCH_ENV, NULL)) {
        return SHIMMY_OPEN_URL_SKIPPED;
    }
    const bool hosted = vm && activity;
    return hosted && open_from_thread(vm, activity, url) ? SHIMMY_OPEN_URL_OPENED
                                                         : SHIMMY_OPEN_URL_FAILED;
}
