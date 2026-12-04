#define _POSIX_C_SOURCE 200809L

#include "civilization_paths_linux.h"

#include <SDL3/SDL.h>

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

static void set_error(char *error, size_t capacity, const char *text) {
    if (error && capacity) (void)snprintf(error, capacity, "%s", text);
}

int civ_linux_path_join(char *output, size_t capacity,
                        const char *directory, const char *name) {
    size_t length;
    int written;
    if (!output || capacity == 0u || !directory || !name) return 0;
    length = strlen(directory);
    if (length && directory[length - 1u] == '/')
        written = snprintf(output, capacity, "%s%s", directory, name);
    else
        written = snprintf(output, capacity, "%s/%s", directory, name);
    return written > 0 && (size_t)written < capacity;
}

int civ_linux_ensure_directory(const char *path) {
    char work[CIV_LINUX_PATH_CAPACITY];
    struct stat info;
    size_t index;
    size_t length;
    if (!path || !path[0]) return 0;
    length = strlen(path);
    if (length >= sizeof(work)) return 0;
    memcpy(work, path, length + 1u);
    for (index = 1u; index < length; ++index) {
        if (work[index] != '/') continue;
        work[index] = '\0';
        if (mkdir(work, 0755) != 0 && errno != EEXIST) return 0;
        work[index] = '/';
    }
    if (mkdir(work, 0755) != 0 && errno != EEXIST) return 0;
    return stat(work, &info) == 0 && S_ISDIR(info.st_mode);
}

int civ_linux_regular_file_exists(const char *path) {
    struct stat info;
    return path && path[0] && stat(path, &info) == 0 && S_ISREG(info.st_mode);
}

static int base_directory(const char *variable, const char *home_relative,
                          char *output, size_t capacity) {
    const char *value = getenv(variable);
    const char *home;
    int written;
    /* The XDG specification ignores relative values. */
    if (value && value[0] == '/') {
        written = snprintf(output, capacity, "%s", value);
        return written > 0 && (size_t)written < capacity;
    }
    home = getenv("HOME");
    if (!home || home[0] != '/') return 0;
    written = snprintf(output, capacity, "%s/%s", home, home_relative);
    return written > 0 && (size_t)written < capacity;
}

static void find_controller_db(CivLinuxPaths *paths) {
    const char *base = SDL_GetBasePath();
    char candidate[CIV_LINUX_PATH_CAPACITY];
    paths->controller_db_path[0] = '\0';
    if (!base) return;
    /* Development build: copied beside the executable. */
    if (civ_linux_path_join(candidate, sizeof(candidate), base,
                            "gamecontrollerdb.txt") &&
        civ_linux_regular_file_exists(candidate)) {
        (void)snprintf(paths->controller_db_path,
                       sizeof(paths->controller_db_path), "%s", candidate);
        return;
    }
    /* Installed layout: <prefix>/bin/../share/<app>/gamecontrollerdb.txt */
    if (snprintf(candidate, sizeof(candidate),
                 "%s../share/" CIV_LINUX_APP_DIRECTORY "/gamecontrollerdb.txt",
                 base) > 0 &&
        civ_linux_regular_file_exists(candidate))
        (void)snprintf(paths->controller_db_path,
                       sizeof(paths->controller_db_path), "%s", candidate);
}

