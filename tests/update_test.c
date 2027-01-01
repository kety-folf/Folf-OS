// Tests for replacing Folf-OS itself: whenever the power goes off, there must be
// a complete kernel to start. Runs on the build machine: make test
#include "../src/impl/kernel/boot_state.c"
#include "new_file.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

#define SECTORS 16384 // 8 MB
static uint8_t disk[SECTORS * SECTOR_SIZE];
static uint8_t saved[SECTORS * SECTOR_SIZE];
static int writes;
static int writes_left = -1; // the power goes off when this reaches 0

static bool disk_read(struct BlockDevice* device, uint64_t sector, void* data) {
    (void) device;
    CHECK(sector < SECTORS);
    memcpy(data, disk + sector * SECTOR_SIZE, SECTOR_SIZE);
    return true;
}

static bool disk_write(struct BlockDevice* device, uint64_t sector, const void* data) {
    (void) device;
    CHECK(sector < SECTORS);
    writes++;
    if (writes_left == 0) return false;
    if (writes_left > 0) writes_left--;
    memcpy(disk + sector * SECTOR_SIZE, data, SECTOR_SIZE);
    return true;
}

static bool disk_flush(struct BlockDevice* device) { (void) device; return true; }

static struct BlockDevice device = { .num_sectors = SECTORS, .read = disk_read, .write = disk_write, .flush = disk_flush };
static struct FatVolume volume;

static void restart() {
    writes_left = -1;
    CHECK(fat_mount(&volume, &device, 0, SECTORS));
}

// A kernel is its number again and again, and its size also depends on that.
static uint32_t kernel_size(int number) { return 20000 + 777 * number; }

static enum FatResult write_kernel(char slot, int number) {
    static struct NewFile file;
    new_file_start(&file, &volume);
    enum FatResult result = FAT_OK;
    for (uint32_t done = 0; done < kernel_size(number) && result == FAT_OK;) {
        uint8_t data[1460];
        uint32_t length = kernel_size(number) - done < sizeof(data) ? kernel_size(number) - done : sizeof(data);
        memset(data, number, sizeof(data));
        result = new_file_add(&file, data, length);
        done += length;
    }
    if (result == FAT_OK) result = new_file_finish(&file, boot_slot_path(slot));
    if (result != FAT_OK) new_file_cancel(&file);
    return result;
}

// The number of the kernel, or 0 if it is missing or incomplete.
static int read_kernel(char slot) {
    struct FatEntry entry;
    struct FatFile file;
    uint8_t data[SECTOR_SIZE];
    uint32_t length, total = 0;
    int number = 0;
    if (fat_find(&volume, boot_slot_path(slot), &entry) != FAT_OK) return 0;
    fat_open(&volume, &entry, &file);
    while (fat_read(&file, data, &length) == FAT_OK && length > 0) {
        if (total == 0) number = data[0];
        for (uint32_t i = 0; i < length; i++) if (data[i] != number) return 0;
        total += length;
    }
    return total == kernel_size(number) ? number : 0;
}

// What installed.cfg does. Returns the kernel that starts.
static int start(char* slot, bool* is_trial) {
    struct BootState state;
    CHECK(boot_state_read(&volume, &state) == FAT_OK);
    *is_trial = state.try != 0;
    *slot = state.try != 0 ? state.try : state.good;
    state.try = 0;
    if (*is_trial) CHECK(boot_state_write(&volume, &state) == FAT_OK);
    return read_kernel(*slot);
}

static enum FatResult update(char running, int number) {
    char slot = boot_slot_other(running);
    enum FatResult result = boot_slot_clear(&volume, slot);
    if (result == FAT_OK) result = write_kernel(slot, number);
    if (result == FAT_OK) result = boot_slot_try(&volume, slot, number);
    return result;
}

static void install() {
    struct BootState state = { .good = 'a' };
    CHECK(fat_format(&device, 0, SECTORS));
    restart();
    CHECK(fat_make_folder(&volume, "/boot") == FAT_OK);
    CHECK(write_kernel('a', 1) == FAT_OK);
    CHECK(boot_state_write(&volume, &state) == FAT_OK);
}

