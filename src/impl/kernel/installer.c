#include "installer.h"
#include "boot_info.h"
#include "boot_state.h"
#include "btrfs_format.h"
#include "drives.h"
#include "exfat.h"
#include "fat_parts.h"
#include "input.h"
#include "keyboard.h"
#include "login.h"
#include "other_files.h"
#include "power.h"
#include "print.h"
#include "program.h"
#include "random.h"
#include "string.h"

// How an installed disk is laid out:
//   sector 0        GRUB's first stage and the partition table
//   sector 1...     the rest of GRUB
//   sector 2048...  a FAT partition, with the kernel at /boot/kernel.a
//   and if not FAT  a second partition for everything else
// UEFI doesn't use GRUB. It starts a file from the first partition, and that has to be FAT.
// Both are always there, so the disk also works in another computer.
#define PARTITION_START 2048
#define MOST_DISKS 9 // one digit
#define MIN_DISK_SECTORS (16 * 2048) // 16 MB
#define MIN_TWO_SECTORS (256 * 2048) // for two partitions

// Only for starting. On big disks it is FAT32, because that is what UEFI promises to read.
#define STARTUP_SECTORS (64 * 2048)
#define BIG_DISK_SECTORS (16384 * 2048)
#define BIG_STARTUP_SECTORS (520 * 2048)

#define CLEAR_SECTORS 2048
#define BOOT_CODE_SIZE 440
#define LOADER_PATH "/EFI/BOOT/BOOTX64.EFI" // where UEFI looks for it
#define TYPE_UEFI 0xEF
#define TYPE_EXFAT 0x07
#define TYPE_LINUX 0x83

struct InstallFiles {
    struct BootFile boot; // GRUB's first stage
    struct BootFile core; // the rest of GRUB
    struct BootFile kernel;
    struct BootFile config; // tells GRUB what to start
    struct BootFile loader; // instead of GRUB, on computers with UEFI
};

static void print_disk(int number, struct BlockDevice* disk) {
    uint8_t data[SECTOR_SIZE];

    print_number(number + 1);
    print_str(") ");
    print_number(disk->num_sectors / 2048);
    print_str(" MB  ");
    print_str(disk->name);

    if (!disk->read(disk, 0, data)) {
        print_str("  (can't be read)");
    } else if (data[510] == 0x55 && data[511] == 0xAA) {
        print_str("  (already in use)");
    }
    print_newline();
}

// Returns NULL to cancel. Disks with USB can come and go while we wait, so the numbers are
// only for what was printed.
static struct BlockDevice* choose_disk(int* number) {
    struct BlockDevice* disks[MOST_DISKS];
    int count = drives_disk_count() < MOST_DISKS ? drives_disk_count() : MOST_DISKS;

    if (count == 0) {
        print_str("No disks found. IDE, SATA (AHCI), NVMe and USB disks are supported.\n");
        return NULL;
    }

    print_str("\nDisks:\n");
    for (int i = 0; i < count; i++) {
        disks[i] = drives_get_disk(i);
        print_disk(i, disks[i]);
    }

    while (1) {
        char line[8];

        print_str("Which disk? (q to cancel) ");
        input_read_line(line, sizeof(line));
        if (same_name(line, "q")) {
            return NULL;
        }
        if (line[0] >= '1' && line[0] < '1' + count && line[1] == '\0') {
            *number = line[0] - '1';
            return disks[*number];
        }
    }
}

enum Format {
    FORMAT_BTRFS, // the last digit that someone types, from 1
    FORMAT_EXFAT,
    FORMAT_FAT,
};

