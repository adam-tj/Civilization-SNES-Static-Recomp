#include "civilization_audio_sdl.h"

#include <SDL3/SDL.h>

#include <stdio.h>
#include <string.h>

#define CORE_RATE ((int)CIVILIZATION_RECOMP_AUDIO_SAMPLE_RATE)
#define BYTES_PER_FRAME 4u
/* Base queue target: 40 ms of console audio ahead of the device. */
#define BASE_TARGET_MS 40
#define RATIO_LIMIT 0.006
#define RATIO_PROPORTIONAL 0.004
#define RATIO_INTEGRAL_STEP 0.00002
#define AVERAGE_WEIGHT 0.05

static void set_error(char *error, size_t capacity, const char *text) {
    if (error && capacity) (void)snprintf(error, capacity, "%s", text);
}

static SDL_AudioDeviceID find_device(const char *name) {
    SDL_AudioDeviceID *devices;
    SDL_AudioDeviceID found = SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    int count = 0;
    int index;
    if (!name || !name[0]) return found;
    devices = SDL_GetAudioPlaybackDevices(&count);
    if (!devices) return found;
    for (index = 0; index < count; ++index) {
        const char *device_name = SDL_GetAudioDeviceName(devices[index]);
        if (device_name && strcmp(device_name, name) == 0) {
            found = devices[index];
            break;
        }
    }
    SDL_free(devices);
    return found;
}

int civ_sdl_audio_list_devices(char names[][256], int capacity) {
    SDL_AudioDeviceID *devices;
    int count = 0;
    int index;
    int written = 0;
    if (!names || capacity <= 0) return 0;
    devices = SDL_GetAudioPlaybackDevices(&count);
    if (!devices) return 0;
    for (index = 0; index < count && written < capacity; ++index) {
        const char *name = SDL_GetAudioDeviceName(devices[index]);
        if (!name || !name[0]) continue;
        (void)snprintf(names[written], 256u, "%s", name);
        ++written;
    }
    SDL_free(devices);
    return written;
}

int civ_sdl_audio_open(CivSdlAudio *audio, const char *device_name,
                       int volume_percent, int extra_latency_ms,
                       char *error, size_t error_capacity) {
    SDL_AudioSpec spec;
    if (!audio) return 0;
    civ_sdl_audio_close(audio);
    memset(audio, 0, sizeof(*audio));
    if (!SDL_WasInit(SDL_INIT_AUDIO) && !SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        set_error(error, error_capacity, SDL_GetError());
        return 0;
    }
    spec.format = SDL_AUDIO_S16;
    spec.channels = (int)CIVILIZATION_RECOMP_AUDIO_CHANNELS;
    spec.freq = CORE_RATE;
    audio->stream = SDL_OpenAudioDeviceStream(find_device(device_name), &spec,
                                              NULL, NULL);
    if (!audio->stream) {
        set_error(error, error_capacity, SDL_GetError());
        return 0;
    }
    if (extra_latency_ms < 0) extra_latency_ms = 0;
    audio->target_frames =
        (uint32_t)(CORE_RATE * (BASE_TARGET_MS + extra_latency_ms) / 1000);
    audio->ratio = 1.0;
    audio->speed = 1.0;
    civ_sdl_audio_set_volume(audio, volume_percent);
    /* SDL opens device streams paused; stay paused until play + priming. */
    return 1;
}

void civ_sdl_audio_close(CivSdlAudio *audio) {
    if (!audio) return;
    if (audio->stream) SDL_DestroyAudioStream(audio->stream);
    audio->stream = NULL;
    audio->running = 0;
    audio->primed = 0;
}

int civ_sdl_audio_is_open(const CivSdlAudio *audio) {
    return audio && audio->stream;
}

void civ_sdl_audio_set_volume(CivSdlAudio *audio, int volume_percent) {
    float gain;
    if (!audio || !audio->stream) return;
    if (volume_percent < 0) volume_percent = 0;
    if (volume_percent > 100) volume_percent = 100;
    /* Perceptual curve: 50% is about -12 dB, matching a typical slider. */
    gain = (float)volume_percent / 100.0f;
    gain = gain * gain;
    (void)SDL_SetAudioStreamGain(audio->stream, gain);
}

void civ_sdl_audio_clear(CivSdlAudio *audio) {
    if (!audio || !audio->stream) return;
    (void)SDL_ClearAudioStream(audio->stream);
    audio->average_queued = 0.0;
}

void civ_sdl_audio_pause(CivSdlAudio *audio) {
    if (!audio || !audio->stream) return;
    (void)SDL_PauseAudioStreamDevice(audio->stream);
    audio->running = 0;
    audio->primed = 0;
}

