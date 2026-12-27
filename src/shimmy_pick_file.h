/* SPDX-License-Identifier: MIT */
/* The rules of the Android file picker apart from JNI, so a test can put a fake behind them. */
#ifndef SHIMMY_PICK_FILE_INTERNAL_H
#define SHIMMY_PICK_FILE_INTERNAL_H

#include "shimmy/pick_file.h"

/** What the Java side answered to a request for the picker. */
typedef enum {
    SHIMMY_PICK_JAVA_FAILED,
    SHIMMY_PICK_JAVA_OPENED,
    SHIMMY_PICK_JAVA_BUSY,
} ShimmyPickFileAnswer;

/** The calls into ShimmyPickFileActivity. */
typedef struct {
    void *context;
    ShimmyPickFileAnswer (*open)(void *context, const char *destination);
    /* The number Java holds, or a negative number when the call failed. */
    int (*state)(void *context);
} ShimmyPickFileJava;

ShimmyPickFileOpen shimmy_pick_file_open(const ShimmyPickFileJava *java, const char *destination);
ShimmyPickFileState shimmy_pick_file_state(const ShimmyPickFileJava *java);

#endif
