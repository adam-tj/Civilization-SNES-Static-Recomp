#define _POSIX_C_SOURCE 200809L

#include "civilization_settings_linux.h"

#include "civilization_app_core.h"
#include "civilization_gamepad_sdl.h"

#include <SDL3/SDL.h>

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define INI_LINE_CAPACITY (CIV_LINUX_PATH_CAPACITY + 128u)

static const uint16_t g_binding_masks[CIV_LINUX_BINDING_COUNT] = {
    CIVILIZATION_INPUT_UP, CIVILIZATION_INPUT_DOWN, CIVILIZATION_INPUT_LEFT,
    CIVILIZATION_INPUT_RIGHT, CIVILIZATION_INPUT_B, CIVILIZATION_INPUT_A,
    CIVILIZATION_INPUT_Y, CIVILIZATION_INPUT_X, CIVILIZATION_INPUT_L,
    CIVILIZATION_INPUT_R, CIVILIZATION_INPUT_START, CIVILIZATION_INPUT_SELECT
};

static const char *const g_binding_names[CIV_LINUX_BINDING_COUNT] = {
    "Up", "Down", "Left", "Right", "SNES B", "SNES A", "SNES Y", "SNES X",
    "SNES L", "SNES R", "Start", "Select"
};

const int civ_linux_game_speeds[CIV_LINUX_GAME_SPEED_COUNT] = {100, 150, 200, 300};
const int civ_linux_fast_forward_speeds[CIV_LINUX_FAST_FORWARD_COUNT] = {200, 300, 400, 800};

static int speed_allowed(int value, const int *allowed, int count) {
    int index;
    for (index = 0; index < count; ++index)
        if (allowed[index] == value) return 1;
    return 0;
}

void civ_linux_settings_default_pad_actions(
    int actions[CIV_LINUX_PAD_ACTION_COUNT][CIV_LINUX_PAD_CHORD_SIZE]) {
    if (!actions) return;
    memset(actions, 0, sizeof(int) * CIV_LINUX_PAD_ACTION_COUNT * CIV_LINUX_PAD_CHORD_SIZE);
    actions[CIV_LINUX_PAD_MENU][0] = CIV_GAMEPAD_GUIDE;
    actions[CIV_LINUX_PAD_MENU_ALT][0] = CIV_GAMEPAD_BACK;
    actions[CIV_LINUX_PAD_MENU_ALT][1] = CIV_GAMEPAD_START;
    actions[CIV_LINUX_PAD_FAST_FORWARD][0] = CIV_GAMEPAD_RIGHT_TRIGGER;
    actions[CIV_LINUX_PAD_QUICK_SAVE][0] = CIV_GAMEPAD_LEFT_TRIGGER;
    actions[CIV_LINUX_PAD_QUICK_SAVE][1] = CIV_GAMEPAD_DPAD_UP;
    actions[CIV_LINUX_PAD_QUICK_LOAD][0] = CIV_GAMEPAD_LEFT_TRIGGER;
    actions[CIV_LINUX_PAD_QUICK_LOAD][1] = CIV_GAMEPAD_DPAD_DOWN;
}

const char *civ_linux_pad_action_name(int action) {
    static const char *const names[CIV_LINUX_PAD_ACTION_COUNT] = {
        "Pause / launcher menu", "Pause / launcher menu (alternative)",
        "Fast-forward (hold)", "Save current snapshot", "Load current snapshot"
    };
    if (action < 0 || action >= CIV_LINUX_PAD_ACTION_COUNT) return "";
    return names[action];
}

static const char *const g_pad_action_keys[CIV_LINUX_PAD_ACTION_COUNT] = {
    "PadMenu", "PadMenuAlt", "PadFastForward", "PadQuickSave", "PadQuickLoad"
};

uint16_t civ_linux_binding_mask(int action) {
    if (action < 0 || action >= CIV_LINUX_BINDING_COUNT) return 0u;
    return g_binding_masks[action];
}

const char *civ_linux_binding_action_name(int action) {
    if (action < 0 || action >= CIV_LINUX_BINDING_COUNT) return "";
    return g_binding_names[action];
}

