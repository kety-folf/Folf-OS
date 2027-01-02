// Tests for the installer, and for finding the drives of an installed Folf-OS again. Runs on
// the build machine: make test
// With the name of a folder, it also saves the disks there, to check them with other systems.
#include "accounts.h"
#include "ahci.h"
#include "ata.h"
#include "boot_info.h"
#include "boot_state.h"
#include "disk_call.h"
#include "drives.h"
#include "input.h"
#include "installer.h"
#include "keyboard.h"
#include "login.h"
#include "memory.h"
#include "nvme.h"
#include "open_files.h"
#include "other_files.h"
#include "permissions.h"
#include "power.h"
#include "print.h"
#include "program.h"
#include "random.h"
#include "shared_files.h"
#include "startup_drive.h"
#include "tasks.h"
#include "user_memory.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

char* strcpy(char* to, const char* from); // the kernel has its own, smaller string.h
char* strcat(char* to, const char* from);
char* strstr(const char* text, const char* part);

#define MB 2048ull

// Drives that were removed stay in memory on purpose (see drives.h).
const char* __asan_default_options() { return "detect_leaks=0"; }

// ---- Pretend disks ----

static uint8_t* data_of[2];
static uint64_t sizes[2];
static int64_t writes_left = -1; // -1 never fails
static uint64_t num_writes;

static bool read_many(struct BlockDevice* device, uint64_t sector, uint32_t count, void* data) {
    if (sector >= device->num_sectors || count > device->num_sectors - sector) return false;
    memcpy(data, data_of[device->id] + sector * 512, count * 512ull);
    return true;
}
static bool read_one(struct BlockDevice* device, uint64_t sector, void* data) { return read_many(device, sector, 1, data); }
static bool write_one(struct BlockDevice* device, uint64_t sector, const void* data) {
    CHECK(sector < device->num_sectors);
    num_writes++;
    if (writes_left == 0) return false;
    if (writes_left > 0) writes_left--;
    memcpy(data_of[device->id] + sector * 512, data, 512);
    return true;
}
static bool flush(struct BlockDevice* device) { (void) device; return writes_left != 0; }

