/* Linux launcher settings: INI round trip, sanitising and key rules. */
#define _POSIX_C_SOURCE 200809L

#include "civilization_app_core.h"
#include "civilization_gamepad_sdl.h"
#include "civilization_settings_linux.h"

#include <SDL3/SDL.h>

#include <stdio.h>
#include <string.h>

static int failures;

#define CHECK(condition)                                                      \
    do {                                                                      \
        if (!(condition)) {                                                   \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
            ++failures;                                                       \
        }                                                                     \
    } while (0)

static int write_text(const char *path, const char *text) {
    FILE *file = fopen(path, "w");
    if (!file) return 0;
    fputs(text, file);
    return fclose(file) == 0;
}

int main(int argc, char **argv) {
    char path[CIV_LINUX_PATH_CAPACITY];
    CivLinuxSettings original;
    CivLinuxSettings loaded;
    if (argc != 2) {
        fprintf(stderr, "usage: %s <scratch-directory>\n", argv[0]);
        return 2;
    }
    CHECK(civ_linux_ensure_directory(argv[1]));
    CHECK(civ_linux_path_join(path, sizeof(path), argv[1], "settings.ini"));

    /* Defaults match the Windows launcher. */
    civ_linux_settings_defaults(&original);
    CHECK(original.ntsc_frame_lock == 1);
    CHECK(original.widescreen == 1);
    CHECK(original.skip_intro == 1);
    CHECK(original.snapshot_slot == 1);
    CHECK(original.game_speed_percent == 100);
    CHECK(original.fast_forward_percent == 400);
    CHECK(original.key_bindings[4] == SDL_SCANCODE_D);
    CHECK(civ_linux_key_bindings_valid(original.key_bindings));
    CHECK(civ_linux_settings_key_input(&original, SDL_SCANCODE_UP) == CIVILIZATION_INPUT_UP);
    CHECK(civ_linux_settings_key_input(&original, SDL_SCANCODE_T) == CIVILIZATION_INPUT_SELECT);
    CHECK(civ_linux_settings_key_input(&original, SDL_SCANCODE_Q) == 0u);

    /* Round trip of every field, including names with spaces and symbols. */
    original.integer_scale = CIV_LINUX_INTEGER_SCALE_LARGEST;
    original.pause_on_focus_loss = 1;
    original.auto_run_on_load = 1;
    original.skip_intro = 0;
    snprintf(original.active_save_name, sizeof(original.active_save_name), "Germans (main)");
    original.fullscreen_on_play = 1;
    original.show_fps_counter = 1;
    original.ntsc_frame_lock = 0;
    original.game_speed_percent = 200;
    original.fast_forward_percent = 800;
    original.widescreen = 0;
    original.display_backend = CIV_LINUX_BACKEND_X11;
    original.snapshot_slot = 4;
    original.input_source = CIV_LINUX_INPUT_SOURCE_GAMEPAD;
    original.welcome_shown = 1;
    original.key_bindings[4] = SDL_SCANCODE_LSHIFT;
    original.key_bindings[5] = SDL_SCANCODE_EQUALS;
    original.key_bindings[10] = SDL_SCANCODE_SEMICOLON;
    original.gamepad_bindings[4] = CIV_GAMEPAD_RIGHT_TRIGGER;
    original.pad_actions[CIV_LINUX_PAD_MENU][0] = CIV_GAMEPAD_RIGHT_STICK_BUTTON;
    original.pad_actions[CIV_LINUX_PAD_QUICK_SAVE][0] = CIV_GAMEPAD_LEFT_SHOULDER;
    original.pad_actions[CIV_LINUX_PAD_QUICK_SAVE][1] = CIV_GAMEPAD_DPAD_LEFT;
    original.pad_actions[CIV_LINUX_PAD_QUICK_LOAD][0] = 0;
    original.pad_actions[CIV_LINUX_PAD_QUICK_LOAD][1] = 0;
    original.audio_enabled = 0;
    original.audio_volume_percent = 73;
    original.audio_extra_latency_ms = 12;
    snprintf(original.audio_device, sizeof(original.audio_device), "%s",
             "Built-in Audio Analog Stereo");
    snprintf(original.rom_path, sizeof(original.rom_path), "%s",
             "/home/someone/Games/SNES/Civilization (USA).sfc");
    CHECK(civ_linux_key_bindings_valid(original.key_bindings));
    CHECK(civ_linux_settings_save(&original, path));
    CHECK(civ_linux_settings_load(&loaded, path) == 1);
    CHECK(memcmp(&original, &loaded, sizeof(original)) == 0);

    /* Missing file: defaults, reported as absent. */
    CHECK(civ_linux_path_join(path, sizeof(path), argv[1], "missing.ini"));
    CHECK(civ_linux_settings_load(&loaded, path) == 0);
    CHECK(loaded.widescreen == 1 && loaded.snapshot_slot == 1);

    /* Out-of-range and conflicting values are sanitised. */
    CHECK(civ_linux_path_join(path, sizeof(path), argv[1], "bad.ini"));
    CHECK(write_text(path,
        "[General]\nIntegerScale=11\nSnapshotSlot=0\n"
        "GameSpeedPercent=175\nFastForwardPercent=100\n"
        "[Display]\nBackend=bogus\n"
        "[Input]\nKey0=Escape\nKey1=Down\nGamepadAction3=99\n"
        "PadMenu=99\nPadQuickLoad=0+7\nPadFastForward=junk\n"
        "[Audio]\nVolumePercent=400\nExtraLatencyMs=-5\n"));
    CHECK(civ_linux_settings_load(&loaded, path) == 1);
    civ_linux_settings_defaults(&original);
    CHECK(loaded.integer_scale == 0);
    CHECK(loaded.snapshot_slot == 1);
    CHECK(loaded.game_speed_percent == 100);
    CHECK(loaded.fast_forward_percent == 400);
    CHECK(loaded.display_backend == CIV_LINUX_BACKEND_AUTO);
    CHECK(loaded.audio_volume_percent == 100);
    CHECK(loaded.audio_extra_latency_ms == 0);
    CHECK(memcmp(loaded.key_bindings, original.key_bindings, sizeof(loaded.key_bindings)) == 0);
    CHECK(memcmp(loaded.gamepad_bindings, original.gamepad_bindings,
                 sizeof(loaded.gamepad_bindings)) == 0);
    CHECK(loaded.pad_actions[CIV_LINUX_PAD_MENU][0] == 0);           /* 99 rejected */
    CHECK(loaded.pad_actions[CIV_LINUX_PAD_QUICK_LOAD][0] == 7 &&    /* 0+7 -> 7 */
          loaded.pad_actions[CIV_LINUX_PAD_QUICK_LOAD][1] == 0);
    CHECK(loaded.pad_actions[CIV_LINUX_PAD_FAST_FORWARD][0] ==        /* junk ignored */
          CIV_GAMEPAD_RIGHT_TRIGGER);
    CHECK(original.pad_actions[CIV_LINUX_PAD_MENU][0] == CIV_GAMEPAD_GUIDE);

    /* Whole-number scales: the largest that fits on 1440p and 1080p, a
       requested scale reduced to fit, and no whole scale below 1x. */
    CHECK(civ_linux_integer_scale_fit(CIV_LINUX_INTEGER_SCALE_LARGEST, 2560, 1440, 256, 224) == 6);
    CHECK(civ_linux_integer_scale_fit(CIV_LINUX_INTEGER_SCALE_LARGEST, 1920, 1080, 256, 224) == 4);
    CHECK(civ_linux_integer_scale_fit(CIV_LINUX_INTEGER_SCALE_LARGEST, 2560, 1440, 398, 224) == 6);
    CHECK(civ_linux_integer_scale_fit(CIV_LINUX_INTEGER_SCALE_LARGEST, 1920, 1080, 398, 224) == 4);
    CHECK(civ_linux_integer_scale_fit(3, 2560, 1440, 256, 224) == 3);
    CHECK(civ_linux_integer_scale_fit(10, 2560, 1440, 256, 224) == 6);
    CHECK(civ_linux_integer_scale_fit(2, 1536, 1344, 256, 224) == 2);
    CHECK(civ_linux_integer_scale_fit(6, 1536, 1343, 256, 224) == 5);
    CHECK(civ_linux_integer_scale_fit(1, 255, 224, 256, 224) == 0);
    CHECK(civ_linux_integer_scale_fit(CIV_LINUX_INTEGER_SCALE_FIT, 2560, 1440, 256, 224) == 0);

    /* Reserved launcher keys and duplicates are rejected. */
    original.key_bindings[0] = SDL_SCANCODE_F5;
    CHECK(!civ_linux_key_bindings_valid(original.key_bindings));
    original.key_bindings[0] = SDL_SCANCODE_DOWN;
    CHECK(!civ_linux_key_bindings_valid(original.key_bindings));
    CHECK(civ_linux_key_is_reserved(SDL_SCANCODE_1));
    CHECK(civ_linux_key_is_reserved(SDL_SCANCODE_ESCAPE));
    CHECK(civ_linux_key_is_reserved(SDL_SCANCODE_TAB));
    CHECK(!civ_linux_key_is_reserved(SDL_SCANCODE_Z));

    if (failures) return 1;
    printf("PASS linux settings round trip and validation\n");
    return 0;
}
