// Civilization (SNES) Static Recomp - native Linux launcher.
//
// SDL3 owns the window, renderer, audio and file dialog; Dear ImGui draws the
// launcher menus and dialogs while the game is paused.  The emulated machine
// is the same static core the Windows launcher drives, through the portable
// civilization_app_core API.  Feature set and shortcuts mirror
// frontend/windows/civilization_app_win32.c.

#include <SDL3/SDL.h>

#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlrenderer3.h"

extern "C" {
#include "civilization_app_core.h"
#include "civilization_app_icon.h"
#include "civilization_audio_sdl.h"
#include "civilization_gamepad_sdl.h"
#include "civilization_input_latch.h"
#include "civilization_intro_skip.h"
#include "civilization_paths_linux.h"
#include "civilization_save_games.h"
#include "civilization_settings_linux.h"
}

#include <sys/stat.h>

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <cctype>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifndef CIVILIZATION_RECOMP_VERSION
#define CIVILIZATION_RECOMP_VERSION "1.3.0"
#endif
#ifndef CIVILIZATION_UI_FONT
#define CIVILIZATION_UI_FONT ""
#endif

namespace {

constexpr const char *kAppTitle = "Civilization (SNES)";
constexpr uint32_t kSramBytes = 32768u;
constexpr uint32_t kSramFlushIntervalFrames = 120u;
constexpr int kMaxAudioDevices = 64;
constexpr uint64_t kGamepadCaptureTimeoutNs = 10ull * 1000000000ull;

enum class Dialog {
    None, Welcome, About, Settings, Controls, Audio, SnapshotSave,
    SnapshotLoad, Failure, Message, RomPath, SaveGames
};

struct App {
    SDL_Window *window = nullptr;
    SDL_Renderer *renderer = nullptr;
    SDL_Texture *texture = nullptr;
    float ui_scale = 1.0f;

    CivLinuxPaths paths{};
    CivLinuxSettings settings{};

    CivilizationRecomp *game = nullptr;
    bool paused = true;
    bool quit = false;
    std::string rom_path;
    std::string status;
    bool rom_from_command_line = false;

    CivInputLatch keys{};
    uint16_t gamepad_input = 0u;
    CivGamepadInput gamepad{};
    CivSdlAudio audio{};

    // Background ROM verification and core creation.
    std::thread loader;
    std::atomic<bool> loading{false};
    std::atomic<bool> load_done{false};
    CivilizationRecomp *load_game = nullptr;
    std::string load_error;
    bool play_after_load = false;
    bool resume_after_failed_load = false;

    // Native/portal file dialog result (callback may run on another thread).
    std::mutex picked_mutex;
    std::string picked_path;
    std::string picked_error;
    bool picked = false;
    bool picked_failed = false;
    std::atomic<bool> file_dialog_open{false};

    // Exact rational NTSC pacing (39375000 / 655171 Hz), scaled by the game
    // speed: one frame lasts (1e9 * 655171 * 100) / (39375000 * percent) ns.
    uint64_t frame_ns_base = 0u;
    uint64_t frame_ns_remainder = 0u;
    uint64_t frame_ns_divisor = 1u;
    uint64_t remainder_accumulator = 0u;
    int active_speed_percent = 100;
    bool fast_forward_held = false;
    bool fast_forward_key = false;   // Tab
    bool fast_forward_pad = false;   // controller launcher action
    bool intro_skip_active = false;  // running the boot sequence unseen
    bool intro_audio_muted = false;  // dropping the skipped intro's sound tail

    // Controller launcher actions and menu navigation.
    bool pad_action_active[CIV_LINUX_PAD_ACTION_COUNT] = {};
    uint32_t pad_suppressed = 0u;    // controls in use by an action, hidden from the game
    SDL_Gamepad *imgui_gamepad = nullptr;
    bool pause_panel_visible = false;
    // Last device used for the launcher UI: the controller gets the pause
    // panel, keyboard/mouse get the menu bar.
    bool ui_gamepad = false;
    uint32_t previous_pad_controls = 0u;
    int capture_chord_action = -1;   // Controls: capturing a launcher-action chord
    int capture_chord[CIV_LINUX_PAD_CHORD_SIZE] = {};
    int capture_chord_count = 0;
    uint64_t next_deadline_ns = 0u;
    uint64_t last_render_ns = 0u;

    // Presentation statistics.
    uint64_t presented_frames = 0u;
    uint64_t fps_window_start_ns = 0u;
    uint64_t fps_window_frames = 0u;
    uint32_t presented_last_emu_frame = UINT32_MAX;
    double presented_fps = 0.0;
    bool frame_dirty = false;
    bool fullscreen_active = false;
    bool capture_presented_request = false;

    uint32_t sram_last_flush_frame = 0u;
    int loaded_snapshot_slot = -1;

    // Dialog state.
    Dialog dialog = Dialog::None;
    bool dialog_resume_after = false;
    bool dialog_appearing = false;
    bool startup_pending = false;
    CivLinuxSettings edit{};
    int capture_key_action = -1;
    int capture_pad_action = -1;
    bool capture_wait_neutral = false;
    uint64_t capture_started_ns = 0u;
    std::string controls_message;
    std::string failure_text;
    std::string failure_log_path;
    std::string message_title;
    std::string message_text;
    char rom_path_input[CIV_LINUX_PATH_CAPACITY] = {};

    // Save games dialog.
    std::vector<CivSaveGameEntry> save_games;
    char save_name_input[CIV_SAVE_GAMES_NAME_CAPACITY] = {};
    std::string save_delete_pending;  // path of the named save awaiting confirmation
    std::vector<std::string> audio_devices;

