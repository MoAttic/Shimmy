/* SPDX-License-Identifier: MIT */
/* Video, audio, gamepads and the clock of the runtime on an SDL that lives in this file: the test
 * links no SDL, so no window, device or driver is opened. */
#include "shimmy/runtime/audio.h"
#include "shimmy/runtime/clock.h"
#include "shimmy/runtime/input.h"
#include "shimmy/runtime/video.h"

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

enum { PADS = 4 };

/* One device of each kind: the window, the output stream and the pads that are plugged in. */
static struct {
    int window_w;
    int window_h;
    bool fullscreen;
    int gl_attributes;
    bool opengl;
    int blits;
    int updates;
    char title[64];
    bool relative_mouse;
    bool no_audio_device;
    int streams_opened;
    int streams_destroyed;
    float gain;
    int resumes;
    int bytes_written;
    struct {
        SDL_JoystickID id;
        SDL_GamepadType type;
        Uint16 vendor;
        Uint16 product;
        bool unplugged;
    } pads[PADS];
    int pads_closed;
    Uint64 now;
    Uint64 delayed;
    /* The lists SDL handed out, and how many came back. */
    SDL_DisplayMode *modes[1];
    SDL_JoystickID pad_list[PADS + 1];
    int lists_out;
    int lists_back;
} k;

static int g_window;
static SDL_Surface g_surface;
static int g_stream;

static int pad_index(const SDL_Gamepad *pad)
{
    return (int)((const char *)pad - (const char *)k.pads) / (int)sizeof k.pads[0];
}

bool SDL_SetError(const char *fmt, ...)
{
    (void)fmt;
    return false;
}

const char *SDL_GetError(void)
{
    return "";
}

void SDL_LogError(int category, const char *fmt, ...)
{
    (void)category;
    (void)fmt;
}

void SDL_free(void *mem)
{
    k.lists_back += mem == (void *)k.modes || mem == (void *)k.pad_list;
}

int SDL_abs(int x)
{
    return x < 0 ? -x : x;
}

SDL_PropertiesID SDL_CreateProperties(void)
{
    return 1;
}

void SDL_DestroyProperties(SDL_PropertiesID props)
{
    (void)props;
}

bool SDL_SetStringProperty(SDL_PropertiesID props, const char *name, const char *value)
{
    (void)props;
    if (strcmp(name, SDL_PROP_WINDOW_CREATE_TITLE_STRING) == 0) {
        int n = snprintf(k.title, sizeof k.title, "%s", value);
        return n >= 0 && (size_t)n < sizeof k.title;
    }
    return true;
}

bool SDL_SetNumberProperty(SDL_PropertiesID props, const char *name, Sint64 value)
{
    (void)props;
    if (strcmp(name, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER) == 0) {
        k.window_w = (int)value;
    } else if (strcmp(name, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER) == 0) {
        k.window_h = (int)value;
    }
    return true;
}

bool SDL_SetBooleanProperty(SDL_PropertiesID props, const char *name, bool value)
{
    (void)props;
    if (strcmp(name, SDL_PROP_WINDOW_CREATE_OPENGL_BOOLEAN) == 0) {
        k.opengl = value;
    }
    return true;
}

bool SDL_GL_SetAttribute(SDL_GLAttr attr, int value)
{
    (void)attr;
    (void)value;
    k.gl_attributes++;
    return true;
}

SDL_Window *SDL_CreateWindowWithProperties(SDL_PropertiesID props)
{
    (void)props;
    return (SDL_Window *)&g_window;
}

SDL_DisplayID SDL_GetDisplayForWindow(SDL_Window *window)
{
    (void)window;
    return 1;
}

SDL_DisplayMode **SDL_GetFullscreenDisplayModes(SDL_DisplayID display, int *count)
{
    (void)display;
    *count = 0;
    k.lists_out++;
    return k.modes;
}

bool SDL_SetWindowFullscreenMode(SDL_Window *window, const SDL_DisplayMode *mode)
{
    (void)window;
    (void)mode;
    return true;
}

