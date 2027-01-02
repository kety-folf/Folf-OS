#include "startup_check.h"
#include "drive_check.h"
#include "keyboard.h"
#include "print.h"
#include "tasks.h"

#define ESCAPE 27

static bool go_on() {
    tasks_yield();
    return !keyboard_has_typed() || keyboard_read_char() != ESCAPE;
}

static void print_count(uint64_t count, const char* one, const char* many) {
    if (count > 0) {
        print_str(" ");
        print_number(count);
        print_str(count == 1 ? one : many);
    }
}

static void print_result(enum FatResult result, const struct DriveReport* report) {
    uint32_t damaged = report->shortened + report->removed + report->left;

    if (result == FAT_NOT_ALLOWED) {
        print_str(" skipped.\n");
        return;
    }
    if (result != FAT_OK) {
        print_str(" ");
        print_str(result == FAT_FULL ? "not enough memory" : fat_error(result));
        print_str(".\n");
        return;
    }
    if (!drive_check_found(report)) {
        print_str(" no mistakes.\n");
        return;
    }
    print_str(" repaired.");
    print_count(report->mistakes, " mistake.", " mistakes.");
    print_count(report->is_space_kept ? 0 : (report->lost_space + 1023) / 1024, " KB freed.", " KB freed.");
    print_count(damaged, " damaged file or folder:", " damaged files and folders:");
    for (uint32_t i = 0; i < damaged && i < CHECK_NAMES && report->names[i][0] != '\0'; i++) {
        print_str(i == 0 ? " " : ", ");
        print_str(report->names[i]);
    }
    print_str("\n");
}

void startup_check(struct Drive* drive) {
    struct DriveReport report;

    if (!drive->volume.stays_dirty) {
        return;
    }
    print_str("\n");
    print_str(drive->name);
    print_str(" wasn't closed properly. Checking it (Esc to skip)...");
    print_result(drive_check(&drive->volume, true, go_on, &report), &report);
}