// Returns false to cancel.
static bool choose_format(const struct BlockDevice* disk, enum Format* format) {
    *format = FORMAT_FAT;
    if (disk->num_sectors < MIN_TWO_SECTORS) {
        return true;
    }

    print_str("\n1) Btrfs  has links, owners and permissions. Linux can read it\n"
        "2) exFAT  files of any size. Windows and Linux can read it\n"
        "3) FAT    files up to 4 GB. Everything can read it\n");
    while (1) {
        char line[8];

        print_str("Which format? (q to cancel) ");
        input_read_line(line, sizeof(line));
        if (same_name(line, "q")) {
            return false;
        }
        if (line[0] >= '1' && line[0] <= '3' && line[1] == '\0') {
            *format = line[0] - '1';
            return true;
        }
    }
}

static bool confirm(int number, struct BlockDevice* disk) {
    char line[8];

    print_set_color(PRINT_COLOR_LIGHT_RED, PRINT_COLOR_BLACK);
    print_str("\nEVERYTHING on this disk will be erased. This can't be undone.\n");
    print_set_color(PRINT_COLOR_WHITE, PRINT_COLOR_BLACK);
    print_disk(number, disk);
    print_str("Type ERASE to continue, or anything else to cancel: ");
    input_read_line(line, sizeof(line));

    return strcmp(line, "ERASE") == 0;
}

// Write data to a row of sectors, then read it back to check it.
static bool write_sectors(struct BlockDevice* disk, uint64_t start, const uint8_t* data, uint32_t size) {
    for (uint32_t done = 0; done < size; done += SECTOR_SIZE) {
        uint8_t sector[SECTOR_SIZE] = { 0 };
        uint8_t written[SECTOR_SIZE];
        uint64_t number = start + done / SECTOR_SIZE;

        memcpy(sector, data + done, size - done < SECTOR_SIZE ? size - done : SECTOR_SIZE);
        if (!disk->write(disk, number, sector) || !disk->read(disk, number, written)) {
            return false;
        }
        if (memcmp(sector, written, SECTOR_SIZE) != 0) {
            return false;
        }
    }

    return disk->flush(disk);
}

static bool is_same_file(struct FatVolume* volume, const struct FatEntry* entry, const struct BootFile* source) {
    struct FatFile file;
    uint8_t data[SECTOR_SIZE];
    uint32_t length;
    uint32_t done = 0;

    if (entry->size != source->size) {
        return false;
    }

    fat_open(volume, entry, &file);
    while (fat_read(&file, data, &length) == FAT_OK && length > 0) {
        if (memcmp(data, source->data + done, length) != 0) {
            return false;
        }
        done += length;
    }

    return done == source->size;
}

static bool install_file(struct FatVolume* volume, const char* path, const struct BootFile* file) {
    struct FatEntry entry;

    // read-only, so that rm can't stop Folf-OS from starting
    return fat_write_whole(volume, path, file->data, file->size) == FAT_OK
        && fat_find(volume, path, &entry) == FAT_OK
        && is_same_file(volume, &entry, file)
        && fat_set_read_only(volume, &entry, true) == FAT_OK;
}

static bool install_kernel(struct FatVolume* volume, const struct InstallFiles* files) {
    const struct BootState state = { .good = 'a' };

    return fat_make_folder(volume, "/boot") == FAT_OK
        && fat_make_folder(volume, "/boot/grub") == FAT_OK
        && install_file(volume, boot_slot_path('a'), &files->kernel)
        && install_file(volume, "/boot/grub/grub.cfg", &files->config)
        && fat_make_folder(volume, "/EFI") == FAT_OK
        && fat_make_folder(volume, "/EFI/BOOT") == FAT_OK
        && install_file(volume, LOADER_PATH, &files->loader)
        && boot_state_write(volume, &state) == FAT_OK;
}

// A secret that GRUB gives to the kernel, so that it knows which disk it was
// started from (see startup_drive.c).
static bool install_disk_id(struct FatVolume* volume, const uint8_t id[DISK_ID_SIZE]) {
    struct FatEntry entry;

    return fat_write_whole(volume, DISK_ID_PATH, id, DISK_ID_SIZE) == FAT_OK
        && fat_find(volume, DISK_ID_PATH, &entry) == FAT_OK
        && fat_set_read_only(volume, &entry, true) == FAT_OK;
}