void civ_linux_settings_defaults(CivLinuxSettings *s) {
    if (!s) return;
    memset(s, 0, sizeof(*s));
    s->ntsc_frame_lock = 1;
    s->game_speed_percent = 100;
    s->fast_forward_percent = 400;
    s->widescreen = 1;
    s->skip_intro = 1;
    s->snapshot_slot = 1;
    s->input_source = CIV_LINUX_INPUT_SOURCE_KEYBOARD;
    /* Same physical layout as the Windows launcher's defaults. */
    s->key_bindings[0] = SDL_SCANCODE_UP;
    s->key_bindings[1] = SDL_SCANCODE_DOWN;
    s->key_bindings[2] = SDL_SCANCODE_LEFT;
    s->key_bindings[3] = SDL_SCANCODE_RIGHT;
    s->key_bindings[4] = SDL_SCANCODE_D;
    s->key_bindings[5] = SDL_SCANCODE_F;
    s->key_bindings[6] = SDL_SCANCODE_A;
    s->key_bindings[7] = SDL_SCANCODE_S;
    s->key_bindings[8] = SDL_SCANCODE_E;
    s->key_bindings[9] = SDL_SCANCODE_R;
    s->key_bindings[10] = SDL_SCANCODE_G;
    s->key_bindings[11] = SDL_SCANCODE_T;
    civ_gamepad_default_bindings(s->gamepad_bindings);
    civ_linux_settings_default_pad_actions(s->pad_actions);
    s->audio_enabled = 1;
    s->audio_volume_percent = 50;
    s->audio_extra_latency_ms = 0;
}

void civ_linux_settings_classic_keys(CivLinuxSettings *s) {
    CivLinuxSettings defaults;
    if (!s) return;
    civ_linux_settings_defaults(&defaults);
    memcpy(s->key_bindings, defaults.key_bindings, sizeof(s->key_bindings));
    s->key_bindings[4] = SDL_SCANCODE_Z;
    s->key_bindings[5] = SDL_SCANCODE_X;
    s->key_bindings[6] = SDL_SCANCODE_A;
    s->key_bindings[7] = SDL_SCANCODE_S;
    s->key_bindings[10] = SDL_SCANCODE_RETURN;
    s->key_bindings[11] = SDL_SCANCODE_SPACE;
}

int civ_linux_key_is_reserved(int scancode) {
    return scancode == SDL_SCANCODE_ESCAPE ||
           (scancode >= SDL_SCANCODE_F1 && scancode <= SDL_SCANCODE_F12) ||
           scancode == SDL_SCANCODE_1 || scancode == SDL_SCANCODE_2 ||
           scancode == SDL_SCANCODE_TAB;
}

int civ_linux_key_bindings_valid(const int bindings[CIV_LINUX_BINDING_COUNT]) {
    int first;
    int second;
    if (!bindings) return 0;
    for (first = 0; first < CIV_LINUX_BINDING_COUNT; ++first) {
        if (bindings[first] <= SDL_SCANCODE_UNKNOWN ||
            bindings[first] >= SDL_SCANCODE_COUNT ||
            civ_linux_key_is_reserved(bindings[first])) return 0;
        for (second = first + 1; second < CIV_LINUX_BINDING_COUNT; ++second)
            if (bindings[first] == bindings[second]) return 0;
    }
    return 1;
}

uint16_t civ_linux_settings_key_input(const CivLinuxSettings *s, int scancode) {
    int index;
    if (!s || scancode == SDL_SCANCODE_UNKNOWN) return 0u;
    for (index = 0; index < CIV_LINUX_BINDING_COUNT; ++index)
        if (s->key_bindings[index] == scancode) return g_binding_masks[index];
    return 0u;
}

static char *trim(char *text) {
    char *end;
    while (*text && isspace((unsigned char)*text)) ++text;
    end = text + strlen(text);
    while (end > text && isspace((unsigned char)end[-1])) --end;
    *end = '\0';
    return text;
}

static int parse_int(const char *value, int *out) {
    char *end = NULL;
    long parsed = strtol(value, &end, 10);
    if (!value[0] || !end || *end != '\0' || parsed < -1000000 || parsed > 1000000)
        return 0;
    *out = (int)parsed;
    return 1;
}

static void parse_bool(const char *value, int *out) {
    int parsed;
    if (parse_int(value, &parsed)) *out = parsed != 0;
}

static int binding_index(const char *key, const char *prefix) {
    size_t length = strlen(prefix);
    int index;
    if (strncmp(key, prefix, length) != 0 || !parse_int(key + length, &index) ||
        index < 0 || index >= CIV_LINUX_BINDING_COUNT) return -1;
    return index;
}

