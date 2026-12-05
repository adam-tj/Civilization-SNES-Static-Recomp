#define _POSIX_C_SOURCE 200809L

#include "civilization_save_games.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <fcntl.h>
#include <sys/stat.h>

#define AUTO_PREFIX "auto-"
#define SAVE_SUFFIX ".srm"
/* auto-YYYYMMDD-HHMMSS-NN.srm */
#define AUTO_NAME_LENGTH 27u

static int has_suffix(const char *text, const char *suffix) {
    size_t length = strlen(text);
    size_t suffix_length = strlen(suffix);
    return length > suffix_length && strcmp(text + length - suffix_length, suffix) == 0;
}

static int is_auto_name(const char *name) {
    size_t i;
    if (strlen(name) != AUTO_NAME_LENGTH || strncmp(name, AUTO_PREFIX, 5u) != 0 ||
        !has_suffix(name, SAVE_SUFFIX))
        return 0;
    for (i = 5u; i < AUTO_NAME_LENGTH - 4u; ++i) {
        const int dash = i == 13u || i == 20u;
        if (dash ? name[i] != '-' : !isdigit((unsigned char)name[i])) return 0;
    }
    return 1;
}

/* Local time encoded in an automatic backup's name. */
static time_t auto_name_time(const char *name) {
    struct tm when;
    memset(&when, 0, sizeof(when));
    if (sscanf(name, "auto-%4d%2d%2d-%2d%2d%2d", &when.tm_year, &when.tm_mon,
               &when.tm_mday, &when.tm_hour, &when.tm_min, &when.tm_sec) != 6)
        return (time_t)0;
    when.tm_year -= 1900;
    when.tm_mon -= 1;
    when.tm_isdst = -1;
    return mktime(&when);
}

