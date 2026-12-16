/* SPDX-License-Identifier: MIT */
/* Stand in for SDL3's Wayland input header: just the fields and calls Wayland_GetScancodeForKey uses. */
#ifndef SHIMMY_FIXTURE_SDL_WAYLANDEVENTS_C_H
#define SHIMMY_FIXTURE_SDL_WAYLANDEVENTS_C_H

#include <stdbool.h>
#include <stdint.h>

#define XKB_GROUP_INVALID UINT32_MAX

typedef uint32_t xkb_keysym_t;
typedef enum { SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_RETURN } SDL_Scancode;

struct xkb_keymap {
    xkb_keysym_t keysym;
};

struct SDL_WaylandInput {
    bool keyboard_is_virtual;
    struct {
        struct xkb_keymap *keymap;
        uint32_t current_group;
    } xkb;
};

/* The test program defines these and checks every argument. */
int WAYLAND_xkb_keymap_key_get_syms_by_level(struct xkb_keymap *keymap, uint32_t key, uint32_t group,
                                             uint32_t level, const xkb_keysym_t **syms);
SDL_Scancode SDL_GetScancodeFromKeySym(xkb_keysym_t keysym, uint32_t key);

SDL_Scancode ShimmyFixture_GetScancodeForKey(struct SDL_WaylandInput *input, uint32_t key);

#endif
