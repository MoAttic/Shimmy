/* SPDX-License-Identifier: MIT */
/* Video, audio and the clock of the runtime on an SDL that lives in this file: the test
 * links no SDL, so no window, device or driver is opened. */
#include "shimmy/runtime/audio.h"
#include "shimmy/runtime/clock.h"
#include "shimmy/runtime/video.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <motech/status.h>

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            (void)fprintf(stderr, "%d failed %s\n", __LINE__, #expr);                                    \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)

/* One device of each kind: the window and the output stream. */
static struct {
    int window_w;
    int window_h;
    bool fullscreen;
    int gl_attributes;
    bool opengl;
    int blits;
    int updates;
    char title[64];
    bool no_context;
    int contexts;
    int swaps;
    bool no_audio_device;
    int streams_opened;
    int streams_destroyed;
    SDL_AudioDeviceID opened_id;
    SDL_AudioSpec spec;
    float gain;
    int resumes;
    int queued;
    int mix_limit;
    bool mix_fails;
    Uint64 now;
    Uint64 delayed;
    bool modes_out;
    SDL_DisplayMode chosen;
    bool desktop;
} k;

/* Two display modes, and two playback devices of which one cannot be saved as a key. */
static SDL_DisplayMode g_mode_table[2] = {{.w = 1920, .h = 1080, .refresh_rate = 59.94f},
                                          {.w = 1280, .h = 720, .refresh_rate = 0}};
static SDL_DisplayMode *g_modes[2] = {&g_mode_table[0], &g_mode_table[1]};
static SDL_AudioDeviceID g_devices[2];

static int g_window;
static SDL_Surface g_surface;
static int g_stream;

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
    if (mem == (void *)g_modes) {
        k.modes_out = false;
    }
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
    *count = 2;
    k.modes_out = true;
    return g_modes;
}

bool SDL_GetClosestFullscreenDisplayMode(SDL_DisplayID display, int w, int h, float refresh_rate,
                                         bool include_high_density_modes, SDL_DisplayMode *closest)
{
    (void)display;
    (void)h;
    (void)refresh_rate;
    (void)include_high_density_modes;
    *closest = g_mode_table[w >= g_mode_table[0].w ? 0 : 1];
    return true;
}

bool SDL_SetWindowFullscreenMode(SDL_Window *window, const SDL_DisplayMode *mode)
{
    (void)window;
    k.desktop = !mode;
    if (mode) {
        k.chosen = *mode;
    }
    return true;
}

bool SDL_SetWindowFullscreen(SDL_Window *window, bool fullscreen)
{
    (void)window;
    k.fullscreen = fullscreen;
    return true;
}

static int g_context;

SDL_GLContext SDL_GL_CreateContext(SDL_Window *window)
{
    (void)window;
    if (k.no_context) {
        return NULL;
    }
    k.contexts++;
    return (SDL_GLContext)&g_context;
}

bool SDL_GL_DestroyContext(SDL_GLContext context)
{
    (void)context;
    k.contexts--;
    return true;
}

static void gl_function(void)
{
}

SDL_FunctionPointer SDL_GL_GetProcAddress(const char *proc)
{
    return strcmp(proc, "glClear") == 0 ? gl_function : NULL;
}

