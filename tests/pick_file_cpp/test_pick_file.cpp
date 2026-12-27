// SPDX-License-Identifier: MIT
// A C++ caller of the picker header with no wrapper of its own.
#include "shimmy/pick_file.h"

int main()
{
    const bool opened = shimmy_android_pick_file_open(nullptr, nullptr, "media/original.bin") == SHIMMY_PICK_FILE_BUSY;
    const bool copied = shimmy_android_pick_file_state(nullptr, nullptr) == SHIMMY_PICK_FILE_COPIED;
    return opened && copied ? 0 : 1;
}
