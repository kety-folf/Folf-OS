// Tests for the files of Linux programs. Runs on the build machine: make test
//
// It does the same random things with our code and with the real Linux, and checks
// that every answer is the same.
#include "fat.h"
#include "folder_call.h"
#include "clock.h"
#include "linux_calls.h"
#include "linux_program.h"
#include "location.h"
#include "memory.h"
#include "permissions.h"
#include "processors.h"
#include "program.h"
#include "streams.h"
#include "string.h"
#include "tasks.h"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
int chdir(const char* path);
char* mkdtemp(char* text);
long syscall(long number, ...);
char* strstr(const char* text, const char* find);

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

// ---- The rest of the kernel ----

#define NUM_SECTORS 20000
static uint8_t* disk;
static int writes_left = -1; // -1 for no limit
static uint32_t used_clusters;
static struct Drive drive = { .name = "hd0" };
static struct Task task;
static int memory_count_now = 0;

static bool disk_read(struct BlockDevice* device, uint64_t sector, void* data) {
    (void) device;
    CHECK(sector < NUM_SECTORS);
    memcpy(data, disk + sector * SECTOR_SIZE, SECTOR_SIZE);
    return true;
}

static bool disk_write(struct BlockDevice* device, uint64_t sector, const void* data) {
    (void) device;
    CHECK(sector < NUM_SECTORS);
    if (writes_left == 0) return false;
    if (writes_left > 0) writes_left--;
    memcpy(disk + sector * SECTOR_SIZE, data, SECTOR_SIZE);
    return true;
}

static bool disk_read_many(struct BlockDevice* device, uint64_t sector, uint32_t count, void* data) {
    (void) device;
    CHECK(count > 1 && count <= BLOCK_MOST_SECTORS && sector + count <= NUM_SECTORS);
    memcpy(data, disk + sector * SECTOR_SIZE, count * SECTOR_SIZE);
    return true;
}

static bool disk_flush(struct BlockDevice* device) { (void) device; return true; }
static struct BlockDevice device = { .num_sectors = NUM_SECTORS, .read = disk_read, .write = disk_write, .flush = disk_flush, .read_many = disk_read_many };

static bool has_keys;
static uint64_t now;
struct Task* tasks_current() { return &task; }
int tasks_number(const struct Task* of) { (void) of; return 1; }
struct Location* location_current() { return &task.folder; }
struct Drive* drives_get(int number) { (void) number; return &drive; }
struct Drive* drives_find(const char* name) { return strcmp(name, "hd0") == 0 ? &drive : NULL; }
static bool is_allowed = true;
enum FatResult permissions_check(const struct Location* location, enum Access access) {
    (void) location;
    return is_allowed || access == ACCESS_READ ? FAT_OK : FAT_NOT_ALLOWED;
}
bool open_files_is_read(const struct Location* location, const struct FatEntry* entry) { (void) location; (void) entry; return false; }
void tasks_yield() {}
void random_bytes(uint8_t* data, size_t size) { for (size_t i = 0; i < size; i++) data[i] = rand(); }
void* memory_alloc(size_t size) { memory_count_now++; return calloc(1, size); }
void memory_free(void* memory) { memory_count_now -= memory != NULL; free(memory); }
// small numbers are bad addresses
bool user_memory_check(uint64_t address, uint64_t size, bool can_write) { (void) can_write; return size == 0 || address > 4096; }
bool user_memory_copy_text(uint64_t address, char* text, size_t size) {
    if (address <= 4096) return false;
    for (size_t i = 0; i < size; i++) if ((text[i] = ((const char*) address)[i]) == '\0') return true;
    return false;
}
int64_t linux_terminal_read(uint8_t* data, uint64_t size) { (void) data; (void) size; return 0; }
int64_t linux_terminal_write(const uint8_t* data, uint64_t size) { (void) data; return size; }
int64_t linux_terminal_settings(uint64_t command, uint64_t address) { (void) command; (void) address; return 0; }
bool linux_terminal_has_keys() { return has_keys; }
void folder_find_home(struct Location* location) { *location = (struct Location) { .drive = &drive, .path = "/" }; }
uint64_t timer_ms() { return now; }
void timer_rest() { now++; }
int64_t linux_get_priority(uint64_t a) { return a; }
int64_t linux_get_user() { return 1000; }

