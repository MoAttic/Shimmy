/* SPDX-License-Identifier: MIT */
/* The picker calls with C linkage, as the Android library defines them. */
#include "shimmy/pick_file.h"

#include <stddef.h>

ShimmyPickFileOpen shimmy_android_pick_file_open(JavaVM *vm, jobject activity, const char *destination)
{
    return vm == NULL && activity == NULL && destination != NULL ? SHIMMY_PICK_FILE_BUSY
                                                                 : SHIMMY_PICK_FILE_UNAVAILABLE;
}

ShimmyPickFileState shimmy_android_pick_file_state(JavaVM *vm, jobject activity)
{
    return vm == NULL && activity == NULL ? SHIMMY_PICK_FILE_COPIED : SHIMMY_PICK_FILE_FAILED;
}
