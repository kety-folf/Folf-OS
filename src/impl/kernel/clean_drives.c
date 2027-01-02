#include "clean_drives.h"
#include "drives.h"
#include "shared_files.h"
#include "string.h"
#include "tasks.h"

#define TIME_BETWEEN 1000 // ms
#define MOST_TIMES 5 // until others are saved, even if they are never quiet

static void clean_drive(struct Drive* drive, bool is_now) {
    static uint32_t times = 0;
    bool is_other = drive->volume.other != NULL;

    // Btrfs and ext4 are complete whenever they are saved, also if files are open
    if (!drive->volume.is_dirty || (!is_other && shared_files_is_unsaved(drive))) {
        return;
    }
    if (is_now || drive->volume.is_quiet || (is_other && ++times % MOST_TIMES == 0)) {
        fat_set_clean(&drive->volume);
    }
    drive->volume.is_quiet = true;
}

static void clean(bool is_now) {
    for (int i = 0; i < drives_count(); i++) {
        clean_drive(drives_get(i), is_now);
    }
    if (drives_get_hidden() != NULL) {
        clean_drive(drives_get_hidden(), is_now);
    }
}

void clean_drives_now() {
    clean(true);
}

static void run_in_background() {
    while (true) {
        tasks_rest_for(TIME_BETWEEN);
        clean(false);
    }
}

void clean_drives_start() {
    struct Task* task = tasks_new();

    if (task != NULL) {
        memcpy(task->name, "drives", 7);
        task->is_system = true;
        tasks_start(task, run_in_background);
    }
}
