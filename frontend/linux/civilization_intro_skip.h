#ifndef CIVILIZATION_INTRO_SKIP_H
#define CIVILIZATION_INTRO_SKIP_H

/* Launcher "Skip the KOEI logo and intro" schedule, counted in frames from a
   cold boot or reset (civilization_recomp_current_frame() == 0).

   The KOEI logo ignores the controller; the intro after it takes Start from
   frame 506 (measured with civilization-headless, the same with a blank or a
   saved battery SRAM). The boot is deterministic, so a fixed schedule is
   enough: run unseen, hold Start for a few frames, and hand back while the
   screen is still black, about 6 frames before the title starts fading in.
   Holding Start longer does not select a title-menu item.

   The intro's sound keeps playing after the press and fades out by frame
   571; the title music starts in the audio produced while running to frame
   572. Sound produced before CIV_INTRO_SKIP_AUDIO_FRAME is dropped, so the
   title fades in silently and its music starts cleanly.
   tests/test_linux_intro_skip.c checks this against the real ROM. */

#include <stdint.h>

#include "civilization_app_core.h"

#define CIV_INTRO_SKIP_PRESS_FRAME 510u
#define CIV_INTRO_SKIP_HOLD_FRAMES 4u
#define CIV_INTRO_SKIP_END_FRAME 542u
#define CIV_INTRO_SKIP_AUDIO_FRAME 572u

/* Controller input for the given (not yet run) frame during the skip. */
static inline uint16_t civ_intro_skip_input(uint32_t frame) {
    return frame >= CIV_INTRO_SKIP_PRESS_FRAME &&
                   frame < CIV_INTRO_SKIP_PRESS_FRAME + CIV_INTRO_SKIP_HOLD_FRAMES
               ? (uint16_t)CIVILIZATION_INPUT_START
               : (uint16_t)0u;
}

#endif
