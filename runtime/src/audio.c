/* SPDX-License-Identifier: MIT */

#include "shimmy/runtime/audio.h"

#include <string.h>

#include <motech/status.h>

/** Stereo frames of signed 16 bit samples, which is what MoTechAudioApi mixes. */
enum { CHANNELS = 2, FRAME_BYTES = CHANNELS * (int)sizeof(int16_t), BLOCK_FRAMES = 256 };

/** Frames that stay queued in each latency mode. */
static const size_t LATENCY_FRAMES[MOTECH_AUDIO_LATENCY_COUNT] = {2048, 4096, 6144};

/** Destroys the output stream and forgets its device. */
static void drop_stream(ShimmyAudio *audio) {
    if (audio->stream) {
        SDL_DestroyAudioStream(audio->stream);
    }
    audio->stream = NULL;
    audio->device = 0;
}

/** Opens, gains and resumes a stream on a device. The stream in use changes only on success. */
static bool connect_output(ShimmyAudio *audio, SDL_AudioDeviceID id) {
    const SDL_AudioSpec spec = {SDL_AUDIO_S16, CHANNELS, audio->rate};
    SDL_AudioStream *stream = SDL_OpenAudioDeviceStream(id, &spec, NULL, NULL);
    if (!stream) {
        return false;
    }
    /* The stream can lose its binding before the removal event arrives. */
    const SDL_AudioDeviceID device = SDL_GetAudioStreamDevice(stream);
    if (!device || !SDL_SetAudioStreamGain(stream, audio->muted ? 0.0f : 1.0f) ||
        !SDL_ResumeAudioStreamDevice(stream)) {
        SDL_DestroyAudioStream(stream);
        return false;
    }
    drop_stream(audio);
    audio->stream = stream;
    audio->device = device;
    return true;
}

/** The playback device of a key, or 0 when none has it. */
static SDL_AudioDeviceID find_device(const char *key) {
    if (strcmp(key, SHIMMY_AUDIO_DEFAULT_DEVICE) == 0) {
        return SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    }
    int count = 0;
    SDL_AudioDeviceID *devices = SDL_GetAudioPlaybackDevices(&count);
    SDL_AudioDeviceID found = 0;
    for (int i = 0; devices && !found && i < count; i++) {
        const char *name = SDL_GetAudioDeviceName(devices[i]);
        found = name && strcmp(name, key) == 0 ? devices[i] : 0;
    }
    SDL_free(devices);
    return found;
}

/** Opens the chosen device, or the system default while the chosen one is away. */
static bool reconnect(ShimmyAudio *audio) {
    const SDL_AudioDeviceID chosen = find_device(audio->key);
    drop_stream(audio);
    return connect_output(audio, chosen ? chosen : SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK);
}

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <emscripten/html5.h>

/** Resumes the context SDL plays through. The browser allows that once the player used the page. Some
 * keys, such as Escape, do not count. */
EM_JS(int, shimmy_js_resume_audio, (void), {
    var context = Module["SDL3"].audioContext;
    if (context.state === "running")
        return 1;
    if (!navigator.userActivation.hasBeenActive)
        return 0;
    context.resume();
    return 1;
})

static ShimmyAudio *gesture_target;

/** Removes the page listeners that wait for a user gesture. */
static void disarm_gesture(void) {
    emscripten_set_click_callback(EMSCRIPTEN_EVENT_TARGET_DOCUMENT, NULL, false, NULL);
    emscripten_set_keydown_callback(EMSCRIPTEN_EVENT_TARGET_DOCUMENT, NULL, false, NULL);
    emscripten_set_touchend_callback(EMSCRIPTEN_EVENT_TARGET_DOCUMENT, NULL, false, NULL);
    gesture_target = NULL;
}

/** Unlocks audio when a user gesture can resume the context. */
static bool on_gesture(void *user) {
    ShimmyAudio *audio = user;
    /* A stream that lost its device has no context to resume. */
    if (audio != gesture_target || !audio->stream || !shimmy_js_resume_audio()) {
        return false;
    }
    SDL_ResumeAudioStreamDevice(audio->stream);
    audio->unlocked = true;
    /* Returning false lets the page see the gesture too. The listeners stay until the unlock. */
    disarm_gesture();
    return false;
}

