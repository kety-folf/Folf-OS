#include "system_update.h"
#include "boot_info.h"
#include "boot_state.h"
#include "input.h"
#include "keyboard.h"
#include "package_key.h"
#include "package_site.h"
#include "permissions.h"
#include "print.h"
#include "string.h"
#include "system_version.h"
#include "version.h"

#include <stdbool.h>
#include <stddef.h>

static char running_slot() {
    return boot_info_has_option("kernel.b") ? 'b' : 'a';
}

static void print_colored(const char* text, uint8_t color) {
    print_set_color(color, PRINT_COLOR_BLACK);
    print_str(text);
    print_set_color(PRINT_COLOR_WHITE, PRINT_COLOR_BLACK);
}

// ---- After starting ----

static const char* notice = NULL;

void system_update_started(struct Drive* drive) {
    struct BootState state;

    if (boot_info_has_option("trial")) {
        notice = "This is another version. Log in to keep it. If something is wrong, restart to go back.";
        print_colored("\nThis is another version. Log in to keep it. If something is wrong, restart to\n"
            "go back to the last one.\n", PRINT_COLOR_LIGHT_GREEN);
    } else if (boot_state_read(&drive->volume, &state) == FAT_OK && state.try == 0 && state.new_number != 0) {
        notice = "The new version didn't work, or nobody logged in. This is the old one again.";
        print_colored("\nThe new version didn't work, or nobody logged in. This is the old one again.\n"
            "Nothing was lost. To try the new one again, type: update\n", PRINT_COLOR_YELLOW);
    }
}

const char* system_update_notice() {
    return notice;
}

void system_update_works(struct Drive* drive) {
    struct BootState state;
    enum FatResult result = boot_state_read(&drive->volume, &state);

    notice = NULL; // it was read
    if (result == FAT_OK && state.good == running_slot() && state.new_number == 0) {
        return; // nothing new
    }
    if (result == FAT_OK && state.try != 0) {
        return; // downloaded before someone else logged in, but not tried yet
    }

    state = (struct BootState) { .good = running_slot() };
    result = boot_state_write(&drive->volume, &state);
    if (result != FAT_OK) {
        package_site_print_problem("Can't keep this version", fat_error(result));
    } else if (boot_info_has_option("trial")) {
        print_colored("This version works, and is now the normal one.\n", PRINT_COLOR_LIGHT_GREEN);
    }
}

// ---- Updating ----

static bool get_version(struct SystemVersion* system) {
    static char text[SYSTEM_FILE_SIZE];
    uint32_t size;

    print_str("Looking for a new version...");
    if (!package_site_connect()) {
        return false;
    }
    const char* problem = package_site_get_text("system.txt", text, sizeof(text), &size);
    if (problem == NULL) {
        problem = system_version_read(text, size, package_key, system);
    }
    print_erase_line();
    if (problem != NULL) {
        package_site_print_problem("Can't get the newest version", problem);
    }
    return problem == NULL;
}

static bool ask() {
    print_str("Install it? (y/n) ");

    char key = keyboard_read_char();
    print_char(key >= ' ' ? key : ' ');
    print_newline();
    return key == 'y' || key == 'Y';
}

// Write the new kernel to the disk and read it back.
static const char* download(struct FatVolume* volume, const struct SystemVersion* system, char slot) {
    static struct NewFile file;
    struct FatEntry entry;
    uint8_t hash[SHA256_SIZE];

    enum FatResult result = boot_slot_clear(volume, slot);
    if (result != FAT_OK) {
        return fat_error(result);
    }

    new_file_start(&file, volume);
    const char* problem = package_site_get_file(system->hash, system->size, &file);
    if (problem == NULL) {
        result = new_file_finish(&file, boot_slot_path(slot));
        problem = result == FAT_OK ? NULL : fat_error(result);
    }
    if (problem != NULL) {
        new_file_cancel(&file);
        return problem;
    }

    result = fat_find(volume, boot_slot_path(slot), &entry);
    if (result == FAT_OK) {
        result = package_site_hash(volume, &entry, hash);
    }
    if (result == FAT_OK && memcmp(hash, system->hash, SHA256_SIZE) != 0) {
        result = FAT_DEVICE_ERROR;
    }
    if (result == FAT_OK) {
        result = boot_slot_try(volume, slot, system->number);
    }
    return result == FAT_OK ? NULL : fat_error(result);
}

// The last version is still there, until the next update.
static void go_back(struct FatVolume* volume) {
    enum FatResult result = boot_slot_try(volume, boot_slot_other(running_slot()), 0);

    if (result == FAT_NOT_FOUND) {
        package_site_print_problem("update", "there is no other version on this disk");
    } else if (result != FAT_OK) {
        package_site_print_problem("update", fat_error(result));
    } else {
        print_str("To start the other version, type: reboot\n");
    }
}

void command_update(char* what, char* unused) {
    static struct SystemVersion system;
    struct BootState state;

    if (permissions_is_portable()) {
        package_site_print_problem("update", "only an installed Folf-OS can be updated");
        return;
    }
    if (!permissions_is_admin()) {
        package_site_print_problem("update", "only admins can update Folf-OS");
        return;
    }

    if (what != NULL && same_name(what, "back") && unused == NULL) {
        go_back(&permissions_installed_drive()->volume);
        return;
    }
    if (what != NULL) {
        print_str("Usage: update, or: update back\n");
        return;
    }

    print_str("You have " SYSTEM_TEXT "\n");
    if (!get_version(&system)) {
        return;
    }
    if (system.number <= SYSTEM_NUMBER) {
        print_str("That is the newest version\n");
        return;
    }

    struct FatVolume* volume = &permissions_installed_drive()->volume;
    enum FatResult result = boot_state_read(volume, &state);
    if (result != FAT_OK) {
        package_site_print_problem(BOOT_STATE_PATH, fat_error(result));
        return;
    }
    if (state.try != 0 && state.new_number == system.number) {
        print_str("The new version is ready. To start it, type: reboot\n");
        return;
    }

    print_str("Version ");
    print_str(system.version);
    print_str(" is available: ");
    print_str(system.about);
    print_newline();
    if (!ask()) {
        return;
    }

    print_str("Downloading...");
    const char* problem = download(volume, &system, boot_slot_other(running_slot()));
    print_erase_line();
    if (problem != NULL) {
        package_site_print_problem("Not updated", problem);
        return;
    }
    print_colored("The new version is ready. To start it, type: reboot\n", PRINT_COLOR_LIGHT_GREEN);
}