static void new_disk(int number, uint64_t sectors) {
    if (data_of[number] != NULL) munmap(data_of[number], sizes[number] * 512);
    sizes[number] = sectors;
    data_of[number] = mmap(NULL, sectors * 512, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    CHECK(data_of[number] != MAP_FAILED);
}
static struct BlockDevice* found;
int ata_find_disks(struct BlockDevice disks[ATA_MAX_DISKS]) {
    found = disks;
    for (int i = 0; i < 2; i++) disks[i] = (struct BlockDevice) { .num_sectors = sizes[i], .id = i, .name = "Disk", .read = read_one, .read_many = read_many, .write = write_one, .flush = flush };
    return 2;
}
int ahci_find_disks(struct BlockDevice* disks, int room) { (void) disks; (void) room; return 0; }
int nvme_find_disks(struct BlockDevice* disks, int room) { (void) disks; (void) room; return 0; }

// ---- The rest of the kernel ----

void crash(const char* text) { printf("%s\n", text); exit(1); }
uint64_t clock_ms() { return 1234567890000; }
uint64_t timer_ms() { return 0; }
bool user_memory_hold(uint64_t address, uint64_t size, bool can_write) { (void) address; (void) size; (void) can_write; return true; }
void user_memory_let_go() { }
void* memory_alloc(size_t size) { return calloc(1, size); }
void memory_free(void* memory) { free(memory); }
void* pages_alloc(uint64_t count) { return calloc(count, 4096); }
uint64_t pages_total() { return 100000; }
uint64_t pages_available_for_kernel() { return 2000; }
void random_bytes(uint8_t* data, size_t size) { while (size-- > 0) *data++ = rand(); }
void tasks_yield() {}
struct Task* tasks_current() { return NULL; }
bool user_memory_check(uint64_t address, uint64_t size, bool is_written) { (void) size; (void) is_written; return address != 0; }
bool shared_files_is_drive_used(const struct Drive* drive) { (void) drive; return false; }
bool open_files_is_drive_used(const struct Drive* drive) { (void) drive; return false; }

static char printed[20000];
void print_str(const char* text) { if (strlen(printed) + strlen(text) < sizeof(printed)) strcat(printed, text); }
void print_char(char character) { char text[2] = { character, 0 }; print_str(text); }
void print_newline() { print_str("\n"); }
void print_number(uint64_t number) { char text[30]; snprintf(text, sizeof(text), "%lu", (unsigned long) number); print_str(text); }
void print_set_color(uint8_t foreground, uint8_t background) { (void) foreground; (void) background; }

static const char* const* lines; // what someone types
void input_read_line(char* line, size_t size) { CHECK(*lines != NULL); snprintf(line, size, "%s", *lines++); }
bool login_ask_new(char name[ACCOUNT_NAME_SIZE], char password[PASSWORD_SIZE]) { strcpy(name, "kety"); strcpy(password, "foxpass"); return true; }
static int restarts;
char keyboard_read_char() { return 'x'; }
void power_reboot() { restarts++; }

static bool is_uefi;
static uint8_t big[1200000];
bool boot_info_get_screen(struct Graphics* graphics) { (void) graphics; return is_uefi; }
bool boot_info_find_file(const char* name, struct BootFile* file) {
    *file = (struct BootFile) { big, strcmp(name, "boot.img") == 0 ? 512 : strcmp(name, "core.img") == 0 ? 30000 : strcmp(name, "kernel.bin") == 0 ? sizeof(big) : 700 };
    return true;
}
enum FatResult program_copy_all(struct FatVolume* volume) {
    enum FatResult result = fat_make_folder(volume, "/programs");
    return result == FAT_OK ? fat_write_whole(volume, "/programs/hello", big, 5000) : result;
}

// ---- Tests ----

static void install(const char* const* answers) {
    printed[0] = '\0';
    restarts = 0;
    lines = answers;
    installer_run();
}

static struct BootFile id_of(struct Drive* drive) {
    static uint8_t data[512];
    struct FatEntry entry;
    struct FatFile file;
    uint32_t length;
    CHECK(fat_find(&drive->volume, DISK_ID_PATH, &entry) == FAT_OK);
    fat_open(&drive->volume, &entry, &file);
    CHECK(fat_read(&file, data, &length) == FAT_OK && length == DISK_ID_SIZE);
    return (struct BootFile) { data, length };
}
static bool has(struct Drive* drive, const char* path) { struct FatEntry entry; return fat_find(&drive->volume, path, &entry) == FAT_OK; }

static const char* folder;
static void save(const char* name) {
    if (folder == NULL || sizes[0] > 20000 * MB) return; // too big to look through
    char path[300];
    snprintf(path, sizeof(path), "%s/%s.img", folder, name);
    FILE* file = fopen(path, "wb");
    CHECK(file != NULL);
    static const uint8_t zeros[65536];
    for (uint64_t i = 0; i < sizes[0] * 512; i += 65536) {
        size_t size = sizes[0] * 512 - i < 65536 ? sizes[0] * 512 - i : 65536;
        if (memcmp(data_of[0] + i, zeros, size) != 0) { fseeko(file, i, SEEK_SET); CHECK(fwrite(data_of[0] + i, size, 1, file) == 1); }
    }
    fseeko(file, sizes[0] * 512 - 1, SEEK_SET);
    fputc(data_of[0][sizes[0] * 512 - 1], file);
    fclose(file);
}

static void expect_kind(const struct Drive* drive, const char* kind) {
    const struct FatVolume* volume = &drive->volume;
    CHECK(strcmp(volume->other != NULL ? volume->other->name : volume->is_exfat ? "exFAT" : volume->is_fat32 ? "FAT32" : "FAT16", kind) == 0);
}

// drives.c keeps its disks for as long as it runs, so each size has its own process
static void test_size(uint64_t sectors, const char* format, const char* startup_kind, const char* files_kind) {
    bool is_exfat = format[0] != '3'; // or Btrfs: it has two partitions
    bool is_btrfs = format[0] == '1';
    const char* const with_question[] = { "1", format, "ERASE", NULL };
    const char* const without[] = { "1", "ERASE", NULL };
    struct Drive* startup;
    struct Drive* installed;
    struct Drive* other;

    new_disk(0, sectors);
    new_disk(1, 40 * MB);
    for (size_t i = 0; i < sizeof(big); i++) big[i] = i * 7 ^ i >> 9;
    drives_init();
    CHECK(fat_format(drives_get_disk(1), 0, 40 * MB));
    install(sectors >= 256 * MB ? with_question : without);
    if (restarts != 1) printf("%s\n", printed);
    CHECK(restarts == 1 && *lines == NULL && strstr(printed, "Folf-OS is installed.") != NULL);
    drives_init();

    if (is_exfat) CHECK(!drives_get(2)->volume.stays_dirty && !drives_get(2)->volume.is_dirty);

    // the other disk has one too, which must not be taken
    struct BootFile id = id_of(drives_get(1));
    CHECK(startup_drive_find(&id, &startup, &installed));
    CHECK((startup != installed) == is_exfat && drives_count() == (is_exfat ? 4 : 3));
    expect_kind(startup, startup_kind);
    expect_kind(installed, files_kind);
    CHECK(has(startup, "/boot/kernel.a") && has(startup, "/EFI/BOOT/BOOTX64.EFI") && has(startup, "/boot/grub/grub.cfg") && has(startup, BOOT_STATE_PATH));
    CHECK(has(installed, "/programs/hello") && (has(installed, "/boot/accounts.a") || has(installed, "/boot/accounts.b")));
    CHECK(accounts_load(&installed->volume) == NULL && accounts_login("kety", "foxpass") != NULL);
    if (is_btrfs) {
        struct FatEntry entry;
        uint32_t number = accounts_find("kety")->number;
        CHECK(installed->volume.can_write);
        CHECK(fat_find(&installed->volume, "/home/kety", &entry) == FAT_OK && entry.user == number && entry.group == number && entry.mode == 0700);
        CHECK(fat_find(&installed->volume, "/home", &entry) == FAT_OK && entry.user == 0 && entry.mode == 0755);
        CHECK(fat_find(&installed->volume, has(installed, "/boot/accounts.a") ? "/boot/accounts.a" : "/boot/accounts.b", &entry) == FAT_OK && entry.mode == 0600);

        // a new account with the name of an old one gets the folder, but under its own number
        CHECK(accounts_add("ben", "secret", false) == NULL && accounts_remove("ben") == NULL && accounts_add("ben", "secret2", false) == NULL);
        CHECK(!installed->volume.is_dirty);
        CHECK(fat_find(&installed->volume, "/home/ben", &entry) == FAT_OK && entry.user == number + 2 && accounts_find("ben")->number == number + 2 && entry.mode == 0700);
        CHECK(accounts_remove("ben") == NULL);

        // only programs can be run
        CHECK(fat_write_whole(&installed->volume, "/tool", (const uint8_t*) "#!/bin/sh\n", 10) == FAT_OK && fat_find(&installed->volume, "/tool", &entry) == FAT_OK && entry.mode == 0755);
        CHECK(fat_write_whole(&installed->volume, "/text", (const uint8_t*) "# no\n", 5) == FAT_OK && fat_find(&installed->volume, "/text", &entry) == FAT_OK && entry.mode == 0644);
        CHECK(fat_set_clean(&installed->volume));
    }
    CHECK(has(startup, "/programs") == !is_exfat && has(installed, "/boot/kernel.a") == !is_exfat);

    struct BootFile wrong = { (const uint8_t*) "12345678901234567890123456789012", 32 };
    struct BootFile none = { NULL, 0 };
    struct Drive* a;
    struct Drive* b;
    CHECK(!startup_drive_find(&wrong, &a, &b) && a == NULL && b == NULL && !startup_drive_find(&none, &a, &b));

    other = drives_get(drives_count() - 1);
    if (is_exfat) {
        CHECK(strcmp(startup->name, "hd0") == 0 && strcmp(installed->name, "hd1") == 0 && strcmp(other->name, "hd2") == 0);
        drives_hide(startup);
        CHECK(drives_count() == 3 && drives_get_hidden() == startup && drives_find("boot") == NULL);
    }
    CHECK(strcmp(installed->name, "hd0") == 0 && strcmp(other->name, "hd1") == 0 && drives_find("hd0") == installed && drives_find("hd2") == NULL);

    // nobody can format or delete what Folf-OS needs, also not admins
    static struct DiskDetails details;
    permissions_set_user(installed, "kety", true);
    CHECK(disk_call_get(0, (uint64_t) &details, sizeof(details)) == 1 && details.is_system && details.table == DISK_MBR && !details.is_damaged);
    uint32_t num_system = 0;
    uint64_t before = num_writes;
    for (uint32_t i = 0; i < details.num_parts; i++) {
        const struct DiskPart* part = &details.parts[i];
        num_system += part->is_system;
        for (int action = DISK_ERASE; action <= DISK_REMOVE && part->is_system; action++) {
            struct DiskChange change = { .id = details.id, .action = action, .start = part->start, .num_sectors = part->num_sectors, .files = DISK_FAT, .table = DISK_MBR };
            CHECK(disk_call_change((uint64_t) &change, sizeof(change)) < 0);
        }
    }
    CHECK(num_system == (is_exfat ? 2 : 1) && num_writes == before);
    if (is_exfat) CHECK(strcmp(details.parts[0].drive, "boot") == 0 && strcmp(details.parts[1].drive, "hd0") == 0);

    char name[40];
    snprintf(name, sizeof(name), "%s%luMB", is_btrfs ? "btrfs" : is_exfat ? "exfat" : "fat", (unsigned long) (sectors / MB));
    save(name);
}

static void test_cancel() {
    const char* const answers[][9] = { { "q", NULL }, { "1", "q", NULL }, { "x", "9", "1", "4", "", "3", "no" }, { "1", "1", "erase", NULL } };
    new_disk(0, 300 * MB);
    new_disk(1, 40 * MB);
    drives_init();
    for (int i = 0; i < 4; i++) {
        install(answers[i]);
        CHECK(restarts == 0 && strstr(printed, "Cancelled. No disk was changed.") != NULL && num_writes == 0);
    }
}

// If it fails at any point, the disk must not look installed.
static void test_failing(const char* format) {
    const char* const answers[] = { "1", format, "ERASE", NULL };
    new_disk(0, 256 * MB);
    new_disk(1, 40 * MB);
    drives_init();
    install(answers);
    CHECK(restarts == 1);
    uint64_t needed = num_writes;
    for (uint64_t i = 0; i < needed; i += i < 5 || i > needed - 5 ? 1 : needed / 40) {
        writes_left = i;
        install(answers);
        CHECK(restarts == 0 && strstr(printed, "Install failed: ") != NULL);
        // at first, the old table is still there
        CHECK(i == 0 || i == needed - 0 || data_of[0][510] == 0);
        writes_left = -1;
    }
}

int main(int count, char** words) {
    if (count >= 2 && strcmp(words[1], "one") == 0) {
        folder = count > 3 ? words[3] : NULL;
        switch (atoi(words[2])) {
            case 0: test_size(16 * MB, "3", "FAT16", "FAT16"); break;
            case 1: test_size(255 * MB, "3", "FAT16", "FAT16"); break;
            case 2: test_size(256 * MB, "2", "FAT16", "exFAT"); break;
            case 3: test_size(256 * MB, "3", "FAT16", "FAT16"); break;
            case 4: test_size(6000 * MB + 77, "2", "FAT16", "exFAT"); break;
            case 5: test_size(6000 * MB, "3", "FAT32", "FAT32"); break;
            case 6: test_size(20000 * MB, "2", "FAT32", "exFAT"); break;
            case 7: test_size(3000000 * MB, "2", "FAT32", "exFAT"); break; // only 2 TB fit in the table
            case 8: test_cancel(); break;
            case 9: test_failing("2"); break;
            case 10: test_failing("3"); break;
            case 11: test_size(256 * MB, "1", "FAT16", "Btrfs"); break;
            case 12: test_size(6000 * MB + 77, "1", "FAT16", "Btrfs"); break;
            case 13: test_size(3000000 * MB, "1", "FAT32", "Btrfs"); break;
            case 14: test_failing("1"); break;
            default: return 2;
        }
        return 0;
    }
    for (int i = 0; i <= 14; i++) {
        char command[600];
        snprintf(command, sizeof(command), "'%s' one %d %s", words[0], i, count > 1 ? words[1] : "");
        if (system(command) != 0) { printf("installer test %d failed\n", i); return 1; }
    }
    printf("installer tests passed\n");
    return 0;
}
