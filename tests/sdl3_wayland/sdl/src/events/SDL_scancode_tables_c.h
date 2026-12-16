/* SPDX-License-Identifier: MIT */
/* Stand in for SDL3's scancode table header. Reached through a relative include, as in SDL. */
#ifndef SHIMMY_FIXTURE_SDL_SCANCODE_TABLES_C_H
#define SHIMMY_FIXTURE_SDL_SCANCODE_TABLES_C_H

#include <stdint.h>

typedef enum { SDL_SCANCODE_TABLE_XFREE86_2 = 1 } SDL_ScancodeTable;

SDL_Scancode SDL_GetScancodeFromTable(SDL_ScancodeTable table, uint32_t key);

#endif