int civ_linux_paths_init(CivLinuxPaths *paths, char *error,
                         size_t error_capacity) {
    char config_base[CIV_LINUX_PATH_CAPACITY];
    char data_base[CIV_LINUX_PATH_CAPACITY];
    const char *portable;
    if (!paths) return 0;
    memset(paths, 0, sizeof(*paths));
    portable = getenv("CIVILIZATION_SNES_RECOMP_HOME");
    if (portable && portable[0] == '/') {
        if (snprintf(paths->config_directory, sizeof(paths->config_directory),
                     "%s", portable) <= 0 ||
            snprintf(paths->data_directory, sizeof(paths->data_directory),
                     "%s", portable) <= 0) {
            set_error(error, error_capacity, "CIVILIZATION_SNES_RECOMP_HOME is too long.");
            return 0;
        }
    } else {
        if (!base_directory("XDG_CONFIG_HOME", ".config", config_base,
                            sizeof(config_base)) ||
            !base_directory("XDG_DATA_HOME", ".local/share", data_base,
                            sizeof(data_base))) {
            set_error(error, error_capacity,
                      "Unable to determine the home directory ($HOME is not set).");
            return 0;
        }
        if (!civ_linux_path_join(paths->config_directory,
                                 sizeof(paths->config_directory), config_base,
                                 CIV_LINUX_APP_DIRECTORY) ||
            !civ_linux_path_join(paths->data_directory,
                                 sizeof(paths->data_directory), data_base,
                                 CIV_LINUX_APP_DIRECTORY)) {
            set_error(error, error_capacity, "The configuration path is too long.");
            return 0;
        }
    }
    if (!civ_linux_path_join(paths->settings_path, sizeof(paths->settings_path),
                             paths->config_directory, "settings.ini") ||
        !civ_linux_path_join(paths->rom_directory, sizeof(paths->rom_directory),
                             paths->data_directory, "Rom") ||
        !civ_linux_path_join(paths->saves_directory,
                             sizeof(paths->saves_directory),
                             paths->data_directory, "Saves") ||
        !civ_linux_path_join(paths->sram_path, sizeof(paths->sram_path),
                             paths->saves_directory, "Civilization.srm") ||
        !civ_linux_path_join(paths->screenshots_directory,
                             sizeof(paths->screenshots_directory),
                             paths->data_directory, "Screenshots") ||
        !civ_linux_path_join(paths->logs_directory,
                             sizeof(paths->logs_directory),
                             paths->data_directory, "Logs")) {
        set_error(error, error_capacity, "The data path is too long.");
        return 0;
    }
    if (!civ_linux_ensure_directory(paths->config_directory) ||
        !civ_linux_ensure_directory(paths->rom_directory) ||
        !civ_linux_ensure_directory(paths->saves_directory)) {
        set_error(error, error_capacity,
                  "Unable to create the configuration or data directories.");
        return 0;
    }
    find_controller_db(paths);
    return 1;
}

static int has_sfc_extension(const char *name) {
    size_t length = strlen(name);
    return length > 4u && strcasecmp(name + length - 4u, ".sfc") == 0;
}

int civ_linux_find_first_rom(const char *directory, char *path,
                             size_t capacity) {
    DIR *handle;
    struct dirent *entry;
    char selected[256];
    char candidate[CIV_LINUX_PATH_CAPACITY];
    if (!directory || !path || capacity == 0u) return 0;
    path[0] = '\0';
    selected[0] = '\0';
    handle = opendir(directory);
    if (!handle) return 0;
    while ((entry = readdir(handle)) != NULL) {
        if (!has_sfc_extension(entry->d_name) ||
            strlen(entry->d_name) >= sizeof(selected)) continue;
        if (!civ_linux_path_join(candidate, sizeof(candidate), directory,
                                 entry->d_name) ||
            !civ_linux_regular_file_exists(candidate)) continue;
        if (!selected[0] || strcasecmp(entry->d_name, selected) < 0)
            (void)snprintf(selected, sizeof(selected), "%s", entry->d_name);
    }
    (void)closedir(handle);
    if (!selected[0]) return 0;
    return civ_linux_path_join(path, capacity, directory, selected);
}

int civ_linux_write_file_atomic(const char *path, const void *data,
                                size_t size) {
    char temporary[CIV_LINUX_PATH_CAPACITY];
    FILE *file;
    int written;
    if (!path || !path[0] || (!data && size)) return 0;
    written = snprintf(temporary, sizeof(temporary), "%s.tmp-%ld", path,
                       (long)getpid());
    if (written <= 0 || (size_t)written >= sizeof(temporary)) return 0;
    file = fopen(temporary, "wb");
    if (!file) return 0;
    if ((size && fwrite(data, 1u, size, file) != size) || fflush(file) != 0 ||
        fsync(fileno(file)) != 0) {
        (void)fclose(file);
        (void)remove(temporary);
        return 0;
    }
    if (fclose(file) != 0 || rename(temporary, path) != 0) {
        (void)remove(temporary);
        return 0;
    }
    return 1;
}