// not tested here
int64_t linux_set_memory_end(uint64_t a) { return a; }
int64_t linux_map(uint64_t a, uint64_t b, int c, int d, uint64_t e, uint64_t f) { return a + b + c + d + e + f; }
int64_t linux_unmap(uint64_t a, uint64_t b) { return a + b; }
int64_t linux_protect(uint64_t a, uint64_t b, int c) { return a + b + c; }
int64_t linux_check_memory(uint64_t a, uint64_t b, uint64_t c) { return a + b + c; }
int64_t linux_get_time(int a, uint64_t b) { return a + b; }
int64_t linux_get_time_of_day(uint64_t a) { return a; }
int64_t linux_get_seconds(uint64_t a) { return a; }
int64_t linux_sleep(int a, int b, uint64_t c, uint64_t d) { return a + b + c + d; }
int64_t linux_get_names(uint64_t a) { return a; }
int64_t linux_get_limit(int a, uint64_t b) { return a + b; }
int64_t linux_get_usage(uint64_t a) { return a; }
int64_t linux_get_times(uint64_t a) { return a; }
int64_t linux_get_random(uint64_t a, uint64_t b) { return a + b; }
int64_t linux_set_thread(uint64_t a, uint64_t b) { return a + b; }
int64_t linux_set_signal(uint64_t a, uint64_t b, uint64_t c, uint64_t d) { return a + b + c + d; }
int64_t linux_send_signal(int64_t a, uint64_t b) { return a + b; }
int64_t linux_block_signals(int a, uint64_t b, uint64_t c, uint64_t d) { return a + b + c + d; }
int64_t linux_wait_signal(uint64_t a, uint64_t b) { return a + b; }
int64_t linux_end_signal(struct CpuState* state) { return state->rax; }
void linux_run_signals(struct CpuState* state, int64_t call) { (void) state; (void) call; }
int64_t linux_fork(uint64_t a, uint64_t b, uint64_t c, uint64_t d) { return a + b + c + d; }
int64_t linux_replace(uint64_t a, uint64_t b, uint64_t c) { return a + b + c; }
int64_t linux_wait_child(int64_t a, uint64_t b, int c, uint64_t d) { return a + b + c + d; }
int64_t linux_get_group(int64_t a) { return a; }
int64_t linux_set_group(int64_t a, int64_t b) { return a + b; }
int64_t linux_leave_group() { return 0; }
const struct Task* tasks_first(const struct Task* of) { return of; }
static uint64_t sent_signals;
void tasks_interrupt(struct Task* to, int signal) { (void) to; sent_signals |= SIGNAL_BIT(signal); }
bool tasks_is_interrupted() { return task.is_stop_wanted; }
const char* problem_text(int64_t problem) { (void) problem; return "problem"; }
void program_exit(int code) { exit(code); }
void program_stop() { exit(1); }
void kernel_lock() {}
void kernel_unlock() {}

// ---- Both systems ----

static int real_numbers[LINUX_FILES]; // the real number for each of ours

#define NR_OPENAT 257
#define ADDRESS(pointer) ((uint64_t) (pointer))

static int64_t real(long number, uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
    long result = syscall(number, a, b, c, d);
    return result < 0 ? -errno : result;
}

static void new_disk() {
    memset(disk, 0, NUM_SECTORS * SECTOR_SIZE);
    CHECK(fat_format(&device, 0, NUM_SECTORS) && fat_mount(&drive.volume, &device, 0, NUM_SECTORS));
    memset(&task, 0, sizeof(task));
    task.folder = (struct Location) { .drive = &drive, .path = "/" };
    task.linux_program = calloc(1, sizeof(struct LinuxProgram));
}

static void end_program() {
    linux_close_all(task.linux_program);
    free(task.linux_program);
    CHECK(memory_count_now == 0);
}

// Every cluster that is in use must belong to exactly one file.
static void count_folder(uint32_t cluster, uint8_t* seen) {
    struct FatEntry entry;
    uint32_t index = 0;
    while (fat_next_entry(&drive.volume, cluster, &index, &entry) == FAT_OK) {
        const uint16_t* fat = (const uint16_t*) (disk + drive.volume.fat_start * SECTOR_SIZE);
        uint32_t size = drive.volume.sectors_per_cluster * SECTOR_SIZE, count = 0;
        for (uint32_t next = entry.cluster; next != 0 && next < 0xFFF8; next = fat[next]) {
            CHECK(next >= 2 && !seen[next] && fat[next] != 0);
            seen[next] = 1;
            count++;
            used_clusters++;
        }
        if (entry.is_folder) count_folder(entry.cluster, seen);
        else CHECK(count == (entry.size + size - 1) / size);
    }
}

static void check_disk() {
    static uint8_t seen[65536];
    const uint16_t* fat = (const uint16_t*) (disk + drive.volume.fat_start * SECTOR_SIZE);
    uint32_t in_table = 0;
    memset(seen, 0, sizeof(seen));
    used_clusters = 0;
    count_folder(0, seen);
    for (uint32_t i = 2; i < drive.volume.num_clusters + 2; i++) in_table += fat[i] != 0;
    CHECK(in_table == used_clusters);
}

static char step[200]; // what is being tried

static void same(int line, int64_t ours, int64_t theirs) {
    if (ours != theirs) {
        printf("FAILED line %d (%s): we say %ld, Linux says %ld\n", line, step, (long) ours, (long) theirs);
        exit(1);
    }
}

// What both say about a file, except what we don't keep
static void check_info(int64_t ours, const uint8_t* a, int64_t theirs, const uint8_t* b) {
    same(__LINE__, ours, theirs);
    if (ours != 0) return;
    uint32_t mode_a, mode_b;
    memcpy(&mode_a, a + 24, 4); memcpy(&mode_b, b + 24, 4);
    CHECK((mode_a & 0170000) == (mode_b & 0170000));
    if ((mode_a & 0170000) == 0100000) CHECK(memcmp(a + 48, b + 48, 8) == 0);
}

static int compare_names(const void* a, const void* b) { return strcmp(a, b); }

