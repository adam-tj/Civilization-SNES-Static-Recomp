#ifndef CIVILIZATION_AUDIO_SDL_H
#define CIVILIZATION_AUDIO_SDL_H

/* SDL3 audio output for the Linux launcher.

   The static core produces native 32,040 Hz signed 16-bit stereo PCM.  It is
   queued into an SDL_AudioStream, which resamples to whatever the host device
   (PipeWire, PulseAudio, ALSA) runs at.  Host and console clocks are never
   identical, so once per emulated frame the queue depth is compared with a
   target and the stream's frequency ratio is nudged by at most +/-0.6%
   (inaudible) to keep latency stable without dropping or repeating samples. */

#include <stddef.h>
#include <stdint.h>

#include <SDL3/SDL_audio.h>

#include "civilization_app_core.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct CivSdlAudioStats {
    uint32_t queued_frames;
    uint32_t target_frames;
    double playback_ratio;
    uint64_t underruns;
    uint64_t stale_clears;
} CivSdlAudioStats;

typedef struct CivSdlAudio {
    SDL_AudioStream *stream;
    int running;      /* resumed by the launcher (game is playing) */
    int primed;       /* device actually started after the queue filled */
    uint32_t target_frames;
    double average_queued;
    double integral;
    double ratio;
    uint64_t underruns;
    uint64_t stale_clears;
} CivSdlAudio;

/* device_name: "" or NULL for the system default device. */
int civ_sdl_audio_open(CivSdlAudio *audio, const char *device_name,
                       int volume_percent, int extra_latency_ms,
                       char *error, size_t error_capacity);
void civ_sdl_audio_close(CivSdlAudio *audio);
int civ_sdl_audio_is_open(const CivSdlAudio *audio);
void civ_sdl_audio_set_volume(CivSdlAudio *audio, int volume_percent);
void civ_sdl_audio_pause(CivSdlAudio *audio);
void civ_sdl_audio_resume(CivSdlAudio *audio);
void civ_sdl_audio_clear(CivSdlAudio *audio);

/* Moves all PCM the core has produced into the output queue (or discards it
   when no device is open).  Safe to call mid-frame. */
void civ_sdl_audio_pump(CivSdlAudio *audio, CivilizationRecomp *game);
/* Once per emulated frame: start-up priming, underrun recovery and drift
   correction. */
void civ_sdl_audio_regulate(CivSdlAudio *audio);
uint32_t civ_sdl_audio_queued_frames(const CivSdlAudio *audio);
void civ_sdl_audio_stats(const CivSdlAudio *audio, CivSdlAudioStats *stats);

/* Fills names with up to capacity playback device names; returns the count. */
int civ_sdl_audio_list_devices(char names[][256], int capacity);

#ifdef __cplusplus
}
#endif

#endif
