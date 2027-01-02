#include "disk_call.h"
#include "btrfs_format.h"
#include "drive_check.h"
#include "drives.h"
#include "exfat.h"
#include "fat_parts.h"
#include "memory.h"
#include "open_files.h"
#include "other_files.h"
#include "partition_table.h"
#include "permissions.h"
#include "random.h"
#include "shared_files.h"
#include "string.h"
#include "tasks.h"
#include "user_memory.h"

#include <stddef.h>

#define WRITES_PER_TURN 16 // then others can run
#define SERIAL_FAT16 39 // places in the first sector
#define SERIAL_FAT32 67
#define COPY_FAT32 6 // the sector with a copy of the first one

static void copy_text(char* to, const char* from, size_t size) {
    size_t length = strlen(from);

    length = length < size - 1 ? length : size - 1;
    memcpy(to, from, length);
    to[length] = '\0';
}

static struct Drive* find_drive(const struct BlockDevice* disk, uint64_t start) {
    for (int i = 0; i < drives_count(); i++) {
        struct Drive* drive = drives_get(i);

        if (drive->volume.device == disk && drive->start == start) {
            return drive;
        }
    }

    struct Drive* hidden = drives_get_hidden();
    return hidden != NULL && hidden->volume.device == disk && hidden->start == start ? hidden : NULL;
}

// Does Folf-OS need this drive? On exFAT and Btrfs it has two.
static bool is_system(const struct Drive* drive) {
    return drive == permissions_installed_drive() || drive == drives_get_hidden();
}

static bool has_system(const struct BlockDevice* disk) {
    return permissions_installed_drive() != NULL && permissions_installed_drive()->volume.device == disk;
}

// ---- What is there ----

static void add_part(struct DiskDetails* details, const struct BlockDevice* disk, uint64_t start, uint64_t num_sectors, const char* type) {
    struct DiskPart* part = &details->parts[details->num_parts];
    const struct Drive* drive = type != NULL ? find_drive(disk, start) : NULL;

    if (details->num_parts == DISK_MOST_PARTS) {
        return;
    }
    details->num_parts++;
    part->start = start;
    part->num_sectors = num_sectors;
    part->is_free = type == NULL;
    if (drive != NULL) {
        const struct FatVolume* volume = &drive->volume;

        part->is_system = is_system(drive);
        details->needs_check[details->num_parts - 1] = volume->stays_dirty;
        copy_text(part->drive, drive->name, sizeof(part->drive));
        type = volume->other != NULL ? volume->other->name : volume->is_exfat ? "exFAT" : volume->is_fat32 ? "FAT32" : "FAT16";
    }
    copy_text(part->files, type != NULL ? type : "", sizeof(part->files));
}

// The place between two partitions, if it is big enough for a drive.
static void add_free(struct DiskDetails* details, const struct BlockDevice* disk, uint64_t start, uint64_t end) {
    start = (start + PARTITION_ALIGN - 1) / PARTITION_ALIGN * PARTITION_ALIGN;
    if (start < end && end - start >= FAT_MIN_SECTORS) {
        add_part(details, disk, start, end - start, NULL);
    }
}

static void add_parts(struct DiskDetails* details, const struct BlockDevice* disk, const struct PartitionTable* table) {
    uint64_t end = table->start;

    details->table = table->kind;
    details->is_damaged = table->is_damaged;
    details->room = table->room;
    for (uint32_t i = 0; i < table->count; i++) {
        const struct Partition* part = &table->parts[i];

        if (!table->is_damaged) {
            add_free(details, disk, end, part->start);
        }
        add_part(details, disk, part->start, part->num_sectors, part->type);
        end = part->start + part->num_sectors > end ? part->start + part->num_sectors : end;
    }
    if (table->kind != TABLE_NONE && !table->is_damaged) {
        add_free(details, disk, end, table->end);
    }
}