bool SDL_SetWindowFullscreen(SDL_Window *window, bool fullscreen)
{
    (void)window;
    k.fullscreen = fullscreen;
    return true;
}

bool SDL_SetWindowSize(SDL_Window *window, int w, int h)
{
    (void)window;
    k.window_w = w;
    k.window_h = h;
    return true;
}

bool SDL_GetWindowSizeInPixels(SDL_Window *window, int *w, int *h)
{
    (void)window;
    *w = k.window_w;
    *h = k.window_h;
    return true;
}

SDL_Surface *SDL_GetWindowSurface(SDL_Window *window)
{
    (void)window;
    return &g_surface;
}

bool SDL_BlitSurfaceScaled(SDL_Surface *src, const SDL_Rect *srcrect, SDL_Surface *dst, const SDL_Rect *dstrect,
                           SDL_ScaleMode mode)
{
    (void)src;
    k.blits += !srcrect && !dstrect && dst == &g_surface && mode == SDL_SCALEMODE_NEAREST;
    return true;
}

bool SDL_UpdateWindowSurface(SDL_Window *window)
{
    (void)window;
    k.updates++;
    return true;
}

bool SDL_SetWindowRelativeMouseMode(SDL_Window *window, bool enabled)
{
    (void)window;
    k.relative_mouse = enabled;
    return true;
}

SDL_AudioStream *SDL_OpenAudioDeviceStream(SDL_AudioDeviceID device, const SDL_AudioSpec *spec,
                                           SDL_AudioStreamCallback callback, void *userdata)
{
    (void)device;
    (void)spec;
    (void)callback;
    (void)userdata;
    if (k.no_audio_device) {
        return NULL;
    }
    k.streams_opened++;
    return (SDL_AudioStream *)&g_stream;
}

SDL_AudioDeviceID SDL_GetAudioStreamDevice(SDL_AudioStream *stream)
{
    (void)stream;
    return 7;
}

bool SDL_SetAudioStreamGain(SDL_AudioStream *stream, float gain)
{
    (void)stream;
    k.gain = gain;
    return true;
}

bool SDL_ResumeAudioStreamDevice(SDL_AudioStream *stream)
{
    (void)stream;
    k.resumes++;
    return true;
}

void SDL_DestroyAudioStream(SDL_AudioStream *stream)
{
    (void)stream;
    k.streams_destroyed++;
}

bool SDL_PutAudioStreamData(SDL_AudioStream *stream, const void *buf, int len)
{
    (void)stream;
    (void)buf;
    k.bytes_written += len;
    return true;
}

SDL_JoystickID *SDL_GetGamepads(int *count)
{
    *count = 0;
    for (int i = 0; i < PADS; ++i) {
        if (k.pads[i].id && !k.pads[i].unplugged) {
            k.pad_list[(*count)++] = k.pads[i].id;
        }
    }
    k.pad_list[*count] = 0;
    k.lists_out++;
    return k.pad_list;
}

SDL_Gamepad *SDL_OpenGamepad(SDL_JoystickID id)
{
    for (int i = 0; i < PADS; ++i) {
        if (k.pads[i].id == id) {
            return (SDL_Gamepad *)&k.pads[i];
        }
    }
    return NULL;
}

void SDL_CloseGamepad(SDL_Gamepad *pad)
{
    (void)pad;
    k.pads_closed++;
}

SDL_GamepadType SDL_GetGamepadType(SDL_Gamepad *pad)
{
    return k.pads[pad_index(pad)].type;
}

Uint16 SDL_GetGamepadVendor(SDL_Gamepad *pad)
{
    return k.pads[pad_index(pad)].vendor;
}

Uint16 SDL_GetGamepadProduct(SDL_Gamepad *pad)
{
    return k.pads[pad_index(pad)].product;
}

SDL_JoystickID SDL_GetGamepadID(SDL_Gamepad *pad)
{
    return k.pads[pad_index(pad)].id;
}

Uint64 SDL_GetTicksNS(void)
{
    return k.now;
}

void SDL_DelayNS(Uint64 ns)
{
    k.delayed += ns;
    k.now += ns;
}

