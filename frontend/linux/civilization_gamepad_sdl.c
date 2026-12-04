#include "civilization_gamepad_sdl.h"

#include "civilization_app_core.h"

#include <SDL3/SDL.h>

#include <stdio.h>
#include <string.h>

#define GAMEPAD_REFRESH_FRAMES 60u
#define GAMEPAD_STICK_PRESS 16384
#define GAMEPAD_TRIGGER_PRESS 16384

static void close_gamepad(CivGamepadInput *input) {
    if (!input) return;
    if (input->handle) SDL_CloseGamepad(input->handle);
    input->handle = NULL;
    input->name[0] = '\0';
}

static int open_first_gamepad(CivGamepadInput *input) {
    SDL_JoystickID *gamepads;
    int count = 0;
    int index;
    if (!input || !input->initialized) return 0;
    if (input->handle) return 1;
    gamepads = SDL_GetGamepads(&count);
    if (!gamepads) return 0;
    for (index = 0; index < count; ++index) {
        input->handle = SDL_OpenGamepad(gamepads[index]);
        if (input->handle) {
            const char *name = SDL_GetGamepadName(input->handle);
            (void)snprintf(input->name, sizeof(input->name), "%s",
                           name && name[0] ? name : "Connected gamepad");
            break;
        }
    }
    SDL_free(gamepads);
    return input->handle != NULL;
}

int civ_gamepad_initialize(CivGamepadInput *input, const char *mapping_path) {
    if (!input) return 0;
    memset(input, 0, sizeof(*input));
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "0");
    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) return 0;
    input->initialized = 1;
    /* Polled once per emulated frame, like the Windows launcher. */
    SDL_SetGamepadEventsEnabled(false);
    if (mapping_path && mapping_path[0])
        (void)SDL_AddGamepadMappingsFromFile(mapping_path);
    SDL_UpdateGamepads();
    (void)open_first_gamepad(input);
    input->refresh_countdown = GAMEPAD_REFRESH_FRAMES;
    return 1;
}

void civ_gamepad_shutdown(CivGamepadInput *input) {
    if (!input) return;
    close_gamepad(input);
    if (input->initialized) SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    memset(input, 0, sizeof(*input));
}

static int control_pressed(SDL_Gamepad *gamepad, int control) {
    if (!gamepad) return 0;
    switch (control) {
        case CIV_GAMEPAD_DPAD_UP: return SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_DPAD_UP);
        case CIV_GAMEPAD_DPAD_DOWN: return SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_DPAD_DOWN);
        case CIV_GAMEPAD_DPAD_LEFT: return SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_DPAD_LEFT);
        case CIV_GAMEPAD_DPAD_RIGHT: return SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
        case CIV_GAMEPAD_LEFT_STICK_UP:
            return SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTY) < -GAMEPAD_STICK_PRESS;
        case CIV_GAMEPAD_LEFT_STICK_DOWN:
            return SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTY) > GAMEPAD_STICK_PRESS;
        case CIV_GAMEPAD_LEFT_STICK_LEFT:
            return SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTX) < -GAMEPAD_STICK_PRESS;
        case CIV_GAMEPAD_LEFT_STICK_RIGHT:
            return SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTX) > GAMEPAD_STICK_PRESS;
        case CIV_GAMEPAD_FACE_SOUTH: return SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_SOUTH);
        case CIV_GAMEPAD_FACE_EAST: return SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_EAST);
        case CIV_GAMEPAD_FACE_WEST: return SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_WEST);
        case CIV_GAMEPAD_FACE_NORTH: return SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_NORTH);
        case CIV_GAMEPAD_LEFT_SHOULDER: return SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
        case CIV_GAMEPAD_RIGHT_SHOULDER: return SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
        case CIV_GAMEPAD_LEFT_TRIGGER:
            return SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > GAMEPAD_TRIGGER_PRESS;
        case CIV_GAMEPAD_RIGHT_TRIGGER:
            return SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > GAMEPAD_TRIGGER_PRESS;
        case CIV_GAMEPAD_START: return SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_START);
        case CIV_GAMEPAD_BACK: return SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_BACK);
        case CIV_GAMEPAD_LEFT_STICK_BUTTON: return SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_LEFT_STICK);
        case CIV_GAMEPAD_RIGHT_STICK_BUTTON: return SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_RIGHT_STICK);
        case CIV_GAMEPAD_GUIDE: return SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_GUIDE);
        default: return 0;
    }
}