static void add_partition(uint8_t* partition, uint8_t type, uint32_t start, uint32_t num_sectors) {
    partition[1] = 0xFE; // old-style positions, not used on modern disks
    partition[2] = 0xFF;
    partition[3] = 0xFF;
    partition[4] = type;
    partition[5] = 0xFE;
    partition[6] = 0xFF;
    partition[7] = 0xFF;
    set32(partition + 8, start);
    set32(partition + 12, num_sectors);
}

// How the disk is divided. With FAT, both volumes are the same one.
struct Layout {
    enum Format format;
    struct FatVolume* startup;
    struct FatVolume* files;
    uint32_t startup_sectors;
    uint32_t files_sectors; // 0 if there is only one partition
};

// GRUB's first stage, plus a table with the partitions.
static void make_first_sector(uint8_t data[SECTOR_SIZE], const struct BootFile* boot, const struct Layout* layout) {
    uint8_t* partition = data + 446;

    memset(data, 0, SECTOR_SIZE);
    memcpy(data, boot->data, BOOT_CODE_SIZE);

    // Some computers with UEFI only start from its own type. But other systems hide that.
    add_partition(partition, boot_info_get_screen(NULL) ? TYPE_UEFI : layout->startup->is_fat32 ? 0x0C : 0x0E,
        PARTITION_START, layout->startup_sectors);
    partition[0] = 0x80; // start from this one
    if (layout->files_sectors > 0) {
        add_partition(partition + 16, layout->format == FORMAT_BTRFS ? TYPE_LINUX : TYPE_EXFAT, PARTITION_START + layout->startup_sectors, layout->files_sectors);
    }

    data[510] = 0x55;
    data[511] = 0xAA;
}

static bool format_files(struct BlockDevice* disk, struct Layout* layout) {
    uint64_t start = PARTITION_START + (uint64_t) layout->startup_sectors;
    uint8_t ids[BTRFS_IDS_SIZE];
    uint32_t serial;

    random_bytes(ids, sizeof(ids));
    memcpy(&serial, ids, sizeof(serial));
    if (layout->format == FORMAT_EXFAT) {
        return exfat_format(disk, start, layout->files_sectors, serial) && fat_mount(layout->files, disk, start, layout->files_sectors);
    }
    return fat_clear(disk, start, CLEAR_SECTORS) // what was there could confuse other systems
        && btrfs_format(disk, start, layout->files_sectors, ids, fat_date_now())
        && other_mount(layout->files, disk, start, layout->files_sectors) && layout->files->can_write;
}

static bool format(struct BlockDevice* disk, struct Layout* layout) {

    if (!fat_format(disk, PARTITION_START, layout->startup_sectors)
        || !fat_mount(layout->startup, disk, PARTITION_START, layout->startup_sectors)) {
        return false;
    }
    return layout->files_sectors == 0 || format_files(disk, layout);
}