    // Smoke-test hook: CIVILIZATION_SNES_RECOMP_UI_CAPTURE=<file.bmp> saves
    // the 30th presented frame and exits (works with SDL_VIDEO_DRIVER=offscreen).
    const char *ui_capture_path = nullptr;
    uint32_t rendered_frames = 0u;
};

App g;

// ---------------------------------------------------------------- helpers

std::string format(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
std::string format(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    va_list copy;
    va_copy(copy, args);
    int needed = std::vsnprintf(nullptr, 0, fmt, copy);
    va_end(copy);
    std::string out;
    if (needed > 0) {
        out.resize(static_cast<size_t>(needed) + 1u);
        std::vsnprintf(out.data(), out.size(), fmt, args);
        out.resize(static_cast<size_t>(needed));
    }
    va_end(args);
    return out;
}

void set_status(const std::string &text) {
    g.status = text;
    SDL_Log("%s", text.c_str());
}

std::string timestamp_for_file() {
    SDL_Time ticks = 0;
    SDL_DateTime dt{};
    if (!SDL_GetCurrentTime(&ticks) || !SDL_TimeToDateTime(ticks, &dt, true))
        return "unknown-time";
    return format("%04d%02d%02d-%02d%02d%02d-%03d", dt.year, dt.month, dt.day,
                  dt.hour, dt.minute, dt.second, dt.nanosecond / 1000000);
}

std::string directory_of(const std::string &path) {
    size_t slash = path.find_last_of('/');
    if (slash == std::string::npos) return std::string();
    return slash == 0 ? std::string("/") : path.substr(0, slash);
}

void save_settings() {
    if (!civ_linux_settings_save(&g.settings, g.paths.settings_path))
        set_status(format("Settings could not be written to %s.",
                          g.paths.settings_path));
}

bool keyboard_gameplay_active() {
    return g.settings.input_source == CIV_LINUX_INPUT_SOURCE_KEYBOARD ||
           !civ_gamepad_connected(&g.gamepad);
}

uint16_t opposite_direction(uint16_t mask) {
    if (mask == CIVILIZATION_INPUT_UP) return CIVILIZATION_INPUT_DOWN;
    if (mask == CIVILIZATION_INPUT_DOWN) return CIVILIZATION_INPUT_UP;
    if (mask == CIVILIZATION_INPUT_LEFT) return CIVILIZATION_INPUT_RIGHT;
    if (mask == CIVILIZATION_INPUT_RIGHT) return CIVILIZATION_INPUT_LEFT;
    return 0u;
}

uint16_t current_gameplay_input() {
    if (g.settings.input_source == CIV_LINUX_INPUT_SOURCE_GAMEPAD &&
        civ_gamepad_connected(&g.gamepad))
        return g.gamepad_input;
    return civ_input_latch_sample(&g.keys);
}

// ---------------------------------------------------------------- pacing

void set_pacing_speed(int percent) {
    const uint64_t total = 1000000000ull *
        CIVILIZATION_RECOMP_PRESENTATION_FPS_DENOMINATOR * 100ull;
    if (percent < 25) percent = 25;
    g.active_speed_percent = percent;
    g.frame_ns_divisor = static_cast<uint64_t>(CIVILIZATION_RECOMP_PRESENTATION_FPS_NUMERATOR) *
                         static_cast<uint64_t>(percent);
    g.frame_ns_base = total / g.frame_ns_divisor;
    g.frame_ns_remainder = total % g.frame_ns_divisor;
    g.remainder_accumulator = 0u;
}

void reset_pacing_clock() {
    g.remainder_accumulator = 0u;
    g.next_deadline_ns = SDL_GetTicksNS();
}

void advance_frame_deadline() {
    uint64_t step = g.frame_ns_base;
    g.remainder_accumulator += g.frame_ns_remainder;
    if (g.remainder_accumulator >= g.frame_ns_divisor) {
        g.remainder_accumulator -= g.frame_ns_divisor;
        step += 1u;
    }
    g.next_deadline_ns += step;
}

int effective_speed_percent() {
    int speed = g.settings.game_speed_percent;
    if (g.fast_forward_held && g.settings.fast_forward_percent > speed)
        speed = g.settings.fast_forward_percent;
    return speed;
}

void reset_frame_statistics() {
    g.presented_frames = 0u;
    g.fps_window_start_ns = 0u;
    g.fps_window_frames = 0u;
    g.presented_last_emu_frame = UINT32_MAX;
    g.presented_fps = 0.0;
}

// ---------------------------------------------------------------- window

void update_window_title() {
    if (!g.window) return;
    std::string title;
    if (g.game && !g.paused) {
        title = g.settings.show_fps_counter
            ? format("%s - %.1f FPS", kAppTitle, g.presented_fps)
            : std::string(kAppTitle);
        if (g.fast_forward_held)
            title += format(" - Fast-forward %d%%", g.active_speed_percent);
        else if (g.active_speed_percent != 100)
            title += format(" - Speed %d%%", g.active_speed_percent);
    } else {
        title = format("%s - Launcher", kAppTitle);
    }
    SDL_SetWindowTitle(g.window, title.c_str());
}

// Window icon (X11 title bars and window lists; Wayland desktops use the
// .desktop file's icon instead), with sharp 2x and 4x versions for HiDPI.
void set_window_icon() {
    SDL_Surface *icon = SDL_CreateSurfaceFrom(
        CIV_APP_ICON_SIZE, CIV_APP_ICON_SIZE, SDL_PIXELFORMAT_ARGB8888,
        const_cast<uint32_t *>(civ_app_icon_argb), CIV_APP_ICON_SIZE * 4);
    if (!icon) return;
    for (int scale : {2, 4}) {
        SDL_Surface *larger = SDL_ScaleSurface(icon, CIV_APP_ICON_SIZE * scale,
                                               CIV_APP_ICON_SIZE * scale,
                                               SDL_SCALEMODE_NEAREST);
        if (larger) {
            (void)SDL_AddSurfaceAlternateImage(icon, larger);
            SDL_DestroySurface(larger);
        }
    }
    (void)SDL_SetWindowIcon(g.window, icon);
    SDL_DestroySurface(icon);
}

// In a whole-number scale mode, sizes the (windowed) window to the picture
// exactly: 256 x 224 times the scale, or 398 wide when the widescreen map is
// on. "Largest" takes the biggest scale whose window fits on the display.
void fit_window_to_scale() {
    if (!g.window || g.fullscreen_active ||
        g.settings.integer_scale == CIV_LINUX_INTEGER_SCALE_FIT) return;
    int window_w = 0, window_h = 0, pixel_w = 0, pixel_h = 0;
    SDL_GetWindowSize(g.window, &window_w, &window_h);
    SDL_GetWindowSizeInPixels(g.window, &pixel_w, &pixel_h);
    float density = window_w > 0 && pixel_w > 0
                        ? static_cast<float>(pixel_w) / static_cast<float>(window_w)
                        : SDL_GetWindowPixelDensity(g.window);
    if (density <= 0.0f) density = 1.0f;
    const int frame_w = static_cast<int>(g.settings.widescreen
                                             ? CIVILIZATION_RECOMP_WIDESCREEN_WIDTH
                                             : CIVILIZATION_RECOMP_FRAME_WIDTH);
    const int frame_h = static_cast<int>(CIVILIZATION_RECOMP_FRAME_HEIGHT);
    // Usable display area in pixels, less room for the title bar and borders.
    int max_w = frame_w * CIV_LINUX_INTEGER_SCALE_MAX;
    int max_h = frame_h * CIV_LINUX_INTEGER_SCALE_MAX;
    SDL_Rect usable{};
    if (SDL_GetDisplayUsableBounds(SDL_GetDisplayForWindow(g.window), &usable) &&
        usable.w > 0 && usable.h > 0) {
        max_w = static_cast<int>(static_cast<float>(usable.w - 16) * density);
        max_h = static_cast<int>(static_cast<float>(usable.h - 48) * density);
    }
    int scale = civ_linux_integer_scale_fit(g.settings.integer_scale, max_w, max_h,
                                            frame_w, frame_h);
    if (scale < 1) scale = 1;
    if (SDL_GetWindowFlags(g.window) & SDL_WINDOW_MAXIMIZED) SDL_RestoreWindow(g.window);
    SDL_SetWindowSize(g.window,
                      static_cast<int>(std::ceil(static_cast<float>(frame_w * scale) / density)),
                      static_cast<int>(std::ceil(static_cast<float>(frame_h * scale) / density)));
}

void apply_presentation(bool playing) {
    // Full screen stays on while paused (menus are drawn over the game);
    // only the launcher with no game loaded is always windowed.
    bool fullscreen = g.settings.fullscreen_on_play && g.game != nullptr;
    if (fullscreen != g.fullscreen_active) {
        SDL_SetWindowFullscreen(g.window, fullscreen);
        g.fullscreen_active = fullscreen;
        if (!fullscreen) fit_window_to_scale();
    }
    ImGuiIO &io = ImGui::GetIO();
    if (playing) {
        io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
        SDL_HideCursor();
    } else {
        io.ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
        SDL_ShowCursor();
    }
}

// ---------------------------------------------------------------- audio

void close_audio() {
    civ_sdl_audio_close(&g.audio);
    if (g.game) (void)civilization_recomp_audio_discard(g.game);
}

bool open_audio() {
    close_audio();
    if (!g.game || !g.settings.audio_enabled) return true;
    char error[256] = {};
    if (!civ_sdl_audio_open(&g.audio, g.settings.audio_device,
                            g.settings.audio_volume_percent,
                            g.settings.audio_extra_latency_ms, error,
                            sizeof(error))) {
        set_status(format("Unable to start audio output: %s",
                          error[0] ? error : "unknown error"));
        return false;
    }
    civ_sdl_audio_set_speed(&g.audio, g.active_speed_percent / 100.0);
    civ_sdl_audio_set_muted(&g.audio, g.fast_forward_held || g.intro_audio_muted);
    return true;
}

// Applies the current game speed (setting, or fast-forward while Tab is
// held) to frame pacing and audio playback.  Sound keeps playing, faster and
// higher, at a fixed speed setting; it is muted during fast-forward.
void apply_speed() {
    int speed = effective_speed_percent();
    if (speed != g.active_speed_percent) {
        set_pacing_speed(speed);
        reset_pacing_clock();
        g.fps_window_start_ns = 0u;
    }
    civ_sdl_audio_set_speed(&g.audio, speed / 100.0);
    civ_sdl_audio_set_muted(&g.audio, g.fast_forward_held || g.intro_audio_muted);
    update_window_title();
}

void update_fast_forward() {
    bool held = g.fast_forward_key || g.fast_forward_pad;
    if (g.fast_forward_held == held) return;
    g.fast_forward_held = held;
    apply_speed();
}

void release_fast_forward() {
    g.fast_forward_key = false;
    g.fast_forward_pad = false;
    update_fast_forward();
}

// ---------------------------------------------------------------- SRAM

bool load_battery_sram(CivilizationRecomp *game, std::string &error) {
    if (!civ_linux_regular_file_exists(g.paths.sram_path)) return true;
    FILE *file = std::fopen(g.paths.sram_path, "rb");
    if (!file) {
        error = "Unable to open the battery SRAM file.";
        return false;
    }
    std::vector<uint8_t> image(kSramBytes);
    size_t count = std::fread(image.data(), 1u, image.size(), file);
    int trailing = std::fgetc(file);
    bool bad = std::ferror(file) != 0;
    if (std::fclose(file) != 0) bad = true;
    if (bad || count != image.size() || trailing != EOF) {
        error = "The battery SRAM file is not an exact 32 KiB image.";
        return false;
    }
    char core_error[256] = {};
    if (!civilization_recomp_sram_load(game, image.data(), image.size(),
                                       core_error, sizeof(core_error))) {
        error = core_error[0] ? core_error : "The core rejected the battery SRAM image.";
        return false;
    }
    return true;
}

static_assert(CIV_LINUX_SAVE_NAME_CAPACITY == CIV_SAVE_GAMES_NAME_CAPACITY,
              "the active save name must fit a save name");

// The named save that in-game saves keep up to date ("" = none).
void set_active_named_save(const char *name) {
    std::snprintf(g.settings.active_save_name, sizeof(g.settings.active_save_name), "%s",
                  name ? name : "");
    save_settings();
}

// After the cartridge save is written: update the active named save too,
// so it behaves like a save slot (its old version goes to Backups).
void sync_active_named_save(const uint8_t *image) {
    if (!g.settings.active_save_name[0]) return;
    const int result = civ_save_games_sync_named(g.paths.saves_directory,
                                                 g.settings.active_save_name, image,
                                                 std::time(nullptr));
    if (result == -2) {
        set_status(format("The named save \"%s\" no longer exists; in-game saves now only "
                          "update the current save.", g.settings.active_save_name));
        set_active_named_save("");
    } else if (result < 0) {
        set_status(format("The named save \"%s\" could not be updated.",
                          g.settings.active_save_name));
    }
}

bool flush_battery_sram(bool force) {
    if (!g.game) return true;
    if (!force && !civilization_recomp_sram_dirty(g.game)) return true;
    std::vector<uint8_t> image(kSramBytes);
    if (!civ_linux_ensure_directory(g.paths.saves_directory) ||
        !civilization_recomp_sram_copy(g.game, image.data(), image.size())) {
        set_status(format("Battery SRAM could not be written to %s.", g.paths.sram_path));
        return false;
    }
    // Keep the save being replaced (Saves/Backups); a failed backup is
    // reported but never stops the game's own save from being written.
    const bool backup_failed =
        civ_save_games_backup_live(g.paths.saves_directory, g.paths.sram_path,
                                   image.data(), 1, std::time(nullptr)) < 0;
    if (!civ_linux_write_file_atomic(g.paths.sram_path, image.data(), image.size())) {
        set_status(format("Battery SRAM could not be written to %s.", g.paths.sram_path));
        return false;
    }
    civilization_recomp_sram_mark_clean(g.game);
    g.sram_last_flush_frame = civilization_recomp_current_frame(g.game);
    if (backup_failed)
        set_status("The save was written, but the previous save could not be backed up "
                   "to Saves/Backups.");
    sync_active_named_save(image.data());
    return true;
}

void maybe_flush_battery_sram() {
    if (!g.game || !civilization_recomp_sram_dirty(g.game)) return;
    uint32_t frame = civilization_recomp_current_frame(g.game);
    if (frame - g.sram_last_flush_frame >= kSramFlushIntervalFrames)
        (void)flush_battery_sram(false);
}

// ---------------------------------------------------------------- dialogs

void continue_startup();
void play_game();
void pause_game(const char *message);

void show_message(const std::string &title, const std::string &text);

void open_dialog(Dialog dialog, const char *pause_message) {
    if (g.dialog != Dialog::None) return;
    g.dialog_resume_after = g.game && !g.paused;
    if (g.dialog_resume_after) pause_game(pause_message);
    g.dialog = dialog;
    g.dialog_appearing = true;
    g.edit = g.settings;
    g.capture_key_action = -1;
    g.capture_pad_action = -1;
    g.capture_chord_action = -1;
    g.controls_message.clear();
    if (dialog == Dialog::Audio) {
        static char names[kMaxAudioDevices][256];
        int count = civ_sdl_audio_list_devices(names, kMaxAudioDevices);
        g.audio_devices.clear();
        for (int i = 0; i < count; ++i) g.audio_devices.emplace_back(names[i]);
    }
}

void close_dialog() {
    Dialog closed = g.dialog;
    g.dialog = Dialog::None;
    g.capture_key_action = -1;
    g.capture_pad_action = -1;
    g.capture_chord_action = -1;
    if (closed == Dialog::Welcome && !g.settings.welcome_shown) {
        g.settings.welcome_shown = 1;
        save_settings();
    }
    if (g.dialog_resume_after && g.game) play_game();
    g.dialog_resume_after = false;
    if (g.startup_pending) continue_startup();
}

void show_message(const std::string &title, const std::string &text) {
    if (g.dialog != Dialog::None) close_dialog();
    g.message_title = title;
    g.message_text = text;
    open_dialog(Dialog::Message, nullptr);
}

// ---------------------------------------------------------------- run state

void pause_game(const char *message) {
    civ_sdl_audio_pause(&g.audio);
    g.paused = true;
    release_fast_forward();
    civ_input_latch_reset(&g.keys);
    g.gamepad_input = 0u;
    apply_presentation(false);
    update_window_title();
    if (message) set_status(message);
}

void play_game() {
    if (!g.game) return;
    g.paused = false;
    civ_input_latch_reset(&g.keys);
    g.gamepad_input = 0u;
    civ_sdl_audio_resume(&g.audio);
    reset_pacing_clock();
    g.fps_window_start_ns = 0u;
    if (civ_sdl_audio_is_open(&g.audio))
        set_status("Civilization is running.");
    else
        set_status("Running generated static code. Audio output is disabled in Audio Settings.");
    apply_presentation(true);
    update_window_title();
}

void toggle_pause_play() {
    if (!g.game) return;
    if (g.paused) play_game();
    else pause_game("Paused. Choose Play or press Escape to continue.");
}

bool write_static_core_failure_log(std::string &saved_path) {
    if (!g.game || !civ_linux_ensure_directory(g.paths.logs_directory)) return false;
    std::string path = format("%s/Static-Core-Failure-%s.txt",
                              g.paths.logs_directory,
                              timestamp_for_file().c_str());
    char error[192] = {};
    if (!civilization_recomp_write_diagnostic_log(g.game, path.c_str(), nullptr,
                                                  error, sizeof(error)))
        return false;
    saved_path = path;
    return true;
}

void stop_game_on_core_failure() {
    // A missing static authority is a production error: stop immediately,
    // keep the final frame, save the diagnostics, never fall back.
    civ_sdl_audio_pause(&g.audio);
    g.paused = true;
    civ_input_latch_reset(&g.keys);
    g.gamepad_input = 0u;
    apply_presentation(false);
    update_window_title();
    const char *detail = civilization_recomp_last_error(g.game);
    if (!detail || !detail[0]) detail = "The static core stopped without a text description.";
    std::string log_path;
    std::string text =
        "Civilization stopped because the static-recompiled core reached an "
        "execution or hardware state that is not in its compiled production "
        "authority. No interpreter or emulator fallback was used.\n\n"
        "Error details\n-------------\n";
    text += detail;
    if (write_static_core_failure_log(log_path)) {
        set_status("Static core stopped fail-closed. Diagnostic log: " + log_path);
        text += "\n\nDiagnostic log\n--------------\n" + log_path +
            "\n\nKeep this text file when reporting the problem. It contains the "
            "processor state, exact source and target contexts, expected "
            "successors, recent execution history, timing, audio, PPU and "
            "machine-state hashes needed to reproduce and repair the gap.";
    } else {
        set_status("Static core stopped fail-closed, but its diagnostic log could not be written.");
        text += "\n\nThe Logs folder or diagnostic text file could not be created. "
                "Check that " + std::string(g.paths.logs_directory) +
                " is writable, then reproduce the error.";
    }
    g.failure_text = text;
    g.failure_log_path = log_path;
    if (g.dialog != Dialog::None) {
        g.dialog_resume_after = false;
        close_dialog();
    }
    open_dialog(Dialog::Failure, nullptr);
}

void set_intro_audio_muted(bool muted) {
    g.intro_audio_muted = muted;
    civ_sdl_audio_set_muted(&g.audio, g.fast_forward_held || g.intro_audio_muted);
}

// Skip intro (schedule in civilization_intro_skip.h): only from a cold boot.
// The game stays muted past the hand-back until the title music starts.
void begin_intro_skip() {
    g.intro_skip_active = g.game && g.settings.skip_intro &&
                          civilization_recomp_current_frame(g.game) == 0u;
    set_intro_audio_muted(g.intro_skip_active);
}

// Cold-resets the ROM. With `sram`, the cartridge save is replaced by that
// 32 KiB image first (loading a save game); otherwise it is kept, as on a
// real console. Leaves the game paused; returns false on failure.
bool restart_game(const uint8_t *sram) {
    pause_game(nullptr);
    close_audio();
    char error[256] = {};
    if (!civilization_recomp_reset(g.game, error, sizeof(error)) ||
        (sram && !civilization_recomp_sram_load(g.game, sram, kSramBytes, error,
                                                sizeof(error)))) {
        set_status(error[0] ? error : "Unable to reset the ROM.");
        show_message("Reset failed", "The ROM could not be reset.");
        (void)open_audio();
        return false;
    }
    if (sram) civilization_recomp_sram_mark_clean(g.game);
    g.sram_last_flush_frame = 0u;
    (void)open_audio();
    g.loaded_snapshot_slot = -1;
    reset_frame_statistics();
    g.frame_dirty = true;
    begin_intro_skip();
    return true;
}

void reset_game() {
    if (!g.game) return;
    (void)flush_battery_sram(true);
    if (!restart_game(nullptr)) return;
    set_status("ROM returned to the real cold-reset frame.");
    play_game();
}

// ---------------------------------------------------------------- loading

bool read_rom_file(const std::string &path, std::vector<uint8_t> &rom,
                   std::string &error) {
    FILE *file = std::fopen(path.c_str(), "rb");
    if (!file) {
        error = "Unable to open the selected ROM file:\n" + path;
        return false;
    }
    rom.resize(CIVILIZATION_RECOMP_ROM_SIZE);
    size_t count = std::fread(rom.data(), 1u, rom.size(), file);
    int trailing = std::fgetc(file);
    bool bad = std::ferror(file) != 0;
    if (std::fclose(file) != 0) bad = true;
    if (bad || count != rom.size() || trailing != EOF) {
        error = "The exact 1,572,864-byte unheadered Civilization (USA) NTSC ROM is required.";
        return false;
    }
    return true;
}

void loader_thread_main(std::string path) {
    std::vector<uint8_t> rom;
    std::string error;
    CivilizationRecomp *game = nullptr;
    if (read_rom_file(path, rom, error)) {
        char core_error[256] = {};
        if (!civilization_recomp_create(&game, rom.data(), rom.size(),
                                        core_error, sizeof(core_error))) {
            game = nullptr;
            error = core_error[0] ? core_error
                                  : "The static recompilation could not be started.";
        }
    }
    g.load_game = game;
    g.load_error = error;
    g.load_done.store(true);
}

void browse_for_rom();

void start_rom_load(bool play_after_load) {
    if (g.loading.load()) return;
    if (g.rom_path.empty()) {
        browse_for_rom();
        return;
    }
    (void)flush_battery_sram(true);
    g.play_after_load = play_after_load;
    g.resume_after_failed_load = g.game && !g.paused;
    pause_game(nullptr);
    close_audio();
    g.load_done.store(false);
    g.loading.store(true);
    set_status("Loading and verifying the exact Civilization ROM...");
    g.loader = std::thread(loader_thread_main, g.rom_path);
}

void service_loader() {
    if (!g.loading.load() || !g.load_done.load()) return;
    if (g.loader.joinable()) g.loader.join();
    g.loading.store(false);
    CivilizationRecomp *game = g.load_game;
    g.load_game = nullptr;
    if (!game) {
        set_status(g.load_error.empty() ? "Run failed." : g.load_error);
        show_message("Unable to start Civilization",
                     g.load_error.empty()
                         ? "The static recompilation could not be started."
                         : g.load_error);
        (void)open_audio();
        if (g.resume_after_failed_load) g.dialog_resume_after = true;
        return;
    }
    char geometry_error[256] = {};
    if (!civilization_recomp_set_widescreen(game, g.settings.widescreen,
                                            geometry_error, sizeof(geometry_error))) {
        civilization_recomp_destroy(game);
        show_message("Unable to start Civilization",
                     geometry_error[0] ? geometry_error
                                       : "Unable to apply the display geometry.");
        (void)open_audio();
        return;
    }
    std::string sram_error;
    bool sram_ok = load_battery_sram(game, sram_error);

    close_audio();
    (void)flush_battery_sram(true);
    civilization_recomp_destroy(g.game);
    g.game = game;
    g.loaded_snapshot_slot = -1;
    g.sram_last_flush_frame = 0u;
    begin_intro_skip();
    reset_frame_statistics();
    g.paused = true;
    civ_input_latch_reset(&g.keys);
    (void)open_audio();
    g.frame_dirty = true;

    if (g.settings.rom_path != g.rom_path) {
        std::snprintf(g.settings.rom_path, sizeof(g.settings.rom_path), "%s",
                      g.rom_path.c_str());
        save_settings();
    }
    if (!sram_ok) {
        show_message("Battery SRAM not loaded",
                     sram_error + "\n\nThe game started without saved cities. "
                     "The file was left untouched:\n" + g.paths.sram_path);
        return;
    }
    if (g.play_after_load && g.dialog == Dialog::None) {
        play_game();
    } else {
        set_status("ROM verified. Choose Play or press Escape to start.");
        update_window_title();
    }
}

void SDLCALL file_dialog_callback(void *, const char *const *filelist, int) {
    std::lock_guard<std::mutex> lock(g.picked_mutex);
    if (!filelist) {
        g.picked_failed = true;
        g.picked_error = SDL_GetError();
    } else if (filelist[0]) {
        g.picked_path = filelist[0];
        g.picked = true;
    }
    g.file_dialog_open.store(false);
}

void select_rom_path(const std::string &path) {
    g.rom_path = path;
    std::snprintf(g.settings.rom_path, sizeof(g.settings.rom_path), "%s",
                  path.c_str());
    save_settings();
    if (g.settings.auto_run_on_load || !g.game) {
        set_status("ROM selected. Starting now.");
        start_rom_load(true);
    } else {
        set_status("ROM selected. Choose Run or press F7.");
    }
}

void browse_for_rom() {
    if (g.file_dialog_open.load() || g.loading.load()) return;
    static const SDL_DialogFileFilter filters[] = {
        {"SNES ROM images (*.sfc)", "sfc;SFC"},
        {"All files", "*"},
    };
    static std::string location;
    location = g.rom_path.empty() ? std::string(g.paths.rom_directory)
                                  : directory_of(g.rom_path);
    if (!location.empty() && location.back() != '/') location += '/';
    g.file_dialog_open.store(true);
    SDL_ShowOpenFileDialog(file_dialog_callback, nullptr, g.window, filters,
                           2, location.empty() ? nullptr : location.c_str(),
                           false);
}

void service_file_dialog() {
    std::string path;
    std::string error;
    bool picked = false;
    bool failed = false;
    {
        std::lock_guard<std::mutex> lock(g.picked_mutex);
        picked = g.picked;
        failed = g.picked_failed;
        path = g.picked_path;
        error = g.picked_error;
        g.picked = false;
        g.picked_failed = false;
    }
    if (picked) select_rom_path(path);
    if (failed) {
        // No portal / zenity available: fall back to typing the path.
        set_status("The system file dialog is unavailable (" + error +
                   "). Enter the ROM path instead.");
        std::snprintf(g.rom_path_input, sizeof(g.rom_path_input), "%s",
                      g.rom_path.empty() ? g.paths.rom_directory : g.rom_path.c_str());
        open_dialog(Dialog::RomPath, nullptr);
    }
}

void continue_startup() {
    if (!g.startup_pending) return;
    g.startup_pending = false;
    reset_pacing_clock();
    if (!g.rom_path.empty()) {
        if (g.settings.auto_run_on_load || g.rom_from_command_line) {
            set_status("ROM found. Loading and starting Civilization.");
            start_rom_load(true);
        } else {
            set_status("ROM found. Choose Run or press F7 to start.");
        }
    } else {
        set_status(format("Open the required Civilization ROM (File > Open ROM) "
                          "or place it in %s.", g.paths.rom_directory));
    }
}

// ---------------------------------------------------------------- snapshots

std::string snapshot_slot_path(int slot) {
    return format("%s/snapshot-slot-%d.scsnap", g.paths.saves_directory, slot);
}

std::string snapshot_slot_description(int slot, bool load_mode) {
    struct stat info {};
    std::string path = snapshot_slot_path(slot);
    if (stat(path.c_str(), &info) != 0 || !S_ISREG(info.st_mode))
        return load_mode ? "Empty slot - Not loaded" : "Empty slot";
    char when[64] = "Date unavailable";
    struct tm local {};
    time_t mtime = info.st_mtime;
    if (localtime_r(&mtime, &local))
        std::strftime(when, sizeof(when), "%Y-%m-%d %H:%M", &local);
    if (load_mode)
        return format("Saved %s - %s", when,
                      g.loaded_snapshot_slot == slot ? "Loaded" : "Not loaded");
    return format("Saved %s", when);
}

bool save_snapshot_slot(int slot) {
    if (!g.game) return false;
    if (slot < 1 || slot > CIV_LINUX_SNAPSHOT_SLOTS) slot = 1;
    g.settings.snapshot_slot = slot;
    save_settings();
    if (!civ_linux_ensure_directory(g.paths.saves_directory)) {
        set_status(format("The Saves folder %s could not be created.",
                          g.paths.saves_directory));
        return false;
    }
    std::string path = snapshot_slot_path(slot);
    char error[256] = {};
    if (!civilization_recomp_snapshot_save(g.game, path.c_str(), error,
                                           sizeof(error))) {
        set_status(error[0] ? error : "Snapshot save failed.");
        return false;
    }
    set_status(format("Snapshot slot %d saved at frame %u: %s", slot,
                      civilization_recomp_current_frame(g.game), path.c_str()));
    return true;
}

bool load_snapshot_slot(int slot) {
    if (!g.game) return false;
    if (slot < 1 || slot > CIV_LINUX_SNAPSHOT_SLOTS) slot = 1;
    g.settings.snapshot_slot = slot;
    save_settings();
    std::string path = snapshot_slot_path(slot);
    if (!civ_linux_regular_file_exists(path.c_str())) {
        set_status(format("Snapshot slot %d is empty.", slot));
        return false;
    }
    civ_sdl_audio_clear(&g.audio);
    (void)civilization_recomp_audio_discard(g.game);
    char error[256] = {};
    if (!civilization_recomp_snapshot_load(g.game, path.c_str(), error,
                                           sizeof(error))) {
        set_status(error[0] ? error : "Snapshot load failed.");
        return false;
    }
    (void)civilization_recomp_audio_discard(g.game);
    civ_sdl_audio_clear(&g.audio);
    g.intro_skip_active = false;
    set_intro_audio_muted(false);
    g.loaded_snapshot_slot = slot;
    reset_frame_statistics();
    g.frame_dirty = true;
    set_status(format("Snapshot slot %d loaded at frame %u.", slot,
                      civilization_recomp_current_frame(g.game)));
    return true;
}

void save_current_snapshot() {
    if (!g.game) {
        set_status("Load and run the ROM before using snapshots.");
        return;
    }
    bool resume_after = !g.paused;
    if (resume_after) pause_game("Paused while saving the current snapshot.");
    (void)save_snapshot_slot(g.settings.snapshot_slot);
    if (resume_after && g.game) play_game();
}

void load_current_snapshot() {
    if (!g.game) {
        set_status("Load and run the ROM before using snapshots.");
        return;
    }
    bool resume_after = !g.paused;
    if (resume_after) pause_game("Paused while loading the current snapshot.");
    (void)load_snapshot_slot(g.settings.snapshot_slot);
    if (resume_after && g.game) play_game();
}

void show_snapshot_window(bool save_mode) {
    if (!g.game) {
        set_status("Load and run the ROM before using snapshots.");
        return;
    }
    open_dialog(save_mode ? Dialog::SnapshotSave : Dialog::SnapshotLoad,
                save_mode ? "Paused while Save Snapshot is open."
                          : "Paused while Load Snapshot is open.");
}

void snapshot_action(int slot) {
    bool ok = g.dialog == Dialog::SnapshotSave ? save_snapshot_slot(slot)
                                               : load_snapshot_slot(slot);
    if (ok) close_dialog();
}

// ---------------------------------------------------------------- screenshots

void capture_core_screenshot() {
    if (!g.game) {
        set_status("Load the ROM before capturing a frame.");
        return;
    }
    if (g.fullscreen_active && !g.paused) {
        // Capture the full presented screen on the next render, matching the
        // Windows launcher's full-screen behaviour.  While paused the menus
        // are on screen, so the clean core frame is saved instead.
        g.capture_presented_request = true;
        return;
    }
    const uint32_t *source = civilization_recomp_frame_bgra(g.game);
    uint32_t width = civilization_recomp_frame_width(g.game);
    if (!source || (width != CIVILIZATION_RECOMP_FRAME_WIDTH &&
                    width != CIVILIZATION_RECOMP_WIDESCREEN_WIDTH) ||
        !civ_linux_ensure_directory(g.paths.screenshots_directory)) {
        set_status("Unable to save the current game-frame screenshot.");
        return;
    }
    uint32_t frame = civilization_recomp_current_frame(g.game);
    // Copy the last completed output buffer first, then encode the copy.
    std::vector<uint32_t> pixels(source, source + static_cast<size_t>(width) *
                                                    CIVILIZATION_RECOMP_FRAME_HEIGHT);
    std::string path = format("%s/civilization-frame-%08u-%s.bmp",
                              g.paths.screenshots_directory, frame,
                              timestamp_for_file().c_str());
    SDL_Surface *surface = SDL_CreateSurfaceFrom(
        static_cast<int>(width), static_cast<int>(CIVILIZATION_RECOMP_FRAME_HEIGHT),
        SDL_PIXELFORMAT_XRGB8888, pixels.data(), static_cast<int>(width * 4u));
    bool saved = surface && SDL_SaveBMP(surface, path.c_str());
    SDL_DestroySurface(surface);
    set_status(saved ? format("Screenshot saved at frame %u: %s", frame, path.c_str())
                     : std::string("Unable to save the current game-frame screenshot."));
}

void capture_presented_screen() {
    g.capture_presented_request = false;
    if (!civ_linux_ensure_directory(g.paths.screenshots_directory)) return;
    SDL_Surface *surface = SDL_RenderReadPixels(g.renderer, nullptr);
    if (!surface) {
        set_status("Unable to save the fullscreen screenshot.");
        return;
    }
    uint32_t frame = g.game ? civilization_recomp_current_frame(g.game) : 0u;
    std::string path = format("%s/civilization-fullscreen-%dx%d-frame-%08u-%s.bmp",
                              g.paths.screenshots_directory, surface->w,
                              surface->h, frame, timestamp_for_file().c_str());
    bool saved = SDL_SaveBMP(surface, path.c_str());
    SDL_DestroySurface(surface);
    set_status(saved ? format("Fullscreen screenshot saved at frame %u: %s", frame,
                              path.c_str())
                     : std::string("Unable to save the fullscreen screenshot."));
}

// ---------------------------------------------------------------- settings

void set_widescreen(bool enabled) {
    int previous = g.settings.widescreen;
    g.settings.widescreen = enabled ? 1 : 0;
    char error[256] = {};
    if (g.game && !civilization_recomp_set_widescreen(g.game, g.settings.widescreen,
                                                      error, sizeof(error))) {
        g.settings.widescreen = previous;
        set_status(error[0] ? error : "Unable to change widescreen geometry.");
        return;
    }
    save_settings();
    g.frame_dirty = true;
    fit_window_to_scale();
    set_status(g.settings.widescreen
                   ? "Widescreen map view enabled; menus remain at native width."
                   : "Widescreen disabled; authentic 256-pixel presentation restored.");
}

void toggle_fullscreen_setting() {
    g.settings.fullscreen_on_play = !g.settings.fullscreen_on_play;
    save_settings();
    apply_presentation(g.game && !g.paused);
    set_status(g.settings.fullscreen_on_play
                   ? "Full screen on (stays on while paused)."
                   : "Windowed mode.");
}

// ---------------------------------------------------------------- input

void handle_key_capture(SDL_Scancode code) {
    int action = g.capture_key_action;
    if (code == SDL_SCANCODE_ESCAPE) {
        g.capture_key_action = -1;
        g.controls_message = "Key change cancelled.";
        return;
    }
    if (civ_linux_key_is_reserved(code)) {
        g.controls_message = format("%s is reserved for a launcher shortcut.",
                                    SDL_GetScancodeName(code));
        return;
    }
    for (int other = 0; other < CIV_LINUX_BINDING_COUNT; ++other) {
        if (other != action && g.edit.key_bindings[other] == static_cast<int>(code)) {
            g.edit.key_bindings[other] = g.edit.key_bindings[action];
            g.controls_message = format("Swapped with %s.",
                                        civ_linux_binding_action_name(other));
        }
    }
    g.edit.key_bindings[action] = static_cast<int>(code);
    g.capture_key_action = -1;
}

void on_key_down(const SDL_KeyboardEvent &key) {
    SDL_Scancode code = key.scancode;
    bool ctrl = (key.mod & SDL_KMOD_CTRL) != 0;
    bool alt = (key.mod & SDL_KMOD_ALT) != 0;
    if (g.capture_key_action >= 0) {
        if (!key.repeat) handle_key_capture(code);
        return;
    }
    if (g.capture_pad_action >= 0 || g.capture_chord_action >= 0) {
        if (code == SDL_SCANCODE_ESCAPE) {
            g.capture_pad_action = -1;
            g.capture_chord_action = -1;
            g.controls_message = "Gamepad change cancelled.";
        }
        return;
    }
    if (g.dialog != Dialog::None) {
        if (key.repeat) return;
        if (code == SDL_SCANCODE_ESCAPE &&
            !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId |
                                        ImGuiPopupFlags_AnyPopupLevel)) {
            close_dialog();
        } else if ((g.dialog == Dialog::SnapshotSave ||
                    g.dialog == Dialog::SnapshotLoad) &&
                   code >= SDL_SCANCODE_1 && code <= SDL_SCANCODE_5) {
            snapshot_action(1 + static_cast<int>(code - SDL_SCANCODE_1));
        }
        return;
    }
    if (!key.repeat) {
        if (ctrl && code == SDL_SCANCODE_Q) { g.quit = true; return; }
        if (ctrl && code == SDL_SCANCODE_O) { browse_for_rom(); return; }
        if (alt && code == SDL_SCANCODE_RETURN) { toggle_fullscreen_setting(); return; }
        switch (code) {
            case SDL_SCANCODE_ESCAPE: toggle_pause_play(); return;
            case SDL_SCANCODE_F1: open_dialog(Dialog::Welcome, "Paused while Welcome is open."); return;
            case SDL_SCANCODE_F2: show_snapshot_window(true); return;
            case SDL_SCANCODE_F3: show_snapshot_window(false); return;
            case SDL_SCANCODE_F4: open_dialog(Dialog::Settings, "Paused while Settings is open."); return;
            case SDL_SCANCODE_F5: open_dialog(Dialog::Controls, "Paused while Controller Bindings is open."); return;
            case SDL_SCANCODE_F6: open_dialog(Dialog::Audio, "Paused while Audio Settings is open."); return;
            case SDL_SCANCODE_F7: if (!g.game) start_rom_load(true); return;
            case SDL_SCANCODE_F8: capture_core_screenshot(); return;
            case SDL_SCANCODE_F11: toggle_fullscreen_setting(); return;
            case SDL_SCANCODE_1: save_current_snapshot(); return;
            case SDL_SCANCODE_2: load_current_snapshot(); return;
            case SDL_SCANCODE_TAB:
                if (g.game && !g.paused) {
                    g.fast_forward_key = true;
                    update_fast_forward();
                }
                return;
            default: break;
        }
    }
    if (code == SDL_SCANCODE_TAB) return;
    if (g.game && !g.paused && keyboard_gameplay_active()) {
        uint16_t mask = civ_linux_settings_key_input(&g.settings, code);
        if (mask)
            civ_input_latch_press(&g.keys, mask, opposite_direction(mask),
                                  key.repeat ? 1 : 0);
    }
}

void on_key_up(const SDL_KeyboardEvent &key) {
    if (key.scancode == SDL_SCANCODE_TAB) {
        g.fast_forward_key = false;
        update_fast_forward();
        return;
    }
    if (!g.game || g.paused) return;
    uint16_t mask = civ_linux_settings_key_input(&g.settings, key.scancode);
    if (mask) civ_input_latch_release(&g.keys, mask);
}

void handle_event(const SDL_Event &event) {
    ImGui_ImplSDL3_ProcessEvent(&event);
    switch (event.type) {
        case SDL_EVENT_QUIT:
            g.quit = true;
            break;
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            if (event.window.windowID == SDL_GetWindowID(g.window)) g.quit = true;
            break;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
            civ_input_latch_reset(&g.keys);
            release_fast_forward();
            if (g.settings.pause_on_focus_loss && g.game && !g.paused)
                pause_game("Paused because the window lost focus.");
            break;
        case SDL_EVENT_KEY_DOWN:
            g.ui_gamepad = false;
            on_key_down(event.key);
            break;
        case SDL_EVENT_MOUSE_MOTION:
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_WHEEL:
            // Relative motion while the pointer is hidden in play is ignored.
            if (g.paused || !g.game) g.ui_gamepad = false;
            break;
        case SDL_EVENT_KEY_UP:
            on_key_up(event.key);
            break;
        default:
            break;
    }
}

// ---------------------------------------------------------------- frame

void SDLCALL pump_audio_during_render(CivilizationRecomp *game, void *opaque) {
    civ_sdl_audio_pump(static_cast<CivSdlAudio *>(opaque), game);
}

// ---------------------------------------------------------------- controller

bool any_capture_active() {
    return g.capture_key_action >= 0 || g.capture_pad_action >= 0 ||
           g.capture_chord_action >= 0;
}

uint32_t pressed_gamepad_controls() {
    uint32_t pressed = 0u;
    for (int control = CIV_GAMEPAD_DPAD_UP; control <= CIV_GAMEPAD_CONTROL_LAST; ++control)
        if (civ_gamepad_control_pressed(&g.gamepad, control))
            pressed |= CIV_GAMEPAD_CONTROL_BIT(control);
    return pressed;
}

uint32_t chord_bits(const int chord[CIV_LINUX_PAD_CHORD_SIZE]) {
    uint32_t bits = 0u;
    for (int n = 0; n < CIV_LINUX_PAD_CHORD_SIZE; ++n)
        if (chord[n] >= CIV_GAMEPAD_DPAD_UP && chord[n] <= CIV_GAMEPAD_CONTROL_LAST)
            bits |= CIV_GAMEPAD_CONTROL_BIT(chord[n]);
    return bits;
}

void pad_menu_action() {
    if (g.loading.load()) return;
    if (g.dialog != Dialog::None) close_dialog();
    else if (g.game) toggle_pause_play();
}

// Once per host frame, paused or running: refresh the controller, hand it to
// ImGui for menu navigation, run launcher actions and compute the SNES input.
// Controls used by an active launcher action are hidden from the game until
// they are released, so e.g. LT+Up does not also move the cursor up.
void service_gamepad() {
    civ_gamepad_refresh(&g.gamepad);
    SDL_Gamepad *handle = civ_gamepad_handle(&g.gamepad);
    if (handle != g.imgui_gamepad) {
        g.imgui_gamepad = handle;
        ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_Manual,
                                      handle ? &g.imgui_gamepad : nullptr,
                                      handle ? 1 : 0);
    }
    ImGuiIO &io = ImGui::GetIO();
    const bool capturing = any_capture_active();
    // Menu navigation only while the launcher UI is visible.  During play
    // the game owns the controller and keyboard (ImGui would otherwise react
    // to e.g. the west face button or Tab with its window-switching
    // highlight).  While a binding is being captured, controller presses
    // must not also move the menu focus.
    const bool ui_visible = g.paused || !g.game;
    if (ui_visible && !capturing) io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
    else io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableGamepad;
    if (ui_visible) io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    else io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;