static void apply_value(CivLinuxSettings *s, const char *section,
                        const char *key, const char *value) {
    int index;
    if (strcmp(section, "General") == 0) {
        if (strcmp(key, "IntegerScale") == 0) (void)parse_int(value, &s->integer_scale);
        else if (strcmp(key, "PauseOnFocusLoss") == 0) parse_bool(value, &s->pause_on_focus_loss);
        else if (strcmp(key, "AutoRunOnLoad") == 0) parse_bool(value, &s->auto_run_on_load);
        else if (strcmp(key, "SkipIntro") == 0) parse_bool(value, &s->skip_intro);
        else if (strcmp(key, "FullScreenOnPlay") == 0) parse_bool(value, &s->fullscreen_on_play);
        else if (strcmp(key, "ShowFpsCounter") == 0) parse_bool(value, &s->show_fps_counter);
        else if (strcmp(key, "NtscFrameLock") == 0) parse_bool(value, &s->ntsc_frame_lock);
        else if (strcmp(key, "GameSpeedPercent") == 0) (void)parse_int(value, &s->game_speed_percent);
        else if (strcmp(key, "FastForwardPercent") == 0) (void)parse_int(value, &s->fast_forward_percent);
        else if (strcmp(key, "SnapshotSlot") == 0) (void)parse_int(value, &s->snapshot_slot);
        else if (strcmp(key, "WelcomeShown") == 0) parse_bool(value, &s->welcome_shown);
    } else if (strcmp(section, "Display") == 0) {
        if (strcmp(key, "Widescreen") == 0) parse_bool(value, &s->widescreen);
        else if (strcmp(key, "Backend") == 0) {
            if (strcmp(value, "auto") == 0) s->display_backend = CIV_LINUX_BACKEND_AUTO;
            else if (strcmp(value, "wayland") == 0) s->display_backend = CIV_LINUX_BACKEND_WAYLAND;
            else if (strcmp(value, "x11") == 0) s->display_backend = CIV_LINUX_BACKEND_X11;
        }
    } else if (strcmp(section, "Input") == 0) {
        if (strcmp(key, "Source") == 0) {
            int source;
            if (parse_int(value, &source) &&
                (source == CIV_LINUX_INPUT_SOURCE_KEYBOARD ||
                 source == CIV_LINUX_INPUT_SOURCE_GAMEPAD))
                s->input_source = source;
        } else if ((index = binding_index(key, "Key")) >= 0) {
            SDL_Scancode code = SDL_GetScancodeFromName(value);
            s->key_bindings[index] = (int)code;
        } else if ((index = binding_index(key, "GamepadAction")) >= 0) {
            (void)parse_int(value, &s->gamepad_bindings[index]);
        } else {
            /* PadMenu=21, PadMenuAlt=18+17, PadQuickSave=0 (unbound). */
            int action;
            for (action = 0; action < CIV_LINUX_PAD_ACTION_COUNT; ++action) {
                char first[32];
                const char *plus;
                int a = 0;
                int b = 0;
                if (strcmp(key, g_pad_action_keys[action]) != 0) continue;
                plus = strchr(value, '+');
                if (plus) {
                    size_t length = (size_t)(plus - value);
                    if (length >= sizeof(first)) break;
                    memcpy(first, value, length);
                    first[length] = '\0';
                    if (!parse_int(trim(first), &a) || !parse_int(plus + 1, &b)) break;
                } else if (!parse_int(value, &a)) {
                    break;
                }
                s->pad_actions[action][0] = a;
                s->pad_actions[action][1] = b;
                break;
            }
        }
    } else if (strcmp(section, "Audio") == 0) {
        if (strcmp(key, "Enabled") == 0) parse_bool(value, &s->audio_enabled);
        else if (strcmp(key, "VolumePercent") == 0) (void)parse_int(value, &s->audio_volume_percent);
        else if (strcmp(key, "ExtraLatencyMs") == 0) (void)parse_int(value, &s->audio_extra_latency_ms);
        else if (strcmp(key, "Device") == 0)
            (void)snprintf(s->audio_device, sizeof(s->audio_device), "%s", value);
    } else if (strcmp(section, "ROM") == 0) {
        if (strcmp(key, "Path") == 0)
            (void)snprintf(s->rom_path, sizeof(s->rom_path), "%s", value);
    } else if (strcmp(section, "Saves") == 0) {
        if (strcmp(key, "ActiveNamedSave") == 0)
            (void)snprintf(s->active_save_name, sizeof(s->active_save_name), "%s", value);
    }
}

