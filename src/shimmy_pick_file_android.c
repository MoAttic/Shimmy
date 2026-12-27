/* SPDX-License-Identifier: MIT */
/* The JNI calls from a game thread into io.shimmy.installer.ShimmyPickFileActivity. */
#include "shimmy_pick_file.h"

#include <stddef.h>

/** The local references one call may hold. */
enum { PICK_LOCAL_REFS = 8 };

/** The Java VM of the game and its Activity. */
typedef struct {
    JavaVM *vm;
    jobject activity;
} PickTarget;

/** One call: the environment of this thread and whether the call attached the thread. */
typedef struct {
    JNIEnv *env;
    bool attached;
} PickThread;

/** Attaches the thread when Java does not know it and opens a local frame. */
static bool enter(const PickTarget *target, PickThread *thread)
{
    if (!target->vm || !target->activity) {
        return false;
    }
    JavaVM *vm = target->vm;
    thread->attached = false;
    const jint found = (*vm)->GetEnv(vm, (void **)&thread->env, JNI_VERSION_1_6);
    if (found == JNI_EDETACHED) {
        if ((*vm)->AttachCurrentThread(vm, &thread->env, NULL) != JNI_OK) {
            return false;
        }
        thread->attached = true;
    } else if (found != JNI_OK) {
        return false;
    }
    if ((*thread->env)->PushLocalFrame(thread->env, PICK_LOCAL_REFS) != JNI_OK) {
        (*thread->env)->ExceptionClear(thread->env);
        if (thread->attached) {
            (void)(*vm)->DetachCurrentThread(vm);
        }
        return false;
    }
    return true;
}

/** Drops the local frame and detaches a thread that enter attached. */
static void leave(const PickTarget *target, const PickThread *thread)
{
    JNIEnv *env = thread->env;
    (void)(*env)->PopLocalFrame(env, NULL);
    if (thread->attached) {
        (void)(*target->vm)->DetachCurrentThread(target->vm);
    }
}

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

/** A thread the game started sees only system classes through FindClass, so the Activity's own class
 * loader finds the picker. Answers NULL when Java fails. */
static jclass picker_class(JNIEnv *env, jobject activity)
{
    jclass activity_class = (*env)->GetObjectClass(env, activity);
    jclass class_class = (*env)->GetObjectClass(env, activity_class);
    jmethodID get_loader =
        (*env)->GetMethodID(env, class_class, "getClassLoader", "()Ljava/lang/ClassLoader;");
    if (threw(env) || !get_loader) {
        return NULL;
    }
    jobject loader = (*env)->CallObjectMethod(env, activity_class, get_loader);
    if (threw(env) || !loader) {
        return NULL;
    }
    jmethodID load = (*env)->GetMethodID(env, (*env)->GetObjectClass(env, loader), "loadClass",
                                         "(Ljava/lang/String;)Ljava/lang/Class;");
    if (threw(env) || !load) {
        return NULL;
    }
    jstring name = (*env)->NewStringUTF(env, "io.shimmy.installer.ShimmyPickFileActivity");
    if (threw(env) || !name) {
        return NULL;
    }
    jobject picker = (*env)->CallObjectMethod(env, loader, load, name);
    return threw(env) ? NULL : (jclass)picker;
}

/** Asks ShimmyPickFileActivity.open to start the picker for one destination. */
static ShimmyPickFileAnswer call_open(JNIEnv *env, jobject activity, const char *destination)
{
    jclass picker = picker_class(env, activity);
    if (!picker) {
        return SHIMMY_PICK_JAVA_FAILED;
    }
    jmethodID open =
        (*env)->GetStaticMethodID(env, picker, "open", "(Landroid/app/Activity;Ljava/lang/String;)Z");
    if (threw(env) || !open) {
        return SHIMMY_PICK_JAVA_FAILED;
    }
    jstring path = (*env)->NewStringUTF(env, destination);
    if (threw(env) || !path) {
        return SHIMMY_PICK_JAVA_FAILED;
    }
    const jboolean opened = (*env)->CallStaticBooleanMethod(env, picker, open, activity, path);
    if (threw(env)) {
        return SHIMMY_PICK_JAVA_FAILED;
    }
    return opened ? SHIMMY_PICK_JAVA_OPENED : SHIMMY_PICK_JAVA_BUSY;
}

/** The open call of ShimmyPickFileJava. */
static ShimmyPickFileAnswer java_open(void *context, const char *destination)
{
    const PickTarget *target = context;
    PickThread thread;
    if (!enter(target, &thread)) {
        return SHIMMY_PICK_JAVA_FAILED;
    }
    const ShimmyPickFileAnswer answer = call_open(thread.env, target->activity, destination);
    leave(target, &thread);
    return answer;
}

/** Calls ShimmyPickFileActivity.state, or answers -1. */
static int call_state(JNIEnv *env, jobject activity)
{
    jclass picker = picker_class(env, activity);
    if (!picker) {
        return -1;
    }
    jmethodID state = (*env)->GetStaticMethodID(env, picker, "state", "()I");
    if (threw(env) || !state) {
        return -1;
    }
    const jint value = (*env)->CallStaticIntMethod(env, picker, state);
    return threw(env) ? -1 : (int)value;
}

/** The state call of ShimmyPickFileJava. */
static int java_state(void *context)
{
    const PickTarget *target = context;
    PickThread thread;
    if (!enter(target, &thread)) {
        return -1;
    }
    const int state = call_state(thread.env, target->activity);
    leave(target, &thread);
    return state;
}

ShimmyPickFileOpen shimmy_android_pick_file_open(JavaVM *vm, jobject activity, const char *destination)
{
    PickTarget target = {vm, activity};
    const ShimmyPickFileJava java = {&target, java_open, java_state};
    return shimmy_pick_file_open(&java, destination);
}

ShimmyPickFileState shimmy_android_pick_file_state(JavaVM *vm, jobject activity)
{
    PickTarget target = {vm, activity};
    const ShimmyPickFileJava java = {&target, java_open, java_state};
    return shimmy_pick_file_state(&java);
}