    const uint32_t pressed = pressed_gamepad_controls();
    if (pressed & ~g.previous_pad_controls) g.ui_gamepad = true;
    g.previous_pad_controls = pressed;
    g.pad_suppressed &= pressed;
    for (int action = 0; action < CIV_LINUX_PAD_ACTION_COUNT; ++action) {
        const uint32_t bits = chord_bits(g.settings.pad_actions[action]);
        const bool active = !capturing && bits != 0u && (pressed & bits) == bits;
        const bool edge = active && !g.pad_action_active[action];
        g.pad_action_active[action] = active;
        if (active) g.pad_suppressed |= bits;
        switch (action) {
            case CIV_LINUX_PAD_MENU:
            case CIV_LINUX_PAD_MENU_ALT:
                if (edge) pad_menu_action();
                break;
            case CIV_LINUX_PAD_FAST_FORWARD:
                if (g.fast_forward_pad != (active && g.game && !g.paused)) {
                    g.fast_forward_pad = active && g.game && !g.paused;
                    update_fast_forward();
                }
                break;
            case CIV_LINUX_PAD_QUICK_SAVE:
                if (edge && g.dialog == Dialog::None) save_current_snapshot();
                break;
            case CIV_LINUX_PAD_QUICK_LOAD:
                if (edge && g.dialog == Dialog::None) load_current_snapshot();
                break;
            default:
                break;
        }
    }
    g.gamepad_input = (g.game && !g.paused)
        ? civ_gamepad_snes_mask(&g.gamepad, g.settings.gamepad_bindings, g.pad_suppressed)
        : 0u;
}

