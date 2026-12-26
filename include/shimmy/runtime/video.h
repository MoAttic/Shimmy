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
/** Opens a software window. Destroy with SDL_DestroyWindow. Free the mode list with SDL_free.
 * A null fullscreen mode selects the desktop resolution. */
SDL_Window *shimmy_video_open(const char *title, int w, int h);

/** Which graphics API the window is created for. SOFTWARE keeps shimmy_video_present usable.
 * WEBGL2 asks for an OpenGL ES 3.0 context (WebGL2 in a browser). WEBGPU creates a plain canvas
 * for a WebGPU swap chain and needs shimmy_video_webgpu_available (browser builds only). The page host
 * has already opened the device, and emscripten_webgpu_get_device returns it. */
typedef enum { SHIMMY_VIDEO_SOFTWARE, SHIMMY_VIDEO_WEBGL2, SHIMMY_VIDEO_WEBGPU } ShimmyVideoApi;
/** Opens a window prepared for the chosen graphics API. */
SDL_Window *shimmy_video_open_api(const char *title, int w, int h, ShimmyVideoApi api);
/** Tells whether the page host opened a WebGPU device. */
bool shimmy_video_webgpu_available(void);
/** WEBGPU when the page host opened a device, WEBGL2 everywhere else. */
ShimmyVideoApi shimmy_video_best_api(void);
#ifdef __EMSCRIPTEN__
/** The page host calls this with the new size of the canvas in CSS pixels. The game gets the usual
 * window events of SDL. */
void shimmy_video_host_resized(int w, int h);
#endif

/** The largest centered rectangle of the logical aspect ratio inside the window in pixels.
 * Use it for glViewport or a WebGPU viewport after every resize. */
typedef struct {
    int x, y, w, h;
} ShimmyViewport;
/** Computes the letterboxed viewport for a logical size. */
bool shimmy_video_viewport(SDL_Window *window, int logical_w, int logical_h, ShimmyViewport *out);
/** Lists the fullscreen modes of the display under the window. */
SDL_DisplayMode **shimmy_video_modes(SDL_Window *window, int *count);
/** Enters or leaves fullscreen with an optional display mode. */
bool shimmy_video_fullscreen(SDL_Window *window, bool enable, const SDL_DisplayMode *mode);
/** Resizes the window to a positive size. */
bool shimmy_video_resize(SDL_Window *window, int w, int h);
/** Scales a frame onto the window surface and shows it. */
bool shimmy_video_present(SDL_Window *window, SDL_Surface *frame);
#ifdef __cplusplus
}
#endif
#endif
