/* SPDX-License-Identifier: MIT */
#include "shimmy/runtime.h"
#include "must_format.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <unistd.h>
#endif
#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            (void)fprintf(stderr, "%d failed %s (%s)\n", __LINE__, #expr, SDL_GetError());               \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)

static void video(void) {
    SDL_Window *w = shimmy_video_open("test", 320, 240);
    CHECK(w);
    int count = 0;
    SDL_DisplayMode **modes = shimmy_video_modes(w, &count);
    /* Dummy displays can expose only a desktop mode. */
    CHECK(modes && count >= 0 && modes[count] == NULL);
    CHECK(SDL_GetDesktopDisplayMode(SDL_GetDisplayForWindow(w)));
    SDL_free((void *)modes);
    CHECK(shimmy_video_fullscreen(w, true, NULL));
    CHECK(shimmy_video_fullscreen(w, false, NULL));
    CHECK(shimmy_video_resize(w, 160, 120));
    SDL_Surface *frame = SDL_CreateSurface(32, 32, SDL_PIXELFORMAT_RGBA32);
    CHECK(frame && SDL_FillSurfaceRect(frame, NULL, SDL_MapSurfaceRGB(frame, 255, 0, 0)));
    CHECK(shimmy_video_present(w, frame));
    Uint8 r, g, b, a;
    CHECK(SDL_ReadSurfacePixel(SDL_GetWindowSurface(w), 159, 119, &r, &g, &b, &a));
    CHECK(r == 255 && !g && !b);
    SDL_DestroySurface(frame);
    SDL_DestroyWindow(w);
}

static void audio(void) {
    ShimmyAudio output;
    SDL_AudioSpec spec = {SDL_AUDIO_F32, 2, 48000};
    CHECK(shimmy_audio_open(&output, spec));
    CHECK(shimmy_audio_volume(&output, 0.25f));
    CHECK(!shimmy_audio_volume(&output, -1));
    SDL_Event e = {0};
    e.type = SDL_EVENT_AUDIO_DEVICE_REMOVED;
    e.adevice.which = SDL_GetAudioStreamDevice(output.stream);
    CHECK(e.adevice.which && shimmy_audio_event(&output, &e));
    CHECK(SDL_GetAudioStreamGain(output.stream) == 0.25f);
    shimmy_audio_close(&output);
    e.type = SDL_EVENT_AUDIO_DEVICE_ADDED;
    CHECK(shimmy_audio_event(&output, &e));
    float data[128] = {0};
    CHECK(shimmy_audio_write(&output, data, sizeof data));
    shimmy_audio_close(&output);
}

static void input(void) {
    ShimmyInput in;
    shimmy_input_open(&in);
    ShimmyBinding jump = {SDL_SCANCODE_SPACE, SDL_BUTTON_LEFT, SDL_GAMEPAD_BUTTON_SOUTH};
    SDL_Event e = {0};
    e.type = SDL_EVENT_KEY_DOWN;
    e.key.scancode = jump.key;
    shimmy_input_event(&in, &e);
    CHECK(shimmy_input_down(&in, jump));
    e.type = SDL_EVENT_KEY_UP;
    shimmy_input_event(&in, &e);
    CHECK(!shimmy_input_down(&in, jump));
    e.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    e.button.button = jump.mouse;
    shimmy_input_event(&in, &e);
    CHECK(shimmy_input_down(&in, jump));
    e.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    shimmy_input_event(&in, &e);
    CHECK(!shimmy_input_down(&in, jump));
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    SDL_JoystickID id = SDL_AttachVirtualJoystick(&desc);
    CHECK(id);
    while (SDL_PollEvent(&e)) {
        shimmy_input_event(&in, &e);
    }
    CHECK(in.pad);
    e.type = SDL_EVENT_GAMEPAD_BUTTON_DOWN;
    e.gbutton.which = SDL_GetGamepadID(in.pad);
    e.gbutton.button = (Uint8)jump.button;
    shimmy_input_event(&in, &e);
    CHECK(shimmy_input_down(&in, jump) && in.prompt != MOTECH_PROMPT_KEYBOARD);
    bool active = e.gbutton.which == id;
    CHECK(SDL_DetachVirtualJoystick(id));
    while (SDL_PollEvent(&e)) {
        shimmy_input_event(&in, &e);
    }
    if (active) {
        CHECK(!shimmy_input_down(&in, jump) && in.prompt == MOTECH_PROMPT_KEYBOARD);
    }
    shimmy_input_close(&in);
}