int64_t disk_call_get(uint64_t number, uint64_t address, uint64_t size) {
    if (size > sizeof(struct DiskDetails)) {
        return PROBLEM_BAD_CALL; // the program is newer than this Folf-OS
    }
    if (!user_memory_check(address, size, true)) {
        return PROBLEM_BAD_ADDRESS;
    }
    if (number >= (uint64_t) drives_disk_count()) {
        return 0;
    }

    struct BlockDevice* disk = drives_get_disk(number);
    struct DiskDetails* details = memory_alloc(sizeof(*details));
    struct PartitionTable* table = memory_alloc(sizeof(*table));
    int64_t result = PROBLEM_NO_MEMORY;
    if (details != NULL && table != NULL) {
        memset(details, 0, sizeof(*details));
        details->id = drives_get_disk_id(number);
        details->num_sectors = disk->num_sectors;
        details->is_system = has_system(disk);
        copy_text(details->name, disk->name, sizeof(details->name));
        if (find_drive(disk, 0) != NULL) {
            add_part(details, disk, 0, disk->num_sectors, "");
        } else if (partition_table_read(disk, table)) {
            add_parts(details, disk, table);
        }
        memcpy((void*) address, details, size);
        result = 1;
    }
    memory_free(details);
    memory_free(table);
    return result;
}

// ---- Changing it ----

// Only one change at a time. It writes through this device, which lets others run meanwhile.
static bool is_busy = false;
static struct BlockDevice* target;
static uint32_t num_writes;

static bool patient_read(struct BlockDevice* device, uint64_t sector, void* data) {
    (void) device;
    return target->read(target, sector, data);
}

static bool patient_write_many(struct BlockDevice* device, uint64_t sector, uint32_t count, const void* data) {
    (void) device;
    if (++num_writes % WRITES_PER_TURN == 0) {
        tasks_yield();
    }
    return target->write_many != NULL && count > 1 ? target->write_many(target, sector, count, data) : count == 1 && target->write(target, sector, data);
}

static bool patient_write(struct BlockDevice* device, uint64_t sector, const void* data) {
    return patient_write_many(device, sector, 1, data);
}

static bool patient_flush(struct BlockDevice* device) {
    (void) device;
    return target->flush(target);
}

static struct BlockDevice make_patient(struct BlockDevice* disk) {
    target = disk;
    return (struct BlockDevice) {
        .num_sectors = disk->num_sectors,
        .read = patient_read,
        .write = patient_write,
        .write_many = disk->write_many != NULL ? patient_write_many : NULL,
        .flush = patient_flush,
    };
}

// Other systems tell drives apart by this number.
static bool set_serial(struct BlockDevice* disk, uint64_t start, bool is_fat32) {
    uint8_t data[SECTOR_SIZE];

    for (uint64_t sector = is_fat32 ? COPY_FAT32 : 0;; sector = 0) {
        if (!disk->read(disk, start + sector, data)) {
            return false;
        }
        random_bytes(data + (is_fat32 ? SERIAL_FAT32 : SERIAL_FAT16), 4);
        if (!disk->write(disk, start + sector, data)) {
            return false;
        }
        if (sector == 0) {
            return disk->flush(disk);
        }
    }
}

static enum PartitionFiles files_for(const struct DiskChange* change) {
    return change->files == DISK_BTRFS ? PARTITION_LINUX : change->files == DISK_EXFAT ? PARTITION_EXFAT : change->num_sectors > FAT16_MOST_SECTORS ? PARTITION_FAT32 : PARTITION_FAT16;
}

static bool format(struct BlockDevice* disk, const struct DiskChange* change) {
    uint64_t clear = change->num_sectors < PARTITION_ALIGN ? change->num_sectors : PARTITION_ALIGN;
    uint32_t serial;

    // traces of another file system could confuse others
    if (!fat_clear(disk, change->start, clear)) {
        return false;
    }
    if (change->files == DISK_EXFAT) {
        random_bytes((uint8_t*) &serial, sizeof(serial));
        return exfat_format(disk, change->start, change->num_sectors, serial);
    }
    if (change->files == DISK_BTRFS) {
        uint8_t ids[BTRFS_IDS_SIZE];

        random_bytes(ids, sizeof(ids));
        return btrfs_format(disk, change->start, change->num_sectors, ids, fat_date_now());
    }
    return fat_format(disk, change->start, change->num_sectors) && set_serial(disk, change->start, files_for(change) == PARTITION_FAT32);
}