bool advance_one_frame() {
    if (!g.game) return true;
    CivilizationRecompFrameResult result{};
    uint16_t input = current_gameplay_input();
    // Unmute before running the frame whose audio starts the title music.
    if (g.intro_audio_muted &&
        civilization_recomp_current_frame(g.game) + 1u >= CIV_INTRO_SKIP_AUDIO_FRAME)
        set_intro_audio_muted(false);
    if (!civilization_recomp_advance_streamed(g.game, input, 1u,
                                              pump_audio_during_render,
                                              &g.audio, &result)) {
        stop_game_on_core_failure();
        return false;
    }
    if (keyboard_gameplay_active()) civ_input_latch_consume(&g.keys, input);
    civ_sdl_audio_pump(&g.audio, g.game);
    civ_sdl_audio_regulate(&g.audio);
    maybe_flush_battery_sram();
    if (civilization_recomp_audio_overflowed(g.game))
        civilization_recomp_audio_clear_overflow(g.game);
    if (!result.frame_rendered) {
        if (result.renderer_error[0]) set_status(result.renderer_error);
        return true;
    }
    g.frame_dirty = true;
    return true;
}

void render();

// Runs the next chunk of an intro skip (about 12 ms of unrendered frames, so
// the window stays responsive) and presents a black screen. Returns false
// when no skip is in progress.
bool service_intro_skip() {
    if (!g.intro_skip_active) return false;
    const uint64_t deadline = SDL_GetTicksNS() + 12000000ull;
    uint32_t frame = civilization_recomp_current_frame(g.game);
    while (frame < CIV_INTRO_SKIP_END_FRAME && SDL_GetTicksNS() < deadline) {
        CivilizationRecompFrameResult result{};
        if (!civilization_recomp_advance_headless(
                g.game, civ_intro_skip_input(frame), 1u, &result)) {
            g.intro_skip_active = false;
            stop_game_on_core_failure();
            render();
            return true;
        }
        (void)civilization_recomp_audio_discard(g.game);
        frame = civilization_recomp_current_frame(g.game);
    }
    if (frame >= CIV_INTRO_SKIP_END_FRAME) {
        // Normal play resumes; nothing pressed during the skip carries over.
        g.intro_skip_active = false;
        civ_sdl_audio_clear(&g.audio);
        civ_input_latch_reset(&g.keys);
        reset_pacing_clock();
    }
    render();
    return true;
}

// ---------------------------------------------------------------- UI

void begin_centered_window(const char *title, float width, bool *open) {
    const ImGuiViewport *viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Always,
                            ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSizeConstraints(
        ImVec2(width * g.ui_scale, 0.0f),
        ImVec2(viewport->WorkSize.x - 16.0f, viewport->WorkSize.y - 16.0f));
    if (g.dialog_appearing) ImGui::SetNextWindowFocus();
    ImGui::Begin(title, open,
                 ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove);
}

void end_centered_window(bool open) {
    ImGui::End();
    g.dialog_appearing = false;
    if (!open && g.dialog != Dialog::None) close_dialog();
}

bool dialog_button(const char *label) {
    return ImGui::Button(label, ImVec2(110.0f * g.ui_scale, 0.0f));
}

std::string welcome_text() {
    return format(
        "Welcome to Civilization (SNES) Static Recompilation\n\n"
        "Frontend shortcuts\n"
        "Escape - Switch between the game and the launcher menus\n"
        "F1 - Welcome and shortcut guide\n"
        "F2 - Open the Save Snapshot window\n"
        "F3 - Open the Load Snapshot window\n"
        "1 - Save the current snapshot slot\n"
        "2 - Load the current snapshot slot\n"
        "F4 - Settings\n"
        "F5 - Controls\n"
        "F6 - Audio settings\n"
        "F7 - Run the selected ROM\n"
        "F8 - Capture the current game frame\n"
        "F11 or Alt+Enter - Toggle full screen\n"
        "Tab (hold) - Fast-forward (speed and game speed are in Settings)\n"
        "Controller: Guide or Back+Start - pause/menu, hold right trigger -\n"
        "fast-forward, left trigger + Up/Down - save/load current snapshot.\n"
        "In menus: D-pad moves, A selects, B goes back (rebind in Controls).\n"
        "Ctrl+O - Open a ROM, Ctrl+Q - Quit\n\n"
        "ROM title: Civilization\n"
        "Region: USA NTSC\n"
        "File type: .sfc (unheadered, 1,572,864 bytes)\n"
        "Place the ROM in %s\n"
        "or choose File > Open ROM.\n\n"
        "Settings: %s\n"
        "Battery saves, snapshots and screenshots: %s",
        g.paths.rom_directory, g.paths.settings_path, g.paths.data_directory);
}

void draw_text_dialog(const char *title, const std::string &text) {
    bool open = true;
    begin_centered_window(title, 520.0f, &open);
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 600.0f * g.ui_scale);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    if (g.dialog_appearing) ImGui::SetKeyboardFocusHere();
    if (dialog_button("Close")) open = false;
    end_centered_window(open);
}

void draw_failure_dialog() {
    bool open = true;
    begin_centered_window("Static Recompilation Error", 720.0f, &open);
    ImGui::InputTextMultiline("##failure", g.failure_text.data(),
                              g.failure_text.size() + 1u,
                              ImVec2(700.0f * g.ui_scale, 360.0f * g.ui_scale),
                              ImGuiInputTextFlags_ReadOnly);
    if (!g.failure_log_path.empty()) {
        if (ImGui::Button("Copy log path"))
            SDL_SetClipboardText(g.failure_log_path.c_str());
        ImGui::SameLine();
    }
    if (dialog_button("Close")) open = false;
    end_centered_window(open);
}