/* A virtual pad with the identity of a real one reads its family and confirm button from the
 * controller table. */
static void identity(Uint16 vendor, Uint16 product, MoTechPromptFamily family,
                     SDL_GamepadButton confirm, SDL_GamepadButton cancel) {
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.vendor_id = vendor;
    desc.product_id = product;
    SDL_JoystickID id = SDL_AttachVirtualJoystick(&desc);
    CHECK(id);
    ShimmyInput in;
    shimmy_input_open(&in);
    CHECK(in.pad && SDL_GetGamepadID(in.pad) == id);
    CHECK(in.controller.family == family);
    MoTechSeatSemantic meaning = MOTECH_SEAT_ACTION;
    CHECK(shimmy_input_meaning(&in, confirm, &meaning) && meaning == MOTECH_SEAT_CONFIRM);
    CHECK(shimmy_input_meaning(&in, cancel, &meaning) && meaning == MOTECH_SEAT_CANCEL);
    CHECK(!shimmy_input_meaning(&in, SDL_GAMEPAD_BUTTON_START, &meaning));
    CHECK(!shimmy_input_meaning(&in, SDL_GAMEPAD_BUTTON_INVALID, &meaning));
    CHECK(meaning == MOTECH_SEAT_CANCEL);
    shimmy_input_close(&in);
    CHECK(SDL_DetachVirtualJoystick(id));
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        ;
    }
}

static void identities(void) {
    identity(0x057e, 0x2009, MOTECH_PROMPT_NINTENDO, SDL_GAMEPAD_BUTTON_EAST,
             SDL_GAMEPAD_BUTTON_SOUTH);
    identity(0x045e, 0x0b12, MOTECH_PROMPT_XBOX, SDL_GAMEPAD_BUTTON_SOUTH,
             SDL_GAMEPAD_BUTTON_EAST);
    identity(0x054c, 0x0ce6, MOTECH_PROMPT_PLAYSTATION, SDL_GAMEPAD_BUTTON_SOUTH,
             SDL_GAMEPAD_BUTTON_EAST);
}

static void timing(void) {
    ShimmyClock c = {10, 0};
    CHECK(shimmy_clock_advance(&c, 26) == 2 && c.remainder == 6);
    CHECK(shimmy_clock_advance(&c, 4) == 1 && !c.remainder);
    uint64_t end = shimmy_clock_now() + 1000000;
    shimmy_clock_sleep(end);
    CHECK(shimmy_clock_now() >= end);
}

static void expect(ShimmyFiles *files, int ch) {
    FILE *f = shimmy_files_open(files, "asset");
    CHECK(f && fgetc(f) == ch);
    must_close(f);
}

static void files(void) {
    const char *mods[] = {"mod"};
    ShimmyFiles layers = {"base", "user", mods, 1};
    const char *dirs[] = {"base", "user", "mod"};
    for (int i = 0; i < 3; i++) {
        CHECK(SDL_CreateDirectory(dirs[i]));
        char path[64];
        must_format(path, sizeof path, "%s/asset", dirs[i]);
        FILE *f = fopen(path, "wb");
        CHECK(f && fputc(i, f) == i && !fclose(f));
    }
    expect(&layers, 2);
    layers.count = 0;
    expect(&layers, 1);
    layers.user = NULL;
    expect(&layers, 0);
    CHECK(!shimmy_files_open(&layers, "../user/asset"));
    CHECK(!shimmy_files_open(&layers, "..\\user\\asset"));
    CHECK(!shimmy_files_open(&layers, "/asset"));
    CHECK(!shimmy_files_open(&layers, "C:asset"));
#ifndef _WIN32
    unlink("base/link");
    CHECK(!symlink("../user", "base/link"));
    CHECK(!shimmy_files_open(&layers, "link/asset"));
    CHECK(!unlink("base/link"));
#endif
}