static const uint16_t g_snes_masks[CIV_GAMEPAD_BINDING_COUNT] = {
    CIVILIZATION_INPUT_UP, CIVILIZATION_INPUT_DOWN, CIVILIZATION_INPUT_LEFT,
    CIVILIZATION_INPUT_RIGHT, CIVILIZATION_INPUT_B, CIVILIZATION_INPUT_A,
    CIVILIZATION_INPUT_Y, CIVILIZATION_INPUT_X, CIVILIZATION_INPUT_L,
    CIVILIZATION_INPUT_R, CIVILIZATION_INPUT_START, CIVILIZATION_INPUT_SELECT
};

uint16_t civ_gamepad_snes_mask(const CivGamepadInput *input,
                               const int bindings[CIV_GAMEPAD_BINDING_COUNT],
                               uint32_t suppressed) {
    uint16_t result = 0u;
    int index;
    if (!input || !input->handle || !bindings) return 0u;
    for (index = 0; index < CIV_GAMEPAD_BINDING_COUNT; ++index) {
        int control = bindings[index];
        if (control < CIV_GAMEPAD_DPAD_UP || control > CIV_GAMEPAD_CONTROL_LAST) continue;
        if (suppressed & CIV_GAMEPAD_CONTROL_BIT(control)) continue;
        if (control_pressed(input->handle, control)) result |= g_snes_masks[index];
    }
    return result;
}

int civ_gamepad_control_pressed(const CivGamepadInput *input, int control) {
    return input && input->handle && control_pressed(input->handle, control);
}

SDL_Gamepad *civ_gamepad_handle(const CivGamepadInput *input) {
    return civ_gamepad_connected(input) ? input->handle : NULL;
}

static void refresh(CivGamepadInput *input) {
    SDL_UpdateGamepads();
    if (input->handle && !SDL_GamepadConnected(input->handle)) close_gamepad(input);
    if (!input->handle) {
        if (input->refresh_countdown > 0u) --input->refresh_countdown;
        if (input->refresh_countdown == 0u) {
            (void)open_first_gamepad(input);
            input->refresh_countdown = GAMEPAD_REFRESH_FRAMES;
        }
    }
}

void civ_gamepad_refresh(CivGamepadInput *input) {
    if (!input || !input->initialized) return;
    refresh(input);
}

uint16_t civ_gamepad_poll(CivGamepadInput *input,
                          const int bindings[CIV_GAMEPAD_BINDING_COUNT]) {
    if (!input || !input->initialized || !bindings) return 0u;
    refresh(input);
    return civ_gamepad_snes_mask(input, bindings, 0u);
}

int civ_gamepad_connected(const CivGamepadInput *input) {
    return input && input->handle && SDL_GamepadConnected(input->handle);
}

const char *civ_gamepad_name(const CivGamepadInput *input) {
    if (!civ_gamepad_connected(input)) return "No gamepad connected";
    return input->name[0] ? input->name : "Connected gamepad";
}

