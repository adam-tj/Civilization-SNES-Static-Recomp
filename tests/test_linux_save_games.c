/* Battery-save backups and named saves (frontend/linux/civilization_save_games.c). */
#define _POSIX_C_SOURCE 200809L

#include "civilization_save_games.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int failures;

#define CHECK(condition)                                                      \
    do {                                                                      \
        if (!(condition)) {                                                   \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
            ++failures;                                                       \
        }                                                                     \
    } while (0)

static uint8_t image[CIV_SAVE_GAMES_SRAM_BYTES];
static CivSaveGameEntry entries[CIV_SAVE_GAMES_MAX_LIST];

static const uint8_t *fill(uint8_t value) {
    memset(image, value, sizeof(image));
    return image;
}

static void write_live(const char *live, uint8_t value) {
    CHECK(civ_linux_write_file_atomic(live, fill(value), sizeof(image)));
}

static void set_modified(const char *path, time_t when) {
    struct timespec times[2];
    times[0].tv_sec = times[1].tv_sec = when;
    times[0].tv_nsec = times[1].tv_nsec = 0;
    CHECK(utimensat(AT_FDCWD, path, times, 0) == 0);
}

static int count_kind(const char *saves, int named) {
    int i, n = civ_save_games_list(saves, entries, CIV_SAVE_GAMES_MAX_LIST), count = 0;
    for (i = 0; i < n; ++i) count += entries[i].named == named;
    return count;
}

/* Value of the bytes in the newest automatic backup, or -1. */
static int newest_backup_value(const char *saves) {
    static uint8_t data[CIV_SAVE_GAMES_SRAM_BYTES];
    int i, n = civ_save_games_list(saves, entries, CIV_SAVE_GAMES_MAX_LIST);
    for (i = 0; i < n; ++i)
        if (!entries[i].named) return civ_save_games_read(entries[i].path, data) ? data[0] : -1;
    return -1;
}

static void remove_tree(const char *saves) {
    char command[CIV_LINUX_PATH_CAPACITY + 16];
    snprintf(command, sizeof(command), "rm -rf '%s'", saves);
    if (system(command) != 0) fprintf(stderr, "could not clean %s\n", saves);
}