void draw_settings_dialog() {
    bool open = true;
    begin_centered_window("Settings", 420.0f, &open);
    {
        // Entries: Fit, Largest, then 1x..MAX (index = scale + 1).
        static const char *scales[CIV_LINUX_INTEGER_SCALE_MAX + 2] = {
            "Fit to window (4:3)", "Largest whole scale (8:7)",
            "1x", "2x", "3x", "4x", "5x", "6x", "7x", "8x", "9x", "10x"};
        int index = g.edit.integer_scale == CIV_LINUX_INTEGER_SCALE_LARGEST ? 1
                    : g.edit.integer_scale >= 1 ? g.edit.integer_scale + 1 : 0;
        if (g.dialog_appearing) ImGui::SetKeyboardFocusHere();
        if (ImGui::Combo("Integer scale", &index, scales, CIV_LINUX_INTEGER_SCALE_MAX + 2))
            g.edit.integer_scale = index == 0 ? CIV_LINUX_INTEGER_SCALE_FIT
                                   : index == 1 ? CIV_LINUX_INTEGER_SCALE_LARGEST
                                                : index - 1;
        ImGui::SetItemTooltip("Whole-number scales use square pixels (8:7) and resize the\n"
                              "window to fit. A scale too big for the screen is reduced.\n"
                              "In full screen the widescreen map still fills the screen.");
    }
    bool value;
    value = g.edit.widescreen != 0;
    if (ImGui::Checkbox("Widescreen map view (398x224)", &value)) g.edit.widescreen = value;
    value = g.edit.fullscreen_on_play != 0;
    if (ImGui::Checkbox("Full screen", &value)) g.edit.fullscreen_on_play = value;
    {
        static const char *speed_labels[CIV_LINUX_GAME_SPEED_COUNT] = {
            "100% - normal (60 Hz)", "150% (90 Hz)", "200% (120 Hz)", "300% (180 Hz)"};
        int index = 0;
        for (int n = 0; n < CIV_LINUX_GAME_SPEED_COUNT; ++n)
            if (civ_linux_game_speeds[n] == g.edit.game_speed_percent) index = n;
        if (ImGui::Combo("Game speed", &index, speed_labels, CIV_LINUX_GAME_SPEED_COUNT))
            g.edit.game_speed_percent = civ_linux_game_speeds[index];
        ImGui::SetItemTooltip("Runs the whole game faster: animations, AI turns and music\n"
                              "(sound plays faster and higher, as the console produces it).");
    }
    {
        static const char *ff_labels[CIV_LINUX_FAST_FORWARD_COUNT] = {
            "200%", "300%", "400%", "800%"};
        int index = 0;
        for (int n = 0; n < CIV_LINUX_FAST_FORWARD_COUNT; ++n)
            if (civ_linux_fast_forward_speeds[n] == g.edit.fast_forward_percent) index = n;
        if (ImGui::Combo("Fast-forward (hold Tab)", &index, ff_labels,
                         CIV_LINUX_FAST_FORWARD_COUNT))
            g.edit.fast_forward_percent = civ_linux_fast_forward_speeds[index];
        ImGui::SetItemTooltip("Speed while Tab is held. Sound is muted while fast-forwarding.");
    }
    {
        static const char *backend_labels[CIV_LINUX_BACKEND_COUNT] = {
            "Auto (X11 on GNOME, otherwise native)", "Wayland (native)",
            "X11 / XWayland"};
        ImGui::Combo("Display backend", &g.edit.display_backend, backend_labels,
                     CIV_LINUX_BACKEND_COUNT);
        const char *driver = SDL_GetCurrentVideoDriver();
        ImGui::SetItemTooltip("Takes effect after restarting the launcher.\n"
                              "Currently using: %s%s", driver ? driver : "unknown",
                              std::getenv("SDL_VIDEO_DRIVER") ? " (set by SDL_VIDEO_DRIVER)" : "");
    }
    value = g.edit.ntsc_frame_lock != 0;
    if (ImGui::Checkbox("Lock to exact NTSC frame rate (60.0988 Hz x speed)", &value)) g.edit.ntsc_frame_lock = value;
    value = g.edit.show_fps_counter != 0;
    if (ImGui::Checkbox("Show FPS in the title bar", &value)) g.edit.show_fps_counter = value;
    value = g.edit.pause_on_focus_loss != 0;
    if (ImGui::Checkbox("Pause when the window loses focus", &value)) g.edit.pause_on_focus_loss = value;
    value = g.edit.auto_run_on_load != 0;
    if (ImGui::Checkbox("Auto-run the ROM at startup", &value)) g.edit.auto_run_on_load = value;
    value = g.edit.skip_intro != 0;
    if (ImGui::Checkbox("Skip the KOEI logo and intro", &value)) g.edit.skip_intro = value;
    ImGui::SetItemTooltip("On start and reset, runs the boot sequence unseen and presses\n"
                          "Start for you, so the game opens at the title menu.");
    ImGui::Spacing();
    if (dialog_button("Apply")) {
        int widescreen = g.edit.widescreen;
        const bool backend_changed = g.settings.display_backend != g.edit.display_backend;
        const bool scale_changed = g.settings.integer_scale != g.edit.integer_scale;
        g.settings.display_backend = g.edit.display_backend;
        g.settings.integer_scale = g.edit.integer_scale;
        g.settings.fullscreen_on_play = g.edit.fullscreen_on_play;
        apply_presentation(g.game && !g.paused);
        g.settings.ntsc_frame_lock = g.edit.ntsc_frame_lock;
        g.settings.game_speed_percent = g.edit.game_speed_percent;
        g.settings.fast_forward_percent = g.edit.fast_forward_percent;
        apply_speed();
        g.settings.show_fps_counter = g.edit.show_fps_counter;
        g.settings.pause_on_focus_loss = g.edit.pause_on_focus_loss;
        g.settings.auto_run_on_load = g.edit.auto_run_on_load;
        g.settings.skip_intro = g.edit.skip_intro;
        save_settings();
        if (widescreen != g.settings.widescreen) {
            set_widescreen(widescreen != 0);  // also refits the window
        } else {
            if (scale_changed) fit_window_to_scale();
            set_status("Settings changed and saved.");
        }
        if (backend_changed)
            set_status("Settings saved. The display backend changes after restarting the launcher.");
        open = false;
    }
    ImGui::SameLine();
    if (dialog_button("Cancel")) open = false;
    end_centered_window(open);
}

