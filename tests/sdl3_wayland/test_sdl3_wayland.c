/* SPDX-License-Identifier: MIT */
/* Runs the patched Wayland scancode lookup that shimmy_patch_sdl3_wayland wrote into the build tree.
   The XKB stand in fails on a null keymap or XKB_GROUP_INVALID, as the real lookup misbehaves there. */
#include <stdio.h>
#include <stdlib.h>

#include "SDL_waylandevents_c.h"
#include "../../events/SDL_scancode_tables_c.h"

static int xkb_lookups;

static void require(bool condition, const char *failure)
{
    if (!condition) {
        (void)fprintf(stderr, "test_sdl3_wayland: %s\n", failure);
        exit(EXIT_FAILURE);
    }
}

int WAYLAND_xkb_keymap_key_get_syms_by_level(struct xkb_keymap *keymap, uint32_t key, uint32_t group,
                                             uint32_t level, const xkb_keysym_t **syms)
{
    xkb_lookups++;
    require(keymap != NULL, "XKB lookup received a null keymap");
    require(group != XKB_GROUP_INVALID, "XKB lookup received XKB_GROUP_INVALID");
    require(key == 36 && group == 0 && level == 0, "XKB lookup received the wrong arguments");
    *syms = &keymap->keysym;
    return keymap->keysym != 0;
}

SDL_Scancode SDL_GetScancodeFromTable(SDL_ScancodeTable table, uint32_t key)
{
    require(table == SDL_SCANCODE_TABLE_XFREE86_2, "wrong scancode table");
    return key == 28 ? SDL_SCANCODE_RETURN : SDL_SCANCODE_UNKNOWN;
}

SDL_Scancode SDL_GetScancodeFromKeySym(xkb_keysym_t keysym, uint32_t key)
{
    require(key == 28, "wrong evdev code");
    return keysym == 0xff0d ? SDL_SCANCODE_RETURN : SDL_SCANCODE_UNKNOWN;
}

int main(void)
{
    struct xkb_keymap enter = { 0xff0d };
    struct SDL_WaylandInput input = { true, { &enter, XKB_GROUP_INVALID } };

    require(ShimmyFixture_GetScancodeForKey(&input, 28) == SDL_SCANCODE_UNKNOWN,
            "a virtual key before the modifiers must stay unknown");
    require(xkb_lookups == 0, "a virtual key before the modifiers must skip XKB");

    input.xkb.current_group = 0;
    input.xkb.keymap = NULL;
    require(ShimmyFixture_GetScancodeForKey(&input, 28) == SDL_SCANCODE_UNKNOWN,
            "a virtual key before the keymap must stay unknown");
    require(xkb_lookups == 0, "a virtual key before the keymap must skip XKB");

    input.xkb.keymap = &enter;
    require(ShimmyFixture_GetScancodeForKey(&input, 28) == SDL_SCANCODE_RETURN,
            "a virtual key after the keymap and modifiers must resolve through XKB");
    require(xkb_lookups == 1, "a virtual key after the keymap and modifiers must ask XKB once");

    enter.keysym = 0;
    require(ShimmyFixture_GetScancodeForKey(&input, 28) == SDL_SCANCODE_UNKNOWN,
            "an unmapped virtual key must stay unknown");

    input.keyboard_is_virtual = false;
    input.xkb.keymap = NULL;
    input.xkb.current_group = XKB_GROUP_INVALID;
    require(ShimmyFixture_GetScancodeForKey(&input, 28) == SDL_SCANCODE_RETURN,
            "a physical key must resolve through the scancode table");
    require(xkb_lookups == 2, "a physical key must skip XKB");

    puts("test_sdl3_wayland: 5 cases passed");
    return EXIT_SUCCESS;
}