static void sanitize(CivLinuxSettings *s) {
    CivLinuxSettings defaults;
    int index;
    civ_linux_settings_defaults(&defaults);
    if (s->integer_scale < CIV_LINUX_INTEGER_SCALE_LARGEST ||
        s->integer_scale > CIV_LINUX_INTEGER_SCALE_MAX)
        s->integer_scale = CIV_LINUX_INTEGER_SCALE_FIT;
    if (s->display_backend < 0 || s->display_backend >= CIV_LINUX_BACKEND_COUNT)
        s->display_backend = CIV_LINUX_BACKEND_AUTO;
    if (!speed_allowed(s->game_speed_percent, civ_linux_game_speeds,
                       CIV_LINUX_GAME_SPEED_COUNT))
        s->game_speed_percent = defaults.game_speed_percent;
    if (!speed_allowed(s->fast_forward_percent, civ_linux_fast_forward_speeds,
                       CIV_LINUX_FAST_FORWARD_COUNT))
        s->fast_forward_percent = defaults.fast_forward_percent;
    if (s->snapshot_slot < 1 || s->snapshot_slot > CIV_LINUX_SNAPSHOT_SLOTS)
        s->snapshot_slot = 1;
    if (s->audio_volume_percent < 0) s->audio_volume_percent = 0;
    if (s->audio_volume_percent > 100) s->audio_volume_percent = 100;
    if (s->audio_extra_latency_ms < 0) s->audio_extra_latency_ms = 0;
    if (s->audio_extra_latency_ms > CIV_LINUX_AUDIO_MAX_EXTRA_LATENCY_MS)
        s->audio_extra_latency_ms = CIV_LINUX_AUDIO_MAX_EXTRA_LATENCY_MS;
    if (!civ_linux_key_bindings_valid(s->key_bindings))
        memcpy(s->key_bindings, defaults.key_bindings, sizeof(s->key_bindings));
    for (index = 0; index < CIV_LINUX_PAD_ACTION_COUNT; ++index) {
        int n;
        for (n = 0; n < CIV_LINUX_PAD_CHORD_SIZE; ++n)
            if (s->pad_actions[index][n] < 0 ||
                s->pad_actions[index][n] > CIV_GAMEPAD_CONTROL_LAST)
                s->pad_actions[index][n] = 0;
        if (!s->pad_actions[index][0] && s->pad_actions[index][1]) {
            s->pad_actions[index][0] = s->pad_actions[index][1];
            s->pad_actions[index][1] = 0;
        }
    }
    for (index = 0; index < CIV_LINUX_BINDING_COUNT; ++index) {
        if (s->gamepad_bindings[index] < CIV_GAMEPAD_DPAD_UP ||
            s->gamepad_bindings[index] > CIV_GAMEPAD_CONTROL_LAST) {
            memcpy(s->gamepad_bindings, defaults.gamepad_bindings,
                   sizeof(s->gamepad_bindings));
            break;
        }
    }
}

int civ_linux_settings_load(CivLinuxSettings *s, const char *path) {
    FILE *file;
    char line[INI_LINE_CAPACITY];
    char section[64];
    if (!s) return 0;
    civ_linux_settings_defaults(s);
    if (!path || !path[0]) return 0;
    file = fopen(path, "r");
    if (!file) return 0;
    section[0] = '\0';
    while (fgets(line, sizeof(line), file)) {
        char *text = trim(line);
        char *equals;
        if (!text[0] || text[0] == ';' || text[0] == '#') continue;
        if (text[0] == '[') {
            char *close = strchr(text, ']');
            if (close) {
                *close = '\0';
                (void)snprintf(section, sizeof(section), "%s", trim(text + 1));
            }
            continue;
        }
        equals = strchr(text, '=');
        if (!equals) continue;
        *equals = '\0';
        apply_value(s, section, trim(text), trim(equals + 1));
    }
    (void)fclose(file);
    sanitize(s);
    return 1;
}

typedef struct TextBuffer {
    char *data;
    size_t length;
    size_t capacity;
    int failed;
} TextBuffer;