/** Treats a mouse click as a user gesture. */
static bool on_click(int type, const EmscriptenMouseEvent *event, void *user) {
    (void)type;
    (void)event;
    return on_gesture(user);
}

/** Treats a key press as a user gesture. */
static bool on_key(int type, const EmscriptenKeyboardEvent *event, void *user) {
    (void)type;
    (void)event;
    return on_gesture(user);
}

/** Treats a lifted finger as a user gesture. */
static bool on_touch(int type, const EmscriptenTouchEvent *event, void *user) {
    (void)type;
    (void)event;
    return on_gesture(user);
}

/** Listens for the first gesture that may unlock audio. */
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
    if (audio == gesture_target) {
        disarm_gesture();
    }
#endif
    drop_stream(audio);
    SDL_free(audio->listed);
    *audio = (ShimmyAudio){0};
}

bool shimmy_audio_open(ShimmyAudio *audio, const MoTechAudioApi *mixer, int rate) {
    *audio = (ShimmyAudio){.mixer = mixer,
                           .rate = rate,
                           .speakers = MOTECH_SPEAKERS_AUTO,
                           .latency = MOTECH_AUDIO_LATENCY_BALANCED,
                           .key = SHIMMY_AUDIO_DEFAULT_DEVICE,
                           .unlocked = true};
    bool ok = connect_output(audio, SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK);
#ifdef __EMSCRIPTEN__
    if (ok && !shimmy_js_resume_audio()) {
        arm_gesture(audio);
    }
#endif
    return ok;
}

/** Mixes up to count frames and queues them. Returns the frames queued, or 0 on a refusal. */
static size_t queue_block(ShimmyAudio *audio, size_t count) {
    int16_t block[BLOCK_FRAMES * CHANNELS];
    const size_t wanted = count < BLOCK_FRAMES ? count : BLOCK_FRAMES;
    const int mixed = audio->mixer->mix_frames(audio->mixer->self, block, wanted);
    if (mixed <= 0 || (size_t)mixed > wanted ||
        !SDL_PutAudioStreamData(audio->stream, block, mixed * FRAME_BYTES)) {
        return 0;
    }
    return (size_t)mixed;
}

bool shimmy_audio_pump(ShimmyAudio *audio) {
    if (!audio->stream) {
        return false;
    }
    const int queued = SDL_GetAudioStreamQueued(audio->stream);
    if (queued < 0) {
        return false;
    }
    const size_t target = LATENCY_FRAMES[audio->latency];
    size_t held = (size_t)queued / FRAME_BYTES;
    while (held < target) {
        const size_t added = queue_block(audio, target - held);
        if (!added) {
            return false;
        }
        held += added;
    }
    return true;
}

/** Tells whether the event removed the playback device the stream plays on. */
static bool lost_output(const ShimmyAudio *audio, const SDL_Event *event) {
    if (event->type != SDL_EVENT_AUDIO_DEVICE_REMOVED || event->adevice.recording) {
        return false;
    }
    return audio->stream && event->adevice.which == audio->device;
}

/** Tells whether a playback device arrived while an opened output has no stream. */
static bool gained_output(const ShimmyAudio *audio, const SDL_Event *event) {
    if (event->type != SDL_EVENT_AUDIO_DEVICE_ADDED || event->adevice.recording) {
        return false;
    }
    return audio->mixer && !audio->stream;
}

bool shimmy_audio_event(ShimmyAudio *audio, const SDL_Event *event) {
    if (lost_output(audio, event) || gained_output(audio, event)) {
        return reconnect(audio);
    }
    return audio->stream != NULL;
}

/** Tells whether a device name can be saved as a key: short, and no quote or line break. */
static bool saveable(const char *name) {
    if (!name || !*name || strcmp(name, SHIMMY_AUDIO_DEFAULT_DEVICE) == 0) {
        return false;
    }
    const size_t length = strlen(name);
    return length < MOTECH_AUDIO_OPTION_TEXT_MAX && strcspn(name, "\"\r\n") == length;
}