static int compare_strings(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

/* Sorted automatic backup names in dir (caller frees each and the array). */
static int list_auto_names(const char *dir, char ***names_out) {
    DIR *handle = opendir(dir);
    struct dirent *entry;
    char **names = NULL;
    int count = 0, capacity = 0;
    *names_out = NULL;
    if (!handle) return 0;
    while ((entry = readdir(handle)) != NULL) {
        char *copy;
        if (!is_auto_name(entry->d_name)) continue;
        if (count == capacity) {
            char **grown;
            capacity = capacity ? capacity * 2 : 32;
            grown = (char **)realloc(names, (size_t)capacity * sizeof(*names));
            if (!grown) break;
            names = grown;
        }
        copy = strdup(entry->d_name);
        if (!copy) break;
        names[count++] = copy;
    }
    closedir(handle);
    if (count) qsort(names, (size_t)count, sizeof(*names), compare_strings);
    *names_out = names;
    return count;
}

static void free_names(char **names, int count) {
    int i;
    for (i = 0; i < count; ++i) free(names[i]);
    free(names);
}

int civ_save_games_read(const char *path, uint8_t image[CIV_SAVE_GAMES_SRAM_BYTES]) {
    FILE *file = fopen(path, "rb");
    size_t count;
    int trailing, bad;
    if (!file) return 0;
    count = fread(image, 1u, CIV_SAVE_GAMES_SRAM_BYTES, file);
    trailing = fgetc(file);
    bad = ferror(file) != 0;
    if (fclose(file) != 0) bad = 1;
    return !bad && count == CIV_SAVE_GAMES_SRAM_BYTES && trailing == EOF;
}

/* Gives a copy the source's modification time, so a backup or named save
   shows when the game wrote that save (best effort). */
static void copy_modified_time(const char *source, const char *destination) {
    struct stat info;
    struct timespec times[2];
    if (stat(source, &info) != 0) return;
    times[0] = info.st_atim;
    times[1] = info.st_mtim;
    (void)utimensat(AT_FDCWD, destination, times, 0);
}

int civ_save_games_backup_live(const char *saves_dir, const char *live_path,
                               const uint8_t *replacement, int respect_interval,
                               time_t now) {
    static uint8_t live[CIV_SAVE_GAMES_SRAM_BYTES];
    static uint8_t newest[CIV_SAVE_GAMES_SRAM_BYTES];
    char dir[CIV_LINUX_PATH_CAPACITY], path[CIV_LINUX_PATH_CAPACITY];
    char name[AUTO_NAME_LENGTH + 1u];
    char **names = NULL;
    struct tm local;
    int count, sequence, result = 0, i;

    if (!civ_linux_regular_file_exists(live_path)) return 0;
    if (!civ_save_games_read(live_path, live)) return -1;
    if (replacement && memcmp(live, replacement, sizeof(live)) == 0) return 0;
    if (!civ_linux_path_join(dir, sizeof(dir), saves_dir, "Backups") ||
        !civ_linux_ensure_directory(dir))
        return -1;

    count = list_auto_names(dir, &names);
    if (count > 0) {
        if (respect_interval &&
            now - auto_name_time(names[count - 1]) < CIV_SAVE_GAMES_MIN_AUTO_INTERVAL_SECONDS &&
            now >= auto_name_time(names[count - 1])) {
            free_names(names, count);
            return 0;
        }
        if (civ_linux_path_join(path, sizeof(path), dir, names[count - 1]) &&
            civ_save_games_read(path, newest) && memcmp(live, newest, sizeof(live)) == 0) {
            free_names(names, count);
            return 0;
        }
    }

    if (!localtime_r(&now, &local)) {
        free_names(names, count);
        return -1;
    }
    /* A free name for this second (NN keeps same-second backups ordered). */
    for (sequence = 0; sequence < 100; ++sequence) {
        snprintf(name, sizeof(name), "auto-%04d%02d%02d-%02d%02d%02d-%02d.srm",
                 local.tm_year + 1900, local.tm_mon + 1, local.tm_mday,
                 local.tm_hour, local.tm_min, local.tm_sec, sequence);
        if (!civ_linux_path_join(path, sizeof(path), dir, name)) sequence = 100;
        else if (!civ_linux_regular_file_exists(path)) break;
    }
    if (sequence < 100 && civ_linux_write_file_atomic(path, live, sizeof(live))) {
        result = 1;
        copy_modified_time(live_path, path);
        /* Keep the newest AUTO_KEEP, counting the one just written. */
        for (i = 0; i < count + 1 - CIV_SAVE_GAMES_AUTO_KEEP && i < count; ++i)
            if (civ_linux_path_join(path, sizeof(path), dir, names[i])) (void)remove(path);
    } else {
        result = -1;
    }
    free_names(names, count);
    return result;
}

static int append_directory(const char *dir, int named, CivSaveGameEntry *entries,
                            int count, int capacity) {
    DIR *handle = opendir(dir);
    struct dirent *entry;
    if (!handle) return count;
    while (count < capacity && (entry = readdir(handle)) != NULL) {
        CivSaveGameEntry *item = &entries[count];
        struct stat info;
        size_t stem;
        if (entry->d_name[0] == '.' || !has_suffix(entry->d_name, SAVE_SUFFIX)) continue;
        if (!named && !is_auto_name(entry->d_name)) continue;
        stem = strlen(entry->d_name) - strlen(SAVE_SUFFIX);
        if (stem >= sizeof(item->name)) continue;
        if (!civ_linux_path_join(item->path, sizeof(item->path), dir, entry->d_name) ||
            stat(item->path, &info) != 0 || !S_ISREG(info.st_mode) ||
            info.st_size != (off_t)CIV_SAVE_GAMES_SRAM_BYTES)
            continue;
        memcpy(item->name, entry->d_name, stem);
        item->name[stem] = '\0';
        item->named = named;
        item->modified = info.st_mtime; /* when the game wrote this save */
        ++count;
    }
    closedir(handle);
    return count;
}

static int compare_entries(const void *a, const void *b) {
    const CivSaveGameEntry *x = (const CivSaveGameEntry *)a;
    const CivSaveGameEntry *y = (const CivSaveGameEntry *)b;
    int order;
    if (x->named != y->named) return y->named - x->named;
    if (x->named) {
        order = strcasecmp(x->name, y->name);
        return order ? order : strcmp(x->name, y->name);
    }
    return strcmp(y->name, x->name); /* auto names sort by time: newest first */
}

int civ_save_games_list(const char *saves_dir, CivSaveGameEntry *entries, int capacity) {
    char dir[CIV_LINUX_PATH_CAPACITY];
    int count = 0;
    if (!entries || capacity <= 0) return 0;
    if (civ_linux_path_join(dir, sizeof(dir), saves_dir, "Named"))
        count = append_directory(dir, 1, entries, count, capacity);
    if (civ_linux_path_join(dir, sizeof(dir), saves_dir, "Backups"))
        count = append_directory(dir, 0, entries, count, capacity);
    if (count > 1) qsort(entries, (size_t)count, sizeof(*entries), compare_entries);
    return count;
}

int civ_save_games_clean_name(const char *text, char *name, size_t capacity) {
    size_t length = 0u;
    const char *p;
    if (!name || capacity == 0u) return 0;
    name[0] = '\0';
    if (!text) return 0;
    while (*text == ' ') ++text;
    for (p = text; *p && length + 1u < capacity && length < 48u; ++p) {
        const unsigned char c = (unsigned char)*p;
        name[length++] = (char)(isalnum(c) || strchr(" -_.,()'", c) ? c : '_');
    }
    while (length > 0u && (name[length - 1u] == ' ' || name[length - 1u] == '.')) --length;
    name[length] = '\0';
    /* No hidden files (and so no "." or ".."). */
    while (name[0] == '.') memmove(name, name + 1, strlen(name));
    return name[0] != '\0';
}

static void set_error(char *error, size_t capacity, const char *text) {
    if (error && capacity) snprintf(error, capacity, "%s", text);
}

int civ_save_games_keep_named(const char *saves_dir, const char *source_path,
                              const char *name, char *error, size_t error_capacity) {
    static uint8_t image[CIV_SAVE_GAMES_SRAM_BYTES];
    char clean[CIV_SAVE_GAMES_NAME_CAPACITY];
    char file[CIV_SAVE_GAMES_NAME_CAPACITY + 8u];
    char dir[CIV_LINUX_PATH_CAPACITY], path[CIV_LINUX_PATH_CAPACITY];
    if (!civ_save_games_clean_name(name, clean, sizeof(clean))) {
        set_error(error, error_capacity, "Enter a name for the save.");
        return 0;
    }
    snprintf(file, sizeof(file), "%s%s", clean, SAVE_SUFFIX);
    if (!civ_linux_path_join(dir, sizeof(dir), saves_dir, "Named") ||
        !civ_linux_ensure_directory(dir) ||
        !civ_linux_path_join(path, sizeof(path), dir, file)) {
        set_error(error, error_capacity, "The Saves/Named folder could not be created.");
        return 0;
    }
    if (civ_linux_regular_file_exists(path)) {
        set_error(error, error_capacity, "A named save with that name already exists.");
        return 0;
    }
    if (!civ_save_games_read(source_path, image)) {
        set_error(error, error_capacity, "The save to keep could not be read.");
        return 0;
    }
    if (!civ_linux_write_file_atomic(path, image, sizeof(image))) {
        set_error(error, error_capacity, "The named save could not be written.");
        return 0;
    }
    copy_modified_time(source_path, path);
    set_error(error, error_capacity, "");
    return 1;
}

int civ_save_games_named_path(const char *saves_dir, const char *name, char *path,
                              size_t capacity) {
    char clean[CIV_SAVE_GAMES_NAME_CAPACITY];
    char file[CIV_SAVE_GAMES_NAME_CAPACITY + 8u];
    char dir[CIV_LINUX_PATH_CAPACITY];
    /* Only names that are already clean, so nothing can point elsewhere. */
    if (!name || !civ_save_games_clean_name(name, clean, sizeof(clean)) ||
        strcmp(clean, name) != 0)
        return 0;
    snprintf(file, sizeof(file), "%s%s", clean, SAVE_SUFFIX);
    return civ_linux_path_join(dir, sizeof(dir), saves_dir, "Named") &&
           civ_linux_path_join(path, capacity, dir, file);
}

int civ_save_games_sync_named(const char *saves_dir, const char *name,
                              const uint8_t image[CIV_SAVE_GAMES_SRAM_BYTES], time_t now) {
    static uint8_t current[CIV_SAVE_GAMES_SRAM_BYTES];
    char path[CIV_LINUX_PATH_CAPACITY];
    if (!civ_save_games_named_path(saves_dir, name, path, sizeof(path)) ||
        !civ_linux_regular_file_exists(path))
        return -2;
    if (civ_save_games_read(path, current) && memcmp(current, image, sizeof(current)) == 0)
        return 0;
    if (civ_save_games_backup_live(saves_dir, path, image, 0, now) < 0) return -1;
    return civ_linux_write_file_atomic(path, image, CIV_SAVE_GAMES_SRAM_BYTES) ? 1 : -1;
}

int civ_save_games_delete_named(const char *saves_dir, const char *path) {
    char dir[CIV_LINUX_PATH_CAPACITY];
    size_t length;
    if (!path || !civ_linux_path_join(dir, sizeof(dir), saves_dir, "Named")) return 0;
    length = strlen(dir);
    /* Only files directly inside Named/. */
    if (strncmp(path, dir, length) != 0 || path[length] != '/' ||
        strchr(path + length + 1u, '/') || !has_suffix(path, SAVE_SUFFIX))
        return 0;
    return remove(path) == 0;
}