static int list(bool is_ours, const char* path, char names[64][32]) {
    char data[300];
    int count = 0;
    int64_t size;
    const uint64_t open[6] = { ADDRESS(path), 0200000 };
    int64_t number = is_ours ? linux_run_call(2, open) : real(2, ADDRESS(path), 0200000, 0, 0);
    if (number < 0) return number;
    while (1) {
        const uint64_t values[6] = { number, ADDRESS(data), sizeof(data) };
        size = is_ours ? linux_run_call(217, values) : real(217, number, ADDRESS(data), sizeof(data), 0);
        CHECK(size >= 0);
        if (size == 0) break;
        for (int64_t i = 0; i < size; count++) {
            uint16_t length;
            memcpy(&length, data + i + 16, 2);
            CHECK(length > 0 && count < 64);
            snprintf(names[count], 32, "%d %s", data[i + 18], data + i + 19);
            i += length;
        }
    }
    const uint64_t close[6] = { number };
    CHECK((is_ours ? linux_run_call(3, close) : real(3, number, 0, 0, 0)) == 0);
    qsort(names, count, 32, compare_names);
    return count;
}

static void check_list(const char* path) {
    char ours[64][32] = { 0 }, theirs[64][32] = { 0 };
    int count = list(true, path, ours);
    same(__LINE__, count, list(false, path, theirs));
    if (count > 0) CHECK(memcmp(ours, theirs, sizeof(ours)) == 0);
}

// ---- The tests ----

static const char* const names[] = {
    "a.txt", "b.txt", "c", "sub/a.txt", "sub/d.txt", "sub", "e", "e/f", ".", "sub/..", "none/a", "a.txt/b", "", "./c", "sub/../b.txt", "e/",
    "A long name.text", "sub/Another-Long.Name.tar.gz", "Makefile", ".config", "sub/c++ notes, part 2",
};
#define NUM_NAMES (sizeof(names) / sizeof(names[0]))

// Names where Linux itself is special: it has other answers for "." and for names
// that end with a slash.
static bool is_special(const char* name) {
    size_t length = strlen(name);
    return length > 0 && (name[length - 1] == '.' || name[length - 1] == '/');
}

// We find ".." and a slash at the end only from the text, so what comes before must
// be a folder.
static bool is_folder(const char* name) {
    uint8_t info[144];
    return real(4, ADDRESS(name), ADDRESS(info), 0, 0) == 0 && (info[25] & 0xF0) == 0x40;
}

static const char* random_name() {
    while (1) {
        const char* name = names[rand() % NUM_NAMES];
        bool is_bad = (strstr(name, "sub/..") != NULL && !is_folder("sub")) || (strcmp(name, "e/") == 0 && !is_folder("e"));
        if (!is_bad) return name;
    }
}

static void random_step(int big) {
    static uint8_t data[2][40000];
    static const int flags[] = { 0, 1, 2, 0101, 0102, 0301, 01101, 01102, 02101, 02102, 01001, 0200000, 0200001, 0302 };
    int call = rand() % 20;
    const char* name = random_name();
    const char* other = random_name();
    uint64_t number = rand() % 10;
    uint64_t size = rand() % (rand() % 4 ? 700 : big);
    uint64_t position = rand() % (rand() % 3 ? 2000 : big * 2);
    int64_t result;
    bool is_open = task.linux_program->numbers[number] != NULL;
    uint64_t real_number = is_open ? real_numbers[number] : 999;

#define OURS(number, ...) linux_run_call(number, (const uint64_t[6]) { __VA_ARGS__ })
    snprintf(step, sizeof(step), "%d %s %s file %ld size %ld position %ld", call, name, other, number, size, position);
    for (uint64_t i = 0; i < size; i++) data[0][i] = data[1][i] = rand();
    switch (call) {
        case 0: case 1: case 2: {
            int flag = flags[rand() % (sizeof(flags) / sizeof(flags[0]))];
            if (is_special(name) && (flag & 0100)) return;
            snprintf(step, sizeof(step), "open %s with %o", name, flag);
            result = OURS(257, (uint64_t) -100, ADDRESS(name), flag, 0644);
            int64_t theirs = real(257, (uint64_t) -100, ADDRESS(name), flag, 0644);
            if (result == -24) { if (theirs >= 0) real(3, theirs, 0, 0, 0); return; }
            if (result >= 0 && theirs >= 0) real_numbers[result] = theirs;
            else same(__LINE__, result, theirs);
            return;
        }
        case 3:
            same(__LINE__, OURS(3, number), real(3, real_number, 0, 0, 0));
            return;
        case 4: case 5: case 6:
            same(__LINE__, OURS(1, number, ADDRESS(data[0]), size), real(1, real_number, ADDRESS(data[1]), size, 0));
            return;
        case 7: case 8:
            result = OURS(0, number, ADDRESS(data[0]), size);
            same(__LINE__, result, real(0, real_number, ADDRESS(data[1]), size, 0));
            CHECK(result <= 0 || memcmp(data[0], data[1], result) == 0);
            return;
        case 9:
            result = OURS(17, number, ADDRESS(data[0]), size, position);
            same(__LINE__, result, real(17, real_number, ADDRESS(data[1]), size, position));
            CHECK(result <= 0 || memcmp(data[0], data[1], result) == 0);
            return;
        case 10:
            same(__LINE__, OURS(18, number, ADDRESS(data[0]), size, position), real(18, real_number, ADDRESS(data[1]), size, position));
            return;
        case 11: {
            int from = rand() % 4;
            int64_t offset = (int64_t) position - 1000;
            if (from == 3 || (is_open && task.linux_program->numbers[number]->kind == LINUX_FOLDER)) return;
            same(__LINE__, OURS(8, number, offset, from), real(8, real_number, offset, from, 0));
            return;
        }
        case 12:
            same(__LINE__, OURS(77, number, position), real(77, real_number, position, 0, 0));
            return;
        case 13:
            if (is_special(name)) return;
            same(__LINE__, OURS(87, ADDRESS(name)), real(87, ADDRESS(name), 0, 0, 0));
            return;
        case 14:
            if (is_special(name) || is_special(other)) return;
            result = OURS(82, ADDRESS(name), ADDRESS(other));
            if (result == -18) { // we never move a folder to another one
                CHECK(is_folder(name));
                return;
            }
            int64_t theirs = real(82, ADDRESS(name), ADDRESS(other), 0, 0);
            // if both names are wrong, it doesn't matter which one we complain about
            if ((result == -2 || result == -20) && (theirs == -2 || theirs == -20)) return;
            if (result == -21 && theirs == -39) return; // a file to the folder it is in
            same(__LINE__, result, theirs);
            return;
        case 15: {
            uint8_t a[144], b[144];
            check_info(OURS(4, ADDRESS(name), ADDRESS(a)), a, real(4, ADDRESS(name), ADDRESS(b), 0, 0), b);
            // we remember folders by name, and that may have changed
            if (is_open && task.linux_program->numbers[number]->kind == LINUX_FOLDER) return;
            check_info(OURS(5, number, ADDRESS(a)), a, real(5, real_number, ADDRESS(b), 0, 0), b);
            return;
        }
        case 16:
            check_list(name);
            return;
        case 17:
            if (is_special(name)) return;
            same(__LINE__, OURS(83, ADDRESS(name)), real(83, ADDRESS(name), 0755, 0, 0));
            return;
        case 18:
            if (is_special(name)) return;
            same(__LINE__, OURS(84, ADDRESS(name)), real(84, ADDRESS(name), 0, 0, 0));
            return;
        case 19:
            same(__LINE__, OURS(74, number), real(74, real_number, 0, 0, 0));
            same(__LINE__, OURS(76, ADDRESS(name), position), real(76, ADDRESS(name), position, 0, 0));
            return;
    }
}

