/* SPDX-License-Identifier: MIT */
/* The NativeActivity link opener against a Java VM that lives in this file: the test starts no JVM.
 * It compiles against the jni.h of the JDK. */
#include "shimmy/runtime/url.h"

#include "host/host_env.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL_misc.h>
#include <SDL3/SDL_video.h>

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            (void)fprintf(stderr, "%d failed %s\n", __LINE__, #expr);                              \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)

/* What the fake VM does and what reached it. */
static struct {
    const char *testbench;
    jint found;
    bool start_throws;
    bool threw;
    int attached, detached, pushed, popped, starts;
    char url[64];
    char action[64];
} k;

/* Stand ins for the Java objects: only their addresses matter. */
static int g_class, g_method, g_text, g_object, g_activity;

/* SDL of url.c, which this test never reaches. */
const char *SDL_GetCurrentVideoDriver(void)
{
    return NULL;
}

bool SDL_OpenURL(const char *url)
{
    (void)url;
    return false;
}

const char *shimmy_runtime_host_env_get(const char *name, void *userdata)
{
    (void)userdata;
    return strcmp(name, "SHIMMY_TESTBENCH") == 0 ? k.testbench : NULL;
}

static jclass JNICALL find_class(JNIEnv *env, const char *name)
{
    (void)env;
    (void)name;
    return (jclass)&g_class;
}

static jmethodID JNICALL method_id(JNIEnv *env, jclass type, const char *name, const char *sig)
{
    (void)env;
    (void)type;
    (void)name;
    (void)sig;
    return (jmethodID)&g_method;
}

static jstring JNICALL new_string(JNIEnv *env, const char *text)
{
    (void)env;
    char *kept = strncmp(text, "http", 4) == 0 ? k.url : k.action;
    const int length = snprintf(kept, sizeof k.url, "%s", text);
    CHECK(length >= 0 && (size_t)length < sizeof k.url);
    return (jstring)&g_text;
}

static jobject JNICALL call_static(JNIEnv *env, jclass type, jmethodID method, ...)
{
    (void)env;
    (void)type;
    (void)method;
    return (jobject)&g_object;
}

static jobject JNICALL new_object(JNIEnv *env, jclass type, jmethodID method, ...)
{
    (void)env;
    (void)type;
    (void)method;
    return (jobject)&g_object;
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
    (void)method;
    CHECK(object == (jobject)&g_activity);
    k.starts++;
    k.threw = k.start_throws;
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

static const struct JNINativeInterface_ k_natives = {
    .FindClass = find_class,
    .GetStaticMethodID = method_id,
    .GetMethodID = method_id,
    .NewStringUTF = new_string,
    .CallStaticObjectMethod = call_static,
    .NewObject = new_object,
    .GetObjectClass = object_class,
    .CallVoidMethod = call_void,
    .ExceptionCheck = exception_check,
    .ExceptionDescribe = exception_quiet,
    .ExceptionClear = exception_quiet,
    .PushLocalFrame = push_frame,
    .PopLocalFrame = pop_frame,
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

static ShimmyOpenUrl open_link(const char *url)
{
    return shimmy_android_open_url(&g_vm, (jobject)&g_activity, url);
}

static void a_link_starts_a_view_intent(void)
{
    memset(&k, 0, sizeof k);
    CHECK(open_link("https://itsmo.me/support") == SHIMMY_OPEN_URL_OPENED);
    CHECK(k.starts == 1 && strcmp(k.url, "https://itsmo.me/support") == 0);
    CHECK(strcmp(k.action, "android.intent.action.VIEW") == 0);
    CHECK(k.attached == 0 && k.detached == 0 && k.pushed == 1 && k.popped == 1);
}

static void a_detached_thread_is_attached_and_detached(void)
{
    memset(&k, 0, sizeof k);
    k.found = JNI_EDETACHED;
    CHECK(open_link("https://itsmo.me/attic") == SHIMMY_OPEN_URL_OPENED);
    CHECK(k.attached == 1 && k.detached == 1 && k.starts == 1);
}

static void a_phone_that_takes_no_link_fails(void)
{
    memset(&k, 0, sizeof k);
    k.start_throws = true;
    CHECK(open_link("https://itsmo.me/support") == SHIMMY_OPEN_URL_FAILED);
    CHECK(!k.threw && k.popped == 1);
    memset(&k, 0, sizeof k);
    k.found = JNI_EVERSION;
    CHECK(open_link("https://itsmo.me/support") == SHIMMY_OPEN_URL_FAILED);
    CHECK(k.starts == 0);
    CHECK(shimmy_android_open_url(NULL, (jobject)&g_activity, "https://itsmo.me") ==
          SHIMMY_OPEN_URL_FAILED);
    CHECK(shimmy_android_open_url(&g_vm, NULL, "https://itsmo.me") == SHIMMY_OPEN_URL_FAILED);
}

static void a_bad_link_and_a_testbench_run_start_nothing(void)
{
    memset(&k, 0, sizeof k);
    CHECK(open_link("file:///etc/passwd") == SHIMMY_OPEN_URL_REFUSED);
    CHECK(open_link(NULL) == SHIMMY_OPEN_URL_REFUSED);
    k.testbench = "1";
    CHECK(open_link("https://itsmo.me/support") == SHIMMY_OPEN_URL_SKIPPED);
    CHECK(k.starts == 0 && k.pushed == 0);
}

int main(void)
{
    a_link_starts_a_view_intent();
    a_detached_thread_is_attached_and_detached();
    a_phone_that_takes_no_link_fails();
    a_bad_link_and_a_testbench_run_start_nothing();
    return 0;
}
