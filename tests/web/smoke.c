/* SPDX-License-Identifier: MIT */
/* WebAssembly smoke program. It runs under node (no window, no OPFS) and in a headless browser
 * through the web bundle. It prints "SMOKE PASS" and sets document.title to it when every check
 * that its environment can run has passed. In a browser it then exits, which emrun reports. */
#include "shimmy/runtime.h"
#include <emscripten.h>
#include <GLES3/gl3.h>
#include <stdlib.h>
#include <string.h>

static int failures;
static int frames;
static int uploaded;

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            printf("SMOKE FAIL line %d: %s\n", __LINE__, #expr);                                   \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

EM_JS(int, in_browser, (void), { return typeof window !== "undefined" ? 1 : 0; });
EM_JS(void, set_title, (const char *text), { if (typeof document !== "undefined") document.title = UTF8ToString(text); });

EM_JS(int, abort_requested, (void), { return typeof location !== "undefined" && location.search.indexOf("abort") >= 0 ? 1 : 0; });

static void on_upload(void *arg, const char *path, uint64_t size) {
    (void)arg;
    /* The smoke program simulates sample.bin itself. A file dropped on the page arrives here too. */
    CHECK(!strncmp(path, "/persist/inbox/", 15) && size > 0);
    uploaded++;
}

static bool frame(void *arg, uint64_t now_ns) {
    (void)arg;
    static uint64_t last;
    CHECK(now_ns >= last);
    last = now_ns;
    frames++;
    if (frames < 5)
        return true;
    CHECK(frames == 5);
    printf("SMOKE frames=%d failures=%d\n", frames, failures);
    const char *verdict = failures ? "SMOKE FAIL" : "SMOKE PASS";
    printf("%s\n", verdict);
    set_title(verdict);
    /* Open the page with ?abort to see the crash card on an intentional abort. */
    if (abort_requested()) {
        printf("Intentional abort requested by the page address\n");
        abort();
    }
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

    CHECK(shimmy_video_webgpu_available() == (browser && emscripten_run_script_int("!!navigator.gpu")));
    if (browser && SDL_Init(SDL_INIT_VIDEO)) {
        SDL_Window *w = shimmy_video_open_api("smoke", 640, 480, SHIMMY_VIDEO_WEBGL2);
        CHECK(w);
        ShimmyViewport vp;
        CHECK(w && shimmy_video_viewport(w, 4, 3, &vp));
        SDL_GLContext gl = w ? SDL_GL_CreateContext(w) : NULL;
        CHECK(gl);
        if (gl) {
            /* Dark border, then the logical 4:3 area in the Ko-fi coral inside the viewport. */
            glClearColor(0.05f, 0.05f, 0.07f, 1);
            glClear(GL_COLOR_BUFFER_BIT);
            glEnable(GL_SCISSOR_TEST);
            glScissor(vp.x, vp.y, vp.w, vp.h);
            glClearColor(0.96f, 0.45f, 0.45f, 1);
            glClear(GL_COLOR_BUFFER_BIT);
            glDisable(GL_SCISSOR_TEST);
            CHECK(SDL_GL_SwapWindow(w));
            printf("GL: %s\n", (const char *)glGetString(GL_VERSION));
        }
        if (w) {
            int pw, ph;
            SDL_GetWindowSizeInPixels(w, &pw, &ph);
            printf("viewport %d,%d %dx%d in %dx%d\n", vp.x, vp.y, vp.w, vp.h, pw, ph);
            CHECK(vp.w * 3 == vp.h * 4 || vp.w * 3 + 3 > vp.h * 4);
            CHECK(vp.x * 2 + vp.w <= pw + 1 && vp.y * 2 + vp.h <= ph + 1);
        }
    }
    ShimmyClock clock = {10, 0};
    CHECK(shimmy_clock_advance(&clock, 25) == 2);
    shimmy_clock_run(frame, NULL);
    return 0;
}
