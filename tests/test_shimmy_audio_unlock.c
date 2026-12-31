/* SPDX-License-Identifier: MIT */
/* The browser build of the audio output, compiled natively on stand-in browser calls: a page that
 * starts locked unlocks on the first gesture that can resume its context. */
#include "shimmy/runtime/audio.h"

#include <emscripten/html5.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            (void)fprintf(stderr, "%d failed %s\n", __LINE__, #expr);                                    \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)

static struct {
    bool player_acted; /* The browser resumes the context only after the player used the page. */
    int resumes;
    em_mouse_callback_func click;
    em_key_callback_func key;
    em_touch_callback_func touch;
    void *user;
} k;

static int g_stream;

/* The page script of the audio output. */
int shimmy_js_resume_audio(void);

int shimmy_js_resume_audio(void)
{
    return k.player_acted ? 1 : 0;
}

int emscripten_set_click_callback(const char *target, void *user, bool capture, em_mouse_callback_func callback)
{
    (void)target;
    (void)capture;
    k.user = user;
    k.click = callback;
    return 0;
}

int emscripten_set_keydown_callback(const char *target, void *user, bool capture, em_key_callback_func callback)
{
    (void)target;
    (void)user;
    (void)capture;
    k.key = callback;
    return 0;
}

int emscripten_set_touchend_callback(const char *target, void *user, bool capture, em_touch_callback_func callback)
{
    (void)target;
    (void)user;
    (void)capture;
    k.touch = callback;
    return 0;
}

SDL_AudioStream *SDL_OpenAudioDeviceStream(SDL_AudioDeviceID device, const SDL_AudioSpec *spec,
                                           SDL_AudioStreamCallback callback, void *userdata)
{
    (void)device;
    (void)spec;
    (void)callback;
    (void)userdata;
    return (SDL_AudioStream *)&g_stream;
}

SDL_AudioDeviceID SDL_GetAudioStreamDevice(SDL_AudioStream *stream)
{
    (void)stream;
    return 7;
}

bool SDL_SetAudioStreamGain(SDL_AudioStream *stream, float gain)
{
    (void)stream;
    (void)gain;
    return true;
}

bool SDL_ResumeAudioStreamDevice(SDL_AudioStream *stream)
{
    (void)stream;
    k.resumes++;
    return true;
}

void SDL_DestroyAudioStream(SDL_AudioStream *stream)
{
    (void)stream;
}

void SDL_free(void *mem)
{
    (void)mem;
}

int SDL_GetAudioStreamQueued(SDL_AudioStream *stream)
{
    (void)stream;
    return 0;
}

SDL_AudioDeviceID *SDL_GetAudioPlaybackDevices(int *count)
{
    *count = 0;
    return NULL;
}

const char *SDL_GetAudioDeviceName(SDL_AudioDeviceID devid)
{
    (void)devid;
    return NULL;
}

bool SDL_PutAudioStreamData(SDL_AudioStream *stream, const void *buf, int len)
{
    (void)stream;
    (void)buf;
    (void)len;
    return true;
}

int main(void)
{
    ShimmyAudio audio;
    const MoTechAudioApi mixer = {0};
    CHECK(shimmy_audio_open(&audio, &mixer, 48000));
    CHECK(!audio.unlocked && k.click && k.key && k.touch);
    /* A key that does not count as use leaves the output locked and the listeners in place. */
    EmscriptenKeyboardEvent escape = {0};
    CHECK(!k.key(0, &escape, k.user));
    CHECK(!audio.unlocked && k.click);
    k.player_acted = true;
    int before = k.resumes;
    EmscriptenMouseEvent press = {0};
    CHECK(!k.click(0, &press, k.user));
    CHECK(audio.unlocked && k.resumes == before + 1);
    CHECK(!k.click && !k.key && !k.touch);
    shimmy_audio_close(&audio);

    /* A close before the unlock takes the listeners down, since they hold the output. */
    k.player_acted = false;
    CHECK(shimmy_audio_open(&audio, &mixer, 48000) && k.click);
    shimmy_audio_close(&audio);
    CHECK(!k.click && !k.key && !k.touch);

    k.player_acted = true;
    CHECK(shimmy_audio_open(&audio, &mixer, 48000) && audio.unlocked && !k.click);
    shimmy_audio_close(&audio);
    return 0;
}
