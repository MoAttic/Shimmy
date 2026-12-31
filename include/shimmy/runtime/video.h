/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_RUNTIME_VIDEO_H
#define SHIMMY_RUNTIME_VIDEO_H
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <SDL3/SDL.h>
#include <motech/frame_limit.h>
#include <motech/gpu.h>
/** Opens a software window. Destroy with SDL_DestroyWindow. */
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

/** The OpenGL ES 3.0 host of one window, for motech_gpu. The viewport inside it is
 * motech_viewport_fit over the size that host.output_size gives. */
typedef struct {
    MoTechGlHost host;
    SDL_GLContext context;
} ShimmyGlHost;
/** Creates a context on a window opened for SHIMMY_VIDEO_WEBGL2, makes it current and fills the
 * table. The window outlives the host. */
bool shimmy_video_gl_open(ShimmyGlHost *gl, SDL_Window *window);
/** Destroys the context, after the MoTech device that used it. */
void shimmy_video_gl_close(ShimmyGlHost *gl);
/** Writes the fullscreen modes of the display under the window for MoTechDisplayMonitor. A null
 * modes with a capacity of 0 only counts. False, with count set, when capacity is below it. */
bool shimmy_video_modes(SDL_Window *window, MoTechDisplayMode *modes, size_t capacity, size_t *count);
/** Enters or leaves fullscreen. A null mode selects the desktop resolution. A size the display has no
 * mode for is refused. */
bool shimmy_video_fullscreen(SDL_Window *window, bool enable, const MoTechDisplayMode *mode);
/** Resizes the window to a positive size. */
bool shimmy_video_resize(SDL_Window *window, int w, int h);
/** Scales a frame onto the window surface and shows it. */
bool shimmy_video_present(SDL_Window *window, SDL_Surface *frame);
#endif