static void config(void) {
    ShimmySetting s[] = {{"enabled", SHIMMY_BOOL, {.boolean = true}},
                         {"count", SHIMMY_INT, {.integer = -12}},
                         {"gain", SHIMMY_FLOAT, {.number = .375f}},
                         {"name", SHIMMY_STRING, {.string = "A = B"}}};
    FILE *f = fopen("settings", "w+b");
    CHECK(f && shimmy_config_save(f, s, 4) && fseek(f, 0, SEEK_SET) == 0);
    for (int i = 0; i < 4; i++) {
        memset(&s[i].value, 0, sizeof s[i].value);
    }
    CHECK(shimmy_config_load(f, s, 4));
    CHECK(s[0].value.boolean && s[1].value.integer == -12 && s[2].value.number == .375f &&
          !strcmp(s[3].value.string, "A = B"));
    must_close(f);
    f = fopen("settings", "w+b");
    CHECK(f && fputs("enabled=false\ncount=12x\n", f) >= 0 && fseek(f, 0, SEEK_SET) == 0);
    CHECK(!shimmy_config_load(f, s, 4) && s[0].value.boolean);
    must_close(f);

    /* The path form replaces the file whole and leaves no temporary file. */
    s[1].value.integer = 5;
    CHECK(shimmy_config_save_path("saved", s, 4));
    s[1].value.integer = 6;
    CHECK(shimmy_config_save_path("saved", s, 4));
    s[1].value.integer = 0;
    CHECK(shimmy_config_load_path("saved", s, 4) && s[1].value.integer == 6);
    CHECK(!SDL_GetPathInfo("saved.tmp", NULL));
    /* A save that fails keeps the earlier file. */
    s[2].value.number = INFINITY;
    CHECK(!shimmy_config_save_path("saved", s, 4));
    CHECK(shimmy_config_load_path("saved", s, 4) && s[1].value.integer == 6 && s[2].value.number == .375f);
    CHECK(!shimmy_config_load_path("missing", s, 4) && s[1].value.integer == 6);
}

static void on_upload(void *arg, const char *path, uint64_t size) {
    CHECK(!strcmp(path, "persist/inbox/sample.bin") && size == 12);
    ++*(int *)arg;
}

static void persist(void) {
    CHECK(shimmy_files_persist_mount("persist"));
    CHECK(shimmy_files_persist_mount("persist"));
    SDL_PathInfo info;
    CHECK(SDL_GetPathInfo("persist/inbox", &info) && info.type == SDL_PATHTYPE_DIRECTORY);
    CHECK(!shimmy_files_persist_mount(NULL) && !shimmy_files_persist_mount(""));
    CHECK(!shimmy_files_persist_mount("absent/below"));
    /* A file in the place of a folder is refused. */
    CHECK(!shimmy_files_persist_mount("settings"));
    CHECK(SDL_CreateDirectory("blocked"));
    FILE *f = fopen("blocked/inbox", "wb");
    CHECK(f && !fclose(f));
    CHECK(!shimmy_files_persist_mount("blocked"));

    int uploads = 0;
    shimmy_files_on_upload(on_upload, &uploads);
    shimmy_files_upload_done("persist/inbox/sample.bin", 12);
    CHECK(uploads == 1);
    shimmy_files_on_upload(NULL, NULL);
    shimmy_files_upload_done("persist/inbox/sample.bin", 12);
    CHECK(uploads == 1);
}

static void viewport(void) {
    ShimmyViewport vp;
    SDL_Window *w = shimmy_video_open("viewport", 320, 200);
    CHECK(w && shimmy_video_viewport(w, 4, 3, &vp));
    CHECK(vp.w == 266 && vp.h == 200 && vp.x == 27 && vp.y == 0);
    CHECK(shimmy_video_viewport(w, 2, 1, &vp) && vp.w == 320 && vp.h == 160 && vp.x == 0 && vp.y == 20);
    CHECK(!shimmy_video_viewport(w, 0, 3, &vp) && !shimmy_video_viewport(w, 4, 3, NULL));
    CHECK(!shimmy_video_webgpu_available() && !shimmy_video_open_api("web", 1, 1, SHIMMY_VIDEO_WEBGPU));
    SDL_DestroyWindow(w);
}

static void cpu_budget(void) {
    ShimmyCpuBudget b;
    shimmy_runtime_probe_cpu_budget(&b);
    CHECK(b.online_cpus >= 1.0 && b.effective_cpus > 0.0 && b.recommended_workers >= 1);
    CHECK(shimmy_runtime_effective_cpu_count() > 0.0);
    CHECK(shimmy_runtime_recommended_worker_threads(4) >= 1);
}

int main(void) {
    CHECK(SDL_Init(SDL_INIT_AUDIO | SDL_INIT_VIDEO | SDL_INIT_GAMEPAD));
    CHECK(!strcmp(SDL_GetCurrentVideoDriver(), "dummy"));
    CHECK(!strcmp(SDL_GetCurrentAudioDriver(), "dummy"));
    video();
    audio();
    input();
    identities();
    timing();
    files();
    config();
    persist();
    viewport();
    cpu_budget();
    SDL_Quit();
    return 0;
}