static void close_real() {
    for (int i = 0; i < LINUX_FILES; i++) {
        if (task.linux_program->numbers[i] != NULL) real(3, real_numbers[i], 0, 0, 0);
    }
}

static void check_all_files() {
    for (size_t i = 0; i < NUM_NAMES; i++) {
        static uint8_t a[200000], b[200000];
        if (is_special(names[i]) || (strstr(names[i], "sub/..") != NULL && !is_folder("sub"))) continue;
        int64_t ours = OURS(2, ADDRESS(names[i]), 0), theirs = real(2, ADDRESS(names[i]), 0, 0, 0);
        CHECK((ours < 0) == (theirs < 0));
        if (ours < 0) continue;
        int64_t length = OURS(0, ours, ADDRESS(a), sizeof(a));
        same(__LINE__, length, real(0, theirs, ADDRESS(b), sizeof(b), 0));
        CHECK(length < (int64_t) sizeof(a) && (length <= 0 || memcmp(a, b, length) == 0));
        OURS(3, ours); real(3, theirs, 0, 0, 0);
    }
}

static void test_like_linux() {
    for (int round = 0; round < 250; round++) {
        srand(round);
        new_disk();
        char folder[16];
        snprintf(folder, sizeof(folder), "%d", round); // an empty one
        CHECK(real(83, ADDRESS(folder), 0755, 0, 0) == 0 && chdir(folder) == 0);
        for (int i = 0; i < 400; i++) random_step(round % 5 == 0 ? 40000 : 3000);
        check_all_files();
        close_real();
        CHECK(chdir("..") == 0);
        // with everything closed, the disk must be right, also after reading it again
        linux_close_all(task.linux_program);
        CHECK(fat_mount(&drive.volume, &device, 0, NUM_SECTORS));
        check_disk();
        end_program();
    }
}

static int64_t run(uint64_t number, uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
    return OURS(number, a, b, c, d);
}

