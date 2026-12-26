/* SPDX-License-Identifier: MIT */

#include "shimmy/runtime/video.h"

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

SDL_DisplayMode **shimmy_video_modes(SDL_Window *window, int *count) {
    return SDL_GetFullscreenDisplayModes(SDL_GetDisplayForWindow(window), count);
}

bool shimmy_video_fullscreen(SDL_Window *window, bool enable, const SDL_DisplayMode *mode) {
    bool mode_set = !enable || SDL_SetWindowFullscreenMode(window, mode);
    return mode_set && SDL_SetWindowFullscreen(window, enable);
}

bool shimmy_video_resize(SDL_Window *window, int w, int h) {
    return w > 0 && h > 0 && SDL_SetWindowSize(window, w, h);
}

bool shimmy_video_viewport(SDL_Window *window, int logical_w, int logical_h, ShimmyViewport *out) {
    int pw = 0, ph = 0;
    if (!out || logical_w <= 0 || logical_h <= 0) {
        return false;
    }
    if (!SDL_GetWindowSizeInPixels(window, &pw, &ph) || pw <= 0 || ph <= 0) {
        return false;
    }
    /* Compare pw/ph with logical_w/logical_h by cross multiplication in 64 bits. */
    if ((int64_t)pw * logical_h >= (int64_t)ph * logical_w) {
        out->h = ph;
        out->w = (int)((int64_t)ph * logical_w / logical_h);
    } else {
        out->w = pw;
        out->h = (int)((int64_t)pw * logical_h / logical_w);
    }
    out->x = (pw - out->w) / 2;
    out->y = (ph - out->h) / 2;
    return true;
}

bool shimmy_video_present(SDL_Window *window, SDL_Surface *frame) {
    SDL_Surface *surface = SDL_GetWindowSurface(window);
    if (!surface || !frame) {
        return false;
    }
    return SDL_BlitSurfaceScaled(frame, NULL, surface, NULL, SDL_SCALEMODE_NEAREST) &&
           SDL_UpdateWindowSurface(window);
}