void draw_controls_dialog() {
    bool open = true;
    begin_centered_window("Controller Bindings", 640.0f, &open);
    ImGui::TextUnformatted("Player 1 input source:");
    ImGui::SameLine();
    ImGui::RadioButton("Keyboard", &g.edit.input_source, CIV_LINUX_INPUT_SOURCE_KEYBOARD);
    ImGui::SameLine();
    ImGui::RadioButton("Gamepad", &g.edit.input_source, CIV_LINUX_INPUT_SOURCE_GAMEPAD);
    ImGui::Text("Gamepad: %s", civ_gamepad_name(&g.gamepad));
    if (g.edit.input_source == CIV_LINUX_INPUT_SOURCE_GAMEPAD &&
        !civ_gamepad_connected(&g.gamepad))
        ImGui::TextUnformatted("No gamepad is connected; the keyboard is used until one is.");

    if (g.capture_pad_action >= 0) {
        int control = civ_gamepad_capture_control(&g.gamepad);
        if (g.capture_wait_neutral) {
            if (control == 0) g.capture_wait_neutral = false;
        } else if (control != 0) {
            int action = g.capture_pad_action;
            for (int other = 0; other < CIV_LINUX_BINDING_COUNT; ++other)
                if (other != action && g.edit.gamepad_bindings[other] == control)
                    g.edit.gamepad_bindings[other] = g.edit.gamepad_bindings[action];
            g.edit.gamepad_bindings[action] = control;
            g.capture_pad_action = -1;
        }
        if (g.capture_pad_action >= 0 &&
            SDL_GetTicksNS() - g.capture_started_ns > kGamepadCaptureTimeoutNs) {
            g.capture_pad_action = -1;
            g.controls_message = "No gamepad control was pressed; change cancelled.";
        }
    }

    // Launcher-action chord capture: wait until everything is released, then
    // record up to two controls in press order; releasing all finishes.
    if (g.capture_chord_action >= 0) {
        const uint32_t pressed = pressed_gamepad_controls();
        if (g.capture_wait_neutral) {
            if (pressed == 0u) g.capture_wait_neutral = false;
        } else if (pressed != 0u) {
            for (int control = CIV_GAMEPAD_DPAD_UP; control <= CIV_GAMEPAD_CONTROL_LAST; ++control) {
                if (!(pressed & CIV_GAMEPAD_CONTROL_BIT(control))) continue;
                bool known = false;
                for (int n = 0; n < g.capture_chord_count; ++n)
                    if (g.capture_chord[n] == control) known = true;
                if (!known && g.capture_chord_count < CIV_LINUX_PAD_CHORD_SIZE)
                    g.capture_chord[g.capture_chord_count++] = control;
            }
        } else if (g.capture_chord_count > 0) {
            for (int n = 0; n < CIV_LINUX_PAD_CHORD_SIZE; ++n)
                g.edit.pad_actions[g.capture_chord_action][n] =
                    n < g.capture_chord_count ? g.capture_chord[n] : 0;
            g.capture_chord_action = -1;
        }
        if (g.capture_chord_action >= 0 &&
            SDL_GetTicksNS() - g.capture_started_ns > kGamepadCaptureTimeoutNs) {
            g.capture_chord_action = -1;
            g.controls_message = "No gamepad control was pressed; change cancelled.";
        }
    }

    ImGui::Spacing();
    if (ImGui::BeginTable("bindings", 3,
                          ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                              ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("SNES control");
        ImGui::TableSetupColumn("Keyboard");
        ImGui::TableSetupColumn("Gamepad");
        ImGui::TableHeadersRow();
        for (int action = 0; action < CIV_LINUX_BINDING_COUNT; ++action) {
            ImGui::PushID(action);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(civ_linux_binding_action_name(action));
            ImGui::TableSetColumnIndex(1);
            std::string key_label =
                g.capture_key_action == action
                    ? std::string("Press a key... (Esc cancels)")
                    : std::string(SDL_GetScancodeName(
                          static_cast<SDL_Scancode>(g.edit.key_bindings[action])));
            if (ImGui::Button((key_label + "##key").c_str(), ImVec2(-FLT_MIN, 0.0f))) {
                g.capture_pad_action = -1;
                g.capture_key_action = action;
                g.controls_message.clear();
            }
            ImGui::TableSetColumnIndex(2);
            char pad_name[160];
            civ_gamepad_control_display_name(&g.gamepad, g.edit.gamepad_bindings[action],
                                             pad_name, sizeof(pad_name));
            std::string pad_label = g.capture_pad_action == action
                                        ? std::string("Press a gamepad control...")
                                        : std::string(pad_name);
            if (ImGui::Button((pad_label + "##pad").c_str(), ImVec2(-FLT_MIN, 0.0f))) {
                g.capture_key_action = -1;
                g.capture_pad_action = action;
                g.capture_wait_neutral = true;
                g.capture_started_ns = SDL_GetTicksNS();
                g.controls_message.clear();
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (!g.controls_message.empty()) ImGui::TextUnformatted(g.controls_message.c_str());
    ImGui::TextDisabled("Escape, F1-F12, Tab, 1 and 2 are reserved for launcher shortcuts.");

    ImGui::Spacing();
    ImGui::TextUnformatted("Launcher actions (controller)");
    if (ImGui::BeginTable("pad_actions", 2,
                          ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                              ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Action");
        ImGui::TableSetupColumn("Controller (hold together)");
        ImGui::TableHeadersRow();
        for (int action = 0; action < CIV_LINUX_PAD_ACTION_COUNT; ++action) {
            ImGui::PushID(100 + action);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(civ_linux_pad_action_name(action));
            ImGui::TableSetColumnIndex(1);
            std::string label;
            if (g.capture_chord_action == action) {
                label = "Press one or two controls, then release...";
            } else {
                for (int n = 0; n < CIV_LINUX_PAD_CHORD_SIZE; ++n) {
                    int control = g.edit.pad_actions[action][n];
                    if (!control) continue;
                    char name[160];
                    civ_gamepad_control_display_name(&g.gamepad, control, name, sizeof(name));
                    if (!label.empty()) label += " + ";
                    label += name;
                }
                if (label.empty()) label = "Unbound";
            }
            if (ImGui::Button((label + "##chord").c_str(), ImVec2(-80.0f * g.ui_scale, 0.0f))) {
                g.capture_key_action = -1;
                g.capture_pad_action = -1;
                g.capture_chord_action = action;
                g.capture_chord_count = 0;
                g.capture_wait_neutral = true;
                g.capture_started_ns = SDL_GetTicksNS();
                g.controls_message.clear();
            }
            ImGui::SameLine();
            if (ImGui::Button("Clear", ImVec2(-FLT_MIN, 0.0f))) {
                g.edit.pad_actions[action][0] = 0;
                g.edit.pad_actions[action][1] = 0;
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::TextDisabled("Controls used by a launcher action are not sent to the game while held.\n"
                        "In menus: D-pad/stick moves, A selects, B goes back.");
    ImGui::Spacing();
    if (ImGui::Button("Default keys")) {
        CivLinuxSettings defaults;
        civ_linux_settings_defaults(&defaults);
        std::memcpy(g.edit.key_bindings, defaults.key_bindings, sizeof(g.edit.key_bindings));
    }
    ImGui::SameLine();
    if (ImGui::Button("Classic keys (Z/X)")) civ_linux_settings_classic_keys(&g.edit);
    ImGui::SameLine();
    if (ImGui::Button("Default gamepad")) {
        civ_gamepad_default_bindings(g.edit.gamepad_bindings);
        civ_linux_settings_default_pad_actions(g.edit.pad_actions);
    }
    ImGui::Separator();
    if (dialog_button("Apply")) {
        if (!civ_linux_key_bindings_valid(g.edit.key_bindings)) {
            g.controls_message = "Every SNES control needs its own, non-reserved key.";
        } else {
            std::memcpy(g.settings.key_bindings, g.edit.key_bindings,
                        sizeof(g.settings.key_bindings));
            std::memcpy(g.settings.gamepad_bindings, g.edit.gamepad_bindings,
                        sizeof(g.settings.gamepad_bindings));
            std::memcpy(g.settings.pad_actions, g.edit.pad_actions,
                        sizeof(g.settings.pad_actions));
            g.settings.input_source = g.edit.input_source;
            if (civ_linux_settings_save(&g.settings, g.paths.settings_path))
                set_status("Control settings changed and saved.");
            else
                set_status("Control settings changed, but the settings file could not be written.");
            open = false;
        }
    }
    ImGui::SameLine();
    if (dialog_button("Cancel")) open = false;
    end_centered_window(open);
}

void draw_audio_dialog() {
    bool open = true;
    begin_centered_window("Audio Settings", 460.0f, &open);
    bool enabled = g.edit.audio_enabled != 0;
    if (g.dialog_appearing) ImGui::SetKeyboardFocusHere();
    if (ImGui::Checkbox("Enable audio output", &enabled)) g.edit.audio_enabled = enabled;
    const char *current = g.edit.audio_device[0] ? g.edit.audio_device : "System default device";
    if (ImGui::BeginCombo("Output device", current)) {
        if (ImGui::Selectable("System default device", g.edit.audio_device[0] == '\0'))
            g.edit.audio_device[0] = '\0';
        for (const std::string &name : g.audio_devices) {
            bool selected = name == g.edit.audio_device;
            if (ImGui::Selectable(name.c_str(), selected))
                std::snprintf(g.edit.audio_device, sizeof(g.edit.audio_device), "%s",
                              name.c_str());
        }
        ImGui::EndCombo();
    }
    ImGui::SliderInt("Volume", &g.edit.audio_volume_percent, 0, 100, "%d%%");
    ImGui::SliderInt("Extra latency", &g.edit.audio_extra_latency_ms, 0,
                     CIV_LINUX_AUDIO_MAX_EXTRA_LATENCY_MS, "%d ms");
    ImGui::TextDisabled("The core outputs native 32,040 Hz stereo PCM; SDL resamples it\n"
                        "for the device and small drift corrections keep latency stable.");
    if (civ_sdl_audio_is_open(&g.audio)) {
        CivSdlAudioStats stats;
        civ_sdl_audio_stats(&g.audio, &stats);
        ImGui::Text("Queue target %.1f ms, playback ratio %.4f, underruns %llu",
                    stats.target_frames * 1000.0 / CIVILIZATION_RECOMP_AUDIO_SAMPLE_RATE,
                    stats.playback_ratio,
                    static_cast<unsigned long long>(stats.underruns));
    }
    ImGui::Spacing();
    if (dialog_button("Apply")) {
        g.settings.audio_enabled = g.edit.audio_enabled;
        g.settings.audio_volume_percent = g.edit.audio_volume_percent;
        g.settings.audio_extra_latency_ms = g.edit.audio_extra_latency_ms;
        std::memcpy(g.settings.audio_device, g.edit.audio_device,
                    sizeof(g.settings.audio_device));
        save_settings();
        if (g.game) {
            if (open_audio()) set_status("Audio settings applied and saved.");
        } else {
            set_status("Audio settings saved.");
        }
        open = false;
    }
    ImGui::SameLine();
    if (ImGui::Button("Defaults")) {
        CivLinuxSettings defaults;
        civ_linux_settings_defaults(&defaults);
        g.edit.audio_enabled = defaults.audio_enabled;
        g.edit.audio_volume_percent = defaults.audio_volume_percent;
        g.edit.audio_extra_latency_ms = defaults.audio_extra_latency_ms;
        g.edit.audio_device[0] = '\0';
    }
    ImGui::SameLine();
    if (dialog_button("Cancel")) open = false;
    end_centered_window(open);
}

void draw_snapshot_dialog() {
    bool save_mode = g.dialog == Dialog::SnapshotSave;
    bool open = true;
    begin_centered_window(save_mode ? "Save Snapshot" : "Load Snapshot", 460.0f, &open);
    ImGui::TextUnformatted(save_mode
        ? "Choose a slot (or press 1-5) to save the complete machine state."
        : "Choose a slot (or press 1-5) to restore a saved machine state.");
    ImGui::Spacing();
    int chosen = 0;
    for (int slot = 1; slot <= CIV_LINUX_SNAPSHOT_SLOTS; ++slot) {
        ImGui::PushID(slot);
        std::string label = format("Slot %d%s", slot,
                                   slot == g.settings.snapshot_slot ? " (current)" : "");
        if (g.dialog_appearing && slot == g.settings.snapshot_slot)
            ImGui::SetKeyboardFocusHere();
        if (ImGui::Button(label.c_str(), ImVec2(140.0f * g.ui_scale, 0.0f)))
            chosen = slot;
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(snapshot_slot_description(slot, !save_mode).c_str());
        ImGui::PopID();
    }
    ImGui::Spacing();
    if (!g.status.empty()) ImGui::TextDisabled("%s", g.status.c_str());
    if (dialog_button("Close")) open = false;
    // Act after the window's widgets are complete; a successful action
    // closes the dialog, which end_centered_window() tolerates.
    if (chosen) snapshot_action(chosen);
    end_centered_window(open);
}

void draw_rom_path_dialog() {
    bool open = true;
    begin_centered_window("Open ROM", 560.0f, &open);
    ImGui::TextUnformatted("Path to the unheadered Civilization (USA) .sfc ROM:");
    if (g.dialog_appearing) ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(540.0f * g.ui_scale);
    bool submit = ImGui::InputText("##rompath", g.rom_path_input,
                                   sizeof(g.rom_path_input),
                                   ImGuiInputTextFlags_EnterReturnsTrue);
    std::string accepted;
    if (dialog_button("Open") || submit) {
        std::string path = g.rom_path_input;
        if (civ_linux_regular_file_exists(path.c_str())) accepted = path;
        else set_status("That file does not exist: " + path);
    }
    ImGui::SameLine();
    if (dialog_button("Cancel")) open = false;
    if (!g.status.empty()) ImGui::TextDisabled("%s", g.status.c_str());
    end_centered_window(open && accepted.empty());
    if (!accepted.empty()) select_rom_path(accepted);
}

// ---------------------------------------------------------------- save games

std::string local_time_text(time_t when) {
    char text[64] = "date unavailable";
    struct tm local {};
    if (localtime_r(&when, &local)) std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &local);
    return text;
}

void refresh_save_games() {
    std::vector<CivSaveGameEntry> list(CIV_SAVE_GAMES_MAX_LIST);
    const int count = civ_save_games_list(g.paths.saves_directory, list.data(),
                                          static_cast<int>(list.size()));
    list.resize(static_cast<size_t>(std::max(count, 0)));
    g.save_games.swap(list);
}

void show_save_games_window() {
    if (g.dialog != Dialog::None) return;
    // The file on disk should hold the game's latest save before copying it.
    (void)flush_battery_sram(false);
    refresh_save_games();
    const time_t now = std::time(nullptr);
    struct tm local {};
    if (!localtime_r(&now, &local) ||
        !std::strftime(g.save_name_input, sizeof(g.save_name_input), "Save %Y-%m-%d %H.%M",
                       &local))
        std::snprintf(g.save_name_input, sizeof(g.save_name_input), "My save");
    g.save_delete_pending.clear();
    open_dialog(Dialog::SaveGames, "Paused while Save Games is open.");
}

// Makes the save at `path` the cartridge save (the current one is backed up
// first) and, with a ROM running, restarts it at the title screen.
// A named save (named_save = its name) becomes the active one, which later
// in-game saves keep up to date; a backup leaves no save active.
bool load_save_game(const std::string &path, const std::string &label,
                    const std::string &named_save) {
    std::vector<uint8_t> image(kSramBytes);
    if (!civ_save_games_read(path.c_str(), image.data())) {
        set_status("That save could not be read: " + path);
        return false;
    }
    if (g.game && !flush_battery_sram(true)) return false;
    if (civ_save_games_backup_live(g.paths.saves_directory, g.paths.sram_path, image.data(),
                                   0, std::time(nullptr)) < 0) {
        set_status("The current save could not be backed up, so nothing was changed.");
        return false;
    }
    if (!civ_linux_ensure_directory(g.paths.saves_directory) ||
        !civ_linux_write_file_atomic(g.paths.sram_path, image.data(), image.size())) {
        set_status(format("The save could not be written to %s.", g.paths.sram_path));
        return false;
    }
    set_active_named_save(named_save.c_str());
    if (g.game) {
        if (!restart_game(image.data())) return false;
        set_status(format("Loaded \"%s\". Choose CONTINUE on the title screen.", label.c_str()));
    } else {
        set_status(format("\"%s\" is now the cartridge save. Run the ROM and choose CONTINUE.",
                          label.c_str()));
    }
    return true;
}

// Keeping the current save under a name also makes it the active one.
void keep_named_save(const char *source, const char *what, bool make_active) {
    char error[160] = {};
    if (civ_save_games_keep_named(g.paths.saves_directory, source, g.save_name_input, error,
                                  sizeof(error))) {
        char name[CIV_SAVE_GAMES_NAME_CAPACITY] = {};
        (void)civ_save_games_clean_name(g.save_name_input, name, sizeof(name));
        if (make_active) {
            set_active_named_save(name);
            set_status(format("Kept %s as \"%s\". In-game saves now keep it up to date.",
                              what, name));
        } else {
            set_status(format("Kept %s as \"%s\".", what, name));
        }
        refresh_save_games();
    } else {
        set_status(error);
    }
}

void draw_save_games_dialog() {
    bool open = true;
    begin_centered_window("Save Games", 600.0f, &open);
    const float ui = g.ui_scale;
    const char *active = g.settings.active_save_name;
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 580.0f * ui);
    ImGui::TextUnformatted(
        "The cartridge holds one save game. Named saves work like save slots: load one, "
        "and in-game saves keep it up to date (its earlier versions go to the backups). "
        "Loading restarts the game: choose CONTINUE on the title screen.");
    ImGui::PopTextWrapPos();

    std::string load_path, load_label, load_named, keep_source, delete_path, delete_name;
    bool keep_current = false;

    ImGui::SeparatorText("Current save");
    if (active[0]) {
        ImGui::Text("Playing: %s", active);
    } else {
        ImGui::TextDisabled("Not linked to a named save: in-game saves only update the "
                            "current save.");
    }
    struct stat info {};
    const bool has_current = stat(g.paths.sram_path, &info) == 0 && S_ISREG(info.st_mode);
    if (has_current) ImGui::Text("Last written %s", local_time_text(info.st_mtime).c_str());
    else ImGui::TextDisabled("No save yet.");
    ImGui::SetNextItemWidth(300.0f * ui);
    ImGui::InputText("Name", g.save_name_input, sizeof(g.save_name_input));
    ImGui::BeginDisabled(!has_current);
    if (ImGui::Button("Keep current save under this name")) keep_current = true;
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Starts a new named save from the current one and makes it the\n"
                          "one in-game saves keep up to date.");
    if (g.dialog_appearing) ImGui::SetItemDefaultFocus();

    ImGui::Spacing();
    ImGui::BeginChild("##savegames", ImVec2(0.0f, 300.0f * ui),
                      ImGuiChildFlags_Borders | ImGuiChildFlags_NavFlattened);
    ImGui::SeparatorText("Named saves");
    bool any_named = false, any_backup = false;
    for (size_t i = 0; i < g.save_games.size(); ++i) {
        const CivSaveGameEntry &entry = g.save_games[i];
        if (!entry.named) continue;
        any_named = true;
        const bool playing = std::strcmp(entry.name, active) == 0;
        ImGui::PushID(static_cast<int>(i));
        if (g.save_delete_pending == entry.path) {
            if (ImGui::Button("Delete for good")) {
                delete_path = entry.path;
                delete_name = entry.name;
            }
            ImGui::SameLine();
            if (ImGui::Button("Keep it")) g.save_delete_pending.clear();
        } else {
            if (ImGui::Button("Load")) {
                load_path = entry.path;
                load_label = entry.name;
                load_named = entry.name;
            }
            ImGui::SameLine();
            if (ImGui::Button("Delete")) g.save_delete_pending = entry.path;
        }
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(entry.name);
        ImGui::SameLine();
        ImGui::TextDisabled("%s", local_time_text(entry.modified).c_str());
        if (playing) {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(0.45f, 0.85f, 0.45f, 1.0f), "playing");
        }
        ImGui::PopID();
    }
    if (!any_named)
        ImGui::TextDisabled("None yet. Keep the current save or a backup under a name.");

    ImGui::SeparatorText(format("Automatic backups (newest %d kept)",
                                CIV_SAVE_GAMES_AUTO_KEEP).c_str());
    for (size_t i = 0; i < g.save_games.size(); ++i) {
        const CivSaveGameEntry &entry = g.save_games[i];
        if (entry.named) continue;
        any_backup = true;
        ImGui::PushID(static_cast<int>(i));
        const std::string when = local_time_text(entry.modified);
        if (ImGui::Button("Load")) {
            load_path = entry.path;
            load_label = "backup from " + when;
        }
        ImGui::SameLine();
        if (ImGui::Button("Keep under name")) keep_source = entry.path;
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Saved %s", when.c_str());
        ImGui::PopID();
    }
    if (!any_backup)
        ImGui::TextDisabled("None yet. One is made each time a save is about to change.");
    ImGui::EndChild();

    if (!g.status.empty()) ImGui::TextDisabled("%s", g.status.c_str());
    if (dialog_button("Close")) open = false;
    end_centered_window(open);

    // Act after the window's widgets are complete.
    if (keep_current) {
        (void)flush_battery_sram(false);
        keep_named_save(g.paths.sram_path, "the current save", true);
    }
    if (!keep_source.empty()) keep_named_save(keep_source.c_str(), "the backup", false);
    if (!delete_path.empty()) {
        const bool deleted =
            civ_save_games_delete_named(g.paths.saves_directory, delete_path.c_str());
        set_status(deleted ? "Named save deleted." : "The named save could not be deleted.");
        if (deleted && delete_name == g.settings.active_save_name) set_active_named_save("");
        g.save_delete_pending.clear();
        refresh_save_games();
    }
    if (!load_path.empty() && load_save_game(load_path, load_label, load_named)) {
        // Closing the dialog starts the restarted game.
        g.dialog_resume_after = g.game != nullptr;
        if (g.dialog == Dialog::SaveGames) close_dialog();
    }
}

// Controller "back" (east face button, Xbox B / PlayStation Circle).
bool gamepad_back_pressed() {
    return !any_capture_active() &&
           ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) &&
           !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId |
                                       ImGuiPopupFlags_AnyPopupLevel);
}

void draw_dialogs() {
    if (g.dialog == Dialog::None) return;
    if (gamepad_back_pressed()) {
        close_dialog();
        return;
    }
    const ImGuiViewport *viewport = ImGui::GetMainViewport();
    ImGui::GetBackgroundDrawList()->AddRectFilled(
        viewport->Pos,
        ImVec2(viewport->Pos.x + viewport->Size.x, viewport->Pos.y + viewport->Size.y),
        IM_COL32(0, 0, 0, 150));
    switch (g.dialog) {
        case Dialog::Welcome: draw_text_dialog("Welcome", welcome_text()); break;
        case Dialog::About:
            draw_text_dialog("About Civilization",
                             format("F1 - Open the Welcome window\n\n"
                                    "Civilization (SNES) Static Recompilation\n"
                                    "Version %s (Linux, SDL %d.%d.%d, Dear ImGui %s)\n\n"
                                    "Title: Civilization\nRegion: USA NTSC\nFile type: .sfc",
                                    CIVILIZATION_RECOMP_VERSION,
                                    SDL_VERSIONNUM_MAJOR(SDL_GetVersion()),
                                    SDL_VERSIONNUM_MINOR(SDL_GetVersion()),
                                    SDL_VERSIONNUM_MICRO(SDL_GetVersion()),
                                    IMGUI_VERSION));
            break;
        case Dialog::Settings: draw_settings_dialog(); break;
        case Dialog::Controls: draw_controls_dialog(); break;
        case Dialog::Audio: draw_audio_dialog(); break;
        case Dialog::SnapshotSave:
        case Dialog::SnapshotLoad: draw_snapshot_dialog(); break;
        case Dialog::Failure: draw_failure_dialog(); break;
        case Dialog::Message: draw_text_dialog(g.message_title.c_str(), g.message_text); break;
        case Dialog::RomPath: draw_rom_path_dialog(); break;
        case Dialog::SaveGames: draw_save_games_dialog(); break;
        case Dialog::None: break;
    }
}

void open_rom_path_dialog() {
    std::snprintf(g.rom_path_input, sizeof(g.rom_path_input), "%s",
                  g.rom_path.empty() ? g.paths.rom_directory : g.rom_path.c_str());
    open_dialog(Dialog::RomPath, nullptr);
}

float draw_main_menu() {
    float height = 0.0f;
    bool loading = g.loading.load();
    bool idle = g.dialog == Dialog::None && !loading;
    if (!ImGui::BeginMainMenuBar()) return 0.0f;
    height = ImGui::GetWindowSize().y;
    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("Open ROM...", "Ctrl+O", false, idle)) browse_for_rom();
        if (ImGui::MenuItem("Open ROM by path...", nullptr, false, idle))
            open_rom_path_dialog();
        if (ImGui::MenuItem("Run", "F7", false, idle && !g.game && !g.rom_path.empty()))
            start_rom_load(true);
        if (ImGui::MenuItem(g.paused ? "Play" : "Pause", "Escape", false, idle && g.game))
            toggle_pause_play();
        if (ImGui::MenuItem("Reset ROM", nullptr, false, idle && g.game)) reset_game();
        ImGui::Separator();
        if (ImGui::MenuItem("Save Current Snapshot", "1", false, idle && g.game))
            save_current_snapshot();
        if (ImGui::MenuItem("Load Current Snapshot", "2", false, idle && g.game))
            load_current_snapshot();
        if (ImGui::MenuItem("Save Snapshot...", "F2", false, idle && g.game))
            show_snapshot_window(true);
        if (ImGui::MenuItem("Load Snapshot...", "F3", false, idle && g.game))
            show_snapshot_window(false);
        if (ImGui::MenuItem("Save Games...", nullptr, false, idle)) show_save_games_window();
        if (ImGui::MenuItem("Capture Game Frame", "F8", false, idle && g.game))
            capture_core_screenshot();
        ImGui::Separator();
        if (ImGui::MenuItem("Quit", "Ctrl+Q")) g.quit = true;
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Settings")) {
        if (ImGui::MenuItem("Settings...", "F4", false, idle))
            open_dialog(Dialog::Settings, nullptr);
        if (ImGui::MenuItem("Controller Bindings...", "F5", false, idle))
            open_dialog(Dialog::Controls, nullptr);
        if (ImGui::MenuItem("Audio Settings...", "F6", false, idle))
            open_dialog(Dialog::Audio, nullptr);
        ImGui::Separator();
        if (ImGui::MenuItem("Full Screen", "F11",
                            g.settings.fullscreen_on_play != 0, !loading))
            toggle_fullscreen_setting();
        if (ImGui::MenuItem("Use Widescreen Map View", nullptr,
                            g.settings.widescreen != 0, !loading))
            set_widescreen(!g.settings.widescreen);
        if (ImGui::MenuItem("Auto-Run at Startup", nullptr,
                            g.settings.auto_run_on_load != 0, !loading)) {
            g.settings.auto_run_on_load = !g.settings.auto_run_on_load;
            save_settings();
            set_status(g.settings.auto_run_on_load
                           ? "Auto-Run enabled for the next launch."
                           : "Auto-Run disabled. Found ROMs will wait for Run.");
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Help")) {
        if (ImGui::MenuItem("Welcome", "F1", false, idle)) open_dialog(Dialog::Welcome, nullptr);
        if (ImGui::MenuItem("About", nullptr, false, idle)) open_dialog(Dialog::About, nullptr);
        ImGui::EndMenu();
    }
    ImGui::EndMainMenuBar();
    return height;
}

float draw_status_bar() {
    const ImGuiViewport *viewport = ImGui::GetMainViewport();
    float height = ImGui::GetFrameHeightWithSpacing();
    ImGui::SetNextWindowPos(ImVec2(viewport->Pos.x, viewport->Pos.y + viewport->Size.y - height));
    ImGui::SetNextWindowSize(ImVec2(viewport->Size.x, height));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::Begin("##status", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoFocusOnAppearing |
                     ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::TextUnformatted(g.status.c_str());
    ImGui::End();
    ImGui::PopStyleVar();
    return height;
}

// Settings toggles and Help, shared by the pause panel and the controller
// start screen so every menu-bar command is reachable without it.
void draw_panel_common_buttons(const ImVec2 &size) {
    ImGui::SeparatorText("Settings");
    if (ImGui::Button("Settings...", size)) open_dialog(Dialog::Settings, nullptr);
    if (ImGui::Button("Controller bindings...", size)) open_dialog(Dialog::Controls, nullptr);
    if (ImGui::Button("Audio settings...", size)) open_dialog(Dialog::Audio, nullptr);
    if (ImGui::Button(g.settings.fullscreen_on_play ? "Full screen: On"
                                                    : "Full screen: Off",
                      size))
        toggle_fullscreen_setting();
    if (ImGui::Button(g.settings.widescreen ? "Widescreen map: On" : "Widescreen map: Off",
                      size))
        set_widescreen(!g.settings.widescreen);
    if (ImGui::Button(g.settings.auto_run_on_load ? "Auto-run at startup: On"
                                                  : "Auto-run at startup: Off",
                      size)) {
        g.settings.auto_run_on_load = !g.settings.auto_run_on_load;
        save_settings();
        set_status(g.settings.auto_run_on_load
                       ? "Auto-Run enabled for the next launch."
                       : "Auto-Run disabled. Found ROMs will wait for Run.");
    }
    ImGui::SeparatorText("Help");
    if (ImGui::Button("Welcome and shortcuts", size)) open_dialog(Dialog::Welcome, nullptr);
    if (ImGui::Button("About", size)) open_dialog(Dialog::About, nullptr);
    if (ImGui::Button("Quit", size)) g.quit = true;
}

// Paused with a game loaded and the controller in use: every launcher
// command as large buttons, focused on appearance (D-pad + A, B resumes).
void draw_pause_panel() {
    const bool visible = g.ui_gamepad && g.game && g.paused &&
                         g.dialog == Dialog::None && !g.loading.load();
    const bool appearing = visible && !g.pause_panel_visible;
    g.pause_panel_visible = visible;
    if (!visible) return;
    if (gamepad_back_pressed()) {
        play_game();
        return;
    }
    const ImGuiViewport *viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (appearing) ImGui::SetNextWindowFocus();
    ImGui::Begin("Paused", nullptr,
                 ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove);
    const ImVec2 size(240.0f * g.ui_scale, 0.0f);
    if (appearing) ImGui::SetKeyboardFocusHere();
    if (ImGui::Button("Resume", size)) play_game();
    ImGui::SeparatorText("Game");
    const std::string save_current =
        format("Save to current slot (%d)", g.settings.snapshot_slot);
    const std::string load_current =
        format("Load from current slot (%d)", g.settings.snapshot_slot);
    if (ImGui::Button(save_current.c_str(), size)) save_current_snapshot();
    if (ImGui::Button(load_current.c_str(), size)) load_current_snapshot();
    if (ImGui::Button("Save snapshot...", size)) show_snapshot_window(true);
    if (ImGui::Button("Load snapshot...", size)) show_snapshot_window(false);
    if (ImGui::Button("Save games...", size)) show_save_games_window();
    if (ImGui::Button("Capture game frame", size)) capture_core_screenshot();
    if (ImGui::Button("Reset ROM", size)) reset_game();
    if (ImGui::Button("Open another ROM...", size)) browse_for_rom();
    if (ImGui::Button("Open ROM by path...", size)) open_rom_path_dialog();
    draw_panel_common_buttons(size);
    ImGui::TextDisabled("D-pad move, A select, B resume");
    ImGui::End();
}

void draw_start_panel() {
    static bool was_visible = false;
    const bool visible = !g.game && g.dialog == Dialog::None;
    const bool appearing = visible && !was_visible;
    was_visible = visible;
    if (!visible) return;
    const ImGuiViewport *viewport = ImGui::GetMainViewport();
    const float width = std::min(560.0f * g.ui_scale, viewport->WorkSize.x - 32.0f);
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(width, 0.0f));
    if (appearing) ImGui::SetNextWindowFocus();
    ImGui::Begin("##start", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove);
    ImGui::TextUnformatted("Civilization (SNES) Static Recompilation");
    ImGui::Separator();
    ImGui::PushTextWrapPos(0.0f);
    if (g.loading.load()) {
        ImGui::TextUnformatted("Loading and verifying the exact Civilization ROM...");
    } else {
        if (g.rom_path.empty()) {
            ImGui::TextUnformatted("Open the exact unheadered Civilization (USA) NTSC ROM.");
            ImGui::TextDisabled("Or place it in %s", g.paths.rom_directory);
        } else {
            ImGui::Text("ROM: %s", g.rom_path.c_str());
        }
        ImGui::Spacing();
        if (!g.rom_path.empty()) {
            if (dialog_button("Run (F7)")) start_rom_load(true);
            ImGui::SameLine();
        }
        if (dialog_button("Open ROM...")) browse_for_rom();
        if (g.ui_gamepad) {
            if (ImGui::Button("Open ROM by path...", ImVec2(-FLT_MIN, 0.0f)))
                open_rom_path_dialog();
            draw_panel_common_buttons(ImVec2(-FLT_MIN, 0.0f));
        }
    }
    ImGui::PopTextWrapPos();
    ImGui::End();
}

void draw_game(float top, float bottom) {
    // While the intro is skipped the window stays black (the texture may
    // still hold the frame from before a reset).
    if (!g.game || g.intro_skip_active) return;
    uint32_t frame_width = civilization_recomp_frame_width(g.game);
    const uint32_t *pixels = civilization_recomp_frame_bgra(g.game);
    if (!pixels || frame_width == 0u ||
        frame_width > CIVILIZATION_RECOMP_WIDESCREEN_WIDTH) return;
    if (g.frame_dirty) {
        SDL_Rect rect{0, 0, static_cast<int>(frame_width),
                      static_cast<int>(CIVILIZATION_RECOMP_FRAME_HEIGHT)};
        SDL_UpdateTexture(g.texture, &rect, pixels, static_cast<int>(frame_width * 4u));
        g.frame_dirty = false;
    }
    int window_w = 0;
    int window_h = 0;
    int pixel_w = 0;
    int pixel_h = 0;
    SDL_GetWindowSize(g.window, &window_w, &window_h);
    SDL_GetWindowSizeInPixels(g.window, &pixel_w, &pixel_h);
    if (window_w <= 0 || window_h <= 0 || pixel_w <= 0 || pixel_h <= 0) return;
    const float fw = static_cast<float>(frame_width);
    const float fh = static_cast<float>(CIVILIZATION_RECOMP_FRAME_HEIGHT);
    const bool widescreen = frame_width == CIVILIZATION_RECOMP_WIDESCREEN_WIDTH;
    SDL_FRect source{0.0f, 0.0f, fw, fh};
    SDL_FRect target{};

    // Whole-number scale (square pixels, 8:7 for the 256-wide picture),
    // worked out in real pixels so it stays exact with display scaling. It
    // uses the whole window, so the menu and status bars shown while paused
    // overlap the picture instead of shrinking it. In full screen the
    // 398-wide map (exactly 16:9) fills the screen instead.
    int scale = 0;
    if (!(g.fullscreen_active && widescreen))
        scale = civ_linux_integer_scale_fit(g.settings.integer_scale, pixel_w, pixel_h,
                                            static_cast<int>(frame_width),
                                            static_cast<int>(CIVILIZATION_RECOMP_FRAME_HEIGHT));
    if (scale >= 1) {
        const float to_logical_x = static_cast<float>(window_w) / static_cast<float>(pixel_w);
        const float to_logical_y = static_cast<float>(window_h) / static_cast<float>(pixel_h);
        const int draw_w = static_cast<int>(frame_width) * scale;
        const int draw_h = static_cast<int>(CIVILIZATION_RECOMP_FRAME_HEIGHT) * scale;
        target = SDL_FRect{static_cast<float>((pixel_w - draw_w) / 2) * to_logical_x,
                           static_cast<float>((pixel_h - draw_h) / 2) * to_logical_y,
                           static_cast<float>(draw_w) * to_logical_x,
                           static_cast<float>(draw_h) * to_logical_y};
    } else {
        // Fit between the bars: 256-wide frames at 4:3, the 398-wide map
        // with square pixels.
        const float avail_w = static_cast<float>(window_w);
        const float avail_h = static_cast<float>(window_h) - top - bottom;
        if (avail_h <= 0.0f) return;
        const float aspect = widescreen ? fw / fh : 4.0f / 3.0f;
        float draw_w = avail_w;
        float draw_h = draw_w / aspect;
        if (draw_h > avail_h) {
            draw_h = avail_h;
            draw_w = draw_h * aspect;
        }
        target = SDL_FRect{(avail_w - draw_w) * 0.5f, top + (avail_h - draw_h) * 0.5f,
                           draw_w, draw_h};
    }
#if SDL_VERSION_ATLEAST(3, 4, 0)
    SDL_SetTextureScaleMode(g.texture, scale >= 1 ? SDL_SCALEMODE_NEAREST
                                                  : SDL_SCALEMODE_PIXELART);
#else
    SDL_SetTextureScaleMode(g.texture, SDL_SCALEMODE_NEAREST);
#endif
    SDL_RenderTexture(g.renderer, g.texture, &source, &target);
}

void update_fps(uint64_t now) {
    if (!g.game || g.paused) return;
    uint32_t emu_frame = civilization_recomp_current_frame(g.game);
    if (emu_frame != g.presented_last_emu_frame) {
        g.presented_last_emu_frame = emu_frame;
        ++g.presented_frames;
    }
    if (!g.fps_window_start_ns) {
        g.fps_window_start_ns = now;
        g.fps_window_frames = g.presented_frames;
    } else if (now - g.fps_window_start_ns >= 1000000000ull) {
        g.presented_fps = static_cast<double>(g.presented_frames - g.fps_window_frames) *
                          1e9 / static_cast<double>(now - g.fps_window_start_ns);
        g.fps_window_start_ns = now;
        g.fps_window_frames = g.presented_frames;
        update_window_title();
    }
}

void render() {
    ImGui_ImplSDLRenderer3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    float top = 0.0f;
    float bottom = 0.0f;
    const bool ui = g.paused || !g.game;
    if (ui) {
        // Menu bar for keyboard/mouse; the controller uses the panels.
        if (!g.ui_gamepad) top = draw_main_menu();
        bottom = draw_status_bar();
        draw_start_panel();
        draw_pause_panel();
        draw_dialogs();
    }
    ImGui::Render();
    ImGuiIO &io = ImGui::GetIO();
    SDL_SetRenderScale(g.renderer, io.DisplayFramebufferScale.x,
                       io.DisplayFramebufferScale.y);
    SDL_SetRenderDrawColor(g.renderer, 0, 0, 0, 255);
    SDL_RenderClear(g.renderer);
    draw_game(top, bottom);
    // During play nothing from the launcher UI is drawn over the game.
    if (ui) ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), g.renderer);
    if (g.capture_presented_request) capture_presented_screen();
    if (g.ui_capture_path && ++g.rendered_frames == 30u) {
        SDL_Surface *surface = SDL_RenderReadPixels(g.renderer, nullptr);
        bool saved = surface && SDL_SaveBMP(surface, g.ui_capture_path);
        SDL_DestroySurface(surface);
        std::fprintf(saved ? stdout : stderr, "%s UI capture %s\n",
                     saved ? "Saved" : "Failed to save", g.ui_capture_path);
        g.quit = true;
    }
    SDL_RenderPresent(g.renderer);
    uint64_t now = SDL_GetTicksNS();
    g.last_render_ns = now;
    update_fps(now);
}