// Returns what went wrong, or NULL if it worked.
static const char* install_to(struct BlockDevice* disk, struct FatVolume volumes[2], enum Format format_to, const struct InstallFiles* files, const char* name, const char* password) {
    bool is_split = format_to != FORMAT_FAT;
    struct Layout layout = { .format = format_to, .startup = &volumes[0], .files = &volumes[is_split] };
    uint8_t first_sector[SECTOR_SIZE] = { 0 };
    uint8_t id[DISK_ID_SIZE];
    uint64_t space = disk->num_sectors - PARTITION_START;
    uint32_t num_sectors = space < UINT32_MAX - PARTITION_START ? space : UINT32_MAX - PARTITION_START;

    layout.startup_sectors = !is_split ? num_sectors : disk->num_sectors < BIG_DISK_SECTORS ? STARTUP_SECTORS : BIG_STARTUP_SECTORS;
    layout.files_sectors = num_sectors - layout.startup_sectors;

    // Clear the old partition table first and write the new one last, so a
    // disk that is only half done never looks ready to use.
    if (!write_sectors(disk, 0, first_sector, SECTOR_SIZE)) {
        return "can't write to the disk";
    }

    print_str("Formatting...\n");
    if (!format(disk, &layout)) {
        return "can't format the disk";
    }

    print_str("Copying Folf-OS...\n");
    random_bytes(id, sizeof(id));
    if (!install_kernel(layout.startup, files) || !install_disk_id(layout.startup, id)) {
        return "can't copy the kernel";
    }
    if (is_split && (fat_make_folder(layout.files, "/boot") != FAT_OK || !install_disk_id(layout.files, id))) {
        return "can't write to the second partition";
    }
    if (program_copy_all(layout.files) != FAT_OK) {
        return "can't copy the programs";
    }
    if (accounts_create(layout.files, name, password) != NULL) {
        return "can't make your account";
    }

    if (!fat_set_clean(layout.files)) {
        return "can't write to the disk";
    }

    print_str("Making the disk ready to start...\n");
    make_first_sector(first_sector, &files->boot, &layout);
    if (!write_sectors(disk, 1, files->core.data, files->core.size) || !write_sectors(disk, 0, first_sector, SECTOR_SIZE)) {
        return "can't write GRUB to the disk";
    }

    return NULL;
}

static const char* install(struct BlockDevice* disk, enum Format format_to, const struct InstallFiles* files, const char* name, const char* password) {
    static struct FatVolume volumes[2];

    memset(volumes, 0, sizeof(volumes));
    const char* problem = install_to(disk, volumes, format_to, files, name, password);
    other_unmount(&volumes[1]);
    return problem;
}

void installer_run() {
    struct InstallFiles files;

    if (!boot_info_find_file("boot.img", &files.boot) || files.boot.size != SECTOR_SIZE
        || !boot_info_find_file("core.img", &files.core) || files.core.size > (PARTITION_START - 1) * SECTOR_SIZE
        || !boot_info_find_file("disk.cfg", &files.config)
        || !boot_info_find_file("loader.efi", &files.loader)
        || !boot_info_find_file("kernel.bin", &files.kernel)) {
        print_str("The files needed to install are missing from the boot disc.\n");
        return;
    }

    int number;
    struct BlockDevice* disk = choose_disk(&number);
    if (disk == NULL) {
        print_str("Cancelled. No disk was changed.\n");
        return;
    }

    if (disk->num_sectors < MIN_DISK_SECTORS) {
        print_str("This disk is too small. It must be at least 16 MB.\n");
        return;
    }

    enum Format format_to;
    if (!choose_format(disk, &format_to)) {
        print_str("Cancelled. No disk was changed.\n");
        return;
    }

    char name[ACCOUNT_NAME_SIZE];
    char password[PASSWORD_SIZE];
    print_str("\nMake your account. It will be an admin.\n");
    if (!login_ask_new(name, password)) {
        print_str("Cancelled. No disk was changed.\n");
        return;
    }

    if (!confirm(number, disk)) {
        print_str("Cancelled. No disk was changed.\n");
        return;
    }

    const char* error = install(disk, format_to, &files, name, password);
    memset(password, 0, sizeof(password));
    if (error != NULL) {
        print_set_color(PRINT_COLOR_LIGHT_RED, PRINT_COLOR_BLACK);
        print_str("Install failed: ");
        print_str(error);
        print_newline();
        print_set_color(PRINT_COLOR_WHITE, PRINT_COLOR_BLACK);
        return;
    }

    print_set_color(PRINT_COLOR_LIGHT_GREEN, PRINT_COLOR_BLACK);
    print_str("Folf-OS is installed.\n");
    print_set_color(PRINT_COLOR_WHITE, PRINT_COLOR_BLACK);
    print_str("Take out the boot disc, then press any key to restart. ");
    keyboard_read_char();
    power_reboot();
}