void civ_sdl_audio_resume(CivSdlAudio *audio) {
    if (!audio || !audio->stream) return;
    /* Start fresh: stale audio from before the pause would add latency. */
    civ_sdl_audio_clear(audio);
    audio->integral = 0.0;
    audio->ratio = 1.0;
    (void)SDL_SetAudioStreamFrequencyRatio(audio->stream, (float)audio->speed);
    audio->running = 1;
    audio->primed = 0;
}

void civ_sdl_audio_set_speed(CivSdlAudio *audio, double speed) {
    if (!audio) return;
    if (speed < 0.25) speed = 0.25;
    if (speed > 8.0) speed = 8.0;
    audio->speed = speed;
    if (audio->stream)
        (void)SDL_SetAudioStreamFrequencyRatio(audio->stream,
                                               (float)(audio->speed * audio->ratio));
}

void civ_sdl_audio_set_muted(CivSdlAudio *audio, int muted) {
    if (!audio) return;
    muted = muted ? 1 : 0;
    if (audio->muted == muted) return;
    audio->muted = muted;
    if (!audio->stream) return;
    if (muted) {
        (void)SDL_PauseAudioStreamDevice(audio->stream);
        civ_sdl_audio_clear(audio);
        audio->primed = 0;
    } else if (audio->running) {
        civ_sdl_audio_resume(audio);
    }
}

void civ_sdl_audio_pump(CivSdlAudio *audio, CivilizationRecomp *game) {
    int16_t buffer[1024u * 2u];
    size_t frames;
    if (!game) return;
    if (!audio || !audio->stream || audio->muted) {
        (void)civilization_recomp_audio_discard(game);
        return;
    }
    while ((frames = civilization_recomp_audio_read(game, buffer, 1024u)) > 0u) {
        if (!SDL_PutAudioStreamData(audio->stream, buffer,
                                    (int)(frames * BYTES_PER_FRAME)))
            break;
    }
}

uint32_t civ_sdl_audio_queued_frames(const CivSdlAudio *audio) {
    int bytes;
    if (!audio || !audio->stream) return 0u;
    bytes = SDL_GetAudioStreamQueued(audio->stream);
    return bytes > 0 ? (uint32_t)bytes / BYTES_PER_FRAME : 0u;
}

void civ_sdl_audio_regulate(CivSdlAudio *audio) {
    uint32_t queued;
    double error;
    double ratio;
    if (!audio || !audio->stream || !audio->running || audio->muted) return;
    queued = civ_sdl_audio_queued_frames(audio);
    if (!audio->primed) {
        /* Let the queue reach its target before the device starts so the
           first frames do not immediately underrun. */
        if (queued >= audio->target_frames) {
            audio->average_queued = (double)queued;
            (void)SDL_ResumeAudioStreamDevice(audio->stream);
            audio->primed = 1;
        }
        return;
    }
    if (queued == 0u) {
        /* Underrun (host stall): re-prime instead of crackling. */
        ++audio->underruns;
        (void)SDL_PauseAudioStreamDevice(audio->stream);
        audio->primed = 0;
        return;
    }
    if (queued > audio->target_frames * 4u + (uint32_t)(CORE_RATE / 10)) {
        /* Far too much queued (e.g. after a long host hitch with the frame
           limiter off).  Drop it rather than play it late. */
        ++audio->stale_clears;
        civ_sdl_audio_clear(audio);
        (void)SDL_PauseAudioStreamDevice(audio->stream);
        audio->primed = 0;
        return;
    }
    audio->average_queued += AVERAGE_WEIGHT * ((double)queued - audio->average_queued);
    error = (audio->average_queued - (double)audio->target_frames) /
            (double)audio->target_frames;
    audio->integral += RATIO_INTEGRAL_STEP * error;
    if (audio->integral > RATIO_LIMIT) audio->integral = RATIO_LIMIT;
    if (audio->integral < -RATIO_LIMIT) audio->integral = -RATIO_LIMIT;
    /* More queued than wanted -> consume slightly faster (ratio > 1). */
    ratio = 1.0 + RATIO_PROPORTIONAL * error + audio->integral;
    if (ratio > 1.0 + RATIO_LIMIT) ratio = 1.0 + RATIO_LIMIT;
    if (ratio < 1.0 - RATIO_LIMIT) ratio = 1.0 - RATIO_LIMIT;
    audio->ratio = ratio;
    (void)SDL_SetAudioStreamFrequencyRatio(audio->stream,
                                           (float)(audio->speed * ratio));
}

void civ_sdl_audio_stats(const CivSdlAudio *audio, CivSdlAudioStats *stats) {
    if (!stats) return;
    memset(stats, 0, sizeof(*stats));
    if (!audio) return;
    stats->queued_frames = civ_sdl_audio_queued_frames(audio);
    stats->target_frames = audio->target_frames;
    stats->playback_ratio = audio->stream ? audio->ratio : 0.0;
    stats->underruns = audio->underruns;
    stats->stale_clears = audio->stale_clears;
}
