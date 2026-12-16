/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_RUNTIME_VIDEO_H
#define SHIMMY_RUNTIME_VIDEO_H
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <SDL3/SDL.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Destroy with SDL_DestroyWindow. Free the mode list with SDL_free.
 * A null fullscreen mode selects the desktop resolution. */
SDL_Window *shimmy_video_open(const char *title, int w, int h);
SDL_DisplayMode **shimmy_video_modes(SDL_Window *window, int *count);
bool shimmy_video_fullscreen(SDL_Window *window, bool enable, const SDL_DisplayMode *mode);
bool shimmy_video_resize(SDL_Window *window, int w, int h);
bool shimmy_video_present(SDL_Window *window, SDL_Surface *frame);
#ifdef __cplusplus
}
#endif
#endif
