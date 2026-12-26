/* SPDX-License-Identifier: MIT */
/* The parts of the runtime that need no device: clock steps, input events and settings in a memory
 * stream. integration/test_runtime.c runs video, audio, gamepads and files on SDL. */
#include "shimmy/runtime.h"
#include "must_format.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            (void)fprintf(stderr, "%d failed %s\n", __LINE__, #expr);                                    \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)

static void timing(void) {
    ShimmyClock c = {10, 0};
    CHECK(shimmy_clock_advance(&c, 26) == 2 && c.remainder == 6);
    CHECK(shimmy_clock_advance(&c, 4) == 1 && !c.remainder);
    ShimmyClock stopped = {0, 0};
    CHECK(shimmy_clock_advance(&stopped, 26) == 0);
}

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

#if !defined(_WIN32)
static bool load(const char *text, ShimmySetting *settings, size_t count) {
    char copy[256];
    must_format(copy, sizeof copy, "%s", text);
    FILE *f = fmemopen(copy, strlen(copy), "r");
    CHECK(f);
    bool ok = shimmy_config_load(f, settings, count);
    must_close(f);
    return ok;
}

static void config(void) {
    ShimmySetting s[] = {{"enabled", SHIMMY_BOOL, {.boolean = true}},
                         {"count", SHIMMY_INT, {.integer = -12}},
                         {"gain", SHIMMY_FLOAT, {.number = .375f}},
                         {"name", SHIMMY_STRING, {.string = "A = B"}}};
    char text[256] = {0};
    FILE *f = fmemopen(text, sizeof text, "w");
    CHECK(f && shimmy_config_save(f, s, 4));
    must_close(f);
    CHECK(!strcmp(text, "enabled=true\ncount=-12\ngain=0.375\nname=A = B\n"));
    for (int i = 0; i < 4; i++) {
        memset(&s[i].value, 0, sizeof s[i].value);
    }
    CHECK(load(text, s, 4));
    CHECK(s[0].value.boolean && s[1].value.integer == -12 && s[2].value.number == .375f &&
          !strcmp(s[3].value.string, "A = B"));
    CHECK(!load("enabled=false\ncount=12x\n", s, 4) && s[0].value.boolean);
    CHECK(load("unknown=1\n\ncount=3", s, 4) && s[1].value.integer == 3);

    f = fmemopen(text, sizeof text, "w");
    s[2].value.number = INFINITY;
    CHECK(f && !shimmy_config_save(f, s, 4));
    must_close(f);
}
#endif

int main(void) {
    timing();
    input();
    motion();
    touches();
#if !defined(_WIN32)
    config();
#endif
    return 0;
}