static void test_state() {
    install();
    for (int i = 0; i < 2 * 3 * 3; i++) {
        struct BootState state = { .good = "ab"[i % 2], .try = "\0ab"[i / 2 % 3], .new_number = (uint64_t[]) { 0, 7, 123456789012345678 }[i / 6] }, read;
        CHECK(boot_state_write(&volume, &state) == FAT_OK && boot_state_read(&volume, &read) == FAT_OK);
        CHECK(read.good == state.good && read.try == state.try && read.new_number == state.new_number);
    }
    // what GRUB itself writes, and damage
    struct FatEntry entry;
    struct BootState state;
    char text[SECTOR_SIZE];
    CHECK(fat_find(&volume, BOOT_STATE_PATH, &entry) == FAT_OK && entry.is_read_only && fat_remove(&volume, &entry) == FAT_READ_ONLY);
    memset(text, '#', sizeof(text));
    memcpy(text, "# GRUB Environment Block\nnew=12\ngood=b\ntry=\n", 44);
    CHECK(fat_rewrite_sector(&volume, &entry, (uint8_t*) text) == FAT_OK && boot_state_read(&volume, &state) == FAT_OK);
    CHECK(state.good == 'b' && state.try == 0 && state.new_number == 12);
    for (int i = 0; i < 100000; i++) {
        for (int j = 0; j < SECTOR_SIZE; j++) text[j] = "good=abtrynew\n#1\0"[rand() % 17];
        CHECK(fat_rewrite_sector(&volume, &entry, (uint8_t*) text) == FAT_OK);
        if (boot_state_read(&volume, &state) == FAT_OK) CHECK(state.good == 'a' || state.good == 'b');
    }
}

// Cut the power after each write of an update, from both slots.
static void test_power() {
    char slot;
    bool is_trial;
    int cuts = 0;

    install();
    for (int number = 2; number < 8; number++) {
        int old = start(&slot, &is_trial);
        char old_slot = slot;
        CHECK(old == number - 1 && !is_trial);
        CHECK(boot_slot_clear(&volume, slot) == FAT_NOT_ALLOWED);
        memcpy(saved, disk, sizeof(disk));

        writes = 0;
        CHECK(update(slot, number) == FAT_OK);
        int needed = writes;
        for (int i = 0; i < needed; i++) {
            memcpy(disk, saved, sizeof(disk));
            restart();
            writes_left = i;
            CHECK(update(slot, number) != FAT_OK);
            restart();
            int started = start(&slot, &is_trial);
            CHECK(started == old || (is_trial && started == number));
            // and after that, the old one again
            CHECK(start(&slot, &is_trial) == old && !is_trial && slot == old_slot);
            // a second update must work, whatever was left behind
            CHECK(update(slot, number) == FAT_OK && start(&slot, &is_trial) == number && is_trial);
            CHECK(start(&slot, &is_trial) == old && !is_trial);
            cuts++;
        }

        // now keep it, which is a single write
        memcpy(disk, saved, sizeof(disk));
        restart();
        CHECK(update(slot, number) == FAT_OK);
        CHECK(start(&slot, &is_trial) == number && is_trial);
        struct BootState state = { .good = slot };
        writes = 0;
        CHECK(boot_state_write(&volume, &state) == FAT_OK && writes == 1);
    }

    // and back to the last one
    CHECK(start(&slot, &is_trial) == 7);
    CHECK(boot_slot_try(&volume, boot_slot_other(slot), 0) == FAT_OK);
    CHECK(start(&slot, &is_trial) == 6 && is_trial);
    printf("power cuts during an update: %d\n", cuts);
}

// No room for the new one: the old one stays, and the room is free again.
static void test_full() {
    static uint8_t data[SECTOR_SIZE * 64];
    char slot, name[20];
    bool is_trial;

    install();
    int count = 0;
    enum FatResult result = FAT_OK;
    while (result == FAT_OK) {
        sprintf(name, "/fill%d", count++);
        result = fat_write_whole(&volume, name, data, sizeof(data));
    }
    CHECK(result == FAT_FULL);
    struct FatEntry entry;
    for (int round = 0; round < 50; round++) CHECK(update('a', 30) == FAT_FULL);
    restart();
    CHECK(start(&slot, &is_trial) == 1 && slot == 'a' && !is_trial);
    for (int i = 0; i < 3; i++) {
        sprintf(name, "/fill%d", i);
        CHECK(fat_find(&volume, name, &entry) == FAT_OK && fat_remove(&volume, &entry) == FAT_OK);
    }
    CHECK(update('a', 30) == FAT_OK && start(&slot, &is_trial) == 30 && is_trial);
}

int main() {
    test_state();
    test_full();
    test_power();
    printf("updates: all tests passed\n");
    return 0;
}
