#ifndef CIVILIZATION_SAVE_GAMES_H
#define CIVILIZATION_SAVE_GAMES_H

/* Backups and named copies of the battery save (Saves/Civilization.srm).

   The cartridge holds a single save game, which every in-game save
   overwrites. The launcher keeps:
   - Saves/Backups/auto-YYYYMMDD-HHMMSS-NN.srm: the previous save, copied
     just before the file changes and once per launch (never a duplicate of
     the newest backup); only the newest CIV_SAVE_GAMES_AUTO_KEEP are kept.
   - Saves/Named/<name>.srm: copies the player named; never removed
     automatically.
   Loading either one writes it back as the cartridge save. */

#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "civilization_paths_linux.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CIV_SAVE_GAMES_SRAM_BYTES 32768u
#define CIV_SAVE_GAMES_AUTO_KEEP 20
/* Automatic backups taken because the save is about to change are at
   least this far apart (the game itself only writes the save when the
   player saves, so this only guards against unexpected rapid writes). */
#define CIV_SAVE_GAMES_MIN_AUTO_INTERVAL_SECONDS 60
#define CIV_SAVE_GAMES_NAME_CAPACITY 64
#define CIV_SAVE_GAMES_MAX_LIST 256

typedef struct CivSaveGameEntry {
    int named;                                 /* 1 = Named/, 0 = Backups/ */
    char name[CIV_SAVE_GAMES_NAME_CAPACITY];   /* display name / file stem */
    char path[CIV_LINUX_PATH_CAPACITY];
    time_t modified;                           /* when the game wrote this save */
} CivSaveGameEntry;

/* Reads an exact 32 KiB save image. */
int civ_save_games_read(const char *path, uint8_t image[CIV_SAVE_GAMES_SRAM_BYTES]);

/* Backs up the live save (live_path) into saves_dir/Backups, unless it is
   missing, identical to `replacement` (the image about to be written; NULL
   when nothing is being replaced) or identical to the newest backup. With
   respect_interval, also skips while the newest backup is younger than
   CIV_SAVE_GAMES_MIN_AUTO_INTERVAL_SECONDS. Old backups beyond
   CIV_SAVE_GAMES_AUTO_KEEP are removed. Returns 1 when a backup was made,
   0 when none was needed, -1 on error. */
int civ_save_games_backup_live(const char *saves_dir, const char *live_path,
                               const uint8_t *replacement, int respect_interval,
                               time_t now);

/* Lists named saves (by name) followed by backups (newest first). */
int civ_save_games_list(const char *saves_dir, CivSaveGameEntry *entries, int capacity);

/* Turns user text into a file-safe name (letters, digits, space and
   - _ . , ( ) '; anything else becomes _). Returns 0 when nothing usable
   is left. */
int civ_save_games_clean_name(const char *text, char *name, size_t capacity);

/* Copies source_path to saves_dir/Named/<name>.srm. Fails (0, with a reason
   in `error`) on a bad or existing name or an unreadable source. */
int civ_save_games_keep_named(const char *saves_dir, const char *source_path,
                              const char *name, char *error, size_t error_capacity);

/* Keeps the named save `name` equal to `image` (the cartridge save just
   written), so a loaded named save behaves like a save slot. Its previous
   version goes to Backups first (unless already the newest backup).
   Returns 1 when updated, 0 when already equal, -1 on error, -2 when no
   such named save exists (or the name is not a clean save name). */
int civ_save_games_sync_named(const char *saves_dir, const char *name,
                              const uint8_t image[CIV_SAVE_GAMES_SRAM_BYTES], time_t now);

/* Path of the named save `name` (must already be a clean name). */
int civ_save_games_named_path(const char *saves_dir, const char *name, char *path,
                              size_t capacity);

/* Deletes a named save given its path inside saves_dir/Named. */
int civ_save_games_delete_named(const char *saves_dir, const char *path);

#ifdef __cplusplus
}
#endif

#endif
