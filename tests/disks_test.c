// Tests for partitions, formatting and the system calls of the Disks program, with pretend
// disks. Runs on the build machine: make test
// With the name of a folder, it also saves disks there, to check them with other systems.
#include "ahci.h"
#include "ata.h"
#include "btrfs_format.h"
#include "disk_call.h"
#include "drive_check.h"
#include "drives.h"
#include "exfat.h"
#include "memory.h"
#include "nvme.h"
#include "open_files.h"
#include "other_files.h"
#include "partition_table.h"
#include "permissions.h"
#include "random.h"
#include "shared_files.h"
#include "tasks.h"
#include "user_memory.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

char* strcpy(char* to, const char* from);
int ftruncate(int file, long size);

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

// Drives that were removed stay in memory on purpose (see drives.h).
const char* __asan_default_options() { return "detect_leaks=0"; }

// ---- Two pretend disks ----

struct Fake {
    uint8_t* data;
    uint64_t allowed_start, allowed_end; // writing anywhere else is a mistake
    bool may_write_table;
};
static struct Fake fakes[2];
static struct BlockDevice* real[2];
static int64_t writes_left = -1; // -1 never fails
static uint64_t num_writes;
static int num_yields;
static void (*on_yield)();

static void check_place(struct BlockDevice* device, uint64_t sector) {
    struct Fake* fake = &fakes[device->id];
    CHECK(sector < device->num_sectors);
    bool is_table = sector < 34 || sector >= device->num_sectors - 33;
    CHECK((fake->may_write_table && is_table) || (sector >= fake->allowed_start && sector < fake->allowed_end));
}
static bool read_many(struct BlockDevice* device, uint64_t sector, uint32_t count, void* data) {
    if (sector >= device->num_sectors || count > device->num_sectors - sector) return false;
    memcpy(data, fakes[device->id].data + sector * 512, count * 512ull);
    return true;
}
static bool read_one(struct BlockDevice* device, uint64_t sector, void* data) { return read_many(device, sector, 1, data); }
static bool write_one(struct BlockDevice* device, uint64_t sector, const void* data) {
    check_place(device, sector);
    num_writes++;
    if (writes_left == 0) return false;
    if (writes_left > 0) writes_left--;
    memcpy(fakes[device->id].data + sector * 512, data, 512);
    return true;
}
static bool write_many(struct BlockDevice* device, uint64_t sector, uint32_t count, const void* data) {
    CHECK(count <= BLOCK_MOST_SECTORS);
    for (uint32_t i = 0; i < count; i++) if (!write_one(device, sector + i, (const uint8_t*) data + i * 512)) return false;
    return true;
}
static bool flush(struct BlockDevice* device) { (void) device; return writes_left != 0; }

