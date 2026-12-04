#ifndef CIVILIZATION_PATHS_LINUX_H
#define CIVILIZATION_PATHS_LINUX_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CIV_LINUX_PATH_CAPACITY 4096u
#define CIV_LINUX_APP_DIRECTORY "civilization-snes-recomp"

/* Host locations for the Linux launcher.  The executable may live in a
   read-only location (for example the Nix store), so nothing is written
   beside it.  Settings follow $XDG_CONFIG_HOME and user data (ROM folder,
   battery SRAM, snapshots, screenshots, logs) follows $XDG_DATA_HOME.
   $CIVILIZATION_SNES_RECOMP_HOME, when set, holds both instead
   (a "portable" layout). */
typedef struct CivLinuxPaths {
    char config_directory[CIV_LINUX_PATH_CAPACITY];
    char data_directory[CIV_LINUX_PATH_CAPACITY];
    char settings_path[CIV_LINUX_PATH_CAPACITY];
    char rom_directory[CIV_LINUX_PATH_CAPACITY];
    char saves_directory[CIV_LINUX_PATH_CAPACITY];
    char sram_path[CIV_LINUX_PATH_CAPACITY];
    char screenshots_directory[CIV_LINUX_PATH_CAPACITY];
    char logs_directory[CIV_LINUX_PATH_CAPACITY];
    char controller_db_path[CIV_LINUX_PATH_CAPACITY];
} CivLinuxPaths;

/* Resolves every path and creates the config, data, Rom and Saves
   directories.  Returns 0 when no home/XDG location can be determined or
   a directory cannot be created. */
int civ_linux_paths_init(CivLinuxPaths *paths, char *error, size_t error_capacity);

int civ_linux_ensure_directory(const char *path);
int civ_linux_regular_file_exists(const char *path);
int civ_linux_path_join(char *output, size_t capacity,
                        const char *directory, const char *name);

/* Finds the alphabetically first *.sfc file (case-insensitive) in directory. */
int civ_linux_find_first_rom(const char *directory, char *path, size_t capacity);

/* Writes data to path atomically (temporary file + rename). */
int civ_linux_write_file_atomic(const char *path, const void *data, size_t size);

#ifdef __cplusplus
}
#endif

#endif
