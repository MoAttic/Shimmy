/* SPDX-License-Identifier: MIT */

#include "shimmy/runtime/input.h"

#include <string.h>

static ShimmyPrompt family(SDL_Gamepad *pad) {
    switch (SDL_GetGamepadType(pad)) {
    case SDL_GAMEPAD_TYPE_XBOX360:
    case SDL_GAMEPAD_TYPE_XBOXONE:
        return SHIMMY_XBOX;
    case SDL_GAMEPAD_TYPE_PS3:
    case SDL_GAMEPAD_TYPE_PS4:
    case SDL_GAMEPAD_TYPE_PS5:
        return SHIMMY_PLAYSTATION;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
        return SHIMMY_NINTENDO;
    default:
        return SHIMMY_GAMEPAD;
    }
}

static void find_pad(ShimmyInput *input) {
    int count = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&count);
    for (int i = 0; i < count && !input->pad; i++)
        input->pad = SDL_OpenGamepad(ids[i]);
    SDL_free(ids);
}

void shimmy_input_open(ShimmyInput *input) {
    *input = (ShimmyInput){0};
    find_pad(input);
}

void shimmy_input_close(ShimmyInput *input) {
    if (input->pad)
        SDL_CloseGamepad(input->pad);
    *input = (ShimmyInput){0};
}

void shimmy_input_event(ShimmyInput *input, const SDL_Event *e) {
    SDL_JoystickID id = input->pad ? SDL_GetGamepadID(input->pad) : 0;
    switch (e->type) {
    case SDL_EVENT_GAMEPAD_ADDED:
        if (!input->pad)
            input->pad = SDL_OpenGamepad(e->gdevice.which);
        break;
    case SDL_EVENT_GAMEPAD_REMOVED:
        if (id && id == e->gdevice.which) {
            SDL_CloseGamepad(input->pad);
            input->pad = NULL;
            memset(input->buttons, 0, sizeof input->buttons);
            memset(input->axes, 0, sizeof input->axes);
            input->prompt = SHIMMY_KEYBOARD;
            find_pad(input);
        }
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        if (id && id == e->gbutton.which && e->gbutton.button < SDL_GAMEPAD_BUTTON_COUNT) {
            input->buttons[e->gbutton.button] = e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
            input->prompt = family(input->pad);
        }
        break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        if (id && id == e->gaxis.which && e->gaxis.axis < SDL_GAMEPAD_AXIS_COUNT) {
            input->axes[e->gaxis.axis] = (float)e->gaxis.value / (e->gaxis.value < 0 ? 32768.f : 32767.f);
            if (SDL_abs(e->gaxis.value) > 8000)
                input->prompt = family(input->pad);
        }
        break;
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        if ((unsigned)e->key.scancode < SDL_SCANCODE_COUNT)
            input->keys[e->key.scancode] = e->type == SDL_EVENT_KEY_DOWN;
        input->prompt = SHIMMY_KEYBOARD;
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (e->button.button && e->button.button <= 32) {
            Uint32 mask = 1u << (e->button.button - 1);
            if (e->type == SDL_EVENT_MOUSE_BUTTON_DOWN)
                input->mouse |= mask;
            else
                input->mouse &= ~mask;
        }
        input->prompt = SHIMMY_KEYBOARD;
        break;
    case SDL_EVENT_MOUSE_MOTION:
        input->x = e->motion.x;
        input->y = e->motion.y;
        input->prompt = SHIMMY_KEYBOARD;
        break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        memset(input->keys, 0, sizeof input->keys);
        input->mouse = 0;
        break;
    default:
        break;
    }
}

bool shimmy_input_down(const ShimmyInput *input, ShimmyBinding b) {
    return (b.key > 0 && b.key < SDL_SCANCODE_COUNT && input->keys[b.key]) ||
           (b.mouse && b.mouse <= 32 && (input->mouse & (1u << (b.mouse - 1)))) ||
           ((unsigned)b.button < SDL_GAMEPAD_BUTTON_COUNT && input->buttons[b.button]);
}
