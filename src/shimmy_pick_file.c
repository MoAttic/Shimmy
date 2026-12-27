/* SPDX-License-Identifier: MIT */
#include "shimmy_pick_file.h"

#include <stddef.h>
#include <string.h>

/** One part of a path between slashes: not empty, not "." and not "..". */
static bool part_ok(const char *part, size_t len)
{
    if (len == 0) {
        return false;
    }
    return strncmp(part, "..", len) != 0 || len > strlen("..");
}

/** True for a character that is the same byte in ASCII and in JNI text. */
static bool printable_ascii(char c)
{
    return c >= ' ' && c <= '~';
}

/** A relative path that stays under the folder it starts in. ASCII keeps it the same in JNI. */
static bool destination_ok(const char *path)
{
    if (!path) {
        return false;
    }
    const char *part = path;
    const char *at = path;
    for (; *at != '\0'; at++) {
        if (!printable_ascii(*at)) {
            return false;
        }
        if (*at == '/') {
            if (!part_ok(part, (size_t)(at - part))) {
                return false;
            }
            part = at + 1;
        }
    }
    return part_ok(part, (size_t)(at - part));
}

/** Refuses a bad destination, then asks Java for the picker. */
ShimmyPickFileOpen shimmy_pick_file_open(const ShimmyPickFileJava *java, const char *destination)
{
    if (!destination_ok(destination)) {
        return SHIMMY_PICK_FILE_BAD_DESTINATION;
    }
    switch (java->open(java->context, destination)) {
    case SHIMMY_PICK_JAVA_OPENED:
        return SHIMMY_PICK_FILE_OPENED;
    case SHIMMY_PICK_JAVA_BUSY:
        return SHIMMY_PICK_FILE_BUSY;
    case SHIMMY_PICK_JAVA_FAILED:
        break;
    }
    return SHIMMY_PICK_FILE_UNAVAILABLE;
}

/** Reads the Java number. A failed call or an unknown number is a failed pick. */
ShimmyPickFileState shimmy_pick_file_state(const ShimmyPickFileJava *java)
{
    const int state = java->state(java->context);
    if (state < SHIMMY_PICK_FILE_IDLE || state > SHIMMY_PICK_FILE_FAILED) {
        return SHIMMY_PICK_FILE_FAILED;
    }
    return (ShimmyPickFileState)state;
}