int main(int argc, char **argv) {
    char saves[CIV_LINUX_PATH_CAPACITY], live[CIV_LINUX_PATH_CAPACITY];
    char path[CIV_LINUX_PATH_CAPACITY], name[CIV_SAVE_GAMES_NAME_CAPACITY], error[128];
    const time_t start = 1764940000; /* fixed clock */
    int i, n;
    if (argc != 2) {
        fprintf(stderr, "usage: %s <scratch-directory>\n", argv[0]);
        return 2;
    }
    CHECK(civ_linux_path_join(saves, sizeof(saves), argv[1], "Saves"));
    remove_tree(saves);
    CHECK(civ_linux_ensure_directory(argv[1]) && civ_linux_ensure_directory(saves));
    CHECK(civ_linux_path_join(live, sizeof(live), saves, "Civilization.srm"));

    /* No save yet: nothing to back up. */
    CHECK(civ_save_games_backup_live(saves, live, NULL, 0, start) == 0);

    /* Launch backup, then never a duplicate of the newest backup. */
    write_live(live, 0xA0);
    CHECK(civ_save_games_backup_live(saves, live, NULL, 0, start) == 1);
    CHECK(civ_save_games_backup_live(saves, live, NULL, 0, start + 5) == 0);
    CHECK(count_kind(saves, 0) == 1 && newest_backup_value(saves) == 0xA0);

    /* Rewriting identical contents is not a change. */
    CHECK(civ_save_games_backup_live(saves, live, fill(0xA0), 1, start + 500) == 0);

    /* The game saves B, then C: the save being replaced is kept... */
    CHECK(civ_save_games_backup_live(saves, live, fill(0xB0), 1, start + 500) == 0); /* A already kept */
    write_live(live, 0xB0);
    CHECK(civ_save_games_backup_live(saves, live, fill(0xC0), 1, start + 1000) == 1);
    write_live(live, 0xC0);
    CHECK(newest_backup_value(saves) == 0xB0);
    /* ...but not within the minimum interval of the newest backup. */
    CHECK(civ_save_games_backup_live(saves, live, fill(0xD0), 1,
                                     start + 1000 + CIV_SAVE_GAMES_MIN_AUTO_INTERVAL_SECONDS - 1) == 0);
    /* Without the interval (loading another save), it is kept. */
    CHECK(civ_save_games_backup_live(saves, live, fill(0xD0), 0, start + 1001) == 1);
    CHECK(newest_backup_value(saves) == 0xC0);

    /* Two backups in the same second keep their order. */
    write_live(live, 0xD0);
    CHECK(civ_save_games_backup_live(saves, live, fill(0xE0), 0, start + 1001) == 1);
    CHECK(newest_backup_value(saves) == 0xD0);
    CHECK(count_kind(saves, 0) == 4);

    /* Only the newest AUTO_KEEP backups remain. */
    for (i = 0; i < 30; ++i) {
        write_live(live, (uint8_t)i);
        set_modified(live, start - 100000 + i); /* when "the game" saved it */
        CHECK(civ_save_games_backup_live(saves, live, fill(0xFF), 1, start + 2000 + i * 100) == 1);
    }
    CHECK(count_kind(saves, 0) == CIV_SAVE_GAMES_AUTO_KEEP);
    CHECK(newest_backup_value(saves) == 29);
    n = civ_save_games_list(saves, entries, CIV_SAVE_GAMES_MAX_LIST);
    CHECK(n == CIV_SAVE_GAMES_AUTO_KEEP);
    /* Newest first, each dated when the game wrote that save. */
    CHECK(entries[0].modified == start - 100000 + 29);
    CHECK(entries[n - 1].modified == start - 100000 + 10);

    /* Names are cleaned into safe file names. */
    CHECK(civ_save_games_clean_name("  Germans: try 2/3.  ", name, sizeof(name)) &&
          strcmp(name, "Germans_ try 2_3") == 0);
    CHECK(civ_save_games_clean_name("../secret", name, sizeof(name)) && strcmp(name, "_secret") == 0);
    CHECK(!civ_save_games_clean_name(" .. ", name, sizeof(name)));
    CHECK(!civ_save_games_clean_name("", name, sizeof(name)));

    /* Named saves: listed first, by name; no overwriting; deletable. */
    write_live(live, 0x42);
    set_modified(live, start - 5000);
    CHECK(civ_save_games_keep_named(saves, live, "Romans", error, sizeof(error)));
    CHECK(civ_save_games_keep_named(saves, live, "aztecs", error, sizeof(error)));
    CHECK(!civ_save_games_keep_named(saves, live, "Romans", error, sizeof(error)) &&
          strstr(error, "exists") != NULL);
    CHECK(!civ_save_games_keep_named(saves, live, "   ", error, sizeof(error)));
    n = civ_save_games_list(saves, entries, CIV_SAVE_GAMES_MAX_LIST);
    CHECK(n == CIV_SAVE_GAMES_AUTO_KEEP + 2);
    CHECK(entries[0].named && strcmp(entries[0].name, "aztecs") == 0);
    CHECK(entries[1].named && strcmp(entries[1].name, "Romans") == 0);
    CHECK(!entries[2].named);
    CHECK(civ_save_games_read(entries[1].path, image) && image[0] == 0x42);
    CHECK(entries[1].modified == start - 5000);
    /* Named saves never count toward the automatic limit. */
    write_live(live, 0x43);
    CHECK(civ_save_games_backup_live(saves, live, fill(0xFF), 0, start + 9000) == 1);
    CHECK(count_kind(saves, 1) == 2 && count_kind(saves, 0) == CIV_SAVE_GAMES_AUTO_KEEP);
    /* Deleting works only inside Named/. */
    CHECK(!civ_save_games_delete_named(saves, live));
    CHECK(civ_linux_path_join(path, sizeof(path), saves, "Named/../Civilization.srm"));
    CHECK(!civ_save_games_delete_named(saves, path));
    CHECK(civ_linux_regular_file_exists(live));
    CHECK(civ_save_games_delete_named(saves, entries[0].path));
    CHECK(count_kind(saves, 1) == 1);

    /* The active named save follows the cartridge save like a save slot. */
    CHECK(civ_save_games_sync_named(saves, "Nobody", fill(0x50), start + 9100) == -2);
    CHECK(civ_save_games_sync_named(saves, "../Civilization", fill(0x50), start + 9100) == -2);
    CHECK(civ_save_games_named_path(saves, "Romans", path, sizeof(path)));
    CHECK(civ_save_games_sync_named(saves, "Romans", fill(0x42), start + 9100) == 0);
    CHECK(civ_save_games_sync_named(saves, "Romans", fill(0x50), start + 9200) == 1);
    CHECK(civ_save_games_read(path, image) && image[0] == 0x50);
    /* Its previous version is kept as a backup. */
    CHECK(newest_backup_value(saves) == 0x42);
    CHECK(civ_save_games_sync_named(saves, "Romans", fill(0x60), start + 9300) == 1);
    CHECK(newest_backup_value(saves) == 0x50);
    CHECK(count_kind(saves, 1) == 1 && count_kind(saves, 0) == CIV_SAVE_GAMES_AUTO_KEEP);

    /* A file of the wrong size is not a save. */
    CHECK(civ_linux_write_file_atomic(live, image, 100u));
    CHECK(!civ_save_games_read(live, image));
    CHECK(civ_save_games_backup_live(saves, live, NULL, 0, start + 9999) == -1);

    remove_tree(saves);
    if (failures) {
        fprintf(stderr, "%d save-game check(s) failed\n", failures);
        return 1;
    }
    puts("save games ok");
    return 0;
}