static void test_special_cases() {
    uint8_t data[1000];
    new_disk();

    // bad addresses, numbers and names
    CHECK(run(2, 1, 0, 0, 0) == -14);
    CHECK(run(1, 77, ADDRESS(data), 1, 0) == -9);
    CHECK(run(1, UINT64_MAX, ADDRESS(data), 1, 0) == -9);
    CHECK(run(2, ADDRESS("what?"), 0101, 0, 0) == -22 && run(83, ADDRESS("a:b"), 0, 0, 0) == -2 && run(83, ADDRESS("end."), 0, 0, 0) == -22);
    CHECK(run(2, ADDRESS("hd7:/a"), 0, 0, 0) == -2);
    CHECK(run(999, 1, 2, 3, 4) == -38);
    int64_t file = run(2, ADDRESS("hd0:/a.txt"), 0102, 0, 0);
    CHECK(file == 0);
    CHECK(run(0, file, 1, 10, 0) == -14 && run(1, file, 1, 10, 0) == -14);
    CHECK(run(8, file, 1ull << 40, 0, 0) == 1ll << 40);
    CHECK(run(1, file, ADDRESS(data), 1, 0) == -27);
    CHECK(run(0, file, ADDRESS(data), 1, 0) == 0);
    CHECK(run(8, file, INT64_MAX, 1, 0) == -22);
    CHECK(run(77, file, 1ull << 33, 0, 0) == -27);

    // numbers that share a position, and too many of them
    int64_t copy = run(32, file, 0, 0, 0);
    CHECK(copy == 1 && run(8, file, 5, 0, 0) == 5 && run(8, copy, 0, 1, 0) == 5);
    CHECK(run(33, file, 20, 0, 0) == 20 && run(33, file, LINUX_FILES, 0, 0) == -9);
    CHECK(run(72, file, 1030, 10, 0) == 10 && run(72, 10, 1, 0, 0) == 1 && run(72, file, 1, 0, 0) == 0);
    while ((copy = run(32, file, 0, 0, 0)) >= 0) {}
    CHECK(copy == -24 && run(2, ADDRESS("a.txt"), 0, 0, 0) == -24);
    for (int i = 0; i < LINUX_FILES; i++) CHECK(run(3, i, 0, 0, 0) == 0);

    // devices
    file = run(2, ADDRESS("/dev/zero"), 2, 0, 0);
    data[5] = 1;
    CHECK(run(0, file, ADDRESS(data), 10, 0) == 10 && data[5] == 0 && run(1, file, ADDRESS(data), 10, 0) == 10);
    file = run(2, ADDRESS("/dev/null"), 2, 0, 0);
    CHECK(run(0, file, ADDRESS(data), 10, 0) == 0 && run(1, file, ADDRESS(data), 10, 0) == 10);
    CHECK(run(4, ADDRESS("/dev/null"), ADDRESS(data), 0, 0) == 0 && run(4, ADDRESS("/dev/nothing"), ADDRESS(data), 0, 0) == -2);

    // paths from an open folder, and the current one
    CHECK(run(83, ADDRESS("sub"), 0, 0, 0) == 0);
    int64_t folder = run(2, ADDRESS("sub"), 0200000, 0, 0);
    CHECK(run(257, folder, ADDRESS("new.txt"), 0101, 0) > 0);
    CHECK(run(4, ADDRESS("/sub/new.txt"), ADDRESS(data), 0, 0) == 0);
    CHECK(strcmp(task.folder.path, "/") == 0);
    CHECK(run(81, folder, 0, 0, 0) == 0 && run(79, ADDRESS(data), 5, 0, 0) == 5 && strcmp((char*) data, "/sub") == 0);
    CHECK(run(79, ADDRESS(data), 4, 0, 0) == -34);
    CHECK(run(80, ADDRESS("new.txt"), 0, 0, 0) == -20 && run(80, ADDRESS(".."), 0, 0, 0) == 0);

    // other capital letters are a new name for the same file
    CHECK(run(82, ADDRESS("/sub/new.txt"), ADDRESS("/sub/New.TXT"), 0, 0) == 0 && run(316, folder, ADDRESS("new.txt"), folder, ADDRESS("NEW.txt")) == 0);
    CHECK(run(82, ADDRESS("/sub"), ADDRESS("/Sub"), 0, 0) == 0 && run(82, ADDRESS("/SUB"), ADDRESS("/sub"), 0, 0) == 0);
    struct FatEntry entry;
    CHECK(fat_find(&drive.volume, "/sub/new.txt", &entry) == FAT_OK && strcmp(entry.name, "NEW.txt") == 0);
    CHECK(fat_find(&drive.volume, "/sub", &entry) == FAT_OK && strcmp(entry.name, "sub") == 0);

    // all shared libraries are in one folder
    CHECK(run(83, ADDRESS("/lib"), 0, 0, 0) == 0 && run(3, run(2, ADDRESS("/lib64/ld-linux-x86-64.so.2"), 0101, 0, 0), 0, 0, 0) == 0);
    CHECK(run(4, ADDRESS("/lib/x86_64-linux-gnu/ld-linux-x86-64.so.2"), ADDRESS(data), 0, 0) == 0 && run(4, ADDRESS("/usr/lib64//ld-linux-x86-64.so.2"), ADDRESS(data), 0, 0) == 0);
    CHECK(run(4, ADDRESS("/library"), ADDRESS(data), 0, 0) == -2 && run(4, ADDRESS("/usr/lib/a"), ADDRESS(data), 0, 0) == -2 && run(4, ADDRESS("/lib/../sub"), ADDRESS(data), 0, 0) == 0);

    // temporary files
    CHECK(run(4, ADDRESS("/tmpx"), ADDRESS(data), 0, 0) == -2 && run(4, ADDRESS("/tmp"), ADDRESS(data), 0, 0) == 0);
    int64_t temporary = run(2, ADDRESS("/tmp/tmpfAb3xYz"), 0302, 0600, 0);
    CHECK(temporary >= 0 && fat_find(&drive.volume, "/tmp/tmpfAb3xYz", &entry) == FAT_OK);
    CHECK(run(87, ADDRESS("/tmp/tmpfAb3xYz"), 0, 0, 0) == 0 && run(1, temporary, ADDRESS(data), 100, 0) == 100 && run(3, temporary, 0, 0, 0) == 0);

    // files have no permissions or links
    CHECK(run(90, ADDRESS("/sub/new.txt"), 0600, 0, 0) == 0 && run(90, ADDRESS("none"), 0600, 0, 0) == -2);
    CHECK(run(91, folder, 0600, 0, 0) == 0 && run(91, 31, 0600, 0, 0) == -9 && run(268, folder, ADDRESS("new.txt"), 0600, 0) == 0);
    CHECK(run(89, ADDRESS("/sub/new.txt"), ADDRESS(data), 100, 0) == real(89, ADDRESS("/etc/passwd"), ADDRESS(data), 100, 0));
    CHECK(run(267, folder, ADDRESS("none"), ADDRESS(data), 100) == real(89, ADDRESS("/none"), ADDRESS(data), 100, 0));
    CHECK(run(89, 1, ADDRESS(data), 100, 0) == -14);

    // without permission
    is_allowed = false;
    CHECK(run(90, ADDRESS("/sub/new.txt"), 0600, 0, 0) == -13);
    CHECK(run(2, ADDRESS("/sub/new.txt"), 1, 0, 0) == -13 && run(2, ADDRESS("/sub/new.txt"), 01000, 0, 0) == -13);
    CHECK(run(2, ADDRESS("x"), 0101, 0, 0) == -13 && run(87, ADDRESS("/sub/new.txt"), 0, 0, 0) == -13);
    CHECK(run(82, ADDRESS("/sub/new.txt"), ADDRESS("y"), 0, 0) == -13 && run(83, ADDRESS("y"), 0, 0, 0) == -13);
    CHECK(run(84, ADDRESS("sub"), 0, 0, 0) == -13 && run(76, ADDRESS("/sub/new.txt"), 0, 0, 0) == -13);
    CHECK(run(21, ADDRESS("/sub/new.txt"), 2, 0, 0) == -13 && run(21, ADDRESS("/sub/new.txt"), 4, 0, 0) == 0);
    is_allowed = true;
    end_program();
    check_disk();
}