// ---------------------------------------------------------------- main loop

void run_frame_loop_iteration() {
    SDL_Event event;
    const bool running = g.game && !g.paused;
    if (!running) {
        // Launcher UI: wake for input or about 60 times per second.
        if (SDL_WaitEventTimeout(&event, 16)) {
            handle_event(event);
            while (SDL_PollEvent(&event)) handle_event(event);
        }
    } else {
        while (SDL_PollEvent(&event)) handle_event(event);
    }
    service_loader();
    service_file_dialog();
    service_gamepad();
    if (!g.game || g.paused) {
        render();
        return;
    }
    if (service_intro_skip()) return;

    // Fast-forward mutes audio, so it cannot be the throttle: always pace it
    // with the (speed-scaled) frame clock.
    if (g.settings.ntsc_frame_lock || g.fast_forward_held) {
        uint64_t now = SDL_GetTicksNS();
        if (now < g.next_deadline_ns) {
            SDL_DelayPrecise(g.next_deadline_ns - now);
            return;
        }
        if (!advance_one_frame()) {
            render();
            return;
        }
        // One absolute deadline per emulated frame; if materially late,
        // rebase instead of running a catch-up burst (matches the Windows
        // launcher and Mesen/Snes9x pacing).
        advance_frame_deadline();
        uint64_t after = SDL_GetTicksNS();
        uint64_t tolerance = g.frame_ns_base / 8u;
        if (after > g.next_deadline_ns + tolerance) {
            g.remainder_accumulator = 0u;
            g.next_deadline_ns = after;
        }
        // Present every frame up to ~250 per second (all frames at 100-300%);
        // beyond that, presenting would only slow emulation down.
        if (after - g.last_render_ns >= 4000000ull) render();
        return;
    }

    // Frame limiter off: run as fast as the audio queue allows (audio stays
    // the safety throttle so queued PCM is not overrun), and present at most
    // about 60 times per second.
    bool audio_ready = true;
    if (civ_sdl_audio_is_open(&g.audio)) {
        CivSdlAudioStats stats;
        civ_sdl_audio_stats(&g.audio, &stats);
        audio_ready = stats.queued_frames <=
                      stats.target_frames + CIVILIZATION_RECOMP_AUDIO_SAMPLE_RATE / 30u;
    }
    if (audio_ready) {
        if (!advance_one_frame()) {
            render();
            return;
        }
    } else {
        SDL_DelayNS(500000);
    }
    if (SDL_GetTicksNS() - g.last_render_ns >= 16000000ull) render();
}

