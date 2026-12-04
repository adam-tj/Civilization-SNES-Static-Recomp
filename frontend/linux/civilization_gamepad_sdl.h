#ifndef CIVILIZATION_GAMEPAD_SDL_H
#define CIVILIZATION_GAMEPAD_SDL_H

/* Portable (UTF-8) SDL3 gamepad input for the Linux launcher.  Behaviour and
   control numbering match third_party/civilization-gamepad/gamepad_input_win32,
   so GamepadAction values in settings mean the same thing on both hosts. */

#include <stddef.h>
#include <stdint.h>

#include <SDL3/SDL_gamepad.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CIV_GAMEPAD_BINDING_COUNT 12

typedef enum CivGamepadControl {
    CIV_GAMEPAD_DPAD_UP = 1,
    CIV_GAMEPAD_DPAD_DOWN,
    CIV_GAMEPAD_DPAD_LEFT,
    CIV_GAMEPAD_DPAD_RIGHT,
    CIV_GAMEPAD_LEFT_STICK_UP,
    CIV_GAMEPAD_LEFT_STICK_DOWN,
    CIV_GAMEPAD_LEFT_STICK_LEFT,
    CIV_GAMEPAD_LEFT_STICK_RIGHT,
    CIV_GAMEPAD_FACE_SOUTH,
    CIV_GAMEPAD_FACE_EAST,
    CIV_GAMEPAD_FACE_WEST,
    CIV_GAMEPAD_FACE_NORTH,
    CIV_GAMEPAD_LEFT_SHOULDER,
    CIV_GAMEPAD_RIGHT_SHOULDER,
    CIV_GAMEPAD_LEFT_TRIGGER,
    CIV_GAMEPAD_RIGHT_TRIGGER,
    CIV_GAMEPAD_START,
    CIV_GAMEPAD_BACK,
    CIV_GAMEPAD_LEFT_STICK_BUTTON,
    CIV_GAMEPAD_RIGHT_STICK_BUTTON,
    CIV_GAMEPAD_GUIDE,
    CIV_GAMEPAD_CONTROL_LAST = CIV_GAMEPAD_GUIDE
} CivGamepadControl;

/* Bit for a control in a suppression set (controls are 1..CONTROL_LAST). */
#define CIV_GAMEPAD_CONTROL_BIT(control) (1u << (unsigned)(control))

typedef struct CivGamepadInput {
    SDL_Gamepad *handle;
    int initialized;
    unsigned refresh_countdown;
    char name[160];
} CivGamepadInput;

int civ_gamepad_initialize(CivGamepadInput *input, const char *mapping_path);
void civ_gamepad_shutdown(CivGamepadInput *input);
uint16_t civ_gamepad_poll(CivGamepadInput *input,
                          const int bindings[CIV_GAMEPAD_BINDING_COUNT]);
/* Updates SDL's gamepad state and reconnects if needed.  Call once per
   host frame (paused or running) before reading controls. */
void civ_gamepad_refresh(CivGamepadInput *input);
/* SNES mask from the current state without refreshing; controls whose bit
   is set in suppressed are ignored (they are in use by a launcher action). */
uint16_t civ_gamepad_snes_mask(const CivGamepadInput *input,
                               const int bindings[CIV_GAMEPAD_BINDING_COUNT],
                               uint32_t suppressed);
int civ_gamepad_control_pressed(const CivGamepadInput *input, int control);
SDL_Gamepad *civ_gamepad_handle(const CivGamepadInput *input);
int civ_gamepad_connected(const CivGamepadInput *input);
const char *civ_gamepad_name(const CivGamepadInput *input);
void civ_gamepad_default_bindings(int bindings[CIV_GAMEPAD_BINDING_COUNT]);
const char *civ_gamepad_control_name(int control);
/* Returns the first pressed control, or 0 when none is pressed. */
int civ_gamepad_capture_control(CivGamepadInput *input);
void civ_gamepad_control_display_name(const CivGamepadInput *input, int control,
                                      char *text, size_t capacity);

#ifdef __cplusplus
}
#endif

#endif
