/* SPDX-License-Identifier: MIT */

#include "shimmy/runtime/input.h"

#include <string.h>

/* SDL's pad types and face buttons pass to MoTech as they are, so their values must agree. */
#define SAME(sdl, motech) _Static_assert((int)(sdl) == (int)(motech), #sdl " differs from " #motech)
SAME(SDL_GAMEPAD_TYPE_UNKNOWN, MOTECH_PAD_UNKNOWN);
SAME(SDL_GAMEPAD_TYPE_STANDARD, MOTECH_PAD_STANDARD);
SAME(SDL_GAMEPAD_TYPE_XBOX360, MOTECH_PAD_XBOX360);
SAME(SDL_GAMEPAD_TYPE_XBOXONE, MOTECH_PAD_XBOXONE);
SAME(SDL_GAMEPAD_TYPE_PS3, MOTECH_PAD_PS3);
SAME(SDL_GAMEPAD_TYPE_PS4, MOTECH_PAD_PS4);
SAME(SDL_GAMEPAD_TYPE_PS5, MOTECH_PAD_PS5);
SAME(SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO, MOTECH_PAD_NINTENDO_PRO);
SAME(SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT, MOTECH_PAD_JOYCON_LEFT);
SAME(SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT, MOTECH_PAD_JOYCON_RIGHT);
SAME(SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR, MOTECH_PAD_JOYCON_PAIR);
SAME(SDL_GAMEPAD_BUTTON_SOUTH, MOTECH_SEAT_FACE_SOUTH);
SAME(SDL_GAMEPAD_BUTTON_EAST, MOTECH_SEAT_FACE_EAST);
SAME(SDL_GAMEPAD_BUTTON_WEST, MOTECH_SEAT_FACE_WEST);
SAME(SDL_GAMEPAD_BUTTON_NORTH, MOTECH_SEAT_FACE_NORTH);

/** Pointer button count of the mouse mask and stick travel that counts as use. */
enum { MOUSE_BUTTON_MAX = 32, AXIS_PROMPT_DEADZONE = 8000 };

/* A stick reaches one step further below zero than above it. */
static const float AXIS_FULL_NEGATIVE = 32768.f;
static const float AXIS_FULL_POSITIVE = 32767.f;

/** Opens one pad and reads its profile from the controller table. A pad of a type the table does
 * not know stays closed. */
static void open_pad(ShimmyInput *input, SDL_JoystickID id) {
    SDL_Gamepad *pad = SDL_OpenGamepad(id);
    if (!pad) {
        SDL_LogError(SDL_LOG_CATEGORY_INPUT, "Gamepad %u did not open: %s", (unsigned)id,
                     SDL_GetError());
        return;
    }
    SDL_GamepadType kind = SDL_GetGamepadType(pad);
    int type = (int)kind;
    if (motech_controller_resolve(SDL_GetGamepadVendor(pad), SDL_GetGamepadProduct(pad), type,
                                  &input->controller) != MOTECH_OK) {
        SDL_LogError(SDL_LOG_CATEGORY_INPUT, "Gamepad %u has unknown pad type %d", (unsigned)id,
                     type);
        SDL_CloseGamepad(pad);
        return;
    }
    input->pad = pad;
}

/** Opens the first listed pad that the controller table knows. */
static void find_pad(ShimmyInput *input) {
    int count = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&count);
    for (int i = 0; i < count && !input->pad; i++) {
        open_pad(input, ids[i]);
    }
    SDL_free(ids);
}

void shimmy_input_open(ShimmyInput *input) {
    *input = (ShimmyInput){0};
    find_pad(input);
}

void shimmy_input_close(ShimmyInput *input) {
    if (input->pad) {
        SDL_CloseGamepad(input->pad);
    }
    *input = (ShimmyInput){0};
}

/** Adds, moves or removes one finger in order of arrival. */
static void touch(ShimmyInput *input, const SDL_TouchFingerEvent *finger, bool down) {
    int i = 0;
    while (i < input->touch_count && input->touches[i].id != finger->fingerID) {
        i++;
    }
    if (!down) {
        /* The later fingers move up, so the order stays the order of arrival. */
        if (i < input->touch_count) {
            input->touch_count--;
            memmove(&input->touches[i], &input->touches[i + 1],
                    (size_t)(input->touch_count - i) * sizeof input->touches[0]);
        }
        return;
    }
    if (i == SHIMMY_TOUCH_MAX) {
        return;
    }
    if (i == input->touch_count) {
        input->touch_count++;
    }
    input->touches[i] = (ShimmyTouch){finger->fingerID, finger->x, finger->y};
}

bool shimmy_input_capture(SDL_Window *window, bool enable) {
    return SDL_SetWindowRelativeMouseMode(window, enable);
}

void shimmy_input_take_motion(ShimmyInput *input, float *dx, float *dy) {
    *dx = input->dx;
    *dy = input->dy;
    input->dx = input->dy = 0;
}