static uint64_t sizes[2];
static void new_disk(int number, uint64_t sectors) {
    struct Fake* fake = &fakes[number];
    if (fake->data != NULL) munmap(fake->data, sizes[number] * 512);
    sizes[number] = sectors;
    fake->data = mmap(NULL, sectors * 512, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    CHECK(fake->data != MAP_FAILED);
    *fake = (struct Fake) { .data = fake->data, .allowed_end = sectors, .may_write_table = true };
}

int ata_find_disks(struct BlockDevice disks[ATA_MAX_DISKS]) {
    for (int i = 0; i < 2; i++) {
        disks[i] = (struct BlockDevice) { .num_sectors = sizes[i], .id = i, .read = read_one, .read_many = read_many, .write = write_one, .flush = flush };
        disks[i].write_many = i == 1 ? write_many : NULL;
        strcpy(disks[i].name, i == 0 ? "First Disk" : "Second Disk");
        real[i] = &disks[i];
    }
    return 2;
}
int ahci_find_disks(struct BlockDevice* disks, int room) { (void) disks; (void) room; return 0; }
int nvme_find_disks(struct BlockDevice* disks, int room) { (void) disks; (void) room; return 0; }

// ---- The rest of the kernel ----

static int pieces;
void crash(const char* text) { printf("%s\n", text); exit(1); }
uint64_t clock_ms() { return 1234567890000; }
bool user_memory_hold(uint64_t address, uint64_t size, bool can_write) { (void) address; (void) size; (void) can_write; return true; }
void user_memory_let_go() { }
void* memory_alloc(size_t size) { pieces++; return calloc(1, size); }
void memory_free(void* memory) { pieces -= memory != NULL; free(memory); }
void* pages_alloc(uint64_t count) { return calloc(count, 4096); }
uint64_t pages_total() { return 1000000; }
uint64_t pages_available_for_kernel() { return 900000; }
void random_bytes(uint8_t* data, size_t size) { while (size-- > 0) *data++ = rand(); }
void tasks_yield() { num_yields++; if (on_yield != NULL) on_yield(); }
bool user_memory_check(uint64_t address, uint64_t size, bool is_written) { (void) size; (void) is_written; return address != 0; }
static struct Drive* installed;
static bool is_admin = true;
struct Drive* permissions_installed_drive() { return installed; }
bool permissions_is_admin() { return is_admin; }
static struct Task task;
struct Task* tasks_current() { return &task; }
static const struct Drive* shared_drive;
static const struct Drive* open_drive;
bool shared_files_is_drive_used(const struct Drive* drive) { return drive == shared_drive; }
bool open_files_is_drive_used(const struct Drive* drive) { return drive == open_drive; }

// ---- Helpers ----

static struct DiskDetails now;
static const struct DiskDetails* look(int number) {
    memset(&now, 0xAA, sizeof(now));
    CHECK(disk_call_get(number, (uint64_t) &now, sizeof(now)) == 1);
    return &now;
}
static int64_t change(int number, enum DiskAction action, uint64_t start, uint64_t count, enum DiskFiles files, enum DiskTable table) {
    struct DiskChange change = { .id = look(number)->id, .action = action, .start = start, .num_sectors = count, .files = files, .table = table };
    return disk_call_change((uint64_t) &change, sizeof(change));
}
static int64_t erase(int number, enum DiskTable table) { return change(number, DISK_ERASE, 0, 0, 0, table); }
static int64_t add(int number, uint64_t start, uint64_t count, enum DiskFiles files) { return change(number, DISK_ADD, start, count, files, 0); }
static int64_t format(int number, uint64_t start, uint64_t count, enum DiskFiles files) { return change(number, DISK_FORMAT, start, count, files, 0); }
static int64_t take_away(int number, uint64_t start, uint64_t count) { return change(number, DISK_REMOVE, start, count, 0, 0); }

static void expect_part(int number, uint64_t start, uint64_t count, const char* drive, const char* files) {
    const struct DiskPart* part = &now.parts[number];
    if (part->start != start || part->num_sectors != count || strcmp(part->drive, drive) != 0 || strcmp(part->files, files) != 0 || part->is_free != (files[0] == '\0')) {
        printf("part %d is %lu %lu \"%s\" \"%s\"\n", number, (unsigned long) part->start, (unsigned long) part->num_sectors, part->drive, part->files);
        CHECK(!"the part");
    }
}

static void write_file(const char* drive_name, const char* path, uint32_t size) {
    struct Drive* drive = drives_find(drive_name);
    CHECK(drive != NULL);
    struct FatFile file;
    uint8_t data[512];
    fat_create(&drive->volume, &file);
    for (uint32_t i = 0; i < size; i += 512) {
        for (int j = 0; j < 512; j++) data[j] = (i / 512 * 7 + j) & 0xFF;
        CHECK(fat_write(&file, data, size - i < 512 ? size - i : 512) == FAT_OK);
    }
    CHECK(fat_finish(&file, path) == FAT_OK);
}
static bool has_file(const char* drive_name, const char* path) {
    struct Drive* drive = drives_find(drive_name);
    struct FatEntry entry;
    return drive != NULL && fat_find(&drive->volume, path, &entry) == FAT_OK;
}

static const char* folder;
static void save(int number, const char* name) {
    if (folder == NULL) return;
    char path[300];
    snprintf(path, sizeof(path), "%s/%s.img", folder, name);
    FILE* file = fopen(path, "wb");
    CHECK(file != NULL);
    static const uint8_t zeros[65536];
    for (uint64_t i = 0; i < sizes[number] * 512; i += 65536) { // with holes, so that big ones fit
        size_t size = sizes[number] * 512 - i < 65536 ? sizes[number] * 512 - i : 65536;
        if (memcmp(fakes[number].data + i, zeros, size) != 0) { fseeko(file, i, SEEK_SET); CHECK(fwrite(fakes[number].data + i, size, 1, file) == 1); }
    }
    CHECK(fflush(file) == 0 && ftruncate(fileno(file), sizes[number] * 512) == 0);
    fclose(file);
}

// ---- Tests ----

#define MB 2048ull

static void restart() {
    installed = NULL;
    static bool is_first = true;
    if (!is_first) for (int i = 0; i < 2; i++) { real[i]->num_sectors = drives_get_disk(i)->num_sectors = sizes[i]; }
    is_first = false;
    drives_init();
    CHECK(drives_disk_count() == 2);
}

// The cache would still know an old disk. Reading real sectors through a new one is enough.
static void start_with(uint64_t first, uint64_t second) {
    while (drives_disk_count() > 0) drives_remove_disk(real[drives_disk_count() - 1]);
    new_disk(0, first);
    new_disk(1, second);
    static struct BlockDevice disks[ATA_MAX_DISKS];
    ata_find_disks(disks);
    CHECK(drives_add_disk(&disks[0]) && drives_add_disk(&disks[1]));
}

static void test_mbr() {
    start_with(100 * MB, 3000 * MB);
    CHECK(look(0)->table == DISK_NO_TABLE && now.num_parts == 0 && strcmp(now.name, "First Disk") == 0 && now.num_sectors == 100 * MB);
    CHECK(add(0, MB, 10 * MB, DISK_FAT) == PROBLEM_BAD_PATH); // no table yet
    fakes[0].allowed_end = 0; // these are refused before anything is written
    fakes[0].may_write_table = false;
    CHECK(format(0, 0, 100 * MB, DISK_FAT) == PROBLEM_BAD_PATH && erase(0, DISK_NO_TABLE) == PROBLEM_BAD_CALL && erase(0, 7) == PROBLEM_BAD_CALL);
    fakes[0].allowed_end = 100 * MB;
    memset(fakes[0].data, 0xFF, 100 * 512 * MB);
    CHECK(erase(0, DISK_MBR) == 0);
    CHECK(look(0)->table == DISK_MBR && now.num_parts == 1 && now.room == 4);
    expect_part(0, MB, 99 * MB, "", "");

    uint64_t used = 0;
    for (uint32_t i = 0; i < 4 * 1024; i++) used += fakes[0].data[i];
    CHECK(used > 0 && fakes[0].data[MB * 512 - 1] == 0 && fakes[0].data[MB * 512] == 0xFF && fakes[0].data[100 * MB * 512 - 1] == 0);

    fakes[0].may_write_table = true;
    fakes[0].allowed_start = 21 * MB; fakes[0].allowed_end = 61 * MB;
    CHECK(add(0, 21 * MB, 40 * MB, DISK_EXFAT) == 0);
    look(0);
    CHECK(now.num_parts == 3 && now.room == 3);
    expect_part(0, MB, 20 * MB, "", "");
    expect_part(1, 21 * MB, 40 * MB, "usb0", "exFAT");
    expect_part(2, 61 * MB, 39 * MB, "", "");
    write_file("usb0", "/Hello there.txt", 100000);

    // not over another one, outside, too small, or too early
    fakes[0].allowed_end = 0; fakes[0].may_write_table = false;
    CHECK(add(0, 20 * MB, 5 * MB, DISK_FAT) == PROBLEM_BAD_PATH && add(0, 60 * MB, 5 * MB, DISK_FAT) == PROBLEM_BAD_PATH && add(0, 30 * MB, 5 * MB, DISK_FAT) == PROBLEM_BAD_PATH);
    CHECK(add(0, 10 * MB, 90 * MB, DISK_FAT) == PROBLEM_BAD_PATH && add(0, 61 * MB, 39 * MB + 1, DISK_FAT) == PROBLEM_BAD_PATH && add(0, 61 * MB, UINT64_MAX, DISK_EXFAT) == PROBLEM_BAD_PATH);
    CHECK(add(0, MB - 1, 10 * MB, DISK_FAT) == PROBLEM_BAD_PATH && add(0, 0, 10 * MB, DISK_FAT) == PROBLEM_BAD_PATH && add(0, 61 * MB, 4 * MB - 1, DISK_FAT) == -FAT_FULL);
    CHECK(add(0, 61 * MB, 10 * MB, 3) == PROBLEM_BAD_CALL && add(0, 61 * MB, 30 * MB, DISK_BTRFS) == -FAT_FULL && change(0, 4, 21 * MB, 40 * MB, 0, 0) == PROBLEM_BAD_CALL);
    CHECK(format(0, 21 * MB, 39 * MB, DISK_FAT) == PROBLEM_BAD_PATH && take_away(0, 21 * MB, 41 * MB) == PROBLEM_BAD_PATH && take_away(0, 22 * MB, 40 * MB) == PROBLEM_BAD_PATH);
    CHECK(has_file("usb0", "/hello there.txt"));

    fakes[0].may_write_table = true; fakes[0].allowed_start = MB; fakes[0].allowed_end = 5 * MB;
    CHECK(add(0, MB, 4 * MB, DISK_FAT) == 0);
    fakes[0].allowed_start = 61 * MB; fakes[0].allowed_end = 100 * MB;
    CHECK(add(0, 61 * MB, 4 * MB, DISK_EXFAT) == 0 && add(0, 70 * MB, 30 * MB, DISK_FAT) == 0);
    look(0);
    CHECK(now.room == 0 && now.num_parts == 6);
    expect_part(0, MB, 4 * MB, "usb1", "FAT16");
    expect_part(1, 5 * MB, 16 * MB, "", "");
    expect_part(3, 61 * MB, 4 * MB, "usb2", "exFAT");
    expect_part(4, 65 * MB, 5 * MB, "", "");
    expect_part(5, 70 * MB, 30 * MB, "usb3", "FAT16");
    CHECK(add(0, 5 * MB, 5 * MB, DISK_FAT) == -FAT_FULL); // only four fit
    CHECK(has_file("usb0", "/hello there.txt"));
    fakes[0].allowed_start = MB;
    write_file("usb1", "/a.txt", 3000); write_file("usb2", "/b.txt", 3000); write_file("usb3", "/c.txt", 3000);
    save(0, "mbr");

    // formatting one leaves the others alone
    fakes[0].allowed_start = MB; fakes[0].allowed_end = 5 * MB;
    CHECK(format(0, MB, 4 * MB, DISK_EXFAT) == 0);
    look(0);
    expect_part(0, MB, 4 * MB, "usb1", "exFAT");
    CHECK(!has_file("usb1", "/a.txt") && has_file("usb0", "/Hello there.txt") && has_file("usb2", "/b.txt") && has_file("usb3", "/c.txt"));
    CHECK(fakes[0].data[446 + 16 + 4] == 0x07 && fakes[0].data[510] == 0x55);

    fakes[0].allowed_end = 0;
    CHECK(take_away(0, 21 * MB, 40 * MB) == 0);
    look(0);
    CHECK(now.room == 1 && now.num_parts == 5 && drives_find("usb0") == NULL && has_file("usb3", "/c.txt"));
    expect_part(1, 5 * MB, 56 * MB, "", "");
    fakes[0].allowed_end = 100 * MB;
}

// Btrfs next to others, with both kinds of table
static void test_btrfs() {
    for (int table = DISK_MBR; table <= DISK_GPT; table++) {
        start_with(100 * MB, 1000 * MB);
        CHECK(erase(1, table) == 0 && add(1, MB, 200 * MB, DISK_BTRFS) == 0 && add(1, 201 * MB, 300 * MB, DISK_EXFAT) == 0);
        CHECK(add(1, 501 * MB, BTRFS_MIN_SECTORS - 1, DISK_BTRFS) == -FAT_FULL && add(1, 501 * MB, BTRFS_MIN_SECTORS, DISK_BTRFS) == 0);
        look(1);
        expect_part(0, MB, 200 * MB, "usb0", "Btrfs");
        expect_part(1, 201 * MB, 300 * MB, "usb1", "exFAT");
        expect_part(2, 501 * MB, BTRFS_MIN_SECTORS, "usb2", "Btrfs");
        write_file("usb0", "/One.txt", 200000); write_file("usb1", "/Two.txt", 200000); write_file("usb2", "/Three.txt", 200000);

        // the other way around, and back
        CHECK(format(1, 201 * MB, 300 * MB, DISK_BTRFS) == 0 && format(1, MB, 200 * MB, DISK_FAT) == 0 && format(1, MB, 200 * MB, DISK_BTRFS) == 0);
        look(1);
        expect_part(0, MB, 200 * MB, "usb0", "Btrfs");
        expect_part(1, 201 * MB, 300 * MB, "usb1", "Btrfs");
        CHECK(!has_file("usb0", "/One.txt") && !has_file("usb1", "/Two.txt"));
        if (table == DISK_MBR) CHECK(fakes[1].data[446 + 4] == 0x83 && fakes[1].data[446 + 16 + 4] == 0x83);
        save(1, table == DISK_MBR ? "btrfs_mbr" : "btrfs_gpt");
    }

    // If it stops anywhere, a drive is only found if it is the whole old one or the whole new one.
    // Each header has 8 sectors, and the first one is cleared and written last.
    uint8_t ids[BTRFS_IDS_SIZE] = { 1 };
    struct FatVolume volume;
    new_disk(1, 200 * MB);
    struct BlockDevice device = { .id = 1, .num_sectors = 200 * MB, .read = read_one, .read_many = read_many, .write = write_one, .write_many = write_many, .flush = flush };
    fakes[1].allowed_start = 0; fakes[1].allowed_end = 200 * MB;
    CHECK(btrfs_format(&device, 0, 200 * MB, ids, 0x5C210000));
    num_writes = 0;
    CHECK(btrfs_format(&device, 0, 200 * MB, ids, 0x5C210000));
    uint64_t needed = num_writes;
    for (uint64_t i = 1; i < needed; i += i < 20 || i > needed - 20 ? 1 : 7) {
        writes_left = i;
        CHECK(!btrfs_format(&device, 0, 200 * MB, ids, 0x5C210000));
        writes_left = -1;
        memset(&volume, 0, sizeof(volume));
        bool is_there = other_mount(&volume, &device, 0, 200 * MB);
        CHECK(is_there == (i <= 8 || i > needed - 8));
        if (is_there) {
            uint32_t cluster = 2, num_free = 0;
            while (cluster != 0) CHECK(fat_count_free(&volume, &cluster, 1 << 20, &num_free) == FAT_OK);
            CHECK(num_free > 0 && (!volume.can_write || (fat_make_folder(&volume, "/new") == FAT_OK && fat_set_clean(&volume))));
            other_unmount(&volume);
            CHECK(btrfs_format(&device, 0, 200 * MB, ids, 0x5C210000));
        }
    }
    CHECK(!btrfs_format(&device, 0, BTRFS_MIN_SECTORS - 1, ids, 0) && !btrfs_format(&device, 1, 200 * MB, ids, 0) && !btrfs_format(&device, 300 * MB, 200 * MB, ids, 0) && !btrfs_format(&device, 0, UINT64_MAX, ids, 0));
}

static void test_gpt() {
    start_with(100 * MB, 3000 * MB);
    memset(fakes[1].data, 0xFF, 2 * MB * 512);
    CHECK(erase(1, DISK_GPT) == 0);
    CHECK(look(1)->table == DISK_GPT && now.num_parts == 1 && now.room == 128 && !now.is_damaged);
    expect_part(0, MB, 2999 * MB - 33, "", "");
    num_yields = 0;
    CHECK(add(1, MB, 1000 * MB, DISK_FAT) == 0 && num_yields > 0);
    CHECK(add(1, 1001 * MB, 1500 * MB, DISK_EXFAT) == 0 && add(1, 2501 * MB, 499 * MB - 33, DISK_FAT) == 0);
    look(1);
    CHECK(now.num_parts == 3 && now.room == 125);
    expect_part(0, MB, 1000 * MB, "usb0", "FAT32");
    expect_part(1, 1001 * MB, 1500 * MB, "usb1", "exFAT");
    expect_part(2, 2501 * MB, 499 * MB - 33, "usb2", "FAT16");
    write_file("usb0", "/One.txt", 200000); write_file("usb1", "/Two.txt", 200000); write_file("usb2", "/Three.txt", 200000);
    save(1, "gpt");

    // with either table broken, the other one is used, and repaired by the next change
    uint8_t kept[512];
    for (int i = 0; i < 2; i++) {
        uint8_t* header = fakes[1].data + (i == 0 ? 1 : 3000 * MB - 1) * 512;
        header[90] ^= 1;
        memcpy(kept, header, 512);
        struct PartitionTable* table = malloc(sizeof(*table));
        struct BlockDevice* disk = real[1];
        CHECK(partition_table_read(disk, table) && !table->is_damaged && table->count == 3);
        CHECK(partition_table_set_files(disk, MB, 1000 * MB, PARTITION_FAT32));
        CHECK(memcmp(kept, header, 512) != 0);
        for (int j = 0; j < 2; j++) {
            uint8_t* other = fakes[1].data + (j == 0 ? 1 : 3000 * MB - 1) * 512;
            CHECK(other[24] == (j == 0 ? 1 : 0xFF) && other[32] == (j == 0 ? 0xFF : 1));
        }
        free(table);
    }

    // a power cut at any moment leaves all partitions as before or after
    uint8_t* before = malloc(34 * 512 + 33 * 512);
    memcpy(before, fakes[1].data, 34 * 512); memcpy(before + 34 * 512, fakes[1].data + (3000 * MB - 33) * 512, 33 * 512);
    int num_before = 0, num_after = 0;
    for (int i = 0; i < 80; i++) {
        struct PartitionTable table;
        writes_left = i;
        bool is_done = partition_table_remove(real[1], 1001 * MB, 1500 * MB);
        writes_left = -1;
        CHECK(partition_table_read(real[1], &table) && !table.is_damaged && (table.count == 2 || table.count == 3));
        CHECK(table.kind == TABLE_GPT && table.parts[0].start == MB && (!is_done || table.count == 2));
        num_before += table.count == 3; num_after += table.count == 2;
        memcpy(fakes[1].data, before, 34 * 512); memcpy(fakes[1].data + (3000 * MB - 33) * 512, before + 34 * 512, 33 * 512);
    }
    CHECK(num_before > 10 && num_after > 10);

    // both broken: only erasing is left
    fakes[1].data[512 + 90] ^= 1; fakes[1].data[(3000 * MB - 1) * 512 + 90] ^= 1;
    struct PartitionTable table;
    CHECK(partition_table_read(real[1], &table) && table.is_damaged && table.kind == TABLE_GPT);
    num_writes = 0;
    CHECK(!partition_table_remove(real[1], MB, 1000 * MB) && !partition_table_add(real[1], 2900 * MB, 10 * MB, PARTITION_FAT16) && num_writes == 0);
    memcpy(fakes[1].data, before, 34 * 512); memcpy(fakes[1].data + (3000 * MB - 33) * 512, before + 34 * 512, 33 * 512);

    // all 128
    CHECK(erase(1, DISK_GPT) == 0 && drives_find("usb0") == NULL);
    for (int i = 0; i < 128; i++) CHECK(partition_table_add(real[1], (1 + i * 10) * MB, 10 * MB, PARTITION_FAT16));
    CHECK(!partition_table_add(real[1], 2000 * MB, 10 * MB, PARTITION_FAT16));
    save(1, "gpt_full");
    free(before);
}

static void test_rules() {
    start_with(100 * MB, 300 * MB);
    CHECK(erase(1, DISK_MBR) == 0 && add(1, MB, 50 * MB, DISK_FAT) == 0 && add(1, 51 * MB, 50 * MB, DISK_EXFAT) == 0);
    write_file("usb0", "/a.txt", 1000);
    num_writes = 0;
    is_admin = false;
    CHECK(erase(1, DISK_MBR) == -FAT_NOT_ALLOWED && add(1, 101 * MB, 50 * MB, DISK_FAT) == -FAT_NOT_ALLOWED && format(1, MB, 50 * MB, DISK_FAT) == -FAT_NOT_ALLOWED && take_away(1, MB, 50 * MB) == -FAT_NOT_ALLOWED);
    is_admin = true;
    installed = drives_find("usb0");
    CHECK(look(1)->is_system && now.parts[0].is_system && !now.parts[1].is_system && !look(0)->is_system);
    CHECK(erase(1, DISK_MBR) == -FAT_NOT_ALLOWED && format(1, MB, 50 * MB, DISK_FAT) == -FAT_NOT_ALLOWED && take_away(1, MB, 50 * MB) == -FAT_NOT_ALLOWED);
    shared_drive = drives_find("usb1");
    CHECK(format(1, 51 * MB, 50 * MB, DISK_FAT) == PROBLEM_IN_USE && take_away(1, 51 * MB, 50 * MB) == PROBLEM_IN_USE);
    open_drive = shared_drive; shared_drive = NULL;
    CHECK(format(1, 51 * MB, 50 * MB, DISK_FAT) == PROBLEM_IN_USE && take_away(1, 51 * MB, 50 * MB) == PROBLEM_IN_USE);
    installed = NULL;
    CHECK(erase(1, DISK_MBR) == PROBLEM_IN_USE);
    open_drive = NULL;
    CHECK(num_writes == 0 && has_file("usb0", "/a.txt"));

    // other partitions on the disk of Folf-OS are allowed
    installed = drives_find("usb0");
    CHECK(format(1, 51 * MB, 50 * MB, DISK_FAT) == 0 && add(1, 101 * MB, 50 * MB, DISK_FAT) == 0 && take_away(1, 101 * MB, 50 * MB) == 0);
    CHECK(installed == drives_find("usb0") && has_file("usb0", "/a.txt"));
    installed = NULL;

    // whoever still knows a drive that was removed can't do any harm
    struct Drive* old = drives_find("usb0");
    CHECK(take_away(1, MB, 50 * MB) == 0);
    num_writes = 0;
    CHECK(fat_make_folder(&old->volume, "/new") != FAT_OK && num_writes == 0);

    struct DiskChange change = { .id = 12345, .action = DISK_ERASE, .table = DISK_MBR };
    CHECK(disk_call_change((uint64_t) &change, sizeof(change)) == PROBLEM_BAD_PATH && disk_call_change((uint64_t) &change, sizeof(change) - 1) == PROBLEM_BAD_CALL && disk_call_change(0, sizeof(change)) == PROBLEM_BAD_ADDRESS);
    CHECK(disk_call_get(2, (uint64_t) &now, sizeof(now)) == 0 && disk_call_get(0, 0, sizeof(now)) == PROBLEM_BAD_ADDRESS && disk_call_get(0, (uint64_t) &now, sizeof(now) + 1) == PROBLEM_BAD_CALL);
}

// A drive without partitions can be formatted as it is.
static void test_whole() {
    start_with(100 * MB, 300 * MB);
    CHECK(fat_format(real[0], 0, 100 * MB) && exfat_format(real[1], 0, 300 * MB, 7));
    for (int i = 1; i >= 0; i--) { drives_remove_disk(real[i]); }
    CHECK(drives_add_disk(real[0]) && drives_add_disk(real[1]));
    for (int i = 0; i < 2; i++) {
        look(i);
        CHECK(now.table == DISK_NO_TABLE && now.num_parts == 1);
        expect_part(0, 0, sizes[i], i == 0 ? "usb0" : "usb1", i == 0 ? "FAT16" : "exFAT");
        CHECK(take_away(i, 0, sizes[i]) == PROBLEM_BAD_PATH && add(i, MB, 5 * MB, DISK_FAT) == PROBLEM_BAD_PATH);
        CHECK(format(i, 0, sizes[i], i == 0 ? DISK_EXFAT : DISK_FAT) == 0);
        look(i);
        expect_part(0, 0, sizes[i], i == 0 ? "usb0" : "usb1", i == 0 ? "exFAT" : "FAT16");
    }
    save(0, "whole_exfat"); save(1, "whole_fat");
}

static void test_failing() {
    // wherever the disk stops working, it says so, and the other drives keep working
    for (int number = 0; number < 2; number++) for (int action = 0; action < 4; action++) for (int files = 0; files < 2; files++) {
        if (action + files == 0) start_with(60 * MB, 60 * MB);
        for (int64_t left = 0; left < 3000; left = left < 40 ? left + 1 : left * 5 / 4) {
            writes_left = -1;
            CHECK(erase(number, DISK_GPT) == 0 && add(number, MB, 20 * MB, DISK_FAT) == 0 && add(number, 21 * MB, 20 * MB, DISK_EXFAT) == 0);
            write_file("usb0", "/a.txt", 1000);
            writes_left = left;
            num_writes = 0;
            int64_t result = action == 0 ? erase(number, files == 0 ? DISK_MBR : DISK_GPT) : action == 1 ? add(number, 41 * MB, 10 * MB, files)
                : action == 2 ? format(number, 21 * MB, 20 * MB, files) : take_away(number, 21 * MB, 20 * MB);
            CHECK(result == (writes_left > 0 || (int64_t) num_writes < left ? 0 : -FAT_DEVICE_ERROR) || writes_left == 0);
            bool is_done = result == 0;
            writes_left = -1;
            if (action != 0) {
                CHECK(has_file("usb0", "/a.txt"));
                look(number);
                CHECK(now.table == DISK_GPT && !now.is_damaged);
                if (action == 3 && !is_done) CHECK(drives_find("usb1") != NULL || now.parts[1].is_free);
            }
            if (is_done) break;
        }
    }
}

// Something happens to the disks while one is formatted.
static int event;
static void pull_out() { if (event++ == 3) drives_remove_disk(real[1]); }
static int num_refused;
static void try_another() {
    struct DiskChange change = { .id = drives_get_disk_id(0), .action = DISK_ERASE, .table = DISK_MBR };
    num_refused += disk_call_change((uint64_t) &change, sizeof(change)) == PROBLEM_IN_USE;
    CHECK(drives_count() == 0); // nobody can use it meanwhile
}
static void test_meanwhile() {
    start_with(100 * MB, 3000 * MB);
    CHECK(erase(1, DISK_MBR) == 0);
    event = 0; on_yield = pull_out;
    CHECK(add(1, MB, 2000 * MB, DISK_FAT) == -FAT_DEVICE_ERROR);
    CHECK(event > 3 && drives_disk_count() == 1 && drives_count() == 0);
    on_yield = NULL;
    CHECK(drives_add_disk(real[1]));
    CHECK(look(1)->num_parts == 1 && now.parts[0].is_free);
    on_yield = try_another;
    CHECK(add(1, MB, 2000 * MB, DISK_EXFAT) == 0 && num_refused > 0);
    on_yield = NULL;
}

// The sizes where something changes, and what Linux thinks of them
static void test_sizes() {
    static const uint64_t list[] = { 4 * MB, 4 * MB + 1, 5 * MB + 777, 31 * MB, 64 * MB, 64 * MB + 1, 255 * MB, 256 * MB, 256 * MB + 1, 511 * MB, 512 * MB, 512 * MB + 1, 1024 * MB, 8192 * MB,
        8192 * MB + 1, 16384 * MB + 5, 32768 * MB, 32768 * MB + 1, 65536 * MB, 200000 * MB, 1900000 * MB };
    for (size_t i = 0; i < sizeof(list) / sizeof(list[0]); i++) for (int files = 0; files < 2; files++) {
        struct FatVolume volume;
        new_disk(1, list[i] + MB);
        struct BlockDevice device = { .id = 1, .num_sectors = list[i] + MB, .read = read_one, .read_many = read_many, .write = write_one, .write_many = write_many, .flush = flush };
        fakes[1].allowed_start = MB;
        fakes[1].may_write_table = false;
        memset(fakes[1].data + MB * 512, 0xFF, MB * 512);
        CHECK(files == DISK_FAT ? fat_format(&device, MB, list[i]) : exfat_format(&device, MB, list[i], 0x1234ABCD));
        CHECK(fat_mount(&volume, &device, MB, list[i]) && volume.is_exfat == (files == DISK_EXFAT));
        uint32_t cluster = 2, num_free = 0;
        if (list[i] <= 65536 * MB) {
            while (cluster != 0) CHECK(fat_count_free(&volume, &cluster, 1 << 20, &num_free) == FAT_OK);
            CHECK(num_free <= volume.num_clusters && volume.num_clusters - num_free < 200);
            CHECK((uint64_t) num_free * volume.sectors_per_cluster > list[i] * 9 / 10 - MB);
        }
        CHECK(fat_make_folder(&volume, "/A folder") == FAT_OK);
        if (folder != NULL && list[i] <= 70000 * MB) { char name[60]; snprintf(name, sizeof(name), "size_%s_%lu", files == DISK_FAT ? "fat" : "exfat", (unsigned long) list[i]); save(1, name); }
    }
    struct BlockDevice device = { .id = 1, .num_sectors = sizes[1], .read = read_one, .write = write_one, .flush = flush };
    CHECK(!exfat_format(&device, MB, 4 * MB - 1, 1) && !exfat_format(&device, MB, sizes[1], 1) && !exfat_format(&device, sizes[1] + 1, 4 * MB, 1) && !exfat_format(&device, 4 * MB, UINT64_MAX, 1));
}

// A 5 TB disk, where the numbers need more than 32 bits
static void test_huge() {
    uint64_t size = 5ull << 31, half = 3ull << 31;
    start_with(100 * MB, size);
    CHECK(erase(1, DISK_MBR) == 0);
    look(1);
    expect_part(0, MB, (1ull << 32) - MB, "", "");
    CHECK(add(1, MB, 1ull << 32, DISK_EXFAT) == PROBLEM_BAD_PATH);
    CHECK(erase(1, DISK_GPT) == 0);
    CHECK(add(1, MB, half, DISK_FAT) == -FAT_TOO_BIG && add(1, half + MB, 100 * MB, DISK_EXFAT) == 0);
    look(1);
    expect_part(1, half + MB, 100 * MB, "usb0", "exFAT");
    write_file("usb0", "/far.txt", 5000);
    CHECK(has_file("usb0", "/far.txt"));
}

// Tables made of anything never crash, and never make us write in the wrong place.
static int64_t check(int number, enum DiskAction action, uint64_t start, uint64_t count, struct DriveReport* report) {
    struct DiskChange change = { .id = look(number)->id, .action = action, .start = start, .num_sectors = count };
    memset(report, 0xAA, sizeof(*report));
    return disk_call_check((uint64_t) &change, (uint64_t) report, sizeof(*report));
}
static void test_checking() {
    struct DriveReport report;
    start_with(100 * MB, 300 * MB);
    CHECK(erase(1, DISK_MBR) == 0);
    for (int files = 0; files < 2; files++) {
        uint64_t start = MB + files * 50 * MB;
        const char* name = files == 0 ? "usb0" : "usb1";
        CHECK(add(1, start, 50 * MB, files) == 0);
        write_file(name, "/a.txt", 100000);
        struct FatVolume* volume = &drives_find(name)->volume;
        CHECK(volume->is_dirty && look(1)->needs_check[files] == 0 && fat_set_clean(volume));
        CHECK(check(1, DISK_CHECK, start, 50 * MB, &report) == 0 && report.files == 1 && report.folders == 0 && !report.was_open && !drive_check_found(&report));

        // the name goes away, and the space stays
        struct FatEntry entry;
        volume = &drives_find(name)->volume;
        CHECK(fat_find(volume, "/a.txt", &entry) == FAT_OK && fat_remove_name(volume, &entry) == FAT_OK);
        volume->stays_dirty = true;
        CHECK(look(1)->needs_check[files] == 1);
        CHECK(check(1, DISK_CHECK, start, 50 * MB, &report) == 0 && report.lost_space >= 100000 && report.was_open && look(1)->needs_check[files] == 1);
        int yields = num_yields;
        CHECK(check(1, DISK_REPAIR, start, 50 * MB, &report) == 0 && report.lost_space >= 100000 && look(1)->needs_check[files] == 0 && num_yields > yields);
        CHECK(check(1, DISK_CHECK, start, 50 * MB, &report) == 0 && report.lost_space == 0 && !report.was_open);

        // the rules
        is_admin = false; CHECK(check(1, DISK_CHECK, start, 50 * MB, &report) == -FAT_NOT_ALLOWED); is_admin = true;
        CHECK(check(1, DISK_CHECK, start, 49 * MB, &report) == PROBLEM_BAD_PATH && check(1, DISK_CHECK, start + 1, 50 * MB, &report) == PROBLEM_BAD_PATH);
        CHECK(check(1, DISK_REMOVE, start, 50 * MB, &report) == PROBLEM_BAD_CALL && check(1, DISK_CHECK_LATER + 1, start, 50 * MB, &report) == PROBLEM_BAD_CALL);
        shared_drive = drives_find(name); CHECK(check(1, DISK_REPAIR, start, 50 * MB, &report) == PROBLEM_IN_USE); shared_drive = NULL;
        open_drive = drives_find(name); CHECK(check(1, DISK_REPAIR, start, 50 * MB, &report) == PROBLEM_IN_USE); open_drive = NULL;
        installed = drives_find(name);
        CHECK(check(1, DISK_REPAIR, start, 50 * MB, &report) == -FAT_NOT_ALLOWED);
        CHECK(check(1, DISK_CHECK_LATER, start, 50 * MB, &report) == 0 && look(1)->needs_check[files] == 1);
        CHECK(fat_set_clean(&installed->volume)); // nobody may say otherwise
        installed = NULL;
        struct FatVolume again;
        CHECK(fat_mount(&again, drives_get_disk(1), start, 50 * MB) && again.stays_dirty);

        // the window is closed
        task.is_stop_wanted = true; CHECK(check(1, DISK_REPAIR, start, 50 * MB, &report) == -FAT_NOT_ALLOWED && drives_find(name) != NULL); task.is_stop_wanted = false;
    }
    struct DiskChange old = { 0 };
    CHECK(disk_call_check((uint64_t) &old, (uint64_t) &report, sizeof(report) + 1) == PROBLEM_BAD_CALL && disk_call_check((uint64_t) &old, 0, 8) == PROBLEM_BAD_ADDRESS);
}

static void test_damaged() {
    start_with(60 * MB, 60 * MB);
    for (int i = 0; i < 20000; i++) {
        int kind = i % 2;
        if (i % 50 < 2) {
            partition_table_create(real[kind], kind == 0 ? TABLE_MBR : TABLE_GPT);
            partition_table_add(real[kind], MB, 10 * MB, PARTITION_FAT16);
            partition_table_add(real[kind], 20 * MB, 10 * MB, PARTITION_EXFAT);
        }
        uint8_t* data = fakes[kind].data;
        uint64_t place = kind == 0 ? 440ull + rand() % 72 : rand() % 2 ? 512ull + rand() % 400 : (60 * MB - 1) * 512 + rand() % 92;
        for (int j = rand() % 3; j >= 0; j--) data[place + j] = rand() % 2 ? rand() : 0xFF;
        struct PartitionTable table;
        CHECK(partition_table_read(real[kind], &table));
        CHECK(table.count <= 128);
        fakes[kind].allowed_end = 0;
        uint64_t start = rand() % 60 * MB, count = (4 + rand() % 20) * MB;
        bool is_allowed = table.kind != TABLE_NONE && !table.is_damaged && table.room > 0 && partition_table_is_free(&table, start, count);
        if (is_allowed) CHECK(start >= 34 && start + count <= 60 * MB);
        CHECK(partition_table_add(real[kind], start, count, rand() % 3) == is_allowed);
        fakes[kind].allowed_end = 60 * MB;
    }
}

int main(int argc, char** argv) {
    folder = argc > 1 ? argv[1] : NULL;
    new_disk(0, 10 * MB); new_disk(1, 10 * MB);
    restart();
    CHECK(strcmp(drives_get(0)->name, "ram") == 0 && look(0)->num_parts == 0);
    // disks of the computer itself are called hd0 and so on
    CHECK(erase(0, DISK_MBR) == 0 && add(0, MB, 4 * MB, DISK_FAT) == 0 && add(0, 5 * MB, 5 * MB, DISK_EXFAT) == 0);
    look(0); expect_part(0, MB, 4 * MB, "hd0", "FAT16"); expect_part(1, 5 * MB, 5 * MB, "hd1", "exFAT");
    CHECK(format(0, MB, 4 * MB, DISK_EXFAT) == 0);
    look(0); expect_part(0, MB, 4 * MB, "hd0", "exFAT");
    CHECK(strcmp(drives_get(0)->name, "ram") == 0);
    drives_remove(drives_get(0));
    drives_remove(drives_find("hd0")); drives_remove(drives_find("hd1"));

    test_mbr();
    test_gpt();
    test_btrfs();
    test_rules();
    test_checking();
    test_whole();
    test_failing();
    test_meanwhile();
    test_damaged();
    test_huge();
    test_sizes();
    printf("disks tests passed\n");
    return 0;
}
