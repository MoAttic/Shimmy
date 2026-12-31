/* SPDX-License-Identifier: MIT */
/* The boot check of the web bundle. CI starts it in a headless browser through emrun, which reports
 * the exit code: 0 when a file persists, a window and audio open and five frames draw.
 * It needs a cross-origin isolated page with OPFS, so it runs in a browser only. */
#include "shimmy/runtime.h"

#include <GLES3/gl3.h>
#include <emscripten.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include <motech/status.h>
#include <motech/viewport.h>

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
    ShimmyGlHost gl;
    double last;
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

/* The mixer of the boot check is silent. */
static int silence(void *self, int16_t *out, size_t frames) {
    (void)self;
    memset(out, 0, frames * 2 * sizeof *out);
    return (int)frames;
}

static const MoTechAudioApi mixer = {.mix_frames = silence};

static int make_folder(void *self, const char *path) {
    (void)self;
    struct stat st;
    const bool there = mkdir(path, 0777) == 0 || (stat(path, &st) == 0 && S_ISDIR(st.st_mode));
    return there ? MOTECH_OK : MOTECH_ERR_IO;
}

static const MoTechFs files = {.mkdir = make_folder};

/* The browser storage mounts, keeps files and hands a finished upload to the game. */
static void storage(void) {
    expect(shimmy_files_persist_mount(&files, "/persist"), "the browser storage mounts");
    file_survives("/persist/settings");
    file_survives("/persist/inbox/sample.bin");
    shimmy_files_on_upload(count_upload, NULL);
    shimmy_files_upload_done("/persist/inbox/sample.bin", UPLOAD_BYTES);
    expect(game.uploads == 1, "the upload reaches the game");
}

/* The window and audio open. */
static void devices(void) {
    expect(SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO), "SDL starts");
    ShimmyVideoApi api = shimmy_video_best_api();
    game.window = shimmy_video_open_api("Shimmy boot check", 640, 480, api);
    expect(game.window != NULL, "the window opens");
    if (game.window && api == SHIMMY_VIDEO_WEBGL2) {
        expect(shimmy_video_gl_open(&game.gl, game.window), "the WebGL2 context opens");
    }
    expect(shimmy_audio_open(&game.audio, &mixer, 48000), "audio opens");
}

/* The 4:3 area of the drawable. */
static MoTechViewportRect area(void) {
    int width = 0;
    int height = 0;
    MoTechViewportRect view = {0};
    expect(SDL_GetWindowSizeInPixels(game.window, &width, &height) &&
               motech_viewport_fit((float)width, (float)height, 4.0f / 3.0f, &view) == MOTECH_OK,
           "the viewport is answered");
    return view;
}

/* A dark border with the logical 4:3 area in coral. */
static void draw(void) {
    if (shimmy_video_best_api() == SHIMMY_VIDEO_WEBGPU) {
        expect(clear_with_webgpu(), "WebGPU draws");
        return;
    }
    const MoTechViewportRect view = area();
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0.05f, 0.05f, 0.07f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_SCISSOR_TEST);
    glScissor((GLint)view.x, (GLint)view.y, (GLsizei)view.w, (GLsizei)view.h);
    glClearColor(0.96f, 0.45f, 0.45f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    game.gl.host.swap(game.gl.host.self);
}

static bool frame(void *arg, double now) {
    (void)arg;
    expect(now >= game.last, "the clock never runs back");
    game.last = now;
    expect(shimmy_audio_pump(&game.audio), "audio is pumped");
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
