/* SPDX-License-Identifier: MIT */

#include "shimmy/runtime/audio.h"

void shimmy_audio_close(ShimmyAudio *audio) {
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
    shimmy_audio_close(audio);
    return false;
}

bool shimmy_audio_open(ShimmyAudio *audio, SDL_AudioSpec spec) {
    *audio = (ShimmyAudio){.spec = spec, .gain = 1};
    return connect_output(audio);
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
        shimmy_audio_close(audio);
        return connect_output(audio);
    }
    if (event->type == SDL_EVENT_AUDIO_DEVICE_ADDED && !event->adevice.recording && !audio->stream)
        return connect_output(audio);
    return audio->stream != NULL;
}