static void reset(void)
{
    memset(&k, 0, sizeof k);
}

static void video(void)
{
    reset();
    SDL_Window *w = shimmy_video_open("test", 320, 240);
    CHECK(w && strcmp(k.title, "test") == 0 && k.window_w == 320 && k.window_h == 240);
    CHECK(!k.opengl && k.gl_attributes == 0);
    int count = -1;
    SDL_DisplayMode **modes = shimmy_video_modes(w, &count);
    CHECK(modes == k.modes && count == 0);
    CHECK(shimmy_video_fullscreen(w, true, NULL) && k.fullscreen);
    CHECK(shimmy_video_fullscreen(w, false, NULL) && !k.fullscreen);
    CHECK(shimmy_video_resize(w, 160, 120) && k.window_w == 160 && k.window_h == 120);
    CHECK(!shimmy_video_resize(w, 0, 120) && k.window_w == 160);
    SDL_Surface frame = {0};
    CHECK(shimmy_video_present(w, &frame) && k.blits == 1 && k.updates == 1);
    CHECK(!shimmy_video_present(w, NULL) && k.blits == 1);
    CHECK(!shimmy_video_webgpu_available() && !shimmy_video_open_api("web", 1, 1, SHIMMY_VIDEO_WEBGPU));
    CHECK(shimmy_video_best_api() == SHIMMY_VIDEO_WEBGL2);
    CHECK(shimmy_video_open_api("gl", 64, 64, SHIMMY_VIDEO_WEBGL2) && k.opengl && k.gl_attributes == 3);
}

static void viewport(void)
{
    reset();
    ShimmyViewport vp;
    SDL_Window *w = shimmy_video_open("viewport", 320, 200);
    CHECK(w && shimmy_video_viewport(w, 4, 3, &vp));
    CHECK(vp.w == 266 && vp.h == 200 && vp.x == 27 && vp.y == 0);
    CHECK(shimmy_video_viewport(w, 2, 1, &vp) && vp.w == 320 && vp.h == 160 && vp.x == 0 && vp.y == 20);
    CHECK(!shimmy_video_viewport(w, 0, 3, &vp) && !shimmy_video_viewport(w, 4, 3, NULL));
}

static void audio(void)
{
    reset();
    ShimmyAudio output;
    SDL_AudioSpec spec = {SDL_AUDIO_F32, 2, 48000};
    CHECK(shimmy_audio_open(&output, spec) && output.unlocked && k.resumes == 1 && k.gain == 1);
    CHECK(shimmy_audio_volume(&output, 0.25f) && k.gain == 0.25f);
    CHECK(!shimmy_audio_volume(&output, -1) && k.gain == 0.25f);
    SDL_Event e = {0};
    e.type = SDL_EVENT_AUDIO_DEVICE_REMOVED;
    e.adevice.which = 7;
    k.gain = 0;
    CHECK(shimmy_audio_event(&output, &e) && k.streams_destroyed == 1 && k.streams_opened == 2);
    CHECK(k.gain == 0.25f);
    shimmy_audio_close(&output);
    e.type = SDL_EVENT_AUDIO_DEVICE_ADDED;
    CHECK(shimmy_audio_event(&output, &e) && k.streams_opened == 3);
    float data[128] = {0};
    CHECK(shimmy_audio_write(&output, data, sizeof data) && k.bytes_written == (int)sizeof data);
    shimmy_audio_close(&output);
    CHECK(!shimmy_audio_write(&output, data, sizeof data));
    k.no_audio_device = true;
    CHECK(!shimmy_audio_open(&output, spec));
}

static void plug(int slot, SDL_JoystickID id, SDL_GamepadType type, Uint16 vendor, Uint16 product)
{
    k.pads[slot].id = id;
    k.pads[slot].type = type;
    k.pads[slot].vendor = vendor;
    k.pads[slot].product = product;
}

