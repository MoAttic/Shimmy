/* SPDX-License-Identifier: MIT */
/* The orientation request against a Java VM that lives in this file: the test starts no JVM. It
 * compiles against the jni.h of the JDK. */
#include "shimmy/runtime/orientation.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL_system.h>

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            (void)fprintf(stderr, "%d failed %s\n", __LINE__, #expr);                              \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)

/* What the fake VM does and what reached it. */
static struct {
    jint found;
    bool set_throws;
    bool threw;
    bool no_activity;
    int attached, detached, pushed, popped, calls, released;
    int request;
    char method[64];
} k;

/* Stand ins for the Java objects: only their addresses matter. */
static int g_class, g_method, g_activity;

static jmethodID JNICALL method_id(JNIEnv *env, jclass type, const char *name, const char *sig)
{
    (void)env;
    (void)type;
    CHECK(strcmp(sig, "(I)V") == 0);
    const int length = snprintf(k.method, sizeof k.method, "%s", name);
    CHECK(length >= 0 && (size_t)length < sizeof k.method);
    return (jmethodID)&g_method;
}

static jclass JNICALL object_class(JNIEnv *env, jobject object)
{
    (void)env;
    (void)object;
    return (jclass)&g_class;
}

static void JNICALL call_void(JNIEnv *env, jobject object, jmethodID method, ...)
{
    (void)env;
    CHECK(object == (jobject)&g_activity);
    (void)method; /* release builds compile the CHECK above away from nothing else */
    va_list args;
    va_start(args, method);
    k.request = va_arg(args, jint);
    va_end(args);
    k.calls++;
    k.threw = k.set_throws;
}

static jboolean JNICALL exception_check(JNIEnv *env)
{
    (void)env;
    return k.threw;
}

static void JNICALL exception_quiet(JNIEnv *env)
{
    (void)env;
    k.threw = false;
}

static jint JNICALL push_frame(JNIEnv *env, jint refs)
{
    (void)env;
    (void)refs;
    k.pushed++;
    return JNI_OK;
}

static jobject JNICALL pop_frame(JNIEnv *env, jobject result)
{
    (void)env;
    k.popped++;
    return result;
}

static void JNICALL release(JNIEnv *env, jobject object)
{
    (void)env;
    CHECK(object == (jobject)&g_activity);
    k.released++;
}

static const struct JNINativeInterface_ k_natives = {
    .GetMethodID = method_id,
    .GetObjectClass = object_class,
    .CallVoidMethod = call_void,
    .ExceptionCheck = exception_check,
    .ExceptionDescribe = exception_quiet,
    .ExceptionClear = exception_quiet,
    .PushLocalFrame = push_frame,
    .PopLocalFrame = pop_frame,
    .DeleteLocalRef = release,
};
static JNIEnv g_env = &k_natives;

static jint JNICALL get_env(JavaVM *vm, void **env, jint version)
{
    (void)vm;
    (void)version;
    if (k.found == JNI_OK) {
        *env = (void *)&g_env;
    }
    return k.found;
}

static jint JNICALL attach(JavaVM *vm, void **env, void *args)
{
    (void)vm;
    (void)args;
    k.attached++;
    *env = (void *)&g_env;
    return JNI_OK;
}

static jint JNICALL detach(JavaVM *vm)
{
    (void)vm;
    k.detached++;
    return JNI_OK;
}

static const struct JNIInvokeInterface_ k_invoke = {
    .GetEnv = get_env,
    .AttachCurrentThread = attach,
    .DetachCurrentThread = detach,
};
static JavaVM g_vm = &k_invoke;

/* SDL of the SDL game call. */
void *SDL_GetAndroidJNIEnv(void)
{
    return &g_env;
}

void *SDL_GetAndroidActivity(void)
{
    return k.no_activity ? NULL : &g_activity;
}

static void a_request_reaches_the_activity(void)
{
    memset(&k, 0, sizeof k);
    CHECK(shimmy_android_set_orientation(&g_vm, (jobject)&g_activity, 6));
    CHECK(k.calls == 1 && k.request == 6);
    CHECK(strcmp(k.method, "setRequestedOrientation") == 0);
    CHECK(k.attached == 0 && k.detached == 0 && k.pushed == 1 && k.popped == 1);
}

static void a_detached_thread_is_attached_and_detached(void)
{
    memset(&k, 0, sizeof k);
    k.found = JNI_EDETACHED;
    CHECK(shimmy_android_set_orientation(&g_vm, (jobject)&g_activity, 10));
    CHECK(k.attached == 1 && k.detached == 1 && k.request == 10);
}

static void a_failure_answers_false(void)
{
    memset(&k, 0, sizeof k);
    k.set_throws = true;
    CHECK(!shimmy_android_set_orientation(&g_vm, (jobject)&g_activity, 5));
    CHECK(!k.threw && k.popped == 1);
    memset(&k, 0, sizeof k);
    k.found = JNI_EVERSION;
    CHECK(!shimmy_android_set_orientation(&g_vm, (jobject)&g_activity, 5));
    CHECK(!shimmy_android_set_orientation(NULL, (jobject)&g_activity, 5));
    CHECK(!shimmy_android_set_orientation(&g_vm, NULL, 5));
    CHECK(k.calls == 0);
}

static void an_sdl_game_asks_its_own_activity(void)
{
    memset(&k, 0, sizeof k);
    CHECK(shimmy_android_request_orientation(13));
    CHECK(k.calls == 1 && k.request == 13 && k.released == 1);
    memset(&k, 0, sizeof k);
    k.no_activity = true;
    CHECK(!shimmy_android_request_orientation(13));
    CHECK(k.calls == 0);
}

int main(void)
{
    a_request_reaches_the_activity();
    a_detached_thread_is_attached_and_detached();
    a_failure_answers_false();
    an_sdl_game_asks_its_own_activity();
    return 0;
}