/** Lists the devices again and counts them beside the system default. */
static size_t device_count(void *self) {
    ShimmyAudio *audio = self;
    int count = 0;
    SDL_free(audio->listed);
    audio->listed = SDL_GetAudioPlaybackDevices(&count);
    audio->listed_count = 0;
    for (int i = 0; audio->listed && i < count; i++) {
        if (saveable(SDL_GetAudioDeviceName(audio->listed[i]))) {
            audio->listed[audio->listed_count++] = audio->listed[i];
        }
    }
    return audio->listed_count + 1;
}

/** The saved key of one listed device. */
static const char *device_key(void *self, size_t index) {
    const ShimmyAudio *audio = self;
    if (!index) {
        return SHIMMY_AUDIO_DEFAULT_DEVICE;
    }
    return index <= audio->listed_count ? SDL_GetAudioDeviceName(audio->listed[index - 1]) : NULL;
}

/** The shown name of one listed device. */
static const char *device_label(void *self, size_t index) {
    return index ? device_key(self, index) : "Auto";
}

/** The layouts that a stereo mix renders. */
static uint32_t speaker_layouts(void *self) {
    (void)self;
    return (1U << (unsigned)MOTECH_SPEAKERS_AUTO) | (1U << (unsigned)MOTECH_SPEAKERS_HEADPHONES) |
           (1U << (unsigned)MOTECH_SPEAKERS_STEREO);
}

/** MOTECH_OK for a config that this backend can play. */
static int judge(const MoTechAudioOutputConfig *config) {
    if (!config || !config->device || strlen(config->device) >= MOTECH_AUDIO_OPTION_TEXT_MAX) {
        return MOTECH_ERR_INVALID;
    }
    if (config->speakers >= MOTECH_SPEAKERS_COUNT || config->latency >= MOTECH_AUDIO_LATENCY_COUNT) {
        return MOTECH_ERR_INVALID;
    }
    const bool surround = config->speakers > MOTECH_SPEAKERS_STEREO;
    return surround || config->spatial ? MOTECH_ERR_UNSUPPORTED : MOTECH_OK;
}

/** Moves the stream to the device of a key. A refusal leaves the previous stream playing. */
static int move_output(ShimmyAudio *audio, const char *key) {
    if (audio->stream && strcmp(key, audio->key) == 0) {
        return MOTECH_OK;
    }
    const SDL_AudioDeviceID id = find_device(key);
    if (!id) {
        return MOTECH_ERR_NOT_FOUND;
    }
    if (!connect_output(audio, id)) {
        return MOTECH_ERR_IO;
    }
    /* judge bounded the length, and the key may be the one held already. */
    memmove(audio->key, key, strlen(key) + 1);
    return MOTECH_OK;
}

/** Reopens the output as the config asks. */
static int apply(void *self, const MoTechAudioOutputConfig *config) {
    ShimmyAudio *audio = self;
    int status = judge(config);
    if (status == MOTECH_OK) {
        status = move_output(audio, config->device);
    }
    if (status == MOTECH_OK) {
        audio->speakers = config->speakers;
        audio->latency = config->latency;
    }
    return status;
}

/** Mutes or unmutes the stream, and every later one. */
static int set_muted(void *self, bool muted) {
    ShimmyAudio *audio = self;
    if (audio->stream && !SDL_SetAudioStreamGain(audio->stream, muted ? 0.0f : 1.0f)) {
        return MOTECH_ERR_IO;
    }
    audio->muted = muted;
    return MOTECH_OK;
}

MoTechAudioOutputApi shimmy_audio_output_api(ShimmyAudio *audio) {
    return (MoTechAudioOutputApi){.self = audio,
                                  .device_count = device_count,
                                  .device_key = device_key,
                                  .device_label = device_label,
                                  .speaker_layouts = speaker_layouts,
                                  .apply = apply,
                                  .set_muted = set_muted};
}

MoTechAudioOutputConfig shimmy_audio_output_config(const ShimmyAudio *audio) {
    return (MoTechAudioOutputConfig){audio->key, audio->speakers, false, audio->latency};
}
