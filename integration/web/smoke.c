/* SPDX-License-Identifier: MIT */
/* WebAssembly smoke program. It runs under node (no window, no OPFS) and in a headless browser
 * through the web bundle. It prints "SMOKE PASS" when every check that its environment can run has
 * passed. In a browser it then exits, which emrun reports. With ?stay in the page address it keeps
 * running and prints what reaches it, which page_test.mjs reads. */
#include "shimmy/runtime.h"
#include <emscripten.h>
#include <GLES3/gl3.h>
#include <stdlib.h>
#include <string.h>

static int failures;
static int frames;
static int uploaded;
static SDL_Window *window;
static ShimmyAudio audio;
static ShimmyInput input;

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            printf("SMOKE FAIL line %d: %s\n", __LINE__, #expr);                                   \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

EM_JS(int, in_browser, (void), { return typeof window !== "undefined" ? 1 : 0; })
EM_JS(int, page_asks_for, (const char *word), {
    return typeof location !== "undefined" && location.search.includes(UTF8ToString(word)) ? 1 : 0;
})

/* A game does this through emscripten_webgpu_get_device. The smoke program links no WebGPU port. */
EM_JS(int, clear_webgpu, (void), {
    var device = Module["preinitializedWebGPUDevice"];
    var context = Module["canvas"].getContext("webgpu");
    if (!device || !context)
        return 0;
    context.configure({device : device, format : navigator.gpu.getPreferredCanvasFormat()});
    var encoder = device.createCommandEncoder();
    var target = {view : context.getCurrentTexture().createView(), loadOp : "clear", storeOp : "store"};
    target.clearValue = {r : 0.96, g : 0.45, b : 0.45, a : 1};
    encoder.beginRenderPass({colorAttachments : [target]}).end();
    device.queue.submit([encoder.finish()]);
    return 1;
})

static void on_upload(void *arg, const char *path, uint64_t size) {
    (void)arg;
    /* The smoke program simulates sample.bin itself. A file dropped on the page arrives here too. */
    FILE *f = fopen(path, "rb");
    CHECK(!strncmp(path, "/persist/inbox/", 15) && f && !fseek(f, 0, SEEK_END) && (uint64_t)ftell(f) == size);
    if (f)
        fclose(f);
    printf("upload %s %llu\n", path, (unsigned long long)size);
    uploaded++;
}

/* A dark border, then the logical 4:3 area in coral inside the viewport. */
static void draw(void) {
    if (shimmy_video_best_api() == SHIMMY_VIDEO_WEBGPU) {
        CHECK(clear_webgpu());
        return;
    }
    ShimmyViewport vp;
    CHECK(shimmy_video_viewport(window, 4, 3, &vp));
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0.05f, 0.05f, 0.07f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_SCISSOR_TEST);
    glScissor(vp.x, vp.y, vp.w, vp.h);
    glClearColor(0.96f, 0.45f, 0.45f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    CHECK(SDL_GL_SwapWindow(window));
}

/* One frame of the page that stays: prints each change of size, audio, keys, pointer and touches. */
static void report(void) {
    static bool unlocked;
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        shimmy_input_event(&input, &e);
        if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED)
            printf("pixels %dx%d\n", (int)e.window.data1, (int)e.window.data2);
        if (e.type == SDL_EVENT_KEY_DOWN)
            printf("key %s\n", SDL_GetScancodeName(e.key.scancode));
        if (e.type == SDL_EVENT_FINGER_DOWN)
            printf("touches %d\n", input.touch_count);
        if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT)
            printf("capture %d\n", shimmy_input_capture(window, true));
        if (e.type == SDL_EVENT_KEY_DOWN && e.key.scancode == SDL_SCANCODE_S)
            CHECK(shimmy_files_export_saves());
    }
    if (audio.unlocked != unlocked)
        printf("audio unlocked\n");
    unlocked = audio.unlocked;
}

static bool frame(void *arg, uint64_t now_ns) {
    (void)arg;
    static uint64_t last;
    CHECK(now_ns >= last);
    last = now_ns;
    frames++;
    if (window) {
        draw();
        report();
    }
    if (frames != 5)
        return true;
    printf("SMOKE frames=%d failures=%d\n", frames, failures);
    printf("%s\n", failures ? "SMOKE FAIL" : "SMOKE PASS");
    /* Open the page with ?abort to see the crash card on an intentional abort. */
    if (page_asks_for("abort")) {
        printf("Intentional abort requested by the page address\n");
        abort();
    }
    if (page_asks_for("stay"))
        return true;
    if (in_browser())
        emscripten_force_exit(failures ? 1 : 0);
    return false;
}

int main(void) {
    int browser = in_browser();
    ShimmySetting s[] = {{"enabled", SHIMMY_BOOL, {.boolean = true}},
                         {"count", SHIMMY_INT, {.integer = 7}},
                         {"name", SHIMMY_STRING, {.string = "web"}}};
    CHECK(!shimmy_config_load_path("/missing/settings", s, 3));
    CHECK(s[1].value.integer == 7);
    CHECK(shimmy_config_save_path("/settings", s, 3));
    s[1].value.integer = 0;
    CHECK(shimmy_config_load_path("/settings", s, 3) && s[1].value.integer == 7);

    /* OPFS needs a browser with cross-origin isolation. Elsewhere the mount reports false. */
    bool persisted = shimmy_files_persist_mount("/persist");
    printf("persist mount: %s\n", persisted ? "OPFS" : "unavailable");
    if (browser)
        CHECK(persisted);
    if (persisted) {
        CHECK(shimmy_config_save_path("/persist/settings", s, 3));
        s[1].value.integer = 0;
        CHECK(shimmy_config_load_path("/persist/settings", s, 3) && s[1].value.integer == 7);
        FILE *f = fopen("/persist/inbox/sample.bin", "wb");
        CHECK(f && fwrite("hello world\n", 1, 12, f) == 12 && !fclose(f));
        shimmy_files_on_upload(on_upload, NULL);
        shimmy_files_upload_done("/persist/inbox/sample.bin", 12);
        CHECK(uploaded == 1);
    }

    CHECK(browser || !shimmy_video_webgpu_available());
    CHECK(browser || !shimmy_files_export_saves());
    if (browser) {
        CHECK(SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD));
        ShimmyVideoApi api = shimmy_video_best_api();
        window = shimmy_video_open_api("Shimmy smoke", 640, 480, api);
        CHECK(window);
        if (window && api == SHIMMY_VIDEO_WEBGL2) {
            CHECK(SDL_GL_CreateContext(window));
            printf("GL: %s\n", (const char *)glGetString(GL_VERSION));
        }
        ShimmyViewport vp = {0};
        int pw = 0, ph = 0;
        CHECK(window && shimmy_video_viewport(window, 4, 3, &vp) && SDL_GetWindowSizeInPixels(window, &pw, &ph));
        printf("viewport %d,%d %dx%d in %dx%d\n", vp.x, vp.y, vp.w, vp.h, pw, ph);
        CHECK(vp.w * 3 == vp.h * 4 || vp.w * 3 + 3 > vp.h * 4);
        CHECK(vp.x * 2 + vp.w <= pw + 1 && vp.y * 2 + vp.h <= ph + 1);
        CHECK(shimmy_audio_open(&audio, (SDL_AudioSpec){SDL_AUDIO_F32, 2, 48000}));
        shimmy_input_open(&input);
    }
    ShimmyClock clock = {10, 0};
    CHECK(shimmy_clock_advance(&clock, 25) == 2);
    shimmy_clock_run(frame, NULL);
    return 0;
}
