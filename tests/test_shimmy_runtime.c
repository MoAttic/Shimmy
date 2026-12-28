/* SPDX-License-Identifier: MIT */
/* The part of the runtime that needs no device: input events. test_shimmy_runtime_devices.c and test_shimmy_runtime_files.c cover the rest. */
#include "shimmy/runtime.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            (void)fprintf(stderr, "%d failed %s\n", __LINE__, #expr);                                    \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)

static void input(void) {
    ShimmyInput in = {0};
    ShimmyBinding jump = {SDL_SCANCODE_SPACE, SDL_BUTTON_LEFT, SDL_GAMEPAD_BUTTON_SOUTH};
    SDL_Event e = {0};
    e.type = SDL_EVENT_KEY_DOWN;
    e.key.scancode = jump.key;
    shimmy_input_event(&in, &e);
    CHECK(shimmy_input_down(&in, jump) && in.prompt == MOTECH_PROMPT_KEYBOARD);
    /* With no open pad a face button has no meaning. */
    MoTechSeatSemantic meaning = MOTECH_SEAT_ACTION;
    CHECK(!shimmy_input_meaning(&in, SDL_GAMEPAD_BUTTON_SOUTH, &meaning));
    CHECK(meaning == MOTECH_SEAT_ACTION);
    e.type = SDL_EVENT_KEY_UP;
    shimmy_input_event(&in, &e);
    CHECK(!shimmy_input_down(&in, jump));
    e.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    e.button.button = jump.mouse;
    shimmy_input_event(&in, &e);
    CHECK(shimmy_input_down(&in, jump));
    e.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    shimmy_input_event(&in, &e);
    CHECK(!shimmy_input_down(&in, jump));
    /* A button of a gamepad that is not open changes nothing. */
    e.type = SDL_EVENT_GAMEPAD_BUTTON_DOWN;
    e.gbutton.which = 1;
    e.gbutton.button = (Uint8)jump.button;
    shimmy_input_event(&in, &e);
    CHECK(!shimmy_input_down(&in, jump));
}

static void motion(void) {
    ShimmyInput in = {0};
    SDL_Event e = {0};
    e.type = SDL_EVENT_MOUSE_MOTION;
    e.motion.xrel = 3;
    e.motion.yrel = -2;
    shimmy_input_event(&in, &e);
    shimmy_input_event(&in, &e);
    float dx = 0, dy = 0;
    shimmy_input_take_motion(&in, &dx, &dy);
    CHECK(dx == 6 && dy == -4);
    shimmy_input_take_motion(&in, &dx, &dy);
    CHECK(dx == 0 && dy == 0);
}

static void finger(ShimmyInput *in, Uint32 type, SDL_FingerID id, float x) {
    SDL_Event e = {0};
    e.type = type;
    e.tfinger.fingerID = id;
    e.tfinger.x = x;
    shimmy_input_event(in, &e);
}

static void touches(void) {
    ShimmyInput in = {0};
    for (SDL_FingerID id = 1; id <= SHIMMY_TOUCH_MAX + 1; id++) {
        finger(&in, SDL_EVENT_FINGER_DOWN, id, 0.1f);
    }
    CHECK(in.touch_count == SHIMMY_TOUCH_MAX);
    finger(&in, SDL_EVENT_FINGER_MOTION, 2, 0.5f);
    CHECK(in.touches[1].id == 2 && in.touches[1].x == 0.5f && in.touch_count == SHIMMY_TOUCH_MAX);
    finger(&in, SDL_EVENT_FINGER_UP, 1, 0);
    CHECK(in.touch_count == SHIMMY_TOUCH_MAX - 1 && in.touches[0].id == 2);
    finger(&in, SDL_EVENT_FINGER_CANCELED, SHIMMY_TOUCH_MAX, 0);
    CHECK(in.touch_count == SHIMMY_TOUCH_MAX - 2);
    /* A finger that is not down changes nothing. */
    finger(&in, SDL_EVENT_FINGER_UP, 99, 0);
    CHECK(in.touch_count == SHIMMY_TOUCH_MAX - 2);
    SDL_Event lost = {0};
    lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    shimmy_input_event(&in, &lost);
    CHECK(in.touch_count == 0);
}

int main(void) {
    input();
    motion();
    touches();
    return 0;
}
