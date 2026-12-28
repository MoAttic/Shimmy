/* SPDX-License-Identifier: MIT */
/* The boot check of the web bundle. CI starts it in a headless browser through emrun, which reports
 * the exit code: 0 when a file persists, a window, audio and gamepads open and five frames draw.
 * It needs a cross-origin isolated page with OPFS, so it runs in a browser only. */
#include "shimmy/runtime.h"

#include <GLES3/gl3.h>
#include <emscripten.h>
#include <stdio.h>
#include <string.h>

/* A game reaches its WebGPU device through emscripten_webgpu_get_device. This program links no
 * WebGPU port, so it clears one frame from the page. */
EM_JS(int, clear_with_webgpu, (void), {
    const device = Module["preinitializedWebGPUDevice"];
    const context = Module["canvas"].getContext("webgpu");
    if (!device || !context)
        return 0;
    context.configure({device, format : navigator.gpu.getPreferredCanvasFormat()});
    const encoder = device.createCommandEncoder();
    const view = context.getCurrentTexture().createView();
    const clearValue = {r : 0.96, g : 0.45, b : 0.45, a : 1};
    encoder.beginRenderPass({colorAttachments : [ {view, clearValue, loadOp : "clear", storeOp : "store"} ]}).end();
    device.queue.submit([encoder.finish()]);
    return 1;
})

enum { FRAMES = 5, UPLOAD_BYTES = 12 };

static struct {
    SDL_Window *window;
    ShimmyAudio audio;
    ShimmyInput input;
    uint64_t last_ns;
    int frames;
    int uploads;
    int failures;
} game;

static void expect(bool held, const char *what) {
    if (!held) {
        (void)printf("boot check failed: %s\n", what);
        game.failures++;
    }
}

/* A file written under path reads back. */
static void file_survives(const char *path) {
    char text[UPLOAD_BYTES + 1] = {0};
    FILE *file = fopen(path, "wb");
    expect(file && fwrite("hello world\n", 1, UPLOAD_BYTES, file) == UPLOAD_BYTES && !fclose(file), "a file is written");
    file = fopen(path, "rb");
    expect(file && fread(text, 1, UPLOAD_BYTES, file) == UPLOAD_BYTES && !fclose(file), "the file is read");
    expect(strcmp(text, "hello world\n") == 0, "the file holds what was written");
}

static void count_upload(void *arg, const char *path, uint64_t size) {
    (void)arg;
    game.uploads += size == UPLOAD_BYTES && strncmp(path, "/persist/inbox/", 15) == 0;
}

/* The browser storage mounts, keeps files and hands a finished upload to the game. */
static void storage(void) {
    expect(shimmy_files_persist_mount("/persist"), "the browser storage mounts");
    file_survives("/persist/settings");
    file_survives("/persist/inbox/sample.bin");
    shimmy_files_on_upload(count_upload, NULL);
    shimmy_files_upload_done("/persist/inbox/sample.bin", UPLOAD_BYTES);
    expect(game.uploads == 1, "the upload reaches the game");
}

/* The window, its 4:3 viewport, audio and input open. */
static void devices(void) {
    expect(SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD), "SDL starts");
    ShimmyVideoApi api = shimmy_video_best_api();
    game.window = shimmy_video_open_api("Shimmy boot check", 640, 480, api);
    expect(game.window != NULL, "the window opens");
    if (game.window && api == SHIMMY_VIDEO_WEBGL2) {
        expect(SDL_GL_CreateContext(game.window) != NULL, "the WebGL2 context opens");
    }
    ShimmyViewport view = {0};
    int width = 0;
    int height = 0;
    expect(game.window && shimmy_video_viewport(game.window, 4, 3, &view) &&
               SDL_GetWindowSizeInPixels(game.window, &width, &height),
           "the viewport is answered");
    expect(view.x * 2 + view.w <= width + 1 && view.y * 2 + view.h <= height + 1, "the viewport fits the window");
    expect(shimmy_audio_open(&game.audio, (SDL_AudioSpec){SDL_AUDIO_F32, 2, 48000}), "audio opens");
    shimmy_input_open(&game.input);
}

/* A dark border with the logical 4:3 area in coral. */
static void draw(void) {
    if (shimmy_video_best_api() == SHIMMY_VIDEO_WEBGPU) {
        expect(clear_with_webgpu(), "WebGPU draws");
        return;
    }
    ShimmyViewport view;
    expect(shimmy_video_viewport(game.window, 4, 3, &view), "the viewport is answered");
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0.05f, 0.05f, 0.07f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_SCISSOR_TEST);
    glScissor(view.x, view.y, view.w, view.h);
    glClearColor(0.96f, 0.45f, 0.45f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    expect(SDL_GL_SwapWindow(game.window), "the frame is presented");
}

static bool frame(void *arg, uint64_t now_ns) {
    (void)arg;
    expect(now_ns >= game.last_ns, "the clock never runs back");
    game.last_ns = now_ns;
    if (game.window) {
        draw();
    }
    if (++game.frames < FRAMES) {
        return true;
    }
    (void)printf("boot check: %d frames, %d failures\n", game.frames, game.failures);
    emscripten_force_exit(game.failures ? 1 : 0);
    return false;
}

int main(void) {
    file_survives("/settings");
    storage();
    devices();
    shimmy_clock_run(frame, NULL);
    return 0;
}
