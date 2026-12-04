/* Launcher "Skip the KOEI logo and intro": the frame schedule in
   frontend/linux/civilization_intro_skip.h, checked against the real ROM
   through the same app-core calls the Linux launcher makes. */
#include "civilization_app_core.h"
#include "civilization_intro_skip.h"

#include <stdio.h>
#include <stdlib.h>

static int failures;

#define CHECK(condition)                                                      \
    do {                                                                      \
        if (!(condition)) {                                                   \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
            ++failures;                                                       \
        }                                                                     \
    } while (0)

/* About two seconds after the hand-back: the title menu is fully shown,
   while without the skip the intro is still playing. */
#define TITLE_CHECK_FRAME (CIV_INTRO_SKIP_END_FRAME + 120u)

typedef struct FrameInfo {
    uint64_t hash;
    unsigned lit_pixels;
} FrameInfo;

static int load_file(const char *path, uint8_t **data, size_t *size) {
    FILE *file = fopen(path, "rb");
    long length;
    if (!file) return 0;
    if (fseek(file, 0, SEEK_END) != 0 || (length = ftell(file)) < 0 ||
        fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return 0;
    }
    *data = (uint8_t *)malloc((size_t)length);
    if (!*data || fread(*data, 1u, (size_t)length, file) != (size_t)length) {
        free(*data);
        fclose(file);
        return 0;
    }
    fclose(file);
    *size = (size_t)length;
    return 1;
}

static int frame_info(const CivilizationRecomp *game, FrameInfo *info) {
    const uint32_t *pixels = civilization_recomp_frame_bgra(game);
    const uint32_t width = civilization_recomp_frame_width(game);
    uint32_t i;
    if (!pixels || width == 0u) return 0;
    info->hash = 1469598103934665603ull;
    info->lit_pixels = 0u;
    for (i = 0u; i < width * CIVILIZATION_RECOMP_FRAME_HEIGHT; ++i) {
        info->hash = (info->hash ^ pixels[i]) * 1099511628211ull;
        if (pixels[i] & 0x00FFFFFFu) ++info->lit_pixels;
    }
    return 1;
}

/* Runs unrendered up to target - 1 with Start held for [press, press + hold)
   (hold 0 = no input), renders frame `target` and describes it. */
static int run_to(CivilizationRecomp *game, uint32_t target, uint32_t press,
                  uint32_t hold, FrameInfo *info) {
    CivilizationRecompFrameResult result;
    uint32_t frame = civilization_recomp_current_frame(game);
    while (frame + 1u < target) {
        uint16_t input = frame >= press && frame < press + hold
                             ? (uint16_t)CIVILIZATION_INPUT_START : (uint16_t)0u;
        if (!civilization_recomp_advance_headless(game, input, 1u, &result)) return 0;
        (void)civilization_recomp_audio_discard(game);
        frame = civilization_recomp_current_frame(game);
    }
    if (!civilization_recomp_advance(game, 0u, 1u, &result) || !result.frame_rendered)
        return 0;
    (void)civilization_recomp_audio_discard(game);
    return civilization_recomp_current_frame(game) == target && frame_info(game, info);
}

/* The launcher's loop: civ_intro_skip_input() for every frame up to the
   end frame (the last one rendered here so it can be inspected). */
static int run_launcher_schedule(CivilizationRecomp *game, FrameInfo *at_end) {
    CivilizationRecompFrameResult result;
    uint32_t frame = civilization_recomp_current_frame(game);
    if (frame != 0u) return 0;
    while (frame + 1u < CIV_INTRO_SKIP_END_FRAME) {
        if (!civilization_recomp_advance_headless(game, civ_intro_skip_input(frame),
                                                  1u, &result)) return 0;
        (void)civilization_recomp_audio_discard(game);
        frame = civilization_recomp_current_frame(game);
    }
    if (!civilization_recomp_advance(game, civ_intro_skip_input(frame), 1u, &result) ||
        !result.frame_rendered) return 0;
    (void)civilization_recomp_audio_discard(game);
    return civilization_recomp_current_frame(game) == CIV_INTRO_SKIP_END_FRAME &&
           frame_info(game, at_end);
}

/* Runs unrendered with no input up to `target`; returns the peak sample
   magnitude of the audio produced (-1 on failure). */
