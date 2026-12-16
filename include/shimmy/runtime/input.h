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

typedef struct {
    SDL_Gamepad *pad;
    ShimmyPrompt prompt;
    bool keys[SDL_SCANCODE_COUNT], buttons[SDL_GAMEPAD_BUTTON_COUNT];
    Uint32 mouse;
    float x, y, axes[SDL_GAMEPAD_AXIS_COUNT];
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
void shimmy_input_close(ShimmyInput *input);
#ifdef __cplusplus
}
#endif
#endif