bool SDL_GL_SwapWindow(SDL_Window *window)
{
    (void)window;
    k.swaps++;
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

SDL_AudioStream *SDL_OpenAudioDeviceStream(SDL_AudioDeviceID device, const SDL_AudioSpec *spec,
                                           SDL_AudioStreamCallback callback, void *userdata)
{
    (void)callback;
    (void)userdata;
    if (k.no_audio_device) {
        return NULL;
    }
    k.opened_id = device;
    k.spec = *spec;
    k.streams_opened++;
    return (SDL_AudioStream *)&g_stream;
}

SDL_AudioDeviceID *SDL_GetAudioPlaybackDevices(int *count)
{
    g_devices[0] = 11;
    g_devices[1] = 12;
    *count = 2;
    return g_devices;
}

const char *SDL_GetAudioDeviceName(SDL_AudioDeviceID devid)
{
    return devid == 11 ? "a \"quoted\" one" : "Speakers";
}

int SDL_GetAudioStreamQueued(SDL_AudioStream *stream)
{
    (void)stream;
    return k.queued;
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
    k.queued += len;
    return true;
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
    CHECK(shimmy_video_resize(w, 160, 120) && k.window_w == 160 && k.window_h == 120);
    CHECK(!shimmy_video_resize(w, 0, 120) && k.window_w == 160);
    SDL_Surface frame = {0};
    CHECK(shimmy_video_present(w, &frame) && k.blits == 1 && k.updates == 1);
    CHECK(!shimmy_video_present(w, NULL) && k.blits == 1);
    CHECK(!shimmy_video_webgpu_available() && !shimmy_video_open_api("web", 1, 1, SHIMMY_VIDEO_WEBGPU));
    CHECK(shimmy_video_best_api() == SHIMMY_VIDEO_WEBGL2);
    CHECK(shimmy_video_open_api("gl", 64, 64, SHIMMY_VIDEO_WEBGL2) && k.opengl && k.gl_attributes == 3);
}

static void display_modes(void)
{
    reset();
    SDL_Window *w = shimmy_video_open("modes", 320, 240);
    size_t count = 0;
    CHECK(shimmy_video_modes(w, NULL, 0, &count) && count == 2 && !k.modes_out);
    MoTechDisplayMode modes[2] = {0};
    count = 0;
    CHECK(!shimmy_video_modes(w, modes, 1, &count) && count == 2 && modes[0].width == 0);
    CHECK(shimmy_video_modes(w, modes, 2, &count));
    CHECK(modes[0].width == 1920 && modes[0].height == 1080 && modes[0].refresh_mhz == 59940);
    CHECK(modes[1].width == 1280 && modes[1].refresh_mhz == 0);
    CHECK(shimmy_video_fullscreen(w, true, NULL) && k.fullscreen && k.desktop);
    CHECK(shimmy_video_fullscreen(w, false, NULL) && !k.fullscreen);
    CHECK(shimmy_video_fullscreen(w, true, &modes[1]) && k.chosen.w == 1280 && !k.desktop);
    CHECK(shimmy_video_fullscreen(w, false, NULL));
    const MoTechDisplayMode absent = {800, 600, 0};
    CHECK(!shimmy_video_fullscreen(w, true, &absent) && !k.fullscreen);
}

static void gl_host(void)
{
    reset();
    SDL_Window *w = shimmy_video_open("gl", 320, 200);
    ShimmyGlHost gl;
    CHECK(shimmy_video_gl_open(&gl, w) && k.contexts == 1);
    CHECK(gl.host.table.struct_size == sizeof(MoTechGlHost) && gl.host.profile == MOTECH_GL_ES_30);
    int32_t width = 0;
    int32_t height = 0;
    gl.host.output_size(gl.host.self, &width, &height);
    CHECK(width == 320 && height == 200);
    CHECK(gl.host.load(gl.host.self, "glClear") && !gl.host.load(gl.host.self, "glAbsent"));
    gl.host.swap(gl.host.self);
    CHECK(k.swaps == 1);
    shimmy_video_gl_close(&gl);
    CHECK(k.contexts == 0 && !gl.context);
    shimmy_video_gl_close(&gl);
    CHECK(k.contexts == 0);
    k.no_context = true;
    CHECK(!shimmy_video_gl_open(&gl, w) && !gl.host.load);
}

static int mix_frames(void *self, int16_t *out, size_t frames)
{
    CHECK(self == &k);
    size_t n = k.mix_limit && frames > (size_t)k.mix_limit ? (size_t)k.mix_limit : frames;
    memset(out, 0, n * 2 * sizeof *out);
    return k.mix_fails ? MOTECH_ERR_IO : (int)n;
}

static const MoTechAudioApi k_mixer = {.self = &k, .mix_frames = mix_frames};

/* Stereo 16 bit frames take 4 bytes each. */
static void audio_pump(void)
{
    reset();
    ShimmyAudio output;
    CHECK(shimmy_audio_open(&output, &k_mixer, 48000) && output.unlocked && k.resumes == 1 && k.gain == 1);
    CHECK(k.spec.format == SDL_AUDIO_S16 && k.spec.channels == 2 && k.spec.freq == 48000);
    CHECK(shimmy_audio_pump(&output) && k.queued == 4096 * 4);
    k.mix_limit = 100;
    k.queued = 4000 * 4;
    CHECK(shimmy_audio_pump(&output) && k.queued == 4096 * 4);
    k.queued = 0;
    k.mix_fails = true;
    CHECK(!shimmy_audio_pump(&output) && k.queued == 0);
    k.queued = -1;
    CHECK(!shimmy_audio_pump(&output));
    shimmy_audio_close(&output);
    CHECK(!shimmy_audio_pump(&output));
}

static void audio_events(void)
{
    reset();
    ShimmyAudio output;
    CHECK(shimmy_audio_open(&output, &k_mixer, 48000));
    SDL_Event e = {0};
    e.type = SDL_EVENT_AUDIO_DEVICE_REMOVED;
    e.adevice.which = 7;
    k.gain = 0;
    CHECK(shimmy_audio_event(&output, &e) && k.streams_destroyed == 1 && k.streams_opened == 2);
    CHECK(k.gain == 1);
    shimmy_audio_close(&output);
    e.type = SDL_EVENT_AUDIO_DEVICE_ADDED;
    CHECK(!shimmy_audio_event(&output, &e) && k.streams_opened == 2);
    k.no_audio_device = true;
    CHECK(!shimmy_audio_open(&output, &k_mixer, 48000));
    k.no_audio_device = false;
    CHECK(shimmy_audio_event(&output, &e) && k.streams_opened == 3);
    shimmy_audio_close(&output);
}

static void audio_backend(void)
{
    reset();
    ShimmyAudio output;
    CHECK(shimmy_audio_open(&output, &k_mixer, 48000));
    const MoTechAudioOutputApi api = shimmy_audio_output_api(&output);
    CHECK(api.device_count(api.self) == 2);
    CHECK(strcmp(api.device_key(api.self, 0), "auto") == 0 && strcmp(api.device_label(api.self, 0), "Auto") == 0);
    CHECK(strcmp(api.device_key(api.self, 1), "Speakers") == 0 && !api.device_key(api.self, 2));
    CHECK(api.speaker_layouts(api.self) == 7u);
    CHECK(api.set_muted(api.self, true) == MOTECH_OK && k.gain == 0);
    MoTechAudioOutputConfig config = {"Speakers", MOTECH_SPEAKERS_STEREO, false, MOTECH_AUDIO_LATENCY_SAFE};
    CHECK(api.apply(api.self, &config) == MOTECH_OK && k.opened_id == 12 && k.gain == 0);
    MoTechAudioOutputConfig now = shimmy_audio_output_config(&output);
    CHECK(strcmp(now.device, "Speakers") == 0 && now.speakers == MOTECH_SPEAKERS_STEREO);
    CHECK(shimmy_audio_pump(&output) && k.queued == 6144 * 4);
    /* Each refusal leaves the previous output as it was. */
    config.device = "Absent";
    CHECK(api.apply(api.self, &config) == MOTECH_ERR_NOT_FOUND);
    config.device = "auto";
    config.spatial = true;
    CHECK(api.apply(api.self, &config) == MOTECH_ERR_UNSUPPORTED);
    config.spatial = false;
    config.speakers = MOTECH_SPEAKERS_SURROUND51;
    CHECK(api.apply(api.self, &config) == MOTECH_ERR_UNSUPPORTED);
    config.speakers = MOTECH_SPEAKERS_COUNT;
    CHECK(api.apply(api.self, &config) == MOTECH_ERR_INVALID && api.apply(api.self, NULL) == MOTECH_ERR_INVALID);
    config.speakers = MOTECH_SPEAKERS_AUTO;
    k.no_audio_device = true;
    CHECK(api.apply(api.self, &config) == MOTECH_ERR_IO && output.stream);
    CHECK(strcmp(shimmy_audio_output_config(&output).device, "Speakers") == 0);
    shimmy_audio_close(&output);
}

static int g_frames;

static bool three_frames(void *arg, double now)
{
    (void)arg;
    CHECK(now >= 0);
    g_frames++;
    return g_frames != 3;
}

static void timing(void)
{
    reset();
    k.now = 2000000000;
    CHECK(shimmy_clock_now(NULL) == 2.0);
    shimmy_clock_sleep(2.5);
    CHECK(k.delayed == 500000000 && shimmy_clock_now(NULL) == 2.5);
    shimmy_clock_sleep(1.0);
    CHECK(k.delayed == 500000000);
    shimmy_clock_run(three_frames, NULL);
    CHECK(g_frames == 3);
}

int main(void)
{
    video();
    display_modes();
    gl_host();
    audio_pump();
    audio_events();
    audio_backend();
    timing();
    return 0;
}