void civ_gamepad_default_bindings(int bindings[CIV_GAMEPAD_BINDING_COUNT]) {
    if (!bindings) return;
    bindings[0] = CIV_GAMEPAD_DPAD_UP;
    bindings[1] = CIV_GAMEPAD_DPAD_DOWN;
    bindings[2] = CIV_GAMEPAD_DPAD_LEFT;
    bindings[3] = CIV_GAMEPAD_DPAD_RIGHT;
    bindings[4] = CIV_GAMEPAD_FACE_SOUTH;
    bindings[5] = CIV_GAMEPAD_FACE_EAST;
    bindings[6] = CIV_GAMEPAD_FACE_WEST;
    bindings[7] = CIV_GAMEPAD_FACE_NORTH;
    bindings[8] = CIV_GAMEPAD_LEFT_SHOULDER;
    bindings[9] = CIV_GAMEPAD_RIGHT_SHOULDER;
    bindings[10] = CIV_GAMEPAD_START;
    bindings[11] = CIV_GAMEPAD_BACK;
}

const char *civ_gamepad_control_name(int control) {
    static const char *const names[] = {
        "", "D-pad Up", "D-pad Down", "D-pad Left", "D-pad Right",
        "Left Stick Up", "Left Stick Down", "Left Stick Left",
        "Left Stick Right", "South / bottom face button",
        "East / right face button", "West / left face button",
        "North / top face button", "Left shoulder", "Right shoulder",
        "Left trigger", "Right trigger", "Start / Menu", "Back / View",
        "Left stick button", "Right stick button", "Guide / Home"
    };
    if (control < CIV_GAMEPAD_DPAD_UP || control > CIV_GAMEPAD_CONTROL_LAST)
        return "Unknown gamepad control";
    return names[control];
}

int civ_gamepad_capture_control(CivGamepadInput *input) {
    int control;
    if (!input || !input->initialized) return 0;
    SDL_UpdateGamepads();
    if (input->handle && !SDL_GamepadConnected(input->handle)) close_gamepad(input);
    if (!input->handle) (void)open_first_gamepad(input);
    if (!input->handle) return 0;
    for (control = CIV_GAMEPAD_DPAD_UP; control <= CIV_GAMEPAD_CONTROL_LAST; ++control)
        if (control_pressed(input->handle, control)) return control;
    return 0;
}

static const char *button_label_name(SDL_GamepadButtonLabel label) {
    switch (label) {
        case SDL_GAMEPAD_BUTTON_LABEL_A: return "A";
        case SDL_GAMEPAD_BUTTON_LABEL_B: return "B";
        case SDL_GAMEPAD_BUTTON_LABEL_X: return "X";
        case SDL_GAMEPAD_BUTTON_LABEL_Y: return "Y";
        case SDL_GAMEPAD_BUTTON_LABEL_CROSS: return "Cross";
        case SDL_GAMEPAD_BUTTON_LABEL_CIRCLE: return "Circle";
        case SDL_GAMEPAD_BUTTON_LABEL_SQUARE: return "Square";
        case SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE: return "Triangle";
        default: return "";
    }
}

void civ_gamepad_control_display_name(const CivGamepadInput *input, int control,
                                      char *text, size_t capacity) {
    SDL_GamepadButton button = SDL_GAMEPAD_BUTTON_INVALID;
    const char *label = "";
    const char *base;
    if (!text || capacity == 0u) return;
    base = civ_gamepad_control_name(control);
    if (civ_gamepad_connected(input)) {
        switch (control) {
            case CIV_GAMEPAD_FACE_SOUTH: button = SDL_GAMEPAD_BUTTON_SOUTH; break;
            case CIV_GAMEPAD_FACE_EAST: button = SDL_GAMEPAD_BUTTON_EAST; break;
            case CIV_GAMEPAD_FACE_WEST: button = SDL_GAMEPAD_BUTTON_WEST; break;
            case CIV_GAMEPAD_FACE_NORTH: button = SDL_GAMEPAD_BUTTON_NORTH; break;
            default: break;
        }
        if (button != SDL_GAMEPAD_BUTTON_INVALID)
            label = button_label_name(SDL_GetGamepadButtonLabel(input->handle, button));
    }
    if (label[0]) (void)snprintf(text, capacity, "%s (%s)", base, label);
    else (void)snprintf(text, capacity, "%s", base);
}