// Ask both which files are ready.
static void test_waiting() {
    struct pollfd ours[5], theirs[5];
    const char* name = "/dev/null";
    new_disk();

    int64_t file = run(2, ADDRESS(name), 2, 0, 0);
    int real_file = real(2, ADDRESS(name), 2, 0, 0);
    for (int round = 0; round < 2000; round++) {
        for (int i = 0; i < 5; i++) {
            int kind = rand() % 3;
            ours[i] = (struct pollfd) { kind == 0 ? (int) file : kind == 1 ? -1 : 30, rand() % 0x200, 0x7777 };
            theirs[i] = ours[i];
            theirs[i].fd = kind == 0 ? real_file : kind == 1 ? -1 : 900;
        }
        CHECK(run(7, ADDRESS(ours), 5, 0, 0) == real(7, ADDRESS(theirs), 5, 0, 0));
        for (int i = 0; i < 5; i++) CHECK(ours[i].revents == theirs[i].revents);
    }
    real(3, real_file, 0, 0, 0);

    // the keyboard is the only one that has to be waited for
    int64_t keys = run(2, ADDRESS("/dev/tty"), 2, 0, 0);
    int64_t time[2] = { 1, 1 };
    ours[0] = (struct pollfd) { keys, POLLIN, 0 };
    now = 0;
    CHECK(run(7, ADDRESS(ours), 1, 50, 0) == 0 && now == 50 && ours[0].revents == 0);
    CHECK(run(271, ADDRESS(ours), 1, ADDRESS(time), 0) == 0 && now == 50 + 1001);
    has_keys = true;
    CHECK(run(7, ADDRESS(ours), 1, UINT32_MAX, 0) == 1 && ours[0].revents == POLLIN);
    CHECK(run(271, ADDRESS(ours), 1, 0, 0) == 1);
    has_keys = false;
    ours[0].events = POLLIN | POLLOUT;
    CHECK(run(7, ADDRESS(ours), 1, -1, 0) == 1 && ours[0].revents == POLLOUT);
    time[1] = 1000000000;
    CHECK(run(271, ADDRESS(ours), 1, ADDRESS(time), 0) == -22);
    // every device is a different one, as on Linux
    const char* devices[] = { "/dev/null", "/dev/zero", "/dev/urandom", "/dev/tty" };
    struct stat info[5], real_info;
    CHECK(run(5, 1, ADDRESS(&info[4]), 0, 0) == 0);
    for (int i = 0; i < 4; i++) {
        CHECK(run(4, ADDRESS(devices[i]), ADDRESS(&info[i]), 0, 0) == 0 && S_ISCHR(info[i].st_mode));
        for (int j = 0; j < i; j++) CHECK(info[i].st_ino != info[j].st_ino && info[i].st_rdev != info[j].st_rdev);
        if (i < 3) CHECK(real(4, ADDRESS(devices[i]), ADDRESS(&real_info), 0, 0) == 0 && real_info.st_rdev == info[i].st_rdev);
    }
    CHECK(info[3].st_ino == info[4].st_ino);

    // waiting for a number, without threads
    uint32_t numbers[2] = { 5, 0 };
    CHECK(run(202, ADDRESS(numbers), 1, 10, 0) == 0 && run(202, ADDRESS(numbers), 0x81, 10, 0) == 0);
    CHECK(run(202, ADDRESS(numbers), 0x80, 6, 0) == -11 && run(202, ADDRESS(numbers), 0x189, 6, 0) == -11);
    CHECK(run(202, ADDRESS(numbers) + 2, 0, 5, 0) == -22 && run(202, 8, 0, 5, 0) == -14 && run(202, ADDRESS(numbers), 77, 5, 0) == -38);
    task.is_stop_wanted = true;
    CHECK(run(202, ADDRESS(numbers), 0, 5, 0) == -4);
    task.is_stop_wanted = false;
    CHECK(run(7, 1, 1, 0, 0) == -14 && run(7, ADDRESS(ours), 1000, 0, 0) == -22 && run(7, 0, UINT64_MAX / 8 + 2, 0, 0) == -22);
    end_program();
}

