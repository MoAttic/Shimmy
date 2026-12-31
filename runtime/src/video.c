/* SPDX-License-Identifier: MIT */

#include "shimmy/runtime/video.h"

#include <math.h>

/** OpenGL ES major version that a WebGL2 context asks for. */
enum { WEBGL2_GLES_MAJOR = 3 };

#ifdef __EMSCRIPTEN__
#include <emscripten.h>

/** The page host opened the device before the program started. navigator.gpu alone proves no adapter. */
EM_JS(int, shimmy_js_host_webgpu, (void), { return Module["shimmyGraphics"] === "webgpu" ? 1 : 0; })

bool shimmy_video_webgpu_available(void) { return shimmy_js_host_webgpu() != 0; }

EMSCRIPTEN_KEEPALIVE
void shimmy_video_host_resized(int w, int h) {
    int count = 0;
    SDL_Window **windows = SDL_GetWindows(&count);
    /* A page has one canvas, so one window. SDL sizes a fullscreen window itself. */
    if (windows && count > 0 && !(SDL_GetWindowFlags(windows[0]) & SDL_WINDOW_FULLSCREEN))
        SDL_SetWindowSize(windows[0], w, h);
    SDL_free(windows);
}
#else
bool shimmy_video_webgpu_available(void) { return false; }
#endif

ShimmyVideoApi shimmy_video_best_api(void) {
    return shimmy_video_webgpu_available() ? SHIMMY_VIDEO_WEBGPU : SHIMMY_VIDEO_WEBGL2;
}

SDL_Window *shimmy_video_open_api(const char *title, int w, int h, ShimmyVideoApi api) {
    if (api == SHIMMY_VIDEO_WEBGPU && !shimmy_video_webgpu_available()) {
        SDL_SetError("WebGPU is not available in this environment");
        return NULL;
    }
    SDL_PropertiesID props = SDL_CreateProperties();
    if (!props) {
        return NULL;
    }
    bool ok = SDL_SetStringProperty(props, SDL_PROP_WINDOW_CREATE_TITLE_STRING, title);
    ok = ok && SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, w);
    ok = ok && SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, h);
    ok = ok && SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_RESIZABLE_BOOLEAN, true);
    if (api == SHIMMY_VIDEO_WEBGL2) {
        ok = ok && SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
        ok = ok && SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, WEBGL2_GLES_MAJOR);
        ok = ok && SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
        ok = ok && SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_OPENGL_BOOLEAN, true);
    }
#ifdef __EMSCRIPTEN__
    /* The page host sizes the canvas with CSS. SDL then gives it one pixel for each device pixel. */
    ok = ok && SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_HIGH_PIXEL_DENSITY_BOOLEAN, true);
#endif
    SDL_Window *window = ok ? SDL_CreateWindowWithProperties(props) : NULL;
    SDL_DestroyProperties(props);
    return window;
}

SDL_Window *shimmy_video_open(const char *title, int w, int h) {
    return shimmy_video_open_api(title, w, h, SHIMMY_VIDEO_SOFTWARE);
}

/** Looks a function of the current context up by name. */
static MoTechGlFn gl_load(void *self, const char *name) {
    (void)self;
    return SDL_GL_GetProcAddress(name);
}

/** Writes the drawable size in pixels, or 0 by 0 when the window gives none. */
static void gl_output_size(void *self, int32_t *width, int32_t *height) {
    int w = 0;
    int h = 0;
    if (!SDL_GetWindowSizeInPixels(self, &w, &h)) {
        w = 0;
        h = 0;
    }
    *width = w;
    *height = h;
}

/** Shows the back buffer. */
static void gl_swap(void *self) {
    if (!SDL_GL_SwapWindow(self)) {
        SDL_LogError(SDL_LOG_CATEGORY_VIDEO, "swap: %s", SDL_GetError());
    }
}

bool shimmy_video_gl_open(ShimmyGlHost *gl, SDL_Window *window) {
    *gl = (ShimmyGlHost){0};
    gl->context = SDL_GL_CreateContext(window);
    if (!gl->context) {
        return false;
    }
    gl->host = (MoTechGlHost){.table = MOTECH_TABLE_HEADER(MoTechGlHost),
                              .self = window,
                              .profile = MOTECH_GL_ES_30,
                              .load = gl_load,
                              .output_size = gl_output_size,
                              .swap = gl_swap};
    return true;
}

void shimmy_video_gl_close(ShimmyGlHost *gl) {
    if (gl->context && !SDL_GL_DestroyContext(gl->context)) {
        SDL_LogError(SDL_LOG_CATEGORY_VIDEO, "context: %s", SDL_GetError());
    }
    *gl = (ShimmyGlHost){0};
}

/** Millihertz in one hertz. */
static const float MHZ_PER_HZ = 1000.0f;

bool shimmy_video_modes(SDL_Window *window, MoTechDisplayMode *modes, size_t capacity,
                        size_t *count) {
    int listed = 0;
    SDL_DisplayMode **found = SDL_GetFullscreenDisplayModes(SDL_GetDisplayForWindow(window), &listed);
    if (!found) {
        return false;
    }
    *count = (size_t)listed;
    const bool fits = *count <= capacity;
    for (size_t i = 0; modes && fits && i < *count; i++) {
        modes[i] = (MoTechDisplayMode){(uint32_t)found[i]->w, (uint32_t)found[i]->h,
                                       (uint32_t)lroundf(found[i]->refresh_rate * MHZ_PER_HZ)};
    }
    SDL_free((void *)found);
    const bool measuring = !modes && !capacity;
    return fits || measuring;
}

/** Sets the display mode that the window takes in fullscreen. Null is the desktop. */
static bool choose_mode(SDL_Window *window, const MoTechDisplayMode *mode) {
    if (!mode) {
        return SDL_SetWindowFullscreenMode(window, NULL);
    }
    SDL_DisplayMode closest = {0};
    if (!SDL_GetClosestFullscreenDisplayMode(SDL_GetDisplayForWindow(window), (int)mode->width,
                                             (int)mode->height,
                                             (float)mode->refresh_mhz / MHZ_PER_HZ, true, &closest)) {
        return false;
    }
    if (closest.w != (int)mode->width || closest.h != (int)mode->height) {
        return SDL_SetError("no fullscreen mode of that size");
    }
    return SDL_SetWindowFullscreenMode(window, &closest);
}

bool shimmy_video_fullscreen(SDL_Window *window, bool enable, const MoTechDisplayMode *mode) {
    bool mode_set = !enable || choose_mode(window, mode);
    return mode_set && SDL_SetWindowFullscreen(window, enable);
}

bool shimmy_video_resize(SDL_Window *window, int w, int h) {
    return w > 0 && h > 0 && SDL_SetWindowSize(window, w, h);
}

bool shimmy_video_present(SDL_Window *window, SDL_Surface *frame) {
    SDL_Surface *surface = SDL_GetWindowSurface(window);
    if (!surface || !frame) {
        return false;
    }
    return SDL_BlitSurfaceScaled(frame, NULL, surface, NULL, SDL_SCALEMODE_NEAREST) &&
           SDL_UpdateWindowSurface(window);
}
