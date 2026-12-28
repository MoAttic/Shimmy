// SPDX-License-Identifier: MIT
// A C++ game reads the public headers inside extern "C", since they are plain C23. Every header that
// needs no other library is here, so one that C++ cannot read fails the build.
extern "C" {
#include "shimmy/crash.h"
#include "shimmy/desktop.h"
#include "shimmy/dialog.h"
#include "shimmy/linux_backend.h"
#include "shimmy/manifest.h"
#include "shimmy/paths.h"
#include "shimmy/payload.h"
#include "shimmy/pick_file.h"
#include "shimmy/release.h"
#include "shimmy/render.h"
#include "shimmy/runtime/clock.h"
#include "shimmy/runtime/config.h"
#include "shimmy/runtime/cpu_budget.h"
#include "shimmy/runtime/files.h"
#include "shimmy/shimmy.h"
#include "shimmy/uninstall.h"
#include "shimmy/wizard.h"
}

int main()
{
    const bool opened = shimmy_android_pick_file_open(nullptr, nullptr, "media/original.bin") == SHIMMY_PICK_FILE_BUSY;
    const bool copied = shimmy_android_pick_file_state(nullptr, nullptr) == SHIMMY_PICK_FILE_COPIED;
    return opened && copied ? 0 : 1;
}
