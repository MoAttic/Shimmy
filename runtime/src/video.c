/* SPDX-License-Identifier: MIT */

#include "shimmy/runtime/video.h"

SDL_Window *shimmy_video_open(const char *title, int w, int h) {
    return SDL_CreateWindow(title, w, h, SDL_WINDOW_RESIZABLE);
}

SDL_DisplayMode **shimmy_video_modes(SDL_Window *window, int *count) {
    return SDL_GetFullscreenDisplayModes(SDL_GetDisplayForWindow(window), count);
}

bool shimmy_video_fullscreen(SDL_Window *window, bool enable, const SDL_DisplayMode *mode) {
    return (!enable || SDL_SetWindowFullscreenMode(window, mode)) &&
           SDL_SetWindowFullscreen(window, enable);
}

bool shimmy_video_resize(SDL_Window *window, int w, int h) {
    return w > 0 && h > 0 && SDL_SetWindowSize(window, w, h);
}

bool shimmy_video_present(SDL_Window *window, SDL_Surface *frame) {
    SDL_Surface *surface = SDL_GetWindowSurface(window);
    return surface && frame &&
           SDL_BlitSurfaceScaled(frame, NULL, surface, NULL, SDL_SCALEMODE_NEAREST) &&
           SDL_UpdateWindowSurface(window);
}
