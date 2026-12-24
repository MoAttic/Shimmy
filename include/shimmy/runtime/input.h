/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_RUNTIME_INPUT_H
#define SHIMMY_RUNTIME_INPUT_H
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <SDL3/SDL.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef enum {
    SHIMMY_KEYBOARD,
    SHIMMY_GAMEPAD,
    SHIMMY_XBOX,
    SHIMMY_PLAYSTATION,
    SHIMMY_NINTENDO
} ShimmyPrompt;

/* A finger on the screen. x and y run from 0 to 1 across the window. */
typedef struct {
    SDL_FingerID id;
    float x, y;
} ShimmyTouch;
#define SHIMMY_TOUCH_MAX 10

typedef struct {
    SDL_Gamepad *pad;
    ShimmyPrompt prompt;
    bool keys[SDL_SCANCODE_COUNT], buttons[SDL_GAMEPAD_BUTTON_COUNT];
    Uint32 mouse;
    float x, y, axes[SDL_GAMEPAD_AXIS_COUNT];
    float dx, dy; /* mouse motion since the last shimmy_input_take_motion */
    ShimmyTouch touches[SHIMMY_TOUCH_MAX];
    int touch_count;
} ShimmyInput;

/* Bind any combination. Use UNKNOWN, zero and INVALID for unused slots. */
typedef struct {
    SDL_Scancode key;
    Uint8 mouse;
    SDL_GamepadButton button;
} ShimmyBinding;

void shimmy_input_open(ShimmyInput *input);
void shimmy_input_event(ShimmyInput *input, const SDL_Event *event);
bool shimmy_input_down(const ShimmyInput *input, ShimmyBinding binding);
/* Hides the pointer and reports motion only. A browser grants its pointer lock on the next click or
 * key, and the player leaves it with Escape. */
bool shimmy_input_capture(SDL_Window *window, bool enable);
/* Returns the mouse motion gathered since the last call and starts again from zero. */
void shimmy_input_take_motion(ShimmyInput *input, float *dx, float *dy);
void shimmy_input_close(ShimmyInput *input);
#ifdef __cplusplus
}
#endif
#endif