/** Forgets the removed pad and opens another one. */
static void pad_removed(ShimmyInput *input) {
    SDL_CloseGamepad(input->pad);
    input->pad = NULL;
    input->controller = (MoTechControllerProfile){0};
    memset(input->buttons, 0, sizeof input->buttons);
    memset(input->axes, 0, sizeof input->axes);
    input->prompt = MOTECH_PROMPT_KEYBOARD;
    find_pad(input);
}

/** Records a stick or trigger position and marks the pad as used past the dead zone. */
static void pad_axis(ShimmyInput *input, const SDL_GamepadAxisEvent *axis) {
    float full = axis->value < 0 ? AXIS_FULL_NEGATIVE : AXIS_FULL_POSITIVE;
    input->axes[axis->axis] = (float)axis->value / full;
    if (SDL_abs(axis->value) > AXIS_PROMPT_DEADZONE) {
        input->prompt = input->controller.family;
    }
}

/** Records a button of the open pad and marks the pad as used. */
static void pad_button(ShimmyInput *input, SDL_JoystickID id, const SDL_Event *e) {
    if (id && id == e->gbutton.which && e->gbutton.button < SDL_GAMEPAD_BUTTON_COUNT) {
        input->buttons[e->gbutton.button] = e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
        input->prompt = input->controller.family;
    }
}

/** Handles the events of the open pad. */
static void gamepad_event(ShimmyInput *input, const SDL_Event *e) {
    SDL_JoystickID id = input->pad ? SDL_GetGamepadID(input->pad) : 0;
    switch (e->type) {
    case SDL_EVENT_GAMEPAD_ADDED:
        if (!input->pad) {
            open_pad(input, e->gdevice.which);
        }
        break;
    case SDL_EVENT_GAMEPAD_REMOVED:
        if (id && id == e->gdevice.which) {
            pad_removed(input);
        }
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        pad_button(input, id, e);
        break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        if (id && id == e->gaxis.which && e->gaxis.axis < SDL_GAMEPAD_AXIS_COUNT) {
            pad_axis(input, &e->gaxis);
        }
        break;
    default:
        break;
    }
}

/** Records a mouse button in the held mask. */
static void mouse_button(ShimmyInput *input, const SDL_Event *e) {
    if (e->button.button && e->button.button <= MOUSE_BUTTON_MAX) {
        Uint32 mask = 1u << (e->button.button - 1u);
        if (e->type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
            input->mouse |= mask;
        } else {
            input->mouse &= ~mask;
        }
    }
    input->prompt = MOTECH_PROMPT_KEYBOARD;
}

/** Handles keyboard, mouse and window focus events. */
static void desktop_event(ShimmyInput *input, const SDL_Event *e) {
    switch (e->type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        if ((unsigned)e->key.scancode < SDL_SCANCODE_COUNT) {
            input->keys[e->key.scancode] = e->type == SDL_EVENT_KEY_DOWN;
        }
        input->prompt = MOTECH_PROMPT_KEYBOARD;
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        mouse_button(input, e);
        break;
    case SDL_EVENT_MOUSE_MOTION:
        input->x = e->motion.x;
        input->y = e->motion.y;
        input->dx += e->motion.xrel;
        input->dy += e->motion.yrel;
        input->prompt = MOTECH_PROMPT_KEYBOARD;
        break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        memset(input->keys, 0, sizeof input->keys);
        input->mouse = 0;
        input->touch_count = 0;
        break;
    default:
        break;
    }
}

/** Handles the events of the touch screen. */
static void touch_event(ShimmyInput *input, const SDL_Event *e) {
    switch (e->type) {
    case SDL_EVENT_FINGER_DOWN:
    case SDL_EVENT_FINGER_MOTION:
        touch(input, &e->tfinger, true);
        break;
    case SDL_EVENT_FINGER_UP:
    case SDL_EVENT_FINGER_CANCELED:
        touch(input, &e->tfinger, false);
        break;
    default:
        break;
    }
}

void shimmy_input_event(ShimmyInput *input, const SDL_Event *e) {
    gamepad_event(input, e);
    desktop_event(input, e);
    touch_event(input, e);
}

bool shimmy_input_meaning(const ShimmyInput *input, SDL_GamepadButton button,
                          MoTechSeatSemantic *out) {
    if (!input->pad) {
        return SDL_SetError("No gamepad is open");
    }
    /* SDL names face buttons by their place, so MoTech swaps nothing. */
    if (motech_controller_resolve_confirm(&input->controller, MOTECH_CONTROLLER_BUTTONS_POSITIONAL,
                                          (MoTechSeatFace)button, out) != MOTECH_OK) {
        return SDL_SetError("Button %d is not a face button", (int)button);
    }
    return true;
}

bool shimmy_input_down(const ShimmyInput *input, ShimmyBinding b) {
    bool key = b.key > 0 && b.key < SDL_SCANCODE_COUNT && input->keys[b.key];
    bool mouse =
        b.mouse && b.mouse <= MOUSE_BUTTON_MAX && (input->mouse & (1u << (b.mouse - 1u)));
    bool button = (unsigned)b.button < SDL_GAMEPAD_BUTTON_COUNT && input->buttons[b.button];
    return key || mouse || button;
}