static void input(void)
{
    reset();
    ShimmyInput in;
    shimmy_input_open(&in);
    CHECK(!in.pad);
    ShimmyBinding jump = {SDL_SCANCODE_SPACE, SDL_BUTTON_LEFT, SDL_GAMEPAD_BUTTON_SOUTH};
    plug(0, 11, SDL_GAMEPAD_TYPE_XBOXONE, 0x045e, 0x0b12);
    SDL_Event e = {0};
    e.type = SDL_EVENT_GAMEPAD_ADDED;
    e.gdevice.which = 11;
    shimmy_input_event(&in, &e);
    CHECK(in.pad);
    e.type = SDL_EVENT_GAMEPAD_BUTTON_DOWN;
    e.gbutton.which = 11;
    e.gbutton.button = (Uint8)jump.button;
    shimmy_input_event(&in, &e);
    CHECK(shimmy_input_down(&in, jump) && in.prompt != MOTECH_PROMPT_KEYBOARD);
    k.pads[0].unplugged = true;
    e.type = SDL_EVENT_GAMEPAD_REMOVED;
    e.gdevice.which = 11;
    shimmy_input_event(&in, &e);
    CHECK(!in.pad && k.pads_closed == 1);
    CHECK(!shimmy_input_down(&in, jump) && in.prompt == MOTECH_PROMPT_KEYBOARD);
    CHECK(k.lists_out == k.lists_back);
    CHECK(shimmy_input_capture(NULL, true) && k.relative_mouse);
    shimmy_input_close(&in);
}

/* A pad with the identity of a real one reads its family and confirm button from the controller
 * table. */
static void identity(SDL_GamepadType type, Uint16 vendor, Uint16 product, MoTechPromptFamily family,
                     SDL_GamepadButton confirm, SDL_GamepadButton cancel)
{
    reset();
    plug(0, 3, type, vendor, product);
    ShimmyInput in;
    shimmy_input_open(&in);
    CHECK(in.pad && in.controller.family == family);
    MoTechSeatSemantic meaning = MOTECH_SEAT_ACTION;
    CHECK(shimmy_input_meaning(&in, confirm, &meaning) && meaning == MOTECH_SEAT_CONFIRM);
    CHECK(shimmy_input_meaning(&in, cancel, &meaning) && meaning == MOTECH_SEAT_CANCEL);
    CHECK(!shimmy_input_meaning(&in, SDL_GAMEPAD_BUTTON_START, &meaning));
    CHECK(!shimmy_input_meaning(&in, SDL_GAMEPAD_BUTTON_INVALID, &meaning));
    CHECK(meaning == MOTECH_SEAT_CANCEL);
    shimmy_input_close(&in);
    CHECK(k.pads_closed == 1);
}

static int g_frames;

static bool three_frames(void *arg, uint64_t now_ns)
{
    (void)arg;
    (void)now_ns;
    g_frames++;
    return g_frames != 3;
}

static void timing(void)
{
    reset();
    k.now = 5000;
    CHECK(shimmy_clock_now() == 5000);
    shimmy_clock_sleep(1005000);
    CHECK(k.delayed == 1000000 && shimmy_clock_now() == 1005000);
    shimmy_clock_sleep(10);
    CHECK(k.delayed == 1000000);
    shimmy_clock_run(three_frames, NULL);
    CHECK(g_frames == 3);
}

int main(void)
{
    video();
    viewport();
    audio();
    input();
    identity(SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO, 0x057e, 0x2009, MOTECH_PROMPT_NINTENDO, SDL_GAMEPAD_BUTTON_EAST,
             SDL_GAMEPAD_BUTTON_SOUTH);
    identity(SDL_GAMEPAD_TYPE_XBOXONE, 0x045e, 0x0b12, MOTECH_PROMPT_XBOX, SDL_GAMEPAD_BUTTON_SOUTH,
             SDL_GAMEPAD_BUTTON_EAST);
    identity(SDL_GAMEPAD_TYPE_PS5, 0x054c, 0x0ce6, MOTECH_PROMPT_PLAYSTATION, SDL_GAMEPAD_BUTTON_SOUTH,
             SDL_GAMEPAD_BUTTON_EAST);
    timing();
    return 0;
}
