/* SPDX-License-Identifier: MIT */

#include "shimmy/runtime/audio.h"

static void drop_stream(ShimmyAudio *audio) {
    if (audio->stream)
        SDL_DestroyAudioStream(audio->stream);
    audio->stream = NULL;
    audio->device = 0;
}

static bool connect_output(ShimmyAudio *audio) {
    audio->stream =
        SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &audio->spec, NULL, NULL);
    if (!audio->stream)
        return false;
    /* The stream can lose its binding before the removal event arrives. */
    audio->device = SDL_GetAudioStreamDevice(audio->stream);
    if (audio->device && SDL_SetAudioStreamGain(audio->stream, audio->gain) &&
        SDL_ResumeAudioStreamDevice(audio->stream))
        return true;
    drop_stream(audio);
    return false;
}

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <emscripten/html5.h>

/* The shell page records every AudioContext the page makes in Module.shimmyAudioContexts. */
EM_JS(int, shimmy_js_resume_audio, (void), {
    var list = (typeof Module !== "undefined" && Module.shimmyAudioContexts) || [];
    var running = list.length > 0;
    for (var i = 0; i < list.length; i++) {
        if (list[i].state !== "running") {
            list[i].resume();
            running = running && list[i].state === "running";
        }
    }
    return running ? 1 : 0;
});

static ShimmyAudio *gesture_target;

static void disarm_gesture(void) {
    emscripten_set_click_callback(EMSCRIPTEN_EVENT_TARGET_DOCUMENT, NULL, false, NULL);
    emscripten_set_keydown_callback(EMSCRIPTEN_EVENT_TARGET_DOCUMENT, NULL, false, NULL);
    emscripten_set_touchend_callback(EMSCRIPTEN_EVENT_TARGET_DOCUMENT, NULL, false, NULL);
    gesture_target = NULL;
}

static bool on_gesture(void *user) {
    ShimmyAudio *audio = user;
    if (audio != gesture_target)
        return false;
    shimmy_js_resume_audio();
    if (audio->stream)
        SDL_ResumeAudioStreamDevice(audio->stream);
    audio->unlocked = true;
    /* Returning false lets the page see the gesture too. The listeners stay until the unlock. */
    disarm_gesture();
    return false;
}

static bool on_click(int type, const EmscriptenMouseEvent *event, void *user) {
    (void)type;
    (void)event;
    return on_gesture(user);
}

static bool on_key(int type, const EmscriptenKeyboardEvent *event, void *user) {
    (void)type;
    (void)event;
    return on_gesture(user);
}

static bool on_touch(int type, const EmscriptenTouchEvent *event, void *user) {
    (void)type;
    (void)event;
    return on_gesture(user);
}

static void arm_gesture(ShimmyAudio *audio) {
    audio->unlocked = false;
    gesture_target = audio;
    emscripten_set_click_callback(EMSCRIPTEN_EVENT_TARGET_DOCUMENT, audio, false, on_click);
    emscripten_set_keydown_callback(EMSCRIPTEN_EVENT_TARGET_DOCUMENT, audio, false, on_key);
    emscripten_set_touchend_callback(EMSCRIPTEN_EVENT_TARGET_DOCUMENT, audio, false, on_touch);
}
#endif

void shimmy_audio_close(ShimmyAudio *audio) {
#ifdef __EMSCRIPTEN__
    /* The listeners hold a pointer to audio, which the caller may free after the close. */
    if (audio == gesture_target)
        disarm_gesture();
#endif
    drop_stream(audio);
}

bool shimmy_audio_open(ShimmyAudio *audio, SDL_AudioSpec spec) {
    *audio = (ShimmyAudio){.spec = spec, .gain = 1, .unlocked = true};
    bool ok = connect_output(audio);
#ifdef __EMSCRIPTEN__
    if (ok && !shimmy_js_resume_audio())
        arm_gesture(audio);
#endif
    return ok;
}

bool shimmy_audio_write(ShimmyAudio *audio, const void *samples, int bytes) {
    return audio->stream && SDL_PutAudioStreamData(audio->stream, samples, bytes);
}

bool shimmy_audio_volume(ShimmyAudio *audio, float gain) {
    if (!(gain >= 0 && gain <= 1))
        return false;
    if (audio->stream && !SDL_SetAudioStreamGain(audio->stream, gain))
        return false;
    audio->gain = gain;
    return true;
}

bool shimmy_audio_event(ShimmyAudio *audio, const SDL_Event *event) {
    if (event->type == SDL_EVENT_AUDIO_DEVICE_REMOVED && !event->adevice.recording &&
        audio->stream && event->adevice.which == audio->device) {
        drop_stream(audio);
        return connect_output(audio);
    }
    if (event->type == SDL_EVENT_AUDIO_DEVICE_ADDED && !event->adevice.recording && !audio->stream)
        return connect_output(audio);
    return audio->stream != NULL;
}
