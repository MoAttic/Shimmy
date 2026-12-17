/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_RUNTIME_AUDIO_H
#define SHIMMY_RUNTIME_AUDIO_H
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <SDL3/SDL.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    SDL_AudioSpec spec;
    SDL_AudioStream *stream;
    SDL_AudioDeviceID device;
    float gain;
    /* Browsers keep audio suspended until a user gesture. False until one arrives (always true
     * outside a browser). shimmy_audio_write still queues samples while locked. */
    bool unlocked;
} ShimmyAudio;

/* Open once, then forward device events even if the initial open failed. */
bool shimmy_audio_open(ShimmyAudio *audio, SDL_AudioSpec spec);
bool shimmy_audio_write(ShimmyAudio *audio, const void *samples, int bytes);
bool shimmy_audio_volume(ShimmyAudio *audio, float gain);
bool shimmy_audio_event(ShimmyAudio *audio, const SDL_Event *event);
void shimmy_audio_close(ShimmyAudio *audio);
#ifdef __cplusplus
}
#endif
#endif
