#ifndef CIVILIZATION_SETTINGS_LINUX_H
#define CIVILIZATION_SETTINGS_LINUX_H

#include <stdint.h>

#include "civilization_paths_linux.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CIV_LINUX_BINDING_COUNT 12
#define CIV_LINUX_INPUT_SOURCE_KEYBOARD 0
#define CIV_LINUX_INPUT_SOURCE_GAMEPAD 1
#define CIV_LINUX_SNAPSHOT_SLOTS 5
#define CIV_LINUX_AUDIO_MAX_EXTRA_LATENCY_MS 40
#define CIV_LINUX_AUDIO_DEVICE_CAPACITY 256u
#define CIV_LINUX_SAVE_NAME_CAPACITY 64u  /* = CIV_SAVE_GAMES_NAME_CAPACITY */

/* Launcher actions on the controller.  Each is a chord of up to two gamepad
   controls (CivGamepadControl values, 0 = unused) that must be held
   together. */
enum {
    CIV_LINUX_PAD_MENU = 0,       /* pause / open launcher menu, like Escape */
    CIV_LINUX_PAD_MENU_ALT,       /* second binding for the same (Back+Start) */
    CIV_LINUX_PAD_FAST_FORWARD,   /* hold, like Tab */
    CIV_LINUX_PAD_QUICK_SAVE,     /* like key 1 */
    CIV_LINUX_PAD_QUICK_LOAD,     /* like key 2 */
    CIV_LINUX_PAD_ACTION_COUNT
};
#define CIV_LINUX_PAD_CHORD_SIZE 2

/* Video backend; applied at startup (needs a launcher restart). */
enum {
    CIV_LINUX_BACKEND_AUTO = 0,  /* X11 (XWayland) on GNOME Wayland, else SDL's choice */
    CIV_LINUX_BACKEND_WAYLAND,
    CIV_LINUX_BACKEND_X11,
    CIV_LINUX_BACKEND_COUNT
};

/* Picture scaling: fit the window at 4:3, the largest whole multiple of the
   frame that fits (square pixels), or a fixed whole multiple 1..MAX. */
#define CIV_LINUX_INTEGER_SCALE_FIT 0
#define CIV_LINUX_INTEGER_SCALE_LARGEST (-1)
#define CIV_LINUX_INTEGER_SCALE_MAX 10

/* Binding order matches the Windows launcher:
   Up, Down, Left, Right, B, A, Y, X, L, R, Start, Select. */
typedef struct CivLinuxSettings {
    int integer_scale;          /* CIV_LINUX_INTEGER_SCALE_*, or 1..MAX = whole scale */
    int pause_on_focus_loss;
    int auto_run_on_load;
    int skip_intro;             /* fast-forward the KOEI logo and press Start */
    int fullscreen_on_play;
    int show_fps_counter;
    int ntsc_frame_lock;
    int game_speed_percent;     /* 100, 150, 200 or 300 (60/90/120/180 Hz) */
    int fast_forward_percent;   /* speed while Tab is held: 200..800 */
    int widescreen;
    int display_backend;        /* CIV_LINUX_BACKEND_* */
    int snapshot_slot;          /* 1..5 */
    int input_source;
    int welcome_shown;
    int key_bindings[CIV_LINUX_BINDING_COUNT];     /* SDL_Scancode values */
    int gamepad_bindings[CIV_LINUX_BINDING_COUNT]; /* CivGamepadControl */
    int pad_actions[CIV_LINUX_PAD_ACTION_COUNT][CIV_LINUX_PAD_CHORD_SIZE];
    int audio_enabled;
    int audio_volume_percent;
    int audio_extra_latency_ms;
    char audio_device[CIV_LINUX_AUDIO_DEVICE_CAPACITY]; /* "" = default */
    char rom_path[CIV_LINUX_PATH_CAPACITY];
    /* Named save (Saves/Named/<name>.srm) that in-game saves keep up to
       date; "" = none. */
    char active_save_name[CIV_LINUX_SAVE_NAME_CAPACITY];
} CivLinuxSettings;

void civ_linux_settings_defaults(CivLinuxSettings *settings);
/* Replace only the keyboard bindings with the "classic" Z/X layout. */
void civ_linux_settings_classic_keys(CivLinuxSettings *settings);
/* Loads settings over defaults; returns 1 when the file existed. */
int civ_linux_settings_load(CivLinuxSettings *settings, const char *path);
int civ_linux_settings_save(const CivLinuxSettings *settings, const char *path);

void civ_linux_settings_default_pad_actions(
    int actions[CIV_LINUX_PAD_ACTION_COUNT][CIV_LINUX_PAD_CHORD_SIZE]);
const char *civ_linux_pad_action_name(int action);

uint16_t civ_linux_binding_mask(int action);
const char *civ_linux_binding_action_name(int action);
uint16_t civ_linux_settings_key_input(const CivLinuxSettings *settings, int scancode);
/* Keys owned by launcher shortcuts (Escape, F1-F12, 1, 2, Tab). */
int civ_linux_key_is_reserved(int scancode);

/* Allowed speed values, in percent of the NTSC rate. */
#define CIV_LINUX_GAME_SPEED_COUNT 4
#define CIV_LINUX_FAST_FORWARD_COUNT 4
extern const int civ_linux_game_speeds[CIV_LINUX_GAME_SPEED_COUNT];
extern const int civ_linux_fast_forward_speeds[CIV_LINUX_FAST_FORWARD_COUNT];
int civ_linux_key_bindings_valid(const int bindings[CIV_LINUX_BINDING_COUNT]);

/* Whole-number scale for a frame_width x frame_height frame in an area of
   area_width x area_height pixels: `requested` (1..MAX, or
   CIV_LINUX_INTEGER_SCALE_LARGEST for no limit) reduced until it fits.
   Returns 0 when not even 1x fits or scaling is not by whole numbers. */
int civ_linux_integer_scale_fit(int requested, int area_width, int area_height,
                                int frame_width, int frame_height);

#ifdef __cplusplus
}
#endif

#endif
