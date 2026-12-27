/* SPDX-License-Identifier: MIT */
/* The part of the Emscripten HTML5 events a native test needs. The test defines the three setters. */
#ifndef SHIMMY_TEST_EMSCRIPTEN_HTML5_H
#define SHIMMY_TEST_EMSCRIPTEN_HTML5_H

#include <stdbool.h>

#define EMSCRIPTEN_EVENT_TARGET_DOCUMENT ((const char *)1)

typedef struct {
    int unused;
} EmscriptenMouseEvent;
typedef struct {
    int unused;
} EmscriptenKeyboardEvent;
typedef struct {
    int unused;
} EmscriptenTouchEvent;

typedef bool (*em_mouse_callback_func)(int, const EmscriptenMouseEvent *, void *);
typedef bool (*em_key_callback_func)(int, const EmscriptenKeyboardEvent *, void *);
typedef bool (*em_touch_callback_func)(int, const EmscriptenTouchEvent *, void *);

int emscripten_set_click_callback(const char *target, void *user, bool capture, em_mouse_callback_func callback);
int emscripten_set_keydown_callback(const char *target, void *user, bool capture, em_key_callback_func callback);
int emscripten_set_touchend_callback(const char *target, void *user, bool capture, em_touch_callback_func callback);

#endif