void print_usage(const char *program) {
    std::printf(
        "Civilization (SNES) Static Recomp %s - Linux launcher\n\n"
        "Usage: %s [OPTIONS] [ROM.sfc]\n\n"
        "  ROM.sfc        Exact unheadered Civilization (USA) ROM; starts it immediately.\n"
        "  -h, --help     Show this help.\n"
        "  -v, --version  Show the version.\n\n"
        "Settings are stored in $XDG_CONFIG_HOME/" CIV_LINUX_APP_DIRECTORY "/settings.ini and\n"
        "saves, snapshots, screenshots and logs in $XDG_DATA_HOME/" CIV_LINUX_APP_DIRECTORY "/.\n"
        "Set CIVILIZATION_SNES_RECOMP_HOME to keep everything in one directory instead.\n",
        CIVILIZATION_RECOMP_VERSION, program);
}

void fatal(const char *message) {
    std::fprintf(stderr, "%s\n", message);
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, kAppTitle, message, g.window);
}

bool running_on_gnome_wayland() {
    const char *desktop = std::getenv("XDG_CURRENT_DESKTOP");
    const char *wayland = std::getenv("WAYLAND_DISPLAY");
    const char *x11 = std::getenv("DISPLAY");
    if (!desktop || !wayland || !wayland[0] || !x11 || !x11[0]) return false;
    std::string lower(desktop);
    for (char &c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return lower.find("gnome") != std::string::npos;
}

// Display backend.  An explicit SDL_VIDEO_DRIVER always wins.  Auto uses X11
// (XWayland) on GNOME's Wayland session, where the native Wayland path's
// client-side decorations leave unrepainted outlines behind after full-screen
// changes; elsewhere SDL chooses.  Each choice keeps the other as a fallback.
void apply_display_backend_hint() {
    const char *forced = std::getenv("SDL_VIDEO_DRIVER");
    if (forced && forced[0]) return;
    switch (g.settings.display_backend) {
        case CIV_LINUX_BACKEND_WAYLAND:
            SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "wayland,x11");
            break;
        case CIV_LINUX_BACKEND_X11:
            SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "x11,wayland");
            break;
        default:
            if (running_on_gnome_wayland())
                SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "x11,wayland");
            break;
    }
}

void setup_imgui() {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard |
                      ImGuiConfigFlags_NavEnableGamepad;
    ImGui::StyleColorsDark();
    ImGuiStyle &style = ImGui::GetStyle();
    style.WindowRounding = 6.0f;
    style.FrameRounding = 4.0f;
    style.ScaleAllSizes(g.ui_scale);
    style.FontScaleDpi = g.ui_scale;
    const char *font = std::getenv("CIVILIZATION_SNES_RECOMP_FONT");
    if (!font || !font[0]) font = CIVILIZATION_UI_FONT;
    if (font[0] && civ_linux_regular_file_exists(font) &&
        io.Fonts->AddFontFromFileTTF(font, 16.0f)) {
        // Loaded a scalable UI font.
    } else {
        io.Fonts->AddFontDefault();
    }
    ImGui_ImplSDL3_InitForSDLRenderer(g.window, g.renderer);
    ImGui_ImplSDLRenderer3_Init(g.renderer);
}

}  // namespace

int main(int argc, char **argv) {
    std::string command_line_rom;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            print_usage(argv[0]);
            return 0;
        }
        if (arg == "-v" || arg == "--version") {
            std::printf("%s\n", CIVILIZATION_RECOMP_VERSION);
            return 0;
        }
        if (!arg.empty() && arg[0] == '-') {
            std::fprintf(stderr, "Unknown option: %s\n\n", arg.c_str());
            print_usage(argv[0]);
            return 2;
        }
        command_line_rom = arg;
    }

    g.ui_capture_path = std::getenv("CIVILIZATION_SNES_RECOMP_UI_CAPTURE");
    if (g.ui_capture_path && !g.ui_capture_path[0]) g.ui_capture_path = nullptr;

    SDL_SetAppMetadata(kAppTitle, CIVILIZATION_RECOMP_VERSION,
                       "io.github.civilization_snes_recomp");
    SDL_SetHint(SDL_HINT_APP_ID, CIV_LINUX_APP_DIRECTORY);
    // Settings are read before SDL starts: the display backend must be
    // chosen before the video subsystem initialises.
    char error[512] = {};
    if (!civ_linux_paths_init(&g.paths, error, sizeof(error))) {
        fatal(error);
        return 1;
    }
    // One backup of the save as it was at launch (skipped if unchanged).
    (void)civ_save_games_backup_live(g.paths.saves_directory, g.paths.sram_path,
                                     nullptr, 0, std::time(nullptr));
    bool settings_existed = civ_linux_settings_load(&g.settings, g.paths.settings_path) != 0;
    if (!settings_existed) save_settings();
    apply_display_backend_hint();

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) {
        std::fprintf(stderr, "SDL initialisation failed: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Log("Video driver: %s", SDL_GetCurrentVideoDriver());
    set_pacing_speed(effective_speed_percent());

    // Window sized for a 4:3 game area plus menu and status bars.
    float content_scale = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
    if (content_scale <= 0.0f) content_scale = 1.0f;
    int width = static_cast<int>(1024.0f * content_scale);
    int height = static_cast<int>(820.0f * content_scale);
    SDL_Rect usable{};
    if (SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &usable)) {
        if (usable.w > 0 && width > usable.w * 9 / 10) width = usable.w * 9 / 10;
        if (usable.h > 0 && height > usable.h * 9 / 10) height = usable.h * 9 / 10;
    }
    g.window = SDL_CreateWindow(kAppTitle, width, height,
                                SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY |
                                    SDL_WINDOW_HIDDEN);
    if (!g.window) {
        fatal(format("Unable to create the window: %s", SDL_GetError()).c_str());
        SDL_Quit();
        return 1;
    }
    // Small enough for the 1x whole-number scale.
    SDL_SetWindowMinimumSize(g.window, static_cast<int>(CIVILIZATION_RECOMP_FRAME_WIDTH),
                             static_cast<int>(CIVILIZATION_RECOMP_FRAME_HEIGHT));
    set_window_icon();
    fit_window_to_scale();
    g.renderer = SDL_CreateRenderer(g.window, nullptr);
    if (!g.renderer) {
        fatal(format("Unable to create the renderer: %s", SDL_GetError()).c_str());
        SDL_DestroyWindow(g.window);
        SDL_Quit();
        return 1;
    }
    // Pacing is driven by the exact NTSC clock, not the monitor refresh.
    SDL_SetRenderVSync(g.renderer, 0);
    g.texture = SDL_CreateTexture(g.renderer, SDL_PIXELFORMAT_XRGB8888,
                                  SDL_TEXTUREACCESS_STREAMING,
                                  static_cast<int>(CIVILIZATION_RECOMP_WIDESCREEN_WIDTH),
                                  static_cast<int>(CIVILIZATION_RECOMP_FRAME_HEIGHT));
    if (!g.texture) {
        fatal(format("Unable to create the frame texture: %s", SDL_GetError()).c_str());
        SDL_DestroyRenderer(g.renderer);
        SDL_DestroyWindow(g.window);
        SDL_Quit();
        return 1;
    }
    // UI scale beyond what high-pixel-density rendering already provides
    // (e.g. X11 with a 2x Xft.dpi; Wayland reports it as pixel density).
    float pixel_density = SDL_GetWindowPixelDensity(g.window);
    float display_scale = SDL_GetWindowDisplayScale(g.window);
    if (pixel_density > 0.0f && display_scale > 0.0f)
        g.ui_scale = display_scale / pixel_density;
    if (g.ui_scale < 1.0f) g.ui_scale = 1.0f;

    setup_imgui();
    civ_input_latch_reset(&g.keys);
    (void)civ_gamepad_initialize(&g.gamepad, g.paths.controller_db_path);
    SDL_ShowWindow(g.window);
    apply_presentation(false);
    update_window_title();

    // Choose the ROM: command line, then the saved path, then the Rom folder.
    char found[CIV_LINUX_PATH_CAPACITY] = {};
    if (!command_line_rom.empty()) {
        g.rom_path = command_line_rom;
        g.rom_from_command_line = true;
    } else if (civ_linux_regular_file_exists(g.settings.rom_path)) {
        g.rom_path = g.settings.rom_path;
    } else if (civ_linux_find_first_rom(g.paths.rom_directory, found, sizeof(found))) {
        g.rom_path = found;
    }

    g.startup_pending = true;
    if (!g.settings.welcome_shown) open_dialog(Dialog::Welcome, nullptr);
    else continue_startup();

    // Smoke-test hook companion: open a named dialog before capturing.
    if (const char *name = std::getenv("CIVILIZATION_SNES_RECOMP_UI_CAPTURE_DIALOG")) {
        static const struct { const char *name; Dialog dialog; } named[] = {
            {"welcome", Dialog::Welcome}, {"about", Dialog::About},
            {"settings", Dialog::Settings}, {"controls", Dialog::Controls},
            {"audio", Dialog::Audio}, {"rompath", Dialog::RomPath},
        };
        for (const auto &entry : named) {
            if (std::strcmp(entry.name, name) != 0) continue;
            if (g.dialog != Dialog::None) close_dialog();
            open_dialog(entry.dialog, nullptr);
        }
        if (std::strcmp(name, "savegames") == 0) {
            if (g.dialog != Dialog::None) close_dialog();
            show_save_games_window();
        }
    }

    while (!g.quit) run_frame_loop_iteration();

    if (g.loader.joinable()) g.loader.join();
    if (g.load_game) civilization_recomp_destroy(g.load_game);
    (void)flush_battery_sram(true);
    save_settings();
    civ_sdl_audio_close(&g.audio);
    civilization_recomp_destroy(g.game);
    g.game = nullptr;
    civ_gamepad_shutdown(&g.gamepad);
    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    SDL_DestroyTexture(g.texture);
    SDL_DestroyRenderer(g.renderer);
    SDL_DestroyWindow(g.window);
    SDL_Quit();
    return 0;
}
