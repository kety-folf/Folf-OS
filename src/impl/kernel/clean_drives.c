#include "clean_drives.h"
#include "drives.h"
#include "shared_files.h"
#include "string.h"
#include "tasks.h"

#define TIME_BETWEEN 1000 // ms

static void clean(bool is_now) {
    for (int i = 0; i < drives_count(); i++) {
        struct Drive* drive = drives_get(i);

        if (!drive->volume.is_dirty || shared_files_is_unsaved(drive)) {
            continue;
        }
        if (is_now || drive->volume.is_quiet) {
            fat_set_clean(&drive->volume);
        }
        drive->volume.is_quiet = true;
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
