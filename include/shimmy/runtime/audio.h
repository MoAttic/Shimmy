/* SPDX-License-Identifier: MIT */
/* The SDL3 output of a MoTech audio mixer, and the MoTech audio output backend of the platform. */
#ifndef SHIMMY_RUNTIME_AUDIO_H
#define SHIMMY_RUNTIME_AUDIO_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <SDL3/SDL.h>
#include <motech/audio.h>
#include <motech/audio_options.h>

/** The device key that follows the system default. */
#define SHIMMY_AUDIO_DEFAULT_DEVICE "auto"

/** The one output stream of a game. Only the functions below write it. */
typedef struct {
    const MoTechAudioApi *mixer; /* borrowed until the close */
    SDL_AudioStream *stream;
    SDL_AudioDeviceID device;
    SDL_AudioDeviceID *listed; /* the playback devices of the last device_count */
    size_t listed_count;
    int rate;
    uint32_t speakers; /* MoTechSpeakerLayout */
    uint32_t latency;  /* MoTechAudioLatency */
    char key[MOTECH_AUDIO_OPTION_TEXT_MAX];
    bool muted;
    /* Browsers keep audio suspended until a user gesture. False until one arrives (always true
     * outside a browser). shimmy_audio_pump still queues samples while locked. */
    bool unlocked;
} ShimmyAudio;

/** Opens the default device for the mixer at rate frames a second, in the balanced buffer. Forward
 * device events even if this failed, so a device that arrives later is opened. */
bool shimmy_audio_open(ShimmyAudio *audio, const MoTechAudioApi *mixer, int rate);
/** Pulls stereo frames from the mixer on the calling thread until the buffer of the latency mode is
 * queued. Call it once a frame. False without a stream or when the mixer or the stream refuses. */
bool shimmy_audio_pump(ShimmyAudio *audio);
/** Follows output device removal and arrival by reconnecting the stream. The chosen device is opened
 * again when it is there, and the system default while it is not. */
bool shimmy_audio_event(ShimmyAudio *audio, const SDL_Event *event);
/** Releases the output stream, the device list and any gesture listeners. */
void shimmy_audio_close(ShimmyAudio *audio);
/** The table that MoTech audio options drive. It is valid as long as audio. Surround layouts and
 * spatial audio are refused with MOTECH_ERR_UNSUPPORTED, since the mixer gives stereo. */
MoTechAudioOutputApi shimmy_audio_output_api(ShimmyAudio *audio);
/** How the output is open, for MoTechAudioOptionsDesc. The device key points into audio. */
MoTechAudioOutputConfig shimmy_audio_output_config(const ShimmyAudio *audio);
#endif