// A full disk must give an answer, and lose nothing that it said was written.
// The same with our pipes and the real ones
static void test_pipes() {
    static uint8_t data[2][5000];
    int32_t ours[2], theirs[2];
    struct pollfd a[2], b[2];

    new_disk();
    signal(SIGPIPE, SIG_IGN);
    snprintf(step, sizeof(step), "pipes");
    same(__LINE__, OURS(293, ADDRESS(ours), 1), -22);
    same(__LINE__, OURS(293, 0, 0), -14);
    CHECK(OURS(293, ADDRESS(ours), 04000) == 0 && real(293, ADDRESS(theirs), 04000, 0, 0) == 0 && ours[0] == 0 && ours[1] == 1);
    for (int i = 0; i < 3000; i++) {
        uint64_t size = rand() % sizeof(data[0]);
        uint32_t waiting[2] = { 0 };

        // Linux can hold less in some cases, so stay below that
        same(__LINE__, OURS(16, ours[0], 0x541B, ADDRESS(&waiting[0])), real(16, theirs[0], 0x541B, ADDRESS(&waiting[1]), 0));
        CHECK(waiting[0] == waiting[1]);
        if (rand() % 2 && waiting[0] < 20000) {
            for (uint64_t j = 0; j < size; j++) data[0][j] = rand();
            same(__LINE__, OURS(1, ours[1], ADDRESS(data[0]), size), real(1, theirs[1], ADDRESS(data[0]), size, 0));
        } else {
            int64_t result = OURS(0, ours[0], ADDRESS(data[0]), size);
            same(__LINE__, result, real(0, theirs[0], ADDRESS(data[1]), size, 0));
            CHECK(result <= 0 || memcmp(data[0], data[1], result) == 0);
        }
        for (int j = 0; j < 2; j++) {
            a[j] = (struct pollfd) { ours[j], POLLIN | POLLOUT, 0 };
            b[j] = (struct pollfd) { theirs[j], POLLIN | POLLOUT, 0 };
        }
        same(__LINE__, OURS(7, ADDRESS(a), 2, 0), real(7, ADDRESS(b), 2, 0, 0));
        CHECK(a[0].revents == b[0].revents && a[1].revents == b[1].revents);
    }

    // what doesn't work with pipes
    uint8_t info[2][144];
    same(__LINE__, OURS(8, ours[0], 0, 0), real(8, theirs[0], 0, 0, 0));
    same(__LINE__, OURS(17, ours[0], ADDRESS(data[0]), 5, 0), real(17, theirs[0], ADDRESS(data[0]), 5, 0));
    same(__LINE__, OURS(0, ours[1], ADDRESS(data[0]), 5), real(0, theirs[1], ADDRESS(data[0]), 5, 0));
    same(__LINE__, OURS(1, ours[0], ADDRESS(data[0]), 5), real(1, theirs[0], ADDRESS(data[0]), 5, 0));
    same(__LINE__, OURS(77, ours[1], 5), real(77, theirs[1], 5, 0, 0));
    same(__LINE__, OURS(5, ours[0], ADDRESS(info[0])), real(5, theirs[0], ADDRESS(info[1]), 0, 0));
    CHECK((info[0][25] & 0xF0) == 0x10 && (info[1][25] & 0xF0) == 0x10);

    // without a writer, and without a reader
    same(__LINE__, OURS(3, ours[1]), real(3, theirs[1], 0, 0, 0));
    while (real(0, theirs[0], ADDRESS(data[1]), 5000, 0) > 0) { }
    while (OURS(0, ours[0], ADDRESS(data[0]), 5000) > 0) { }
    same(__LINE__, OURS(0, ours[0], ADDRESS(data[0]), 5), 0);
    same(__LINE__, OURS(7, ADDRESS(a), 1, 0), real(7, ADDRESS(b), 1, 0, 0));
    CHECK(a[0].revents == b[0].revents);
    OURS(3, ours[0]);
    real(3, theirs[0], 0, 0, 0);

    CHECK(OURS(22, ADDRESS(ours)) == 0 && real(22, ADDRESS(theirs), 0, 0, 0) == 0);
    same(__LINE__, OURS(3, ours[0]), real(3, theirs[0], 0, 0, 0));
    a[0].fd = ours[1];
    b[0].fd = theirs[1];
    same(__LINE__, OURS(7, ADDRESS(a), 1, 0), real(7, ADDRESS(b), 1, 0, 0));
    CHECK(a[0].revents == b[0].revents && sent_signals == 0);
    same(__LINE__, OURS(1, ours[1], ADDRESS(data[0]), 5), real(1, theirs[1], ADDRESS(data[0]), 5, 0));
    CHECK(sent_signals == SIGNAL_BIT(SIGNAL_PIPE));
    real(3, theirs[1], 0, 0, 0);
    end_program(); // closes the other one

    // what the command line gives a program, and what the next one keeps
    new_disk();
    CHECK(stream_make_pipe(&task.input, &task.output));
    CHECK(linux_open_first(task.linux_program, &task));
    CHECK(OURS(1, 1, ADDRESS("abc"), 3) == 3 && OURS(0, 0, ADDRESS(data[0]), 9) == 3 && memcmp(data[0], "abc", 3) == 0);
    CHECK(OURS(1, 0, ADDRESS("abc"), 3) == -9 && linux_get_file(2)->kind == LINUX_TERMINAL);
    CHECK(OURS(2, ADDRESS("/x"), 02000102) == 3 && OURS(32, 3) == 4);
    linux_close_on_start(task.linux_program);
    CHECK(linux_get_file(3) == NULL && linux_get_file(4) != NULL && linux_get_file(0) != NULL);
    stream_release(task.input);
    stream_release(task.output);
    end_program();
}