static int64_t change_disk(struct BlockDevice* real, const struct DiskChange* change) {
    struct BlockDevice patient = make_patient(real);
    struct BlockDevice* disk = &patient;
    bool is_done = false;

    switch (change->action) {
        case DISK_ERASE:
            is_done = partition_table_create(disk, change->table == DISK_GPT ? TABLE_GPT : TABLE_MBR);
            return is_done ? 0 : -FAT_DEVICE_ERROR;
        case DISK_ADD:
            // it isn't in the table until it can be used
            is_done = format(disk, change) && partition_table_add(disk, change->start, change->num_sectors, files_for(change));
            break;
        case DISK_FORMAT:
            is_done = format(disk, change) && (change->start == 0 || partition_table_set_files(disk, change->start, change->num_sectors, files_for(change)));
            break;
        case DISK_REMOVE:
            is_done = partition_table_remove(disk, change->start, change->num_sectors);
            break;
    }
    return is_done ? 0 : -FAT_DEVICE_ERROR;
}

// Is this really there, and may it be changed? Nothing is written before all of this is sure.
static int64_t check_change(struct BlockDevice* disk, const struct DiskChange* change, struct PartitionTable* table) {
    bool is_known = false;

    if (change->action > DISK_REMOVE || (change->action == DISK_ERASE && change->table != DISK_MBR && change->table != DISK_GPT)) {
        return PROBLEM_BAD_CALL;
    }
    if (change->action == DISK_ERASE) {
        if (disk->num_sectors < FAT_MIN_SECTORS + 2 * PARTITION_ALIGN) {
            return -FAT_FULL;
        }
        return has_system(disk) ? -FAT_NOT_ALLOWED : 0;
    }

    if (change->action != DISK_REMOVE) {
        if (change->files > DISK_BTRFS) {
            return PROBLEM_BAD_CALL;
        }
        if (change->num_sectors < (change->files == DISK_BTRFS ? BTRFS_MIN_SECTORS : FAT_MIN_SECTORS)) {
            return -FAT_FULL;
        }
        if (change->files == DISK_FAT && change->num_sectors > UINT32_MAX) {
            return -FAT_TOO_BIG;
        }
    }

    const struct Drive* drive = find_drive(disk, change->start);
    if (drive != NULL && is_system(drive)) {
        return -FAT_NOT_ALLOWED;
    }
    if (find_drive(disk, 0) != NULL) { // it has no table
        is_known = change->action == DISK_FORMAT && change->start == 0 && change->num_sectors == disk->num_sectors;
        return is_known ? 0 : PROBLEM_BAD_PATH;
    }
    if (!partition_table_read(disk, table)) {
        return -FAT_DEVICE_ERROR;
    }
    if (table->kind == TABLE_NONE || table->is_damaged) {
        return PROBLEM_BAD_PATH;
    }
    if (change->action == DISK_ADD) {
        if (table->room == 0) {
            return -FAT_FULL;
        }
        return partition_table_is_free(table, change->start, change->num_sectors) ? 0 : PROBLEM_BAD_PATH;
    }
    for (uint32_t i = 0; i < table->count; i++) {
        is_known |= table->parts[i].start == change->start && table->parts[i].num_sectors == change->num_sectors;
    }
    return is_known ? 0 : PROBLEM_BAD_PATH;
}

// The drives that will be gone: all of the disk, or only this part.
static struct Drive* next_drive(const struct BlockDevice* disk, const struct DiskChange* change, int* number) {
    while (*number < drives_count()) {
        struct Drive* drive = drives_get((*number)++);

        if (drive->volume.device == disk && (change->action == DISK_ERASE || drive->start == change->start)) {
            return drive;
        }
    }
    return NULL;
}

// Get what a program wants, and the disk. Returns 0 or a problem.
static int64_t start_change(uint64_t address, struct DiskChange* change, struct BlockDevice** disk) {
    if (!user_memory_check(address, sizeof(*change), false)) {
        return PROBLEM_BAD_ADDRESS;
    }
    memcpy(change, (const void*) address, sizeof(*change)); // it can't change any more
    if (!permissions_is_admin()) {
        return -FAT_NOT_ALLOWED;
    }
    *disk = NULL;
    for (int i = 0; i < drives_disk_count(); i++) {
        *disk = drives_get_disk_id(i) == change->id ? drives_get_disk(i) : *disk;
    }
    return *disk == NULL ? PROBLEM_BAD_PATH : is_busy ? PROBLEM_IN_USE : 0;
}