static int audio_peak_to(CivilizationRecomp *game, uint32_t target) {
    static int16_t samples[2u * 4096u];
    CivilizationRecompFrameResult result;
    int peak = 0;
    while (civilization_recomp_current_frame(game) < target) {
        size_t frames, i;
        if (!civilization_recomp_advance_headless(game, 0u, 1u, &result)) return -1;
        while ((frames = civilization_recomp_audio_read(game, samples, 4096u)) > 0u)
            for (i = 0u; i < frames * 2u; ++i) {
                int magnitude = samples[i] < 0 ? -samples[i] : samples[i];
                if (magnitude > peak) peak = magnitude;
            }
    }
    return peak;
}

int main(int argc, char **argv) {
    uint8_t *rom = NULL;
    size_t rom_size = 0u;
    char error[256] = {0};
    CivilizationRecomp *game = NULL;
    FrameInfo at_end, skipped, early, long_hold, unskipped, after_reset;
    if (argc != 2) {
        fprintf(stderr, "usage: %s ROM\n", argv[0]);
        return 2;
    }
    if (!load_file(argv[1], &rom, &rom_size) ||
        !civilization_recomp_create(&game, rom, rom_size, error, sizeof(error))) {
        fprintf(stderr, "ROM rejected: %s\n", error);
        free(rom);
        return 2;
    }

    /* Schedule shape: the press lies inside the window where the intro
       takes Start, and ends before the hand-back. */
    CHECK(CIV_INTRO_SKIP_PRESS_FRAME >= 506u);
    CHECK(CIV_INTRO_SKIP_PRESS_FRAME + CIV_INTRO_SKIP_HOLD_FRAMES < CIV_INTRO_SKIP_END_FRAME);
    CHECK(civ_intro_skip_input(CIV_INTRO_SKIP_PRESS_FRAME - 1u) == 0u);
    CHECK(civ_intro_skip_input(CIV_INTRO_SKIP_PRESS_FRAME) == CIVILIZATION_INPUT_START);
    CHECK(civ_intro_skip_input(CIV_INTRO_SKIP_PRESS_FRAME + CIV_INTRO_SKIP_HOLD_FRAMES) == 0u);

    /* A fresh core starts at frame 0, which is what arms the skip. */
    CHECK(civilization_recomp_current_frame(game) == 0u);

    /* Hand-back happens on a black screen, before the title fades in... */
    CHECK(run_launcher_schedule(game, &at_end));
    CHECK(at_end.lit_pixels == 0u);
    /* After the hand-back only the quiet tail of the intro's sound plays
       (the launcher drops it); the title music starts in the audio of
       CIV_INTRO_SKIP_AUDIO_FRAME. */
    {
        int tail = audio_peak_to(game, CIV_INTRO_SKIP_AUDIO_FRAME - 1u);
        int music = audio_peak_to(game, CIV_INTRO_SKIP_AUDIO_FRAME);
        CHECK(tail > 0 && tail < 2500);
        CHECK(music > 4000);
    }
    /* ...and the title menu follows. */
    CHECK(run_to(game, TITLE_CHECK_FRAME, 0u, 0u, &skipped));
    CHECK(skipped.lit_pixels > 1000u);

    /* Without the press the intro is still running at that frame. */
    CHECK(civilization_recomp_reset(game, error, sizeof(error)));
    CHECK(civilization_recomp_current_frame(game) == 0u);
    CHECK(run_to(game, TITLE_CHECK_FRAME, 0u, 0u, &unskipped));
    CHECK(unskipped.hash != skipped.hash);

    /* The intro ignores Start just before the accepted window... */
    CHECK(civilization_recomp_reset(game, error, sizeof(error)));
    CHECK(run_to(game, TITLE_CHECK_FRAME, 300u, 30u, &early));
    CHECK(early.hash == unskipped.hash);

    /* ...and holding Start far longer lands on the same title screen
       (no title-menu item gets selected). */
    CHECK(civilization_recomp_reset(game, error, sizeof(error)));
    CHECK(run_to(game, TITLE_CHECK_FRAME, CIV_INTRO_SKIP_PRESS_FRAME, 30u, &long_hold));
    CHECK(long_hold.hash == skipped.hash);

    /* Reset (the launcher's Reset ROM) gives the same result again. */
    CHECK(civilization_recomp_reset(game, error, sizeof(error)));
    CHECK(run_launcher_schedule(game, &at_end));
    CHECK(run_to(game, TITLE_CHECK_FRAME, 0u, 0u, &after_reset));
    CHECK(after_reset.hash == skipped.hash);

    civilization_recomp_destroy(game);
    free(rom);
    if (failures) {
        fprintf(stderr, "%d intro-skip check(s) failed\n", failures);
        return 1;
    }
    puts("intro skip schedule ok");
    return 0;
}