static void append(TextBuffer *buffer, const char *format, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;

static void append(TextBuffer *buffer, const char *format, ...) {
    va_list arguments;
    int needed;
    if (buffer->failed) return;
    for (;;) {
        size_t available = buffer->capacity - buffer->length;
        va_start(arguments, format);
        needed = vsnprintf(buffer->data + buffer->length, available, format,
                           arguments);
        va_end(arguments);
        if (needed < 0) { buffer->failed = 1; return; }
        if ((size_t)needed < available) {
            buffer->length += (size_t)needed;
            return;
        }
        {
            size_t grown = buffer->capacity * 2u + (size_t)needed;
            char *data = (char *)realloc(buffer->data, grown);
            if (!data) { buffer->failed = 1; return; }
            buffer->data = data;
            buffer->capacity = grown;
        }
    }
}

int civ_linux_settings_save(const CivLinuxSettings *s, const char *path) {
    TextBuffer buffer;
    int index;
    int saved;
    if (!s || !path || !path[0]) return 0;
    buffer.capacity = 4096u;
    buffer.length = 0u;
    buffer.failed = 0;
    buffer.data = (char *)malloc(buffer.capacity);
    if (!buffer.data) return 0;
    buffer.data[0] = '\0';
    append(&buffer, "; Civilization (SNES) Static Recomp - Linux launcher settings\n");
    append(&buffer, "[General]\n");
    append(&buffer, "IntegerScale=%d\n", s->integer_scale);
    append(&buffer, "PauseOnFocusLoss=%d\n", s->pause_on_focus_loss);
    append(&buffer, "AutoRunOnLoad=%d\n", s->auto_run_on_load);
    append(&buffer, "SkipIntro=%d\n", s->skip_intro);
    append(&buffer, "FullScreenOnPlay=%d\n", s->fullscreen_on_play);
    append(&buffer, "ShowFpsCounter=%d\n", s->show_fps_counter);
    append(&buffer, "NtscFrameLock=%d\n", s->ntsc_frame_lock);
    append(&buffer, "GameSpeedPercent=%d\n", s->game_speed_percent);
    append(&buffer, "FastForwardPercent=%d\n", s->fast_forward_percent);
    append(&buffer, "SnapshotSlot=%d\n", s->snapshot_slot);
    append(&buffer, "WelcomeShown=%d\n", s->welcome_shown);
    append(&buffer, "\n[Display]\n");
    append(&buffer, "Widescreen=%d\n", s->widescreen);
    append(&buffer, "Backend=%s\n",
           s->display_backend == CIV_LINUX_BACKEND_WAYLAND ? "wayland"
           : s->display_backend == CIV_LINUX_BACKEND_X11   ? "x11"
                                                           : "auto");
    append(&buffer, "\n[Input]\n");
    append(&buffer, "Source=%d\n", s->input_source);
    for (index = 0; index < CIV_LINUX_BINDING_COUNT; ++index)
        append(&buffer, "Key%d=%s\n", index,
               SDL_GetScancodeName((SDL_Scancode)s->key_bindings[index]));
    for (index = 0; index < CIV_LINUX_BINDING_COUNT; ++index)
        append(&buffer, "GamepadAction%d=%d\n", index, s->gamepad_bindings[index]);
    for (index = 0; index < CIV_LINUX_PAD_ACTION_COUNT; ++index) {
        if (s->pad_actions[index][1])
            append(&buffer, "%s=%d+%d\n", g_pad_action_keys[index],
                   s->pad_actions[index][0], s->pad_actions[index][1]);
        else
            append(&buffer, "%s=%d\n", g_pad_action_keys[index], s->pad_actions[index][0]);
    }
    append(&buffer, "\n[Audio]\n");
    append(&buffer, "Enabled=%d\n", s->audio_enabled);
    append(&buffer, "VolumePercent=%d\n", s->audio_volume_percent);
    append(&buffer, "ExtraLatencyMs=%d\n", s->audio_extra_latency_ms);
    append(&buffer, "Device=%s\n", s->audio_device);
    append(&buffer, "\n[ROM]\n");
    append(&buffer, "Path=%s\n", s->rom_path);
    append(&buffer, "\n[Saves]\n");
    append(&buffer, "ActiveNamedSave=%s\n", s->active_save_name);
    saved = !buffer.failed &&
            civ_linux_write_file_atomic(path, buffer.data, buffer.length);
    free(buffer.data);
    return saved;
}

int civ_linux_integer_scale_fit(int requested, int area_width, int area_height,
                                int frame_width, int frame_height) {
    int scale;
    if (frame_width <= 0 || frame_height <= 0 || area_width <= 0 || area_height <= 0)
        return 0;
    if (requested == CIV_LINUX_INTEGER_SCALE_FIT) return 0;
    scale = area_width / frame_width;
    if (area_height / frame_height < scale) scale = area_height / frame_height;
    if (requested >= 1 && requested < scale) scale = requested;
    return scale;
}