static bool is_drive_used(const struct Drive* drive) {
    return shared_files_is_drive_used(drive) || open_files_is_drive_used(drive);
}

int64_t disk_call_change(uint64_t address, uint64_t size) {
    struct DiskChange change;
    struct BlockDevice* disk;
    struct Drive* drive;
    int64_t result;

    if (size != sizeof(change)) {
        return PROBLEM_BAD_CALL;
    }
    result = start_change(address, &change, &disk);
    if (result != 0) {
        return result;
    }

    struct PartitionTable* table = memory_alloc(sizeof(*table));
    if (table == NULL) {
        return PROBLEM_NO_MEMORY;
    }
    result = check_change(disk, &change, table);
    memory_free(table);
    for (int i = 0; result == 0 && (drive = next_drive(disk, &change, &i)) != NULL;) {
        if (is_drive_used(drive)) {
            result = PROBLEM_IN_USE;
        }
    }
    if (result != 0) {
        return result;
    }

    // from here, nobody else can get to this part of the disk
    is_busy = true;
    for (int i = 0; (drive = next_drive(disk, &change, &i)) != NULL; i = 0) {
        drives_remove(drive);
    }
    result = change_disk(disk, &change);

    // if it didn't work, the old files may still be there
    if (change.action == DISK_ADD || change.action == DISK_FORMAT || (change.action == DISK_REMOVE && result != 0)) {
        drives_add_part(disk, change.start, change.num_sectors);
    }
    is_busy = false;
    return result;
}

// ---- Checking ----

static bool let_others_run() {
    tasks_yield();
    return !tasks_current()->is_stop_wanted;
}

static int64_t check_drive(struct BlockDevice* real, const struct DiskChange* change, struct DriveReport* report) {
    struct BlockDevice patient = make_patient(real);
    struct FatVolume* volume = memory_alloc(sizeof(*volume));
    enum FatResult result = FAT_DEVICE_ERROR;

    if (volume == NULL) {
        return PROBLEM_NO_MEMORY;
    }
    if (fat_mount(volume, &patient, change->start, change->num_sectors)) {
        result = drive_check(volume, change->action == DISK_REPAIR, let_others_run, report);
    }
    memory_free(volume);
    return result == FAT_FULL ? PROBLEM_NO_MEMORY : -(int64_t) result;
}

int64_t disk_call_check(uint64_t change_address, uint64_t report_address, uint64_t report_size) {
    struct DriveReport report = { .files = 0 };
    struct DiskChange change;
    struct BlockDevice* disk;
    int64_t result;

    if (report_size > sizeof(report)) {
        return PROBLEM_BAD_CALL;
    }
    if (!user_memory_check(report_address, report_size, true)) {
        return PROBLEM_BAD_ADDRESS;
    }
    result = start_change(change_address, &change, &disk);
    if (result != 0) {
        return result;
    }

    struct Drive* drive = find_drive(disk, change.start);
    if (change.action < DISK_CHECK || change.action > DISK_CHECK_LATER) {
        return PROBLEM_BAD_CALL;
    }
    if (drive == NULL || drive->num_sectors != change.num_sectors) {
        return PROBLEM_BAD_PATH;
    }
    if (drive->volume.other != NULL) {
        return -FAT_READ_ONLY;
    }
    if (change.action == DISK_CHECK_LATER) {
        drive->volume.stays_dirty = true; // what the next start looks at
        return fat_set_dirty(&drive->volume) ? 0 : -FAT_DEVICE_ERROR;
    }
    if (is_system(drive)) {
        return -FAT_NOT_ALLOWED;
    }
    if (is_drive_used(drive)) {
        return PROBLEM_IN_USE;
    }

    is_busy = true;
    drives_remove(drive);
    result = check_drive(disk, &change, &report);
    drives_add_part(disk, change.start, change.num_sectors);
    is_busy = false;
    memcpy((void*) report_address, &report, report_size);
    return result;
}