static void test_full() {
    static uint8_t data[30000], back[30000];
    int64_t result, total = 0;
    new_disk();
    for (size_t i = 0; i < sizeof(data); i++) data[i] = i * 7;
    int64_t file = run(2, ADDRESS("big"), 0102, 0, 0);
    while ((result = run(1, file, ADDRESS(data), sizeof(data), 0)) > 0) total += result;
    CHECK(result == -28 && total > 9000000);
    CHECK(run(8, file, 0, 2, 0) == total);
    CHECK(run(3, file, 0, 0, 0) == 0);
    file = run(2, ADDRESS("big"), 2, 0, 0);
    for (int64_t i = 0; i < total; i += result) {
        result = run(0, file, ADDRESS(back), sizeof(back), 0);
        CHECK(result > 0 && memcmp(data, back, result) == 0);
    }
    CHECK(run(77, file, 100, 0, 0) == 0);
    CHECK(run(1, run(2, ADDRESS("b"), 0101, 0, 0), ADDRESS(data), 20000, 0) == 20000);
    end_program();
    check_disk();
}

// If the power goes off at any moment, no cluster may belong to two files, except for
// a file that is being renamed.
static void test_power_cuts() {
    static uint8_t data[3000];
    for (int writes = 0; ; writes++) {
        new_disk();
        int64_t file = run(2, ADDRESS("old"), 0102, 0, 0);
        run(1, file, ADDRESS(data), 3000, 0);
        run(3, file, 0, 0, 0);
        writes_left = writes;
        file = run(2, ADDRESS("old"), 02001, 0, 0);
        run(1, file, ADDRESS(data), 3000, 0);
        run(74, file, 0, 0, 0);
        run(77, file, 700, 0, 0);
        int64_t other = run(2, ADDRESS("A new file, with a long name.text"), 0101, 0, 0);
        run(1, other, ADDRESS(data), 2500, 0);
        run(3, other, 0, 0, 0);
        run(87, ADDRESS("old"), 0, 0, 0);
        run(3, file, 0, 0, 0);
        bool is_done = writes_left > 0;
        writes_left = -1;
        end_program();

        CHECK(fat_mount(&drive.volume, &device, 0, NUM_SECTORS));
        struct FatEntry entry;
        uint8_t* seen = calloc(65536, 1);
        uint32_t index = 0;
        const uint16_t* fat = (const uint16_t*) (disk + drive.volume.fat_start * SECTOR_SIZE);
        while (fat_next_entry(&drive.volume, 0, &index, &entry) == FAT_OK) {
            uint32_t count = 0;
            for (uint32_t next = entry.cluster; next != 0 && next < 0xFFF8; next = fat[next]) {
                CHECK(next >= 2 && !seen[next]);
                seen[next] = 1;
                count++;
            }
            CHECK(count * drive.volume.sectors_per_cluster * SECTOR_SIZE >= entry.size);
        }
        free(seen);
        if (is_done) break;
    }
}

static void test_dates() {
    srand(1);
    for (int i = 0; i < 100000; i++) {
        time_t time = (uint64_t) rand() * 2 % 4102444800u;
        struct tm* date = gmtime(&time);
        CHECK(clock_from_date(date->tm_year + 1900, date->tm_mon + 1, date->tm_mday, date->tm_hour, date->tm_min, date->tm_sec) == (uint64_t) time);
    }
}

int main() {
    char folder[] = "/tmp/folf-linux-XXXXXX";
    disk = malloc(NUM_SECTORS * SECTOR_SIZE);
    CHECK(mkdtemp(folder) != NULL && chdir(folder) == 0);

    test_special_cases();
    test_waiting();
    test_like_linux();
    test_pipes();
    test_full();
    test_power_cuts();
    test_dates();

    char command[64];
    snprintf(command, sizeof(command), "rm -r %s", folder);
    CHECK(system(command) == 0);
    free(disk);
    printf("linux programs: all tests passed\n");
    return 0;
}
