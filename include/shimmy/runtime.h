/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_RUNTIME_H
#define SHIMMY_RUNTIME_H
/* The host initializes SDL video, audio and gamepad, dispatches events
 * and closes these resources before SDL_Quit. */
#include "runtime/video.h"
#include "runtime/audio.h"
#include "runtime/input.h"
#include "runtime/clock.h"
#include "runtime/files.h"
#include "runtime/config.h"
#include "runtime/cpu_budget.h"
#include "runtime/ui_layout.h"
#endif
