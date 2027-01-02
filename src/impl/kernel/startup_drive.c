#include "startup_drive.h"
#include "boot_state.h"
#include "installer.h"
#include "string.h"

#include <stddef.h>

static bool has_disk_id(struct FatVolume* volume, const struct BootFile* id) {
    struct FatEntry entry;
    struct FatFile file;
    uint8_t data[SECTOR_SIZE];
    uint32_t length;

    // Folf-OS is never on a drive that it can't write to
    if (volume->other != NULL || fat_find(volume, DISK_ID_PATH, &entry) != FAT_OK || entry.is_folder || entry.size != DISK_ID_SIZE) {
        return false;
    }

    fat_open(volume, &entry, &file);
    return fat_read(&file, data, &length) == FAT_OK && length == DISK_ID_SIZE && memcmp(data, id->data, DISK_ID_SIZE) == 0;
}

static bool can_start(struct FatVolume* volume) {
    struct FatEntry entry;

    return fat_find(volume, BOOT_STATE_PATH, &entry) == FAT_OK;
}

bool startup_drive_find(const struct BootFile* id, struct Drive** startup, struct Drive** installed) {
    *startup = NULL;
    *installed = NULL;
    if (id->size != DISK_ID_SIZE) {
        return false;
    }

    for (int i = 1; i < drives_count() && *startup == NULL; i++) {
        struct Drive* drive = drives_get(i);

        if (has_disk_id(&drive->volume, id) && can_start(&drive->volume)) {
            *startup = drive;
        }
    }
    if (*startup == NULL) {
        return false;
    }

    *installed = *startup;
    for (int i = 1; i < drives_count(); i++) {
        struct Drive* drive = drives_get(i);

        // both are made together, so they are on the same disk
        if (drive != *startup && drive->volume.device == (*startup)->volume.device && has_disk_id(&drive->volume, id)) {
            *installed = drive;
        }
    }
    return true;
}
