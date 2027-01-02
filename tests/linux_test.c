// Tests for the files of Linux programs. Runs on the build machine: make test
//
// It does the same random things with our code and with the real Linux, and checks
// that every answer is the same.
#include "file_date.h"
#include "fat.h"
#include "folder_call.h"
#include "clock.h"
#include "console.h"
#include "linux_calls.h"
#include "linux_program.h"
#include "location.h"
#include "memory.h"
#include "net.h"
#include "permissions.h"
#include "processors.h"
#include "program.h"
#include "shared_memory.h"
#include "streams.h"
#include "string.h"
#include "tasks.h"
#include "other_files.h"
#include "drive_image.h"

#include <errno.h>
#include <poll.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/epoll.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
int chdir(const char* path);
char* getcwd(char* text, size_t size);
unsigned getuid();
char* strcpy(char* to, const char* from);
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
static uint64_t disk_sectors = NUM_SECTORS;
static uint8_t* disk;
static int writes_left = -1; // -1 for no limit
static uint32_t used_clusters;
static struct Drive drive = { .name = "hd0" };
static struct Task task;
static int memory_count_now = 0;

static bool disk_read(struct BlockDevice* device, uint64_t sector, void* data) {
    (void) device;
    CHECK(sector < disk_sectors);
    memcpy(data, disk + sector * SECTOR_SIZE, SECTOR_SIZE);
    return true;
}

static bool disk_write(struct BlockDevice* device, uint64_t sector, const void* data) {
    (void) device;
    CHECK(sector < disk_sectors);
    if (writes_left == 0) return false;
    if (writes_left > 0) writes_left--;
    memcpy(disk + sector * SECTOR_SIZE, data, SECTOR_SIZE);
    return true;
}

static bool disk_read_many(struct BlockDevice* device, uint64_t sector, uint32_t count, void* data) {
    (void) device;
    CHECK(count > 1 && count <= BLOCK_MOST_SECTORS && sector + count <= disk_sectors);
    memcpy(data, disk + sector * SECTOR_SIZE, count * SECTOR_SIZE);
    return true;
}

static bool disk_flush(struct BlockDevice* device) { (void) device; return true; }
static struct BlockDevice device = { .num_sectors = NUM_SECTORS, .read = disk_read, .write = disk_write, .flush = disk_flush, .read_many = disk_read_many };

static bool has_keys;
static uint64_t now;
struct Task* tasks_current() { return &task; }
struct Task* tasks_get(int number) { static struct Task none; return number == 1 ? &task : &none; }
int tasks_number(const struct Task* of) { (void) of; return 1; }
struct Location* location_current() { return &task.folder; }
struct Drive* drives_get(int number) { (void) number; return &drive; }
struct Drive* drives_find(const char* name) { return strcmp(name, "hd0") == 0 ? &drive : NULL; }
static bool is_allowed = true;

// The real ones are only used for links, owners and permissions.
static struct Account account = { .name = "ben", .number = 1000 };
static bool has_labels = false;
const struct Account* accounts_find(const char* name) { return strcmp(name, "ben") == 0 ? &account : NULL; }
const struct Account* accounts_find_number(uint32_t number) { return number == account.number ? &account : NULL; }
#define permissions_check real_permissions_check
#include "../src/impl/kernel/permissions.c"
#undef permissions_check
enum FatResult permissions_check(const struct Location* location, enum Access access) {
    if (has_labels) return real_permissions_check(location, access);
    return is_allowed || access == ACCESS_READ || access == ACCESS_SEE || access == ACCESS_RUN || access == ACCESS_ENTER ? FAT_OK : FAT_NOT_ALLOWED;
}
bool open_files_is_read(const struct Location* location, const struct FatEntry* entry) { (void) location; (void) entry; return false; }
void tasks_yield() {}
void random_bytes(uint8_t* data, size_t size) { for (size_t i = 0; i < size; i++) data[i] = rand(); }
void* memory_alloc(size_t size) { memory_count_now++; return calloc(1, size); }
void memory_free(void* memory) { memory_count_now -= memory != NULL; free(memory); }
// small numbers are bad addresses
bool swap_is_on() { return true; }
uint64_t swap_total() { return 300; }
uint64_t swap_used() { return 100; }
bool user_memory_check(uint64_t address, uint64_t size, bool can_write) { (void) can_write; return size == 0 || address > 4096; }
bool user_memory_copy_text(uint64_t address, char* text, size_t size) {
    if (address <= 4096) return false;
    for (size_t i = 0; i < size; i++) if ((text[i] = ((const char*) address)[i]) == '\0') return true;
    return false;
}
bool linux_terminal_exists(const struct LinuxFile* file) { (void) file; return true; }
void linux_release_input(struct LinuxInput* input) { if (input != NULL) input->users--; }
static struct LinuxInput window = { .users = 1 };
int64_t linux_terminal_read(const struct LinuxFile* file, uint8_t* data, uint64_t size) { (void) file; (void) data; (void) size; return 0; }
int64_t linux_terminal_write(const struct LinuxFile* file, const uint8_t* data, uint64_t size) { (void) file; (void) data; return size; }
int64_t linux_terminal_settings(const struct LinuxFile* file, uint64_t command, uint64_t address) { (void) file; (void) command; (void) address; return 0; }
bool linux_terminal_has_keys(const struct LinuxFile* file) { (void) file; return has_keys; }
uint64_t linux_terminal_news(const struct LinuxFile* file) { (void) file; return 0; }
void folder_find_home(struct Location* location) { *location = (struct Location) { .drive = &drive, .path = "/" }; }
uint64_t timer_ms() { return now; }
enum NetResult dhcp_get_address(const uint8_t mac[6]) { (void) mac; return NET_NO_ADDRESS; }
enum NetResult dns_find(const char* name, uint32_t* address) { (void) name; (void) address; return NET_BAD_NAME; }
void timer_rest() { now++; }
static uint64_t clock_seconds = 1798854900;
uint64_t clock_ms() { return clock_seconds * 1000; }
const uint8_t* built_in_certificates(uint32_t* size) { *size = 12; return (const uint8_t*) "certificates"; }
int64_t linux_get_priority(uint64_t a) { return a; }
int64_t linux_get_user() { return account.number; }
static bool has_desktop;
static int num_x11_starts;
bool desktop_start_x11() { num_x11_starts++; return has_desktop; }

struct Console* console_current() { return NULL; }
int console_number(const struct Console* console) { (void) console; return 0; }

// not tested here
bool linux_proc_find(int a, uint64_t b, bool c, char d[LINUX_TEXT_SIZE]) { (void) a; (void) b; (void) c; (void) d; return false; }
enum LinuxProcKind linux_proc_kind(const char* name) { (void) name; return PROC_NOTHING; }
int64_t linux_proc_get_info(const char* name, uint64_t a) { (void) name; return a; }
int64_t linux_proc_read_link(const char* name, uint64_t a, uint64_t b) { (void) name; return a + b; }
struct LinuxFile* linux_proc_follow(const char* name, struct Location* location) { (void) name; (void) location; return NULL; }
int64_t linux_proc_fill(struct LinuxFile* file) { (void) file; return 0; }
int64_t linux_proc_list(struct LinuxFile* file, uint64_t a, uint64_t b) { (void) file; return a + b; }
int64_t linux_get_system(uint64_t a) { return a; }
int64_t linux_set_memory_end(uint64_t a) { return a; }
int64_t linux_map(uint64_t a, uint64_t b, int c, int d, uint64_t e, uint64_t f) { return a + b + c + d + e + f; }
int64_t linux_unmap(uint64_t a, uint64_t b) { return a + b; }
int64_t linux_protect(uint64_t a, uint64_t b, int c) { return a + b + c; }
int64_t linux_advise_memory(uint64_t a, uint64_t b, int c) { return a + b + c; }
int64_t linux_check_memory(uint64_t a, uint64_t b, uint64_t c) { return a + b + c; }
int64_t linux_wait_any_child(int a, int64_t b, uint64_t c, int d, uint64_t e) { return a + b + c + d + e; }
void tasks_wait_if_paused() {}
void linux_terminal_init(struct LinuxTerminal* terminal) { memset(terminal, 0, sizeof(*terminal)); }
int64_t linux_save_memory(uint64_t a, uint64_t b, int c) { return a + b + c; }
int64_t linux_find_segment(int32_t a, uint64_t b, int c) { return a + b + c; }
int64_t linux_use_segment(int32_t a, uint64_t b, int c) { return a + b + c; }
int64_t linux_leave_segment(uint64_t a) { return a; }
int64_t linux_change_segment(int32_t a, int b, uint64_t c) { return a + b + c; }
void* pages_alloc_for_program(uint64_t keep) { (void) keep; return aligned_alloc(4096, 4096); }
void* user_memory_take_page() { return pages_alloc_for_program(0); }
void* user_memory_take_page_back() { return pages_alloc_for_program(0); }
bool user_memory_has_room_back() { return true; }
bool swap_read(uint32_t first, uint32_t count) { (void) first; (void) count; return false; }
uint8_t* swap_buffer() { return NULL; }
void swap_give_back(uint32_t place) { (void) place; }
void pages_free(void* page, uint64_t count) { (void) count; free(page); }
uint8_t* user_memory_reach(uint64_t page) { return (uint8_t*) page; }
int64_t linux_get_time(int a, uint64_t b) { return a + b; }
int64_t linux_get_clock_step(int a, uint64_t b) { return a + b; }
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
int64_t linux_block_for_call(uint64_t a, uint64_t b) { (void) a; (void) b; return 0; }
int64_t linux_unblock_after_call(int64_t a) { return a; }
int64_t linux_set_alarm(uint32_t a) { return a; }
int64_t linux_set_timer(int a, uint64_t b, uint64_t c) { return a + b + c; }
int64_t linux_get_timer(int a, uint64_t b) { return a + b; }
int64_t linux_get_waiting_signals(uint64_t a, uint64_t b) { return a + b; }
int64_t linux_wait_for_signals(uint64_t a, uint64_t b, uint64_t c, uint64_t d) { return a + b + c + d; }
int64_t linux_set_signal_stack(const struct CpuState* state, uint64_t a, uint64_t b) { (void) state; return a + b; }
int64_t linux_end_signal(struct CpuState* state) { return state->rax; }
void linux_run_signals(struct CpuState* state, int64_t call) { (void) state; (void) call; }
int64_t linux_fork(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e) { return a + b + c + d + e; }
void linux_exit_thread(int code) { exit(code); }
int64_t linux_set_number_address(uint64_t a) { return a; }
int64_t linux_get_processors(int64_t a, uint64_t b, uint64_t c) { return a + b + c; }
int64_t linux_use_number(uint64_t a, int b, uint32_t c, uint64_t d, uint64_t e, uint32_t f) { return a + b + c + d + e + f; }
int64_t linux_send_thread_signal(int64_t a, int64_t b, uint64_t c) { return a + b + c; }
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
    task.linux_program->input = &window;
    task.linux_thread = calloc(1, sizeof(struct LinuxThread));
}

static void end_program() {
    linux_close_all(task.linux_program);
    free(task.linux_program);
    free(task.linux_thread);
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

// ---- Watching folders (inotify), while the random things happen ----

#define OUR_WATCH 100
#define MAX_TOLD 200
static int64_t real_watch;
static bool is_watch_ended[100];
static bool had_folder_move;

struct Told { int number; uint32_t what; char name[40]; };

static int compare_told(const void* a, const void* b) { return memcmp(a, b, sizeof(struct Told)); }

static int read_told(bool is_ours, struct Told* told) {
    static uint8_t data[40000];
    int64_t size = is_ours ? OURS(0, OUR_WATCH, ADDRESS(data), sizeof(data)) : real(0, real_watch, ADDRESS(data), sizeof(data), 0);
    uint32_t pair = 0;
    int count = 0;
    if (size == -11) return 0;
    CHECK(size > 0);
    for (int64_t i = 0; i < size;) {
        uint32_t header[4];
        memcpy(header, data + i, sizeof(header));
        CHECK(header[3] % 16 == 0 && count < MAX_TOLD && strlen((char*) data + i + 16) < 40);
        struct Told* next = &told[count];
        memset(next, 0, sizeof(*next));
        next->number = header[0];
        next->what = header[1];
        if (header[3] > 0) snprintf(next->name, sizeof(next->name), "%s", data + i + 16);
        if (header[1] & 0x40) pair = header[2];
        if (header[1] & 0x80) CHECK(header[2] != 0 && (pair == 0 || pair == header[2]));
        i += 16 + header[3];
        // a removed file that is still open can be watched on Linux until it is closed
        if (is_ours && (header[1] & 0x8000)) is_watch_ended[header[0]] = true;
        if (header[1] & 0x8400) { if (!is_ours) CHECK(is_watch_ended[header[0]]); continue; }
        if (is_watch_ended[header[0]]) continue;
        // we remember open folders by name
        if (had_folder_move && (header[1] & 0x40000000) && (header[1] & 0x31)) continue;
        count++;
    }
    qsort(told, count, sizeof(*told), compare_told);
    int kept = 0;
    for (int i = 0; i < count; i++) {
        if (told[i].number > 0 && is_watch_ended[told[i].number]) continue;
        if (kept == 0 || compare_told(&told[i], &told[kept - 1]) != 0) told[kept++] = told[i];
    }
    return kept;
}

static void compare_told_things(bool is_folder_replaced) {
    static struct Told a[MAX_TOLD], b[MAX_TOLD];
    int count = read_told(true, a), real_count = read_told(false, b);
    int j = 0;
    for (int i = 0; i < count || j < real_count; i++) {
        if (i < count && is_folder_replaced && a[i].what == 0x40000200) continue; // it is removed first
        if (i >= count || j >= real_count || compare_told(&a[i], &b[j]) != 0) {
            for (int k = 0; k < count; k++) printf("ours %d %x %s\n", a[k].number, a[k].what, a[k].name);
            for (int k = 0; k < real_count; k++) printf("Linux %d %x %s\n", b[k].number, b[k].what, b[k].name);
            printf("FAILED: %s\n", step);
            exit(1);
        }
        j++;
    }
}

// Locks. The newer form belongs to what was opened, so one real program can have several.
struct Part { int16_t kind, from; int64_t start, size; int32_t program; };

static void test_locks() {
    for (int round = 0; round < 300; round++) {
        int64_t ours[5], theirs[5];
        srand(round);
        new_disk();
        real(3, real(2, ADDRESS("locks"), 01102, 0600, 0), 0, 0, 0);
        CHECK(OURS(3, OURS(2, ADDRESS("locks"), 01102)) == 0);
        for (int i = 0; i < 4; i++) {
            int flags = i == 3 && round % 3 == 0 ? rand() % 2 : 2;
            ours[i] = OURS(2, ADDRESS("locks"), flags); theirs[i] = real(2, ADDRESS("locks"), flags, 0, 0);
            CHECK(ours[i] >= 0 && theirs[i] >= 0);
        }
        ours[4] = OURS(32, ours[0]); theirs[4] = real(32, theirs[0], 0, 0, 0); // the same as the first
        if (linux_can_write(task.linux_program->numbers[ours[0]])) {
            same(__LINE__, OURS(77, ours[0], 50), real(77, theirs[0], 50, 0, 0));
        }
        for (int i = 0; i < 200; i++) {
            int which = rand() % 5, command = rand() % 12 == 0 ? 6 : rand() % 3 == 0 ? 36 : 37;
            struct Part a = { rand() % 30 == 0 ? 3 : rand() % 3, rand() % 30 == 0 ? 3 : rand() % 3, rand() % 60 - 10, rand() % 5 == 0 ? 0 : rand() % 50 - 15, rand() % 30 == 0 };
            if (rand() % 20 == 0) a.start = INT64_MAX - rand() % 3;
            if (rand() % 20 == 0) a.size = INT64_MAX - rand() % 3;
            if (command == 36 && a.kind >= 2) a.kind = 0; // newer Linux has another meaning for this
            struct Part b = a;
            snprintf(step, sizeof(step), "locks, round %d, step %d: %d on %d, kind %d from %d, %ld and %ld", round, i, command, which, a.kind, a.from, a.start, a.size);
            if (rand() % 8 == 0) {
                static const int kinds[] = { 1, 2, 8, 5, 6, 12, 0, 3, 4 };
                int how = kinds[rand() % 9] | (rand() % 9 != 0 ? 4 : 4);
                snprintf(step, sizeof(step), "locks, round %d, step %d: whole %d on %d", round, i, how, which);
                same(__LINE__, OURS(73, ours[which], how), real(73, theirs[which], how, 0, 0));
                continue;
            }
            if (rand() % 20 == 0) same(__LINE__, OURS(8, ours[which], i % 40, 0), real(8, theirs[which], i % 40, 0, 0));
            if (command == 6) { // with one program, these always work, but have a wall with the others
                same(__LINE__, OURS(72, ours[which], 6, ADDRESS(&a)), real(72, theirs[which], 6, ADDRESS(&b), 0));
                continue;
            }
            int64_t result = OURS(72, ours[which], command, ADDRESS(&a));
            same(__LINE__, result, real(72, theirs[which], command, ADDRESS(&b), 0));
            if (command == 36 && result == 0) same(__LINE__, a.kind == 2, b.kind == 2); // which one it names may differ
            if (rand() % 25 == 0 && which != 0 && which != 4) { // closing ends them
                same(__LINE__, OURS(3, ours[which]), real(3, theirs[which], 0, 0, 0));
                ours[which] = OURS(2, ADDRESS("locks"), 2); theirs[which] = real(2, ADDRESS("locks"), 2, 0, 0);
            }
        }
        for (int i = 0; i < 5; i++) { OURS(3, ours[i]); real(3, theirs[i], 0, 0, 0); }
        end_program();
    }
    real(87, ADDRESS("locks"), 0, 0, 0);
}

// The older form belongs to programs, so compare it with a simple list of bytes.
static void test_program_locks() {
    for (int round = 0; round < 300; round++) {
        struct LinuxProgram* programs[3];
        uint8_t bytes[3][64] = { 0 };
        int64_t numbers[3][2];
        srand(round);
        new_disk();
        programs[0] = task.linux_program; programs[1] = calloc(1, sizeof(struct LinuxProgram)); programs[2] = calloc(1, sizeof(struct LinuxProgram));
        for (int i = 0; i < 3; i++) {
            task.linux_program = programs[i];
            for (int j = 0; j < 2; j++) CHECK((numbers[i][j] = OURS(2, ADDRESS("locks"), 0102)) >= 0);
        }
        for (int i = 0; i < 200; i++) {
            int who = rand() % 3, start = rand() % 64, end = start + rand() % (64 - start), kind = rand() % 3;
            struct Part part = { kind, 0, start, end == 63 ? 0 : end - start + 1, 0 };
            bool is_free = true;
            snprintf(step, sizeof(step), "program locks, round %d, step %d", round, i);
            task.linux_program = programs[who];
            for (int j = 0; j < 3; j++) for (int k = start; k <= end; k++) {
                if (j != who && bytes[j][k] != 0 && kind != 2 && (kind == 1 || bytes[j][k] == 2)) is_free = false;
            }
            if (rand() % 40 == 0) { // closing either number ends all locks
                CHECK(OURS(3, numbers[who][1]) == 0 && (numbers[who][1] = OURS(2, ADDRESS("locks"), 2)) >= 0);
                memset(bytes[who], 0, 64);
                continue;
            }
            if (rand() % 4 == 0 && kind != 2) {
                CHECK(OURS(72, numbers[who][0], 5, ADDRESS(&part)) == 0 && (part.kind == 2) == is_free);
                if (!is_free) CHECK(part.program == 1 && part.start <= end);
                continue;
            }
            same(__LINE__, OURS(72, numbers[who][rand() % 2], 6, ADDRESS(&part)), is_free ? 0 : -11);
            if (is_free) memset(&bytes[who][start], kind == 2 ? 0 : kind + 1, end - start + 1);
        }
        task.linux_program = programs[1]; linux_close_all(programs[1]); free(programs[1]);
        memset(bytes[1], 0, 64);
        task.linux_program = calloc(1, sizeof(struct LinuxProgram)); // one becomes another
        task.linux_program->input = &window;
        struct LinuxProgram* next = task.linux_program;
        memcpy(next->numbers, programs[2]->numbers, sizeof(next->numbers));
        linux_move_locks(next, programs[2]); free(programs[2]);
        task.linux_program = programs[0];
        for (int k = 0; k < 64; k++) {
            struct Part part = { 1, 0, k, 1, 0 };
            CHECK(OURS(72, numbers[0][0], 5, ADDRESS(&part)) == 0 && (part.kind == 2) == (bytes[2][k] == 0));
        }
        task.linux_program = next; linux_close_all(next); free(next);
        task.linux_program = programs[0];
        end_program();
    }
}

// Programs that load a file must get what is in it now, whatever happened to it or to its name before.
static void test_loaded_files() {
    static uint8_t right[4][40000], data[40000];
    static const char* const names[] = { "one", "two", "three", "four" };
    for (int round = 0; round < 150; round++) {
        uint64_t size[4] = { 0 }, kept[30]; // pages that programs still have
        static uint8_t was[30][4096]; // and what must stay in them
        bool is_there[4] = { false };
        int num_kept = 0;
        srand(round);
        new_disk();
        for (int i = 0; i < 200; i++) {
            int a = rand() % 4, b = rand() % 4, call = rand() % 8;
            uint64_t position = rand() % 30000, length = rand() % 9000;
            if (!is_there[a] || call == 0) { // new, or with other things in it, and often of the same size
                if (is_there[a] && rand() % 2) { CHECK(OURS(87, ADDRESS(names[a])) == 0); is_there[a] = false; }
                int64_t file = OURS(2, ADDRESS(names[a]), 01102);
                CHECK(file >= 0);
                size[a] = rand() % 2 ? 20000 : rand() % 40000;
                for (uint64_t j = 0; j < size[a]; j++) right[a][j] = rand();
                CHECK(OURS(1, file, ADDRESS(right[a]), size[a]) == (int64_t) size[a] && OURS(3, file) == 0);
                is_there[a] = true;
            } else if (call == 1 && a != b) {
                CHECK(OURS(82, ADDRESS(names[a]), ADDRESS(names[b])) == 0);
                memcpy(right[b], right[a], size[a]); size[b] = size[a]; is_there[b] = true; is_there[a] = false;
            } else if (call == 2) {
                int64_t file = OURS(2, ADDRESS(names[a]), 2);
                if (position > size[a]) position = size[a];
                for (uint64_t j = 0; j < length; j++) data[j] = rand();
                CHECK(OURS(18, file, ADDRESS(data), length, position) == (int64_t) length);
                memcpy(right[a] + position, data, length); if (position + length > size[a]) size[a] = position + length;
                CHECK(OURS(3, file) == 0);
            } else if (call == 3 && position < size[a]) {
                CHECK(OURS(76, ADDRESS(names[a]), position) == 0);
                size[a] = position;
            } else if (call == 4 && num_kept > 0) {
                int which = rand() % num_kept;
                CHECK(memcmp((void*) kept[which], was[which], 4096) == 0);
                shared_memory_remove_user(kept[which]); shared_memory_clean();
                kept[which] = kept[--num_kept]; memcpy(was[which], was[num_kept], 4096);
            } else {
                int64_t file = OURS(2, ADDRESS(names[a]), 0);
                struct SharedFile* shared = task.linux_program->numbers[file]->file;
                struct SharedMemory* memory = shared_memory_of_loaded(shared);
                struct SharedMemory* again = shared_memory_of_loaded(shared);
                CHECK(memory != NULL && again == memory);
                shared_memory_release(again);
                uint64_t first = rand() % 10, count = rand() % 5 + 1;
                CHECK(shared_memory_load(memory, shared, first, count));
                for (uint64_t page = first; page < first + count; page++) {
                    uint64_t address = shared_memory_get_page(memory, page, false), start = page * 4096;
                    uint64_t good = start < size[a] ? size[a] - start < 4096 ? size[a] - start : 4096 : 0;
                    memset(data, 0, 4096); memcpy(data, right[a] + start, good);
                    CHECK(address != 0 && memcmp((void*) address, data, 4096) == 0);
                    if (num_kept == 30) { shared_memory_remove_user(kept[--num_kept]); }
                    { shared_memory_add_user(address); kept[num_kept] = address; memcpy(was[num_kept++], data, 4096); }
                }
                shared_memory_release(memory); shared_memory_clean();
                CHECK(OURS(3, file) == 0 && !shared_files_is_drive_used(&drive));
            }
        }
        while (num_kept > 0) shared_memory_remove_user(kept[--num_kept]);
        shared_memory_clean();
        end_program();
    }
    new_disk();
    // while programs share a file to change it, its memory can't be loaded
    int64_t file = OURS(2, ADDRESS("shared"), 0102);
    struct SharedFile* shared = task.linux_program->numbers[file]->file;
    struct SharedMemory* memory = shared_memory_of_file(shared);
    CHECK(shared_memory_of_loaded(shared) == NULL);
    shared_memory_release(memory); shared_memory_clean();
    CHECK(OURS(87, ADDRESS("shared")) == 0 && shared_memory_of_loaded(shared) == NULL && OURS(3, file) == 0);

    // another program that opens the same file later gets the same page, but not after a change
    uint64_t pages[4];
    for (int i = 0; i < 4; i++) {
        file = OURS(2, ADDRESS("library"), i == 0 ? 0102 : 2);
        CHECK(i != 0 || OURS(1, file, ADDRESS(right[0]), 9000) == 9000);
        if (i == 3) CHECK(OURS(18, file, ADDRESS("x"), 1, 5000) == 1);
        shared = task.linux_program->numbers[file]->file;
        memory = shared_memory_of_loaded(shared);
        CHECK(memory != NULL && shared_memory_load(memory, shared, 1, 1));
        pages[i] = shared_memory_get_page(memory, 1, false);
        shared_memory_add_user(pages[i]);
        shared_memory_release(memory); shared_memory_clean();
        CHECK(OURS(3, file) == 0);
    }
    CHECK(pages[0] == pages[1] && pages[1] == pages[2] && shared_memory_users(pages[0]) == 3 && pages[3] != pages[0]);
    CHECK(((uint8_t*) pages[3])[5000 - 4096] == 'x' && memcmp((void*) pages[0], right[0] + 4096, 9000 - 2 * 4096) == 0);
    for (int i = 0; i < 4; i++) shared_memory_remove_user(pages[i]);
    shared_memory_clean();
    end_program();
}

// A file that is in the memory of programs. Whoever reads it must always get the newest.
static void test_shared_memory() {
    static uint8_t right[70000], data[20000];
    for (int round = 0; round < 200; round++) {
        uint64_t pages[17] = { 0 }; // those that a program has
        uint64_t size = 0;
        srand(round);
        new_disk();
        memset(right, 0, sizeof(right));
        int64_t file = OURS(2, ADDRESS("memory"), 0102);
        CHECK(file >= 0);
        for (int i = 0; i < 150; i++) {
            uint64_t position = rand() % 65536, length = rand() % (rand() % 3 == 0 ? 20000 : 300);
            if (position + length > 65536) length = 65536 - position;
            struct SharedFile* shared = task.linux_program->numbers[file]->file;
            int call = rand() % 9, page = rand() % 16;
            if (call < 2) { // normal writing
                for (uint64_t j = 0; j < length; j++) data[j] = rand();
                CHECK(OURS(18, file, ADDRESS(data), length, position) == (int64_t) length);
                if (length > 0) { memcpy(right + position, data, length); if (position + length > size) size = position + length; }
            } else if (call < 4) {
                int64_t count = position >= size ? 0 : length < size - position ? length : size - position;
                CHECK(OURS(17, file, ADDRESS(data), length, position) == count && memcmp(data, right + position, count) == 0);
            } else if (call == 4 && pages[page] == 0) {
                struct SharedMemory* memory = shared_memory_of_file(shared);
                pages[page] = shared_memory_get_page(memory, page, true);
                CHECK(pages[page] != 0 && memcmp((void*) pages[page], right + page * 4096, page * 4096u < size ? (size - page * 4096 < 4096 ? size - page * 4096 : 4096) : 0) == 0);
                shared_memory_add_user(pages[page]);
                shared_memory_release(memory); shared_memory_clean();
            } else if (call == 5 && pages[page] != 0) {
                shared_memory_remove_user(pages[page]); shared_memory_clean(); pages[page] = 0;
            } else if (call == 6 && pages[page] != 0 && page * 4096u < size) { // the program changes its memory
                uint64_t most = size - page * 4096 < 4096 ? size - page * 4096 : 4096, start = rand() % most, count = rand() % (most - start + 1);
                for (uint64_t j = start; j < start + count; j++) right[page * 4096 + j] = ((uint8_t*) pages[page])[j] = rand();
            } else if (call == 7 && rand() % 4 == 0) {
                CHECK(OURS(77, file, position) == 0);
                if (position < size) memset(right + position, 0, size - position);
                size = position;
            } else if (call == 8) {
                CHECK(OURS(74, file) == 0);
                uint32_t done; // now the disk has it, without looking at the memory
                CHECK(shared_file_read(shared, 0, data, sizeof(data), &done) == FAT_OK && memcmp(data, right, done) == 0);
            }
        }
        CHECK(OURS(3, file) == 0); // the memory keeps the file open
        for (int i = 0; i < 16; i++) if (pages[i] != 0) shared_memory_remove_user(pages[i]);
        shared_memory_clean();
        file = OURS(2, ADDRESS("memory"), 0);
        for (uint64_t i = 0; i < size; i += sizeof(data)) {
            int64_t count = OURS(0, file, ADDRESS(data), sizeof(data));
            CHECK(count == (int64_t) (size - i < sizeof(data) ? size - i : sizeof(data)) && memcmp(data, right + i, count) == 0);
        }
        CHECK(OURS(0, file, ADDRESS(data), sizeof(data)) == 0);
        check_disk();
        end_program();
    }

    new_disk(); // memory with a name, and without
    int64_t file = OURS(319, ADDRESS("some name"), 1);
    CHECK(file >= 0 && OURS(1, file, ADDRESS("fox"), 3) == 3 && OURS(17, file, ADDRESS(data), 9, 0) == 3);
    CHECK(OURS(319, ADDRESS("x"), 8) == LINUX_BAD_VALUE && OURS(319, 0, 0) == LINUX_BAD_ADDRESS);
    int64_t other = OURS(2, ADDRESS("/dev/shm/first"), 0302);
    CHECK(other >= 0 && OURS(86, ADDRESS("/dev/shm/first"), ADDRESS("/dev/shm/second")) == 0);
    CHECK(OURS(2, ADDRESS("/dev/shm/first"), 2) == LINUX_NOT_FOUND && OURS(2, ADDRESS("/dev/shm/second"), 2) >= 0);
    CHECK(OURS(86, ADDRESS("/dev/shm/second"), ADDRESS("third")) == LINUX_NOT_PERMITTED && OURS(88, ADDRESS("a"), ADDRESS("b")) == LINUX_NOT_PERMITTED);
    end_program();
}

static void test_watching() {
    static const uint32_t masks[] = { 0xFFF, 0xFFF, 0x3C0, 0x2, 0x80000FFF, 0x1000FFF, 0x20000008, 0x10000FFF, 0x30000001, 0, 0x8000, 0x100 };
    for (int round = 0; round < 200; round++) {
        srand(round);
        new_disk();
        memset(is_watch_ended, 0, sizeof(is_watch_ended));
        had_folder_move = false;
        char folder[16];
        snprintf(folder, sizeof(folder), "w%d", round);
        CHECK(real(83, ADDRESS(folder), 0755, 0, 0) == 0 && chdir(folder) == 0);
        int64_t number = OURS(294, 04000);
        real_watch = real(294, 04000, 0, 0, 0);
        CHECK(number == 0 && real_watch >= 0 && OURS(33, 0, OUR_WATCH) == OUR_WATCH && OURS(3, 0) == 0);
        CHECK(OURS(254, OUR_WATCH, ADDRESS("."), 0xFFF) == 1 && real(254, real_watch, ADDRESS("."), 0xFFF, 0) == 1);
        int last = 1;
        for (int i = 0; i < 300; i++) {
            if (rand() % 6 == 0) {
                const char* name = random_name();
                uint32_t mask = masks[rand() % (sizeof(masks) / sizeof(masks[0]))];
                if (is_special(name)) continue;
                snprintf(step, sizeof(step), "round %d: watch %s for %x", round, name, mask);
                int64_t result = OURS(254, OUR_WATCH, ADDRESS(name), mask);
                same(__LINE__, result, real(254, real_watch, ADDRESS(name), mask, 0));
                if (result > last) last = result;
            } else if (rand() % 30 == 0) {
                int old = 2 + rand() % last;
                snprintf(step, sizeof(step), "round %d: don't watch %d", round, old);
                if (is_watch_ended[old]) continue;
                same(__LINE__, OURS(255, OUR_WATCH, old), real(255, real_watch, old, 0, 0));
            } else {
                static bool was[NUM_NAMES];
                bool is_replaced = false;
                for (size_t j = 0; j < NUM_NAMES; j++) was[j] = is_folder(names[j]);
                random_step(3000);
                for (size_t j = 0; j < NUM_NAMES; j++) had_folder_move |= was[j] && !is_folder(names[j]);
                char to[40];
                if (strstr(step, "14 ") == step) {
                    for (size_t j = 0; j < NUM_NAMES; j++) {
                        snprintf(to, sizeof(to), " %s file", names[j]);
                        is_replaced |= was[j] && strstr(step, to) != NULL;
                    }
                }
                compare_told_things(is_replaced);
                continue;
            }
            compare_told_things(false);
        }
        close_real();
        real(3, real_watch, 0, 0, 0);
        CHECK(chdir("..") == 0);
        end_program();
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

    // files have no permissions or links here
    CHECK(run(90, ADDRESS("/sub/new.txt"), 0600, 0, 0) == 0 && run(90, ADDRESS("none"), 0600, 0, 0) == -2);
    CHECK(run(91, folder, 0600, 0, 0) == 0 && run(91, 31, 0600, 0, 0) == -9 && run(268, folder, ADDRESS("new.txt"), 0600, 0) == 0);
    CHECK(run(89, ADDRESS("/sub/new.txt"), ADDRESS(data), 100, 0) == real(89, ADDRESS("/etc/passwd"), ADDRESS(data), 100, 0));
    CHECK(run(267, folder, ADDRESS("none"), ADDRESS(data), 100) == real(89, ADDRESS("/none"), ADDRESS(data), 100, 0));
    CHECK(run(89, 1, ADDRESS(data), 100, 0) == -14);

    // without permission
    is_allowed = false;
    CHECK(run(90, ADDRESS("/sub/new.txt"), 0600, 0, 0) == -1);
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
static uint32_t get_mode(const char* path) {
    uint8_t info[144];
    uint32_t mode;

    CHECK(run(4, ADDRESS(path), ADDRESS(info), 0, 0) == 0);
    memcpy(&mode, info + 24, sizeof(mode));
    return mode;
}

// Only "can it be changed" is kept, as the read-only label of the disk.
static void test_program_folders() {
    struct Location location;
    const char* others[] = { "/bin/sort", "/usr/local/bin/sort", "/usr/sbin/sort", "/sbin/sort", "/usr/games/sort" };

    new_disk();
    CHECK(run(83, ADDRESS("/programs"), 0, 0, 0) == 0 && run(83, ADDRESS("/usr"), 0, 0, 0) == 0 && run(83, ADDRESS("/usr/bin"), 0, 0, 0) == 0);
    for (int i = 0; i < 2; i++) {
        int64_t file = run(2, ADDRESS(i == 0 ? "/programs/sort" : "/programs/sh"), 0102, 0, 0);
        CHECK(file >= 0 && run(3, file, 0, 0, 0) == 0);
    }
    CHECK(linux_find_system("/bin/sort", &location) && strcmp(location.path, "/usr/bin/sort") == 0);
    linux_find_other_program(&location);
    CHECK(strcmp(location.path, "/programs/sort") == 0 && run(21, ADDRESS("/usr/bin/sort"), 0, 0, 0) == -2);

    // its own one comes first, and writing it doesn't change ours
    int64_t file = run(2, ADDRESS("/bin/sort"), 0102, 0, 0);
    CHECK(run(1, file, ADDRESS("abc"), 3, 0) == 3 && run(3, file, 0, 0, 0) == 0);
    for (int i = 0; i < 5; i++) {
        CHECK(linux_find_system(others[i], &location) && run(21, ADDRESS(others[i]), 0, 0, 0) == 0);
        linux_find_other_program(&location);
        CHECK(strcmp(location.path, "/usr/bin/sort") == 0);
    }
    CHECK(run(87, ADDRESS("/bin/sort"), 0, 0, 0) == 0 && run(21, ADDRESS("/programs/sort"), 0, 0, 0) == 0);

    const char* same[] = { "/usr/bin/nothing", "/usr/bin", "/usr/binary/sh", "/sh" };
    for (int i = 0; i < 4; i++) {
        memcpy(location.path, same[i], strlen(same[i]) + 1);
        linux_find_other_program(&location);
        CHECK(strcmp(location.path, same[i]) == 0);
    }
    end_program();
}

static void test_read_only() {
    new_disk();
    int64_t file = run(2, ADDRESS("hd0:/a.txt"), 0102, 0, 0);
    int64_t reader = run(2, ADDRESS("hd0:/a.txt"), 0, 0, 0);
    CHECK(file >= 0 && reader >= 0 && get_mode("hd0:/a.txt") == 0100755);

    CHECK(run(90, ADDRESS("hd0:/a.txt"), 0444, 0, 0) == 0 && get_mode("hd0:/a.txt") == 0100555);
    CHECK(run(1, file, ADDRESS("abc"), 3, 0) == 3); // it was open before
    CHECK(run(2, ADDRESS("hd0:/a.txt"), 1, 0, 0) == -13 && run(21, ADDRESS("hd0:/a.txt"), 2, 0, 0) == -13);
    // it can still get another name or be removed, also if it takes the place of another
    for (int i = 0; i < 2; i++) { // the second time it isn't open
        const char* name = i == 0 ? "hd0:/a.txt" : "hd0:/c.txt";
        if (i == 1) { int64_t new = run(2, ADDRESS(name), 0102, 0, 0); CHECK(run(3, new, 0, 0, 0) == 0 && run(90, ADDRESS(name), 0444, 0, 0) == 0); }
        int64_t old = run(2, ADDRESS("hd0:/b.txt"), 0102, 0, 0);
        CHECK(run(3, old, 0, 0, 0) == 0 && run(90, ADDRESS("hd0:/b.txt"), 0444, 0, 0) == 0);
        CHECK(run(82, ADDRESS(name), ADDRESS("hd0:/b.txt"), 0, 0) == 0 && get_mode("hd0:/b.txt") == 0100555 && run(21, ADDRESS(name), 0, 0, 0) == -2);
        CHECK(run(82, ADDRESS("hd0:/b.txt"), ADDRESS(name), 0, 0) == 0 && get_mode(name) == 0100555 && run(21, ADDRESS("hd0:/b.txt"), 0, 0, 0) == -2);
    }
    CHECK(run(87, ADDRESS("hd0:/c.txt"), 0, 0, 0) == 0 && run(21, ADDRESS("hd0:/c.txt"), 0, 0, 0) == -2);
    CHECK(run(91, reader, 0644, 0, 0) == -1 && run(91, reader, 0400, 0, 0) == 0); // the second one changes nothing
    CHECK(run(91, file, 0644, 0, 0) == 0 && get_mode("hd0:/a.txt") == 0100755);
    CHECK(run(91, file, 0, 0, 0) == 0 && run(3, file, 0, 0, 0) == 0 && run(3, reader, 0, 0, 0) == 0);
    CHECK(get_mode("hd0:/a.txt") == 0100555); // still there after saving
    CHECK(run(268, -100, ADDRESS("hd0:/a.txt"), 0600, 0) == 0 && get_mode("hd0:/a.txt") == 0100755);

    // a removed file must not change the one that has its place now
    file = run(2, ADDRESS("hd0:/a.txt"), 1, 0, 0);
    CHECK(run(87, ADDRESS("hd0:/a.txt"), 0, 0, 0) == 0);
    int64_t other = run(2, ADDRESS("hd0:/b.txt"), 0102, 0, 0);
    CHECK(run(91, file, 0444, 0, 0) == 0 && get_mode("hd0:/b.txt") == 0100755);
    CHECK(run(3, file, 0, 0, 0) == 0 && run(3, other, 0, 0, 0) == 0);

    CHECK(run(83, ADDRESS("hd0:/folder"), 0, 0, 0) == 0 && run(90, ADDRESS("hd0:/folder"), 0, 0, 0) == 0);
    CHECK(run(84, ADDRESS("hd0:/folder"), 0, 0, 0) == 0); // folders have no label
    CHECK(run(90, ADDRESS("hd0:/none"), 0, 0, 0) == -2 && run(91, 50, 0, 0, 0) == -9);
    CHECK(run(280, -100, ADDRESS("hd0:/b.txt"), 0, 0) == 0 && run(280, 50, 0, 0, 0) == -9);
    end_program();
}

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

// ---- Sockets ----

// Let packets arrive.
static void settle() {
    for (int i = 0; i < 6; i++) { now++; net_poll(); }
}

static int64_t real6(long number, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
    long result = syscall(number, a, b, c, d, e, f);
    return result < 0 ? -errno : result;
}

static int flow_kind; // what the pair is: 0 local, 1 a connection, 2 packets
static bool flow_ip6; // and what addresses it uses

// Two sockets that are connected to each other, on both systems
static void make_pairs(int32_t ours[2], int32_t theirs[2]) {
    if (flow_kind == 0) {
        same(__LINE__, OURS(53, 1, 1 | 04000, 0, ADDRESS(ours)), real(53, 1, 1 | 04000, 0, ADDRESS(theirs)));
        return;
    }
    int type = flow_kind == 1 ? SOCK_STREAM : SOCK_DGRAM;
    int family = flow_ip6 ? AF_INET6 : AF_INET;
    socklen_t size = flow_ip6 ? 28 : 16;
    struct sockaddr_in6 a = { 0 };
    if (flow_ip6) a = (struct sockaddr_in6) { .sin6_family = AF_INET6, .sin6_addr = IN6ADDR_LOOPBACK_INIT };
    else *(struct sockaddr_in*) &a = (struct sockaddr_in) { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    struct sockaddr_in6 b = a;
    socklen_t size_a = sizeof(a), size_b = sizeof(b);
    int server = OURS(41, family, type, 0), real_server = real(41, family, type, 0, 0);
    same(__LINE__, OURS(49, server, ADDRESS(&a), size), real(49, real_server, ADDRESS(&b), size, 0));
    same(__LINE__, OURS(51, server, ADDRESS(&a), ADDRESS(&size_a)), real(51, real_server, ADDRESS(&b), ADDRESS(&size_b), 0));
    CHECK(size_a == size && size_b == size && a.sin6_port != 0 && a.sin6_family == family);
    b.sin6_port = a.sin6_port; CHECK(memcmp(&a, &b, size) == 0);
    real(51, real_server, ADDRESS(&b), ADDRESS(&size_b), 0);
    if (flow_kind == 1) same(__LINE__, OURS(50, server, 5), real(50, real_server, 5, 0, 0));
    ours[0] = OURS(41, family, type, 0);
    theirs[0] = real(41, family, type, 0, 0);
    same(__LINE__, OURS(42, ours[0], ADDRESS(&a), size), real(42, theirs[0], ADDRESS(&b), size, 0));
    settle();
    if (flow_kind == 1) {
        ours[1] = OURS(288, server, ADDRESS(&a), ADDRESS(&size_a), 04000);
        theirs[1] = real(288, real_server, ADDRESS(&b), ADDRESS(&size_b), 04000);
        CHECK(ours[1] >= 0 && theirs[1] >= 0 && size_a == size && a.sin6_port != 0);
        same(__LINE__, OURS(3, server), real(3, real_server, 0, 0, 0));
    } else {
        ours[1] = server;
        theirs[1] = real_server;
        OURS(51, ours[0], ADDRESS(&a), ADDRESS(&size_a)); real(51, theirs[0], ADDRESS(&b), ADDRESS(&size_b), 0);
        same(__LINE__, OURS(42, server, ADDRESS(&a), size), real(42, real_server, ADDRESS(&b), size, 0));
    }
    int yes = 1;
    for (int i = 0; i < 2 && flow_kind == 1; i++) real6(54, theirs[i], 6, 1, ADDRESS(&yes), 4, 0); // don't hold small parts back
    for (int i = 0; i < 2; i++) same(__LINE__, OURS(16, ours[i], 0x5421, ADDRESS(&yes)), real(16, theirs[i], 0x5421, ADDRESS(&yes), 0));
}

static void compare_ready(const int32_t ours[2], const int32_t theirs[2], const bool is_closed[2]) {
    struct pollfd a[2], b[2];
    fd_set sets[2][3];
    struct timeval none = { 0, 0 };
    int wanted = rand() % 2 ? POLLIN | POLLOUT | 0x2000 : rand();
    for (int j = 0; j < 2; j++) {
        a[j] = (struct pollfd) { is_closed[j] ? -1 : ours[j], wanted & 0x21C7, 0 };
        b[j] = (struct pollfd) { is_closed[j] ? -1 : theirs[j], wanted & 0x21C7, 0 };
    }
    same(__LINE__, OURS(7, ADDRESS(a), 2, 0), real(7, ADDRESS(b), 2, 0, 0));
    for (int j = 0; j < 2; j++) if (a[j].revents != b[j].revents) { printf("end %d: %x but %x\n", j, a[j].revents, b[j].revents); CHECK(false); }
    for (int i = 0; i < 3; i++) {
        FD_ZERO(&sets[0][i]); FD_ZERO(&sets[1][i]);
        for (int j = 0; j < 2; j++) if (!is_closed[j] && rand() % 4) { FD_SET(ours[j], &sets[0][i]); FD_SET(theirs[j], &sets[1][i]); }
    }
    same(__LINE__, OURS(23, 64, ADDRESS(&sets[0][0]), ADDRESS(&sets[0][1]), ADDRESS(&sets[0][2]), ADDRESS(&none)),
        real6(23, 64, ADDRESS(&sets[1][0]), ADDRESS(&sets[1][1]), ADDRESS(&sets[1][2]), ADDRESS(&none), 0));
    for (int i = 0; i < 3; i++) for (int j = 0; j < 2; j++) CHECK(is_closed[j] || !FD_ISSET(ours[j], &sets[0][i]) == !FD_ISSET(theirs[j], &sets[1][i]));
}

static void test_sockets() {
    static uint8_t data[2][6000];
    for (int round = 0; round < 1500; round++) {
        int32_t ours[2], theirs[2];
        bool is_closed[2] = { false };
        int waiting[2] = { 0 };
        srand(round);
        new_disk();
        flow_kind = round % 3;
        flow_ip6 = round / 3 % 2;
        snprintf(step, sizeof(step), "making sockets, kind %d, round %d", flow_kind, round);
        make_pairs(ours, theirs);
        for (int i = 0; i < 60; i++) {
            int end = rand() % 2, call = rand() % 12;
            uint64_t size = rand() % 4 ? rand() % 1400 : rand() % 3;
            int flags = 0x4040 | (rand() % 6 == 0 ? 2 : 0) | (rand() % 6 == 0 ? 0x20 : 0);
            snprintf(step, sizeof(step), "kind %d, round %d, step %d: %d on %d size %ld flags %x", flow_kind, round, i, call, end, (long) size, flags);
            if (flow_kind == 1) flags &= ~0x20; // it means something else there
            if (is_closed[end]) { compare_ready(ours, theirs, is_closed); continue; }
            memset(data, 0, sizeof(data));
            if (call < 4 && waiting[end] < 6) {
                struct iovec parts[2][3];
                struct msghdr message[2] = { 0 };
                for (uint64_t j = 0; j < size; j++) data[0][j] = rand();
                for (int j = 0; j < 2; j++) {
                    parts[j][0] = (struct iovec) { data[0], size / 3 }; parts[j][1] = (struct iovec) { data[0] + size / 3, 0 }; parts[j][2] = (struct iovec) { data[0] + size / 3, size - size / 3 };
                    message[j].msg_iov = parts[j]; message[j].msg_iovlen = 3;
                }
                int64_t result = call == 0 ? OURS(1, ours[end], ADDRESS(data[0]), size) : call == 1 ? OURS(46, ours[end], ADDRESS(&message[0]), flags & ~0x22) : OURS(44, ours[end], ADDRESS(data[0]), size, flags & ~0x22);
                same(__LINE__, result, call == 0 ? real(1, theirs[end], ADDRESS(data[0]), size, 0) : call == 1 ? real(46, theirs[end], ADDRESS(&message[1]), flags & ~0x22, 0) : real6(44, theirs[end], ADDRESS(data[0]), size, flags & ~0x22, 0, 0));
                waiting[end]++;
            } else if (call < 9) {
                struct iovec parts[2][3];
                struct msghdr message[2] = { 0 };
                size = rand() % 3 ? sizeof(data[0]) : size;
                waiting[1 - end] = size == sizeof(data[0]) && !(flags & 2) ? (flow_kind == 2 ? waiting[1 - end] - 1 : 0) : waiting[1 - end];
                if (waiting[1 - end] < 0) waiting[1 - end] = 0;
                for (int j = 0; j < 2; j++) {
                    parts[j][0] = (struct iovec) { data[j], size / 3 }; parts[j][1] = (struct iovec) { data[j] + size / 3, 0 }; parts[j][2] = (struct iovec) { data[j] + size / 3, size - size / 3 };
                    message[j].msg_iov = parts[j]; message[j].msg_iovlen = 3; message[j].msg_flags = 77;
                }
                bool is_list = call == 7 && !(flow_kind != 2 && (flags & 2)); // we look at less
                int64_t result = call == 6 ? OURS(0, ours[end], ADDRESS(data[0]), size) : is_list ? OURS(47, ours[end], ADDRESS(&message[0]), flags) : OURS(45, ours[end], ADDRESS(data[0]), size, flags);
                same(__LINE__, result, call == 6 ? real(0, theirs[end], ADDRESS(data[1]), size, 0) : is_list ? real(47, theirs[end], ADDRESS(&message[1]), flags, 0) : real6(45, theirs[end], ADDRESS(data[1]), size, flags, 0, 0));
                CHECK(memcmp(data[0], data[1], sizeof(data[0])) == 0);
                if (is_list && result >= 0) CHECK((message[0].msg_flags & 0x20) == (message[1].msg_flags & 0x20));
            } else if (call == 9 && rand() % 6 == 0 && flow_kind != 2) {
                int how = rand() % 4;
                // what is waiting when nobody wants it any more is different
                if (how != 1 && waiting[1 - end] > 0) continue;
                same(__LINE__, OURS(48, ours[end], how), real(48, theirs[end], how, 0, 0));
                if (how == 0 || how == 2) break; // then both forget things in their own way
            } else if (call == 10 && rand() % 6 == 0 && flow_kind != 2 && waiting[0] == 0 && waiting[1] == 0) {
                same(__LINE__, OURS(3, ours[end]), real(3, theirs[end], 0, 0, 0));
                is_closed[end] = true;
                settle();
                compare_ready(ours, theirs, is_closed);
                int other = 1 - end;
                if (is_closed[other]) break;
                same(__LINE__, OURS(0, ours[other], ADDRESS(data[0]), 50), real(0, theirs[other], ADDRESS(data[1]), 50, 0));
                int64_t result = OURS(44, ours[other], ADDRESS(data[0]), 50, 0x4000);
                same(__LINE__, result, real6(44, theirs[other], ADDRESS(data[0]), 50, 0x4000, 0, 0));
                settle();
                same(__LINE__, OURS(44, ours[other], ADDRESS(data[0]), 50, 0x4000), real6(44, theirs[other], ADDRESS(data[0]), 50, 0x4000, 0, 0));
                same(__LINE__, OURS(0, ours[other], ADDRESS(data[0]), 50), real(0, theirs[other], ADDRESS(data[1]), 50, 0));
                break;
            } else {
                int count[2] = { 0 };
                same(__LINE__, OURS(16, ours[end], 0x541B, ADDRESS(&count[0])), real(16, theirs[end], 0x541B, ADDRESS(&count[1]), 0));
                if (flow_kind != 0) same(__LINE__, count[0], count[1]);
                else CHECK(!count[0] == !count[1]); // newer versions of Linux count too much
            }
            settle();
            compare_ready(ours, theirs, is_closed);
        }
        for (int i = 0; i < 2; i++) if (!is_closed[i]) real(3, theirs[i], 0, 0, 0);
        linux_close_all(task.linux_program);
        for (int i = 0; i < 200; i++) { now += 1000; net_poll(); } // let connections end
        end_program();
    }
}

// The same call on both, with the same values except for the number
#define BOTH(call, ours, theirs, ...) do { \
    uint64_t values[6] = { 0, __VA_ARGS__ }; \
    values[0] = ours; \
    int64_t result = linux_run_call(call, values); \
    same(__LINE__, result, real6(call, theirs, values[1], values[2], values[3], values[4], values[5])); \
} while (0)

// Sockets for IPv6 also do IPv4, unless a program doesn't want that.
static void test_both_families() {
    struct sockaddr_in6 any = { .sin6_family = AF_INET6 }, them[2], loop = { .sin6_family = AF_INET6, .sin6_addr = IN6ADDR_LOOPBACK_INIT };
    struct sockaddr_in old = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    new_disk();
    snprintf(step, sizeof(step), "both families");
    for (int is_only = 0; is_only < 2; is_only++) {
        for (int type = 1; type < 3; type++) {
            int32_t server[2] = { OURS(41, 10, type, 0), real(41, 10, type, 0, 0) }, client[2], value[2] = { 7, 7 };
            socklen_t size[2] = { 4, 4 };
            same(__LINE__, OURS(54, server[0], 41, 26, ADDRESS(&is_only), 4), real6(54, server[1], 41, 26, ADDRESS(&is_only), 4, 0));
            same(__LINE__, OURS(55, server[0], 41, 26, ADDRESS(&value[0]), ADDRESS(&size[0])), real6(55, server[1], 41, 26, ADDRESS(&value[1]), ADDRESS(&size[1]), 0));
            CHECK(value[0] == is_only && value[1] == is_only);
            same(__LINE__, OURS(55, server[0], 1, 39, ADDRESS(&value[0]), ADDRESS(&size[0])), real6(55, server[1], 1, 39, ADDRESS(&value[1]), ADDRESS(&size[1]), 0));
            CHECK(value[0] == 10 && value[1] == 10);
            same(__LINE__, OURS(49, server[0], ADDRESS(&any), 16), real(49, server[1], ADDRESS(&any), 16, 0)); // too short
            same(__LINE__, OURS(49, server[0], ADDRESS(&any), 28), real(49, server[1], ADDRESS(&any), 28, 0));
            same(__LINE__, OURS(54, server[0], 41, 26, ADDRESS(&is_only), 4), real6(54, server[1], 41, 26, ADDRESS(&is_only), 4, 0)); // too late
            uint16_t ports[2];
            for (int i = 0; i < 2; i++) {
                size[i] = 28;
                CHECK((i ? real(51, server[1], ADDRESS(&them[1]), ADDRESS(&size[1]), 0) : OURS(51, server[0], ADDRESS(&them[0]), ADDRESS(&size[0]))) == 0 && size[i] == 28);
                ports[i] = them[i].sin6_port;
            }
            if (type == 1) same(__LINE__, OURS(50, server[0], 5), real(50, server[1], 5, 0, 0));
            // the port for IPv4 is only free if the other one doesn't use it
            client[0] = OURS(41, 2, type, 0); client[1] = real(41, 2, type, 0, 0);
            struct sockaddr_in same_port = { .sin_family = AF_INET, .sin_port = ports[0] }, real_port = { .sin_family = AF_INET, .sin_port = ports[1] };
            same(__LINE__, OURS(49, client[0], ADDRESS(&same_port), 16), real(49, client[1], ADDRESS(&real_port), 16, 0));
            OURS(3, client[0]); real(3, client[1], 0, 0, 0);

            client[0] = OURS(41, 2, type, 0); client[1] = real(41, 2, type, 0, 0);
            struct sockaddr_in real_old = old;
            old.sin_port = ports[0]; real_old.sin_port = ports[1];
            loop.sin6_port = ports[0];
            CHECK(OURS(42, client[0], ADDRESS(&loop), 28) == -97); // not for this kind (Linux says so for some)
            int64_t result = OURS(42, client[0], ADDRESS(&old), 16);
            same(__LINE__, result, real(42, client[1], ADDRESS(&real_old), 16, 0));
            CHECK(type == 2 || result == (is_only ? -111 : 0));
            if (is_only == 0) {
                char text[10];
                same(__LINE__, OURS(44, client[0], ADDRESS("fox"), 3, 0, 0, 0), real6(44, client[1], ADDRESS("fox"), 3, 0, 0, 0));
                settle();
                for (int i = 0; i < 2; i++) {
                    size[i] = 28;
                    if (type == 1) value[i] = i ? real(288, server[1], ADDRESS(&them[1]), ADDRESS(&size[1]), 0) : OURS(288, server[0], ADDRESS(&them[0]), ADDRESS(&size[0]), 0);
                    else CHECK((i ? real6(45, server[1], ADDRESS(text), 10, 0, ADDRESS(&them[1]), ADDRESS(&size[1])) : OURS(45, server[0], ADDRESS(text), 10, 0, ADDRESS(&them[0]), ADDRESS(&size[0]))) == 3);
                    CHECK(size[i] == 28 && them[i].sin6_port != 0);
                }
                them[0].sin6_port = them[1].sin6_port;
                CHECK(memcmp(&them[0], &them[1], 28) == 0 && IN6_IS_ADDR_V4MAPPED(&them[0].sin6_addr));
                if (type == 1) { OURS(3, value[0]); real(3, value[1], 0, 0, 0); }
            }
            OURS(3, client[0]); real(3, client[1], 0, 0, 0);
            // no address is this computer, and only-IPv6 can't reach the others
            client[0] = OURS(41, 10, type, 0); client[1] = real(41, 10, type, 0, 0);
            OURS(54, client[0], 41, 26, ADDRESS(&is_only), 4); real6(54, client[1], 41, 26, ADDRESS(&is_only), 4, 0);
            struct sockaddr_in6 mapped = { .sin6_family = AF_INET6, .sin6_port = ports[0], .sin6_addr = { { { [10] = 255, 255, 127, 0, 0, 1 } } } };
            if (is_only) CHECK(OURS(42, client[0], ADDRESS(&mapped), 28) < 0);
            any.sin6_port = ports[0]; struct sockaddr_in6 real_any = any; real_any.sin6_port = ports[1];
            same(__LINE__, OURS(42, client[0], ADDRESS(&any), 28), real(42, client[1], ADDRESS(&real_any), 28, 0));
            any.sin6_port = 0;
            for (int i = 0; i < 2; i++) { size[i] = 28; if (i) real(52, client[1], ADDRESS(&them[1]), ADDRESS(&size[1]), 0); else OURS(52, client[0], ADDRESS(&them[0]), ADDRESS(&size[0])); }
            CHECK(memcmp(&them[0].sin6_addr, &them[1].sin6_addr, 16) == 0 && IN6_IS_ADDR_LOOPBACK(&them[0].sin6_addr));
            OURS(3, client[0]); real(3, client[1], 0, 0, 0);
            OURS(3, server[0]); real(3, server[1], 0, 0, 0);
        }
    }
    linux_close_all(task.linux_program);
    for (int i = 0; i < 200; i++) { now += 1000; net_poll(); }
    end_program();
}

// Open files that are sent from one program to another. Each is a counter with its own value.
static void test_sent_files() {
    static uint8_t data[2][9000];
    for (int round = 0; round < 1500; round++) {
        int32_t pairs[2][2];
        uint64_t value = 1;
        srand(round);
        new_disk();
        snprintf(step, sizeof(step), "sent files, round %d", round);
        same(__LINE__, OURS(53, 1, 1 | 04000, 0, ADDRESS(pairs[0])), real(53, 1, 1 | 04000, 0, ADDRESS(pairs[1])));
        struct { int32_t pid, uid, gid; } owner[2];
        socklen_t owner_size[2] = { 12, 12 };
        same(__LINE__, OURS(55, pairs[0][0], 1, 17, ADDRESS(&owner[0]), ADDRESS(&owner_size[0])), real6(55, pairs[1][0], 1, 17, ADDRESS(&owner[1]), ADDRESS(&owner_size[1]), 0));
        CHECK(owner_size[0] == owner_size[1] && owner[0].pid == OURS(39));
        for (int i = 0; i < 40; i++) {
            union { struct cmsghdr start; uint8_t bytes[200]; } extra[2] = { 0 };
            struct iovec parts[2][3];
            struct msghdr message[2] = { 0 };
            uint64_t size = rand() % 3 ? rand() % 30 : rand() % 3000;
            uint64_t first = size > 0 ? rand() % size : 0;
            int count = rand() % 5, what = rand() % 5, flags = 0x4040;
            snprintf(step, sizeof(step), "sent files, round %d, step %d: %d, size %ld, %d files", round, i, what, (long) size, count);
            for (int j = 0; j < 2; j++) {
                parts[j][0] = (struct iovec) { data[j], first }; parts[j][1] = (struct iovec) { data[j] + first, 0 }; parts[j][2] = (struct iovec) { data[j] + first, size - first };
                message[j].msg_iov = parts[j]; message[j].msg_iovlen = 3; message[j].msg_control = extra[j].bytes;
            }
            if (what < 2) {
                int32_t files[2][5];
                int bad = rand() % 30;
                for (uint64_t j = 0; j < size; j++) data[0][j] = data[1][j] = rand();
                for (int j = 0; j < count; j++, value++) {
                    files[0][j] = OURS(290, value, 04000); files[1][j] = real(290, value, 04000, 0, 0);
                    CHECK(files[0][j] >= 0 && files[1][j] >= 0);
                }
                for (int j = 0; j < 2; j++) {
                    extra[j].start = (struct cmsghdr) { .cmsg_len = CMSG_LEN(count * 4), .cmsg_level = 1, .cmsg_type = 1 };
                    memcpy(CMSG_DATA(&extra[j].start), files[j], count * 4);
                    if (bad == 0 && count > 0) memcpy(CMSG_DATA(&extra[j].start), &(int) { 99 }, 4);
                    if (bad == 1) extra[j].start.cmsg_len = rand() % 2 ? 3 : 300;
                    if (bad == 2) extra[j].start.cmsg_type = 9;
                    if (bad == 3) extra[j].start.cmsg_level = 41;
                    message[j].msg_controllen = CMSG_SPACE(count * 4);
                }
                if (bad == 1) extra[1].start.cmsg_len = extra[0].start.cmsg_len;
                int64_t result = OURS(46, pairs[0][0], ADDRESS(&message[0]), flags);
                same(__LINE__, result, real(46, pairs[1][0], ADDRESS(&message[1]), flags, 0));
                for (int j = 0; j < count; j++) { OURS(3, files[0][j]); real(3, files[1][j], 0, 0, 0); }
            } else if (what < 4) {
                int64_t room = rand() % 3 ? 200 : rand() % 40;
                bool is_list = what == 2 || rand() % 2, is_closing = rand() % 2;
                memset(data, 0, sizeof(data));
                if (rand() % 5 == 0) flags |= 2;
                if (rand() % 5 == 0) flags |= 0x100;
                if (is_closing) flags |= 0x40000000;
                if (flags & 2) { message[0].msg_iovlen = message[1].msg_iovlen = 1; parts[0][0].iov_len = parts[1][0].iov_len = size; }
                message[0].msg_controllen = message[1].msg_controllen = room;
                int64_t result = is_list ? OURS(47, pairs[0][1], ADDRESS(&message[0]), flags) : OURS(0, pairs[0][1], ADDRESS(data[0]), size);
                same(__LINE__, result, is_list ? real(47, pairs[1][1], ADDRESS(&message[1]), flags, 0) : real(0, pairs[1][1], ADDRESS(data[1]), size, 0));
                CHECK(memcmp(data[0], data[1], sizeof(data[0])) == 0);
                if (result < 0 || !is_list) continue;
                if ((flags & 2) && message[0].msg_controllen == 0 && !(message[0].msg_flags & 8)) {
                    // when it only looks, Linux also shows the files of what comes after that
                    for (uint64_t j = 0; message[1].msg_controllen > 0 && j < (extra[1].start.cmsg_len - 16) / 4; j++) {
                        int32_t file;
                        memcpy(&file, CMSG_DATA(&extra[1].start) + j * 4, 4);
                        real(3, file, 0, 0, 0);
                    }
                    continue;
                }
                same(__LINE__, message[0].msg_flags, message[1].msg_flags);
                same(__LINE__, message[0].msg_controllen, message[1].msg_controllen);
                if (message[0].msg_controllen == 0) continue;
                CHECK(memcmp(&extra[0].start, &extra[1].start, sizeof(extra[0].start)) == 0);
                for (uint64_t j = 0; j < (extra[0].start.cmsg_len - 16) / 4; j++) {
                    int32_t files[2];
                    uint64_t values[2] = { 0 };
                    for (int k = 0; k < 2; k++) memcpy(&files[k], CMSG_DATA(&extra[k].start) + j * 4, 4);
                    same(__LINE__, OURS(0, files[0], ADDRESS(&values[0]), 8), real(0, files[1], ADDRESS(&values[1]), 8, 0));
                    same(__LINE__, values[0], values[1]);
                    same(__LINE__, OURS(72, files[0], 1, 0), real(72, files[1], 1, 0, 0));
                    OURS(3, files[0]); real(3, files[1], 0, 0, 0);
                }
            } else if (rand() % 20 == 0) {
                break; // with some still on their way
            }
        }
        for (int i = 0; i < 2; i++) real(3, pairs[1][i], 0, 0, 0);
        linux_close_all(task.linux_program);
        end_program();
    }

    // a socket inside itself, which nobody could ever free
    int32_t pair[2];
    new_disk();
    snprintf(step, sizeof(step), "a socket inside itself");
    CHECK(OURS(53, 1, 1, 0, ADDRESS(pair)) == 0);
    for (int i = 0; i < 2; i++) {
        uint8_t bytes[CMSG_SPACE(4)] = { 0 };
        struct msghdr message = { .msg_iov = &(struct iovec) { "x", 1 }, .msg_iovlen = 1, .msg_control = bytes, .msg_controllen = sizeof(bytes) };
        *(struct cmsghdr*) bytes = (struct cmsghdr) { .cmsg_len = CMSG_LEN(4), .cmsg_level = 1, .cmsg_type = 1 };
        memcpy(CMSG_DATA((struct cmsghdr*) bytes), &pair[1 - i], 4);
        CHECK(OURS(46, pair[i], ADDRESS(&message), 0) == -109);
        memcpy(CMSG_DATA((struct cmsghdr*) bytes), &pair[i], 4);
        CHECK(OURS(46, pair[i], ADDRESS(&message), 0) == (i == 0 ? 1 : -109));
    }
    linux_close_all(task.linux_program);
    end_program();
}

// Sockets where each message stays in one piece
static void test_messages() {
    static uint8_t data[2][9000];
    for (int round = 0; round < 3000; round++) {
        int32_t pairs[2][2];
        int type = round % 2 ? 5 : 2, waiting[2] = { 0 };
        bool is_ended = false;
        srand(round);
        new_disk();
        snprintf(step, sizeof(step), "messages, round %d", round);
        same(__LINE__, OURS(53, 1, type | 04000, 0, ADDRESS(pairs[0])), real(53, 1, type | 04000, 0, ADDRESS(pairs[1])));
        for (int i = 0; i < 60; i++) {
            union { struct cmsghdr start; uint8_t bytes[64]; } extra[2] = { 0 };
            struct iovec parts[2][3];
            struct msghdr message[2] = { 0 };
            uint64_t size = rand() % 8 == 0 ? 0 : rand() % 3 ? rand() % 30 : rand() % 3000, first = size > 0 ? rand() % size : 0;
            int what = rand() % 12, end = rand() % 2, flags = 0x4040;
            int64_t result = 0;
            snprintf(step, sizeof(step), "messages, type %d, round %d, step %d: %d, end %d, size %ld", type, round, i, what, end, (long) size);
            for (int j = 0; j < 2; j++) {
                parts[j][0] = (struct iovec) { data[j], first }; parts[j][1] = (struct iovec) { data[j] + first, 0 }; parts[j][2] = (struct iovec) { data[j] + first, size - first };
                message[j].msg_iov = parts[j]; message[j].msg_iovlen = 3;
            }
            if (what < 5) {
                if (waiting[end] == 10) continue; // Linux has no more room
                for (uint64_t j = 0; j < size; j++) data[0][j] = data[1][j] = rand();
                if (what == 0) { result = OURS(1, pairs[0][end], ADDRESS(data[0]), size); same(__LINE__, result, real(1, pairs[1][end], ADDRESS(data[1]), size, 0)); }
                if (what == 1) { result = OURS(20, pairs[0][end], ADDRESS(parts[0]), 3); same(__LINE__, result, real(20, pairs[1][end], ADDRESS(parts[1]), 3, 0)); }
                if (what == 2) { result = OURS(44, pairs[0][end], ADDRESS(data[0]), size, flags, 0, 0); same(__LINE__, result, real6(44, pairs[1][end], ADDRESS(data[1]), size, flags, 0, 0)); }
                if (what > 2) {
                    int32_t files[2] = { OURS(290, i + 1, 04000), real(290, i + 1, 04000, 0, 0) };
                    for (int j = 0; j < 2 && what == 4; j++) {
                        extra[j].start = (struct cmsghdr) { .cmsg_len = CMSG_LEN(4), .cmsg_level = 1, .cmsg_type = 1 };
                        memcpy(CMSG_DATA(&extra[j].start), &files[j], 4);
                        message[j].msg_control = extra[j].bytes; message[j].msg_controllen = CMSG_SPACE(4);
                    }
                    result = OURS(46, pairs[0][end], ADDRESS(&message[0]), flags); same(__LINE__, result, real(46, pairs[1][end], ADDRESS(&message[1]), flags, 0));
                    OURS(3, files[0]); real(3, files[1], 0, 0, 0);
                }
                waiting[end] += result >= 0;
            } else if (what < 9) {
                if (type == 2 && is_ended) continue; // there, Linux never tells about the end
                bool was_there = waiting[1 - end] > 0;
                memset(data, 0, sizeof(data));
                if (rand() % 4 == 0) flags |= 2;
                if (rand() % 4 == 0) flags |= 0x20;
                if (what == 5) { result = OURS(0, pairs[0][end], ADDRESS(data[0]), size); same(__LINE__, result, real(0, pairs[1][end], ADDRESS(data[1]), size, 0)); was_there &= size > 0; }
                if (what == 6) { result = OURS(19, pairs[0][end], ADDRESS(parts[0]), 3); same(__LINE__, result, real(19, pairs[1][end], ADDRESS(parts[1]), 3, 0)); was_there &= size > 0; }
                if (what == 7) { result = OURS(45, pairs[0][end], ADDRESS(data[0]), size, flags, 0, 0); same(__LINE__, result, real6(45, pairs[1][end], ADDRESS(data[1]), size, flags, 0, 0)); }
                if (what == 8) {
                    for (int j = 0; j < 2; j++) { message[j].msg_control = extra[j].bytes; message[j].msg_controllen = 64; }
                    result = OURS(47, pairs[0][end], ADDRESS(&message[0]), flags); same(__LINE__, result, real(47, pairs[1][end], ADDRESS(&message[1]), flags, 0));
                    if (result >= 0) {
                        same(__LINE__, message[0].msg_flags & ~0x80, message[1].msg_flags & ~0x80);
                        same(__LINE__, message[0].msg_controllen, message[1].msg_controllen);
                        if (message[0].msg_controllen > 0) {
                            uint64_t values[2] = { 0 };
                            int32_t files[2];
                            for (int j = 0; j < 2; j++) memcpy(&files[j], CMSG_DATA(&extra[j].start), 4);
                            same(__LINE__, OURS(0, files[0], ADDRESS(&values[0]), 8), real(0, files[1], ADDRESS(&values[1]), 8, 0));
                            OURS(3, files[0]); real(3, files[1], 0, 0, 0);
                        }
                    }
                }
                if (memcmp(data[0], data[1], sizeof(data[0]))) same(__LINE__, 1, 0);
                if (was_there && (what < 7 || !(flags & 2))) waiting[1 - end]--;
            } else if (what == 9 && !(type == 2 && is_ended)) {
                struct pollfd ask[2] = { { pairs[0][end], 5, 0 }, { pairs[1][end], 5, 0 } };
                same(__LINE__, OURS(7, ADDRESS(&ask[0]), 1, 0), real(7, ADDRESS(&ask[1]), 1, 0, 0)); same(__LINE__, ask[0].revents, ask[1].revents);
            } else if (what == 10 && type == 2) { // for the other one, Linux adds all messages
                int32_t values[2] = { 0 };
                socklen_t sizes[2] = { 4, 4 };
                same(__LINE__, OURS(16, pairs[0][end], 0x541B, ADDRESS(&values[0])), real(16, pairs[1][end], 0x541B, ADDRESS(&values[1]), 0)); same(__LINE__, values[0], values[1]);
                OURS(55, pairs[0][end], 1, 3, ADDRESS(&values[0]), ADDRESS(&sizes[0])); CHECK(values[0] == 5);
            } else if (what == 11 && rand() % 10 == 0 && type == 5 && !is_ended) {
                int how = rand() % 3;
                is_ended = true;
                same(__LINE__, OURS(48, pairs[0][end], how), real(48, pairs[1][end], how, 0, 0));
                break; // what Linux says after this also depends on what was there
            }
        }
        for (int i = 0; i < 2; i++) real(3, pairs[1][i], 0, 0, 0);
        linux_close_all(task.linux_program);
        end_program();
    }

    // full, too long, the end, and sockets with a name
    int32_t pair[2];
    struct sockaddr_un name = { .sun_family = 1, .sun_path = "/m" };
    static uint8_t large[70000], back[70000];
    new_disk();
    snprintf(step, sizeof(step), "long messages");
    CHECK(OURS(53, 1, 5 | 04000, 0, ADDRESS(pair)) == 0);
    for (int i = 0; i < 70000; i++) large[i] = i * 7 + i / 256;
    CHECK(OURS(1, pair[0], ADDRESS(large), 65533) == -90 && OURS(1, pair[0], ADDRESS(large), 65532) == 65532 && OURS(1, pair[0], ADDRESS(large), 0) == -11);
    CHECK(OURS(0, pair[1], ADDRESS(back), 70000) == 65532 && memcmp(large, back, 65532) == 0 && OURS(0, pair[1], ADDRESS(back), 1) == -11);
    for (int i = 0; i < 200; i++) {
        uint64_t size = 20000 + i * 31;
        CHECK(OURS(1, pair[0], ADDRESS(large + i), size) == (int64_t) size && OURS(1, pair[0], ADDRESS(large), 100) == 100 && OURS(1, pair[0], ADDRESS(large), 50000) == -11);
        CHECK(OURS(0, pair[1], ADDRESS(back), 70000) == (int64_t) size && memcmp(large + i, back, size) == 0 && OURS(0, pair[1], ADDRESS(back), 70000) == 100);
    }
    CHECK(OURS(1, pair[0], ADDRESS("end"), 3) == 3 && OURS(3, pair[0]) == 0 && OURS(0, pair[1], ADDRESS(back), 9) == 3 && OURS(0, pair[1], ADDRESS(back), 9) == 0);
    int64_t server = OURS(41, 1, 5, 0), other = OURS(41, 1, 1, 0), visitor = OURS(41, 1, 5, 0);
    CHECK(OURS(41, 1, 2, 0) == -94 && OURS(49, server, ADDRESS(&name), sizeof(name)) == 0 && OURS(50, server, 5) == 0);
    CHECK(OURS(42, other, ADDRESS(&name), sizeof(name)) == -91 && OURS(42, visitor, ADDRESS(&name), sizeof(name)) == 0);
    int64_t inside = OURS(43, server, 0, 0);
    CHECK(inside >= 0 && OURS(1, visitor, ADDRESS("one"), 3) == 3 && OURS(1, visitor, ADDRESS("two"), 3) == 3 && OURS(0, inside, ADDRESS(back), 99) == 3 && back[0] == 'o');
    linux_close_all(task.linux_program);
    end_program();
}

static void test_socket_cases() {
    uint8_t data[2000] = { 0 };
    struct sockaddr_in internet = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK), .sin_port = htons(45671) };
    struct sockaddr_un local = { .sun_family = AF_UNIX, .sun_path = "sock" };
    struct sockaddr_un hidden = { .sun_family = AF_UNIX, .sun_path = "\0folf-os-test" };
    int a, b, c, d;
    new_disk();
    snprintf(step, sizeof(step), "socket cases");

    // kinds
    static const int kinds[][3] = { { 16, 3, 0 }, { 99, 1, 0 }, { 2, 1, 17 }, { 2, 2, 6 }, { 2, 9, 0 }, { 2, 1 | 0x100, 0 }, { 1, 1, 6 } };
    for (size_t i = 1; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
        snprintf(step, sizeof(step), "kind %zu", i);
        same(__LINE__, OURS(41, kinds[i][0], kinds[i][1], kinds[i][2]), real(41, kinds[i][0], kinds[i][1], kinds[i][2], 0));
    }
    CHECK(OURS(41, 16, 3, 0) == -97);

    for (int kind = 0; kind < 3; kind++) {
        int type = kind == 2 ? SOCK_DGRAM : SOCK_STREAM;
        snprintf(step, sizeof(step), "a new socket of kind %d", kind);
        a = OURS(41, kind == 0 ? 1 : 2, type, 0);
        b = real(41, kind == 0 ? 1 : 2, type, 0, 0);
        bool open[2] = { false, true };
        compare_ready((int32_t[2]) { a, a }, (int32_t[2]) { b, b }, open);
        int yes = 1, value[2];
        BOTH(54, a, b, 1, 2, ADDRESS(&yes), 4);
        BOTH(54, a, b, 1, 2, ADDRESS(&yes), 3);
        BOTH(54, a, b, 1, 4000, ADDRESS(&yes), 4);
        static const int asked[] = { 2, 3, 4, 30, 38, 39 };
        for (size_t i = 0; i < 6; i++) {
            socklen_t size[2] = { 4, 4 };
            if (asked[i] == 2) continue;
            same(__LINE__, OURS(55, a, 1, asked[i], ADDRESS(&value[0]), ADDRESS(&size[0])), real6(55, b, 1, asked[i], ADDRESS(&value[1]), ADDRESS(&size[1]), 0));
            same(__LINE__, value[0], value[1]);
            CHECK(size[0] == size[1]);
        }
        struct timeval limit = { 1, 500000 }, back[2];
        socklen_t size[2] = { 16, 16 };
        BOTH(54, a, b, 1, 20, ADDRESS(&limit), 16);
        same(__LINE__, OURS(55, a, 1, 20, ADDRESS(&back[0]), ADDRESS(&size[0])), real6(55, b, 1, 20, ADDRESS(&back[1]), ADDRESS(&size[1]), 0));
        CHECK(back[0].tv_sec == 1 && back[0].tv_usec == 500000 && back[1].tv_usec == 500000);
        BOTH(8, a, b, 0, 0);
        BOTH(77, a, b, 5);
        BOTH(74, a, b, 0);
        BOTH(43, a, b, 0, 0);
        BOTH(48, a, b, 1);
        BOTH(45, a, b, ADDRESS(data), 5, 0x40);
        BOTH(44, a, b, ADDRESS(data), 5, 0x4040);
        socklen_t length = sizeof(data);
        BOTH(52, a, b, ADDRESS(data), ADDRESS(&length));
        BOTH(42, a, b, ADDRESS(data), 1);
        if (kind != 0) BOTH(49, a, b, ADDRESS(&local), 8);
        struct sockaddr_in elsewhere = internet;
        elsewhere.sin_addr.s_addr = htonl(0x08080808);
        if (kind != 0) BOTH(49, a, b, ADDRESS(&elsewhere), 16);
        struct stat info[2];
        same(__LINE__, OURS(5, a, ADDRESS(&info[0])), real(5, b, ADDRESS(&info[1]), 0, 0));
        CHECK(info[0].st_mode == info[1].st_mode);
        BOTH(3, a, b, 0);
    }
    a = OURS(2, ADDRESS("/dev/null"), 0);
    CHECK(OURS(44, a, ADDRESS(data), 1) == -88 && OURS(3, a) == 0 && OURS(44, 9, ADDRESS(data), 1) == -9);

    // nobody is there
    for (int i = 0; i < 2; i++) {
        snprintf(step, sizeof(step), "nobody %d", i);
        a = OURS(41, 2, SOCK_STREAM | (i ? 04000 : 0), 0); b = real(41, 2, SOCK_STREAM | (i ? 04000 : 0), 0, 0);
        BOTH(42, a, b, ADDRESS(&internet), 16);
        settle();
        if (i) {
            int value[2]; socklen_t size = 4;
            compare_ready((int32_t[2]) { a, a }, (int32_t[2]) { b, b }, (bool[2]) { false, true });
            OURS(55, a, 1, 4, ADDRESS(&value[0]), ADDRESS(&size)); real6(55, b, 1, 4, ADDRESS(&value[1]), ADDRESS(&size), 0);
            CHECK(value[0] == 111 && value[1] == 111);
        }
        BOTH(3, a, b, 0);
    }

    // a server, with names and ports
    for (int kind = 0; kind < 3; kind++) {
        uint64_t address = kind == 0 ? ADDRESS(&local) : kind == 1 ? ADDRESS(&hidden) : ADDRESS(&internet);
        uint64_t size = kind == 0 ? 7 : kind == 1 ? 15 : 16;
        int family = kind == 2 ? 2 : 1;
        struct sockaddr_un name[2] = { 0 };
        socklen_t length[2] = { sizeof(name[0]), sizeof(name[1]) };
        snprintf(step, sizeof(step), "server of kind %d", kind);
        a = OURS(41, family, 1, 0); b = real(41, family, 1, 0, 0);
        c = OURS(41, family, 1, 0); d = real(41, family, 1, 0, 0);
        int yes = 1;
        BOTH(54, a, b, 1, 2, ADDRESS(&yes), 4);
        BOTH(42, c, d, address, size);
        BOTH(49, a, b, address, size);
        if (kind != 0) BOTH(49, a, b, address, size);
        BOTH(42, c, d, address, size); // it has a name, but doesn't listen
        BOTH(50, a, b, 2);
        BOTH(49, c, d, address, size);
        compare_ready((int32_t[2]) { a, a }, (int32_t[2]) { b, b }, (bool[2]) { false, true });
        BOTH(42, c, d, address, size);
        settle();
        BOTH(42, c, d, address, size);
        BOTH(50, c, d, 2);
        compare_ready((int32_t[2]) { a, c }, (int32_t[2]) { b, d }, (bool[2]) { false });
        int one = OURS(43, a, ADDRESS(&name[0]), ADDRESS(&length[0])), other = real(43, b, ADDRESS(&name[1]), ADDRESS(&length[1]), 0);
        CHECK(one >= 0 && other >= 0);
        same(__LINE__, length[0], length[1]);
        length[0] = length[1] = sizeof(name[0]);
        same(__LINE__, OURS(51, one, ADDRESS(&name[0]), ADDRESS(&length[0])), real(51, other, ADDRESS(&name[1]), ADDRESS(&length[1]), 0));
        if (kind != 0) CHECK(length[0] == length[1] && memcmp(&name[0], &name[1], length[0]) == 0);
        else CHECK(strcmp(name[0].sun_path, "/sock") == 0); // ours has the folder too
        // accept doesn't wait here
        BOTH(72, a, b, 4, 04000);
        BOTH(43, a, b, 0, 0);
        // what was sent before closing still arrives
        BOTH(1, c, d, ADDRESS("hello"), 5);
        BOTH(3, c, d, 0);
        settle();
        BOTH(0, one, other, ADDRESS(data), 100);
        CHECK(memcmp(data, "hello", 5) == 0);
        BOTH(0, one, other, ADDRESS(data), 100);
        BOTH(3, one, other, 0);
        BOTH(3, a, b, 0);
        a = OURS(41, family, 1, 0); b = real(41, family, 1, 0, 0);
        BOTH(54, a, b, 1, 2, ADDRESS(&yes), 4);
        // the name stays on Linux, until it is removed like a file
        if (kind == 0) { same(__LINE__, OURS(87, ADDRESS("sock")), -2); real(87, ADDRESS("sock"), 0, 0, 0); }
        BOTH(49, a, b, address, size);
        if (kind == 0) same(__LINE__, OURS(87, ADDRESS("sock")), real(87, ADDRESS("sock"), 0, 0, 0));
        BOTH(3, a, b, 0);
    }

    // waiting has an end
    int32_t pair[2];
    struct timeval limit = { 0, 30000 }, none = { 0, 20001 };
    fd_set set;
    CHECK(OURS(53, 1, 1, 0, ADDRESS(pair)) == 0 && OURS(54, pair[0], 1, 20, ADDRESS(&limit), 16) == 0);
    uint64_t start = now;
    CHECK(OURS(0, pair[0], ADDRESS(data), 5) == -11 && now - start == 30);
    FD_ZERO(&set); FD_SET(pair[0], &set);
    start = now;
    CHECK(OURS(23, pair[0] + 1, ADDRESS(&set), 0, 0, ADDRESS(&none)) == 0 && now - start == 21 && !FD_ISSET(pair[0], &set) && none.tv_usec == 0);
    FD_SET(20, &set);
    CHECK(OURS(23, 21, ADDRESS(&set), 0, 0, ADDRESS(&none)) == -9 && OURS(23, -1, 0, 0, 0, 0) == -22 && OURS(270, 5, 1, 0, 0, 0, 0) == -14);
    task.is_stop_wanted = true;
    CHECK(OURS(0, pair[1], ADDRESS(data), 5) == -4 && OURS(23, 0, 0, 0, 0, 0) == -4);
    task.is_stop_wanted = false;
    // a list that is too long, and open files
    struct msghdr message = { .msg_iov = (struct iovec*) data, .msg_iovlen = 2000 };
    CHECK(OURS(46, pair[0], ADDRESS(&message), 0) == -90 && OURS(46, pair[0], 1, 0) == -14);
    message.msg_iovlen = 0; message.msg_controllen = 20; message.msg_control = (void*) 1;
    CHECK(OURS(46, pair[0], ADDRESS(&message), 0) == -14);

    // several packets at once, as used for names of computers
    struct { struct msghdr msg_hdr; unsigned msg_len; } many[2] = { 0 };
    struct iovec parts[2] = { { data, 3 }, { data, 4 } };
    int port = OURS(41, 2, 2, 0);
    CHECK(OURS(49, port, ADDRESS(&internet), 16) == 0 && OURS(42, port, ADDRESS(&internet), 16) == 0);
    for (int i = 0; i < 2; i++) { many[i].msg_hdr.msg_iov = &parts[i]; many[i].msg_hdr.msg_iovlen = 1; }
    CHECK(OURS(307, port, ADDRESS(many), 2, 0) == 2 && many[0].msg_len == 3 && many[1].msg_len == 4);
    struct sockaddr_in from = { 0 };
    socklen_t length = sizeof(from);
    CHECK(OURS(45, port, ADDRESS(data), 100, 0, ADDRESS(&from), ADDRESS(&length)) == 3 && length == 16 && from.sin_port == internet.sin_port);
    // without an address again
    from.sin_family = AF_UNSPEC;
    CHECK(OURS(42, port, ADDRESS(&from), 16) == 0 && OURS(44, port, ADDRESS(data), 1, 0) == -89);
    CHECK(OURS(44, port, ADDRESS(data), 1473, 0, ADDRESS(&internet), 16) == -90);
    linux_close_all(task.linux_program);

    // the files with names of computers
    CHECK(OURS(2, ADDRESS("/etc/resolv.conf"), 0) == -2);
    net_settings.name_server = 0x0A7B0001;
    a = OURS(2, ADDRESS("/etc/resolv.conf"), 0);
    memset(data, 0, sizeof(data));
    CHECK(a >= 0 && OURS(17, a, ADDRESS(data), 4, 7) == 4 && memcmp(data, "ver ", 4) == 0);
    CHECK(OURS(0, a, ADDRESS(data), 100) == 22 && memcmp(data, "nameserver 10.123.0.1\n", 22) == 0 && OURS(0, a, ADDRESS(data), 100) == 0);
    CHECK(OURS(8, a, 0, 2) == 22 && OURS(8, a, 100, 0) == 100 && OURS(0, a, ADDRESS(data), 100) == 0 && OURS(1, a, ADDRESS(data), 1) == -9);
    struct stat info;
    CHECK(OURS(4, ADDRESS("/etc/hosts"), ADDRESS(&info)) == 0 && info.st_size == 34 && S_ISREG(info.st_mode) && OURS(2, ADDRESS("/etc/hosts"), 1) == -2);
    net_settings.name_server = 0;

    // no memory leaks with a closed listener that still has visitors
    a = OURS(41, 1, 1, 0);
    CHECK(OURS(49, a, ADDRESS(&hidden), 15) == 0 && OURS(50, a, 5) == 0);
    for (int i = 0; i < 3; i++) { c = OURS(41, 1, 1, 0); CHECK(OURS(42, c, ADDRESS(&hidden), 15) == 0); }
    CHECK(OURS(3, a) == 0 && OURS(0, c, ADDRESS(data), 5) == 0);
    linux_close_all(task.linux_program);
    for (int i = 0; i < 200; i++) { now += 1000; net_poll(); }
    end_program();
    remove("sock");
}

// ---- Lists of files to wait for (epoll) ----

#define NEWS 0x80000000u
#define ONCE 0x40000000u

static int compare_events(const void* a, const void* b) {
    uint64_t x = ((const struct epoll_event*) a)->data.u64, y = ((const struct epoll_event*) b)->data.u64;
    return x < y ? -1 : x > y;
}

// Ask both lists what is ready. We may tell about news more often than Linux, but never less.
static void compare_lists(int ours, int theirs, const uint32_t* wanted) {
    struct epoll_event a[64], b[64];
    int64_t count = OURS(232, ours, ADDRESS(a), 64, 0), real_count = real(232, theirs, ADDRESS(b), 64, 0);
    CHECK(count >= 0 && real_count >= 0);
    qsort(a, count, sizeof(a[0]), compare_events);
    qsort(b, real_count, sizeof(b[0]), compare_events);
    int j = 0;
    for (int i = 0; i < count; i++) {
        if (j < real_count && a[i].data.u64 == b[j].data.u64) {
            if (a[i].events != b[j].events) { printf("file %d: %x but %x\n", (int) a[i].data.u64, a[i].events, b[j].events); CHECK(false); }
            j++;
        } else if (!(wanted[a[i].data.u64] & NEWS)) {
            printf("file %d: only we say %x\n", (int) a[i].data.u64, a[i].events); CHECK(false);
        }
    }
    if (j != real_count) { printf("%s: file %d: only Linux says %x\n", step, (int) b[j].data.u64, b[j].events); CHECK(false); }
}

static void test_lists() {
    static uint8_t data[2][6000];
    for (int round = 0; round < 1500; round++) {
        int32_t ours[8], theirs[8]; // pairs, and the last two are copies of others
        bool is_closed[8] = { false };
        int waiting[8] = { 0 };
        uint32_t wanted[2][8] = { 0 };
        int64_t lists[2], real_lists[2];
        srand(round);
        new_disk();
        snprintf(step, sizeof(step), "lists, round %d", round);
        for (int i = 0; i < 2; i++) { lists[i] = OURS(291, 02000000); real_lists[i] = real(291, 02000000, 0, 0, 0); }
        same(__LINE__, OURS(293, ADDRESS(ours), 04000), real(293, ADDRESS(theirs), 04000, 0, 0));
        for (flow_kind = 0; flow_kind < 2; flow_kind++) make_pairs(ours + 2 + flow_kind * 2, theirs + 2 + flow_kind * 2);
        for (int i = 0; i < 2; i++) { ours[6 + i] = OURS(32, ours[i * 3]); theirs[6 + i] = real(32, theirs[i * 3], 0, 0, 0); }
        settle();
        for (int i = 0; i < 80; i++) {
            int file = rand() % 8, call = rand() % 10, list = rand() % 2;
            snprintf(step, sizeof(step), "lists, round %d, step %d: %d on %d", round, i, call, file);
            if (call < 4) {
                static const uint32_t some[] = { 1, 4, 5, 0x2001, 0x2005, 0, 0x1F, 0x41 };
                uint32_t events = some[rand() % 8] | (rand() % 3 == 0 ? NEWS : rand() % 4 == 0 ? ONCE : 0);
                struct epoll_event event = { .events = events, .data.u64 = file };
                int command = rand() % 4;
                int64_t result = OURS(233, lists[list], command, ours[file], ADDRESS(&event));
                same(__LINE__, result, real(233, real_lists[list], command, is_closed[file] ? 999 : theirs[file], ADDRESS(&event)));
                if (result == 0) wanted[list][file] = command == 2 ? 0 : events;
            } else if (call < 6 && file < 6 && file != 0 && !is_closed[file]) {
                uint64_t size = 1 + rand() % 1400;
                if (waiting[file] > 5) continue;
                if (is_closed[file ^ 1] || (file == 1 && is_closed[6] && is_closed[0])) continue;
                same(__LINE__, OURS(1, ours[file], ADDRESS(data[0]), size), real(1, theirs[file], ADDRESS(data[0]), size, 0));
                waiting[file]++;
            } else if (call < 8 && file < 6 && file != 1 && !is_closed[file]) {
                uint64_t size = rand() % 2 ? sizeof(data[0]) : 1u + rand() % 300;
                same(__LINE__, OURS(0, ours[file], ADDRESS(data[0]), size), real(0, theirs[file], ADDRESS(data[1]), size, 0));
                if (size == sizeof(data[0])) waiting[file ^ 1] = 0;
            } else if (call == 8 && rand() % 5 == 0 && !is_closed[file]) {
                // closing with something unread is different for connections
                if (file >= 2 && (waiting[2] || waiting[3] || waiting[4] || waiting[5])) continue;
                same(__LINE__, OURS(3, ours[file]), real(3, theirs[file], 0, 0, 0));
                is_closed[file] = true;
                // its number must not be used for anything else
                ours[file] = 999;
            }
            settle();
            if (rand() % 3) compare_lists(lists[list], real_lists[list], wanted[list]);
        }
        for (int i = 0; i < 8; i++) if (!is_closed[i]) real(3, theirs[i], 0, 0, 0);
        for (int i = 0; i < 2; i++) real(3, real_lists[i], 0, 0, 0);
        linux_close_all(task.linux_program);
        for (int i = 0; i < 200; i++) { now += 1000; net_poll(); }
        end_program();
    }
}

// ---- Counters, timers and signals as files ----

static void test_counters() {
    for (int round = 0; round < 300; round++) {
        int64_t ours[4], theirs[4], list, real_list;
        uint32_t wanted[8] = { 0 };
        srand(round);
        new_disk();
        list = OURS(291, 0); real_list = real(291, 0, 0, 0, 0);
        for (int i = 0; i < 4; i++) {
            int flags = 04000 | (i & 1) | (i == 3 ? 02000000 : 0);
            ours[i] = OURS(290, i * 3, flags); theirs[i] = real(290, i * 3, flags, 0, 0);
            CHECK(ours[i] > 0 && theirs[i] > 0);
            same(__LINE__, OURS(72, ours[i], 1), real(72, theirs[i], 1, 0, 0));
            same(__LINE__, OURS(72, ours[i], 3), real(72, theirs[i], 3, 0, 0));
        }
        for (int i = 0; i < 150; i++) {
            static const uint64_t numbers[] = { 0, 1, 2, 5, UINT64_MAX, UINT64_MAX - 1, UINT64_MAX - 7, 1ull << 63, 77 };
            static const uint32_t some[] = { 1, 4, 5, 0, 0x1F, 0x41 };
            int which = rand() % 4, call = rand() % 6;
            uint64_t a[2] = { numbers[rand() % 9], 5 }, b[2] = { a[0], 5 }, size = rand() % 8 == 0 ? 1u + rand() % 16 : 8;
            snprintf(step, sizeof(step), "counters, round %d, step %d: %d on %d with %lx, size %ld", round, i, call, which, a[0], size);
            if (call < 2) {
                same(__LINE__, OURS(1, ours[which], ADDRESS(a), size), real(1, theirs[which], ADDRESS(a), size, 0));
            } else if (call < 4) {
                same(__LINE__, OURS(0, ours[which], ADDRESS(a), size), real(0, theirs[which], ADDRESS(b), size, 0));
                CHECK(a[0] == b[0] && a[1] == b[1]);
            } else if (call == 4) {
                uint32_t events = some[rand() % 6] | (rand() % 2 == 0 ? NEWS : rand() % 4 == 0 ? ONCE : 0);
                struct epoll_event event = { .events = events, .data.u64 = which };
                int command = 1 + rand() % 3;
                int64_t result = OURS(233, list, command, ours[which], ADDRESS(&event));
                same(__LINE__, result, real(233, real_list, command, theirs[which], ADDRESS(&event)));
                if (result == 0) wanted[which] = command == 2 ? 0 : events;
            }
            if (getenv("SAY")) printf("%s\n", step);
            struct pollfd c = { ours[which], 0x1FF, 0 }, d = { theirs[which], 0x1FF, 0 };
            same(__LINE__, OURS(7, ADDRESS(&c), 1, 0), real(7, ADDRESS(&d), 1, 0, 0));
            CHECK(c.revents == d.revents);
            if (rand() % 3) compare_lists(list, real_list, wanted);
        }
        for (int i = 0; i < 4; i++) real(3, theirs[i], 0, 0, 0);
        real(3, real_list, 0, 0, 0);
        end_program();
    }
}

static int64_t real_ms() {
    struct timespec time;
    clock_gettime(1, &time);
    return time.tv_sec * 1000 + time.tv_nsec / 1000000;
}

// Time is real here, so the computer can be too late. Then that round doesn't count.
#define TURN 30
static bool test_timer_round(int round) {
    struct { int64_t every[2], left[2]; } a = { 0 }, b = { 0 }, old[2];
    struct epoll_event event = { .events = 1 | (round % 2 ? NEWS : 0) };
    uint32_t wanted[1] = { event.events };
    srand(round);
    new_disk();
    now = 100000;
    int64_t start = real_ms(), ours = OURS(283, 1, 04000), theirs = real(283, 1, 04000, 0, 0);
    int64_t list = OURS(291, 0), real_list = real(291, 0, 0, 0, 0);
    OURS(233, list, 1, ours, ADDRESS(&event)); real(233, real_list, 1, theirs, ADDRESS(&event));
    for (int i = 0; i < 12; i++) {
        int call = i == 0 ? 0 : rand() % 5;
        uint64_t rings[2] = { 0 };
        int64_t result = 0, real_result = 0;
        bool is_until = rand() % 3 == 0;
        int64_t left = rand() % 5 * TURN, every = rand() % 3 * TURN;
        snprintf(step, sizeof(step), "timers, round %d, step %d: %d, %ld then %ld", round, i, call, left, every);
        if (call == 0) {
            a.every[1] = b.every[1] = every * 1000000;
            int64_t our_end = is_until ? (int64_t) now + left : left, real_end = is_until ? start + i * TURN + left : left;
            a.left[0] = our_end / 1000; a.left[1] = our_end % 1000 * 1000000;
            b.left[0] = real_end / 1000; b.left[1] = real_end % 1000 * 1000000;
            result = OURS(286, ours, is_until, ADDRESS(&a), ADDRESS(&old[0]));
            real_result = real(286, theirs, is_until, ADDRESS(&b), ADDRESS(&old[1]));
            same(__LINE__, result, real_result);
        }
        // look in the middle between the times when something happens
        now += TURN / 2;
        struct timespec until = { (start + i * TURN + TURN / 2) / 1000, (start + i * TURN + TURN / 2) % 1000 * 1000000 };
        clock_nanosleep(1, 1, &until, NULL);
        if (call == 1) {
            result = OURS(287, ours, ADDRESS(&old[0]));
            real_result = real(287, theirs, ADDRESS(&old[1]), 0, 0);
        } else if (call > 1 && call < 4) {
            result = OURS(0, ours, ADDRESS(&rings[0]), 8);
            real_result = real(0, theirs, ADDRESS(&rings[1]), 8, 0);
        }
        struct pollfd c = { ours, 0x1FF, 0 }, d = { theirs, 0x1FF, 0 };
        OURS(7, ADDRESS(&c), 1, 0); real(7, ADDRESS(&d), 1, 0, 0);
        if (real_ms() - (start + i * TURN) > TURN - 5) {
            real(3, theirs, 0, 0, 0); real(3, real_list, 0, 0, 0);
            end_program();
            return false;
        }
        same(__LINE__, result, real_result);
        same(__LINE__, rings[0], rings[1]);
        if (call < 2) CHECK(memcmp(old[0].every, old[1].every, 16) == 0);
        if (call == 1) {
            int64_t difference = (old[0].left[0] - old[1].left[0]) * 1000 + (old[0].left[1] - old[1].left[1]) / 1000000;
            if (difference < -TURN / 2 || difference > TURN / 2) { printf("%s: %ld ms\n", step, difference); CHECK(false); }
        }
        CHECK(c.revents == d.revents);
        compare_lists(list, real_list, wanted);
        now += TURN / 2;
        until = (struct timespec) { (start + (i + 1) * TURN) / 1000, (start + (i + 1) * TURN) % 1000 * 1000000 + 999999 };
        clock_nanosleep(1, 1, &until, NULL);
    }
    real(3, theirs, 0, 0, 0); real(3, real_list, 0, 0, 0);
    end_program();
    return true;
}

static void test_signals() {
    uint64_t blocked = ~(1ull << 8 | 1ull << 18), before;
    CHECK(real(14, 2, ADDRESS(&blocked), ADDRESS(&before), 8) == 0);
    int id = real(39, 0, 0, 0, 0), thread = real(186, 0, 0, 0, 0);
    for (int round = 0; round < 200; round++) {
        srand(round);
        new_disk();
        uint64_t masks[2] = { 0x7FFFFFFF, rand() & 0x7FFFFFFF };
        uint32_t wanted[2] = { 1, 1 | NEWS };
        int64_t ours[2], theirs[2], list = OURS(291, 0), real_list = real(291, 0, 0, 0, 0);
        for (int i = 0; i < 2; i++) {
            struct epoll_event event = { .events = wanted[i], .data.u64 = i };
            ours[i] = OURS(289, -1, ADDRESS(&masks[i]), 8, 04000); theirs[i] = real(289, -1, ADDRESS(&masks[i]), 8, 04000);
            CHECK(ours[i] > 0 && theirs[i] > 0);
            OURS(233, list, 1, ours[i], ADDRESS(&event)); real(233, real_list, 1, theirs[i], ADDRESS(&event));
        }
        for (int i = 0; i < 60; i++) {
            int signal = 1 + rand() % 31, call = rand() % 7, which = rand() % 2;
            uint32_t a[3][32] = { 0 }, b[3][32] = { 0 };
            snprintf(step, sizeof(step), "signals, round %d, step %d: %d with %d", round, i, call, signal);
            if (call < 2 && signal != 9 && signal != 19 && signal != 18 && (signal < 20 || signal > 22)) {
                task.signals_for_any |= SIGNAL_BIT(signal); CHECK(real(62, id, signal, 0, 0) == 0);
            } else if (call == 2 && signal != 9 && signal != 19 && signal != 18 && (signal < 20 || signal > 22)) {
                task.signals_waiting |= SIGNAL_BIT(signal); CHECK(real(234, id, thread, signal, 0) == 0);
            } else if (call < 5) {
                uint64_t size = rand() % 5 == 0 ? 127 : 128u + rand() % 257;
                int64_t result = OURS(0, ours[which], ADDRESS(a), size);
                same(__LINE__, result, real(0, theirs[which], ADDRESS(b), size, 0));
                for (int j = 0; j < 3; j++) same(__LINE__, a[j][0], b[j][0]);
            } else if (call == 5 && rand() % 4 == 0) {
                masks[1] = rand() & 0x7FFFFFFF;
                same(__LINE__, OURS(289, ours[1], ADDRESS(&masks[1]), 8, 0) == ours[1], real(289, theirs[1], ADDRESS(&masks[1]), 8, 0) == theirs[1]);
            }
            if (getenv("SAY")) printf("%s\n", step);
            struct pollfd c = { ours[which], 0x1FF, 0 }, d = { theirs[which], 0x1FF, 0 };
            same(__LINE__, OURS(7, ADDRESS(&c), 1, 0), real(7, ADDRESS(&d), 1, 0, 0));
            CHECK(c.revents == d.revents);
            if (rand() % 3) compare_lists(list, real_list, wanted);
        }
        static uint8_t rest[128 * 40];
        real(0, theirs[0], ADDRESS(rest), sizeof(rest), 0);
        for (int i = 0; i < 2; i++) real(3, theirs[i], 0, 0, 0);
        real(3, real_list, 0, 0, 0);
        end_program();
    }
    real(14, 2, ADDRESS(&before), 0, 8);
}

static void test_event_cases() {
    int64_t time[4] = { 0, 0, 1, 1000000000 };
    uint64_t data[20] = { 0 };
    struct stat info[2];
    new_disk();
    snprintf(step, sizeof(step), "events, special cases");
    BOTH(290, 0, 0, 2, 0);
    BOTH(283, 5, 5, 0, 0);
    BOTH(283, 1, 1, 1, 0);
    BOTH(294, 1, 1, 0, 0);
    BOTH(289, -1, -1, ADDRESS(data), 4, 0);
    BOTH(289, -1, -1, ADDRESS(data), 8, 1);
    BOTH(289, 999, 999, ADDRESS(data), 8, 0);
    BOTH(289, -1, -1, 0, 8, 0);
    BOTH(287, 999, 999, ADDRESS(data), 0, 0);
    BOTH(254, 999, 999, ADDRESS("."), 1, 0);
    BOTH(255, 999, 999, 1, 0, 0);
    int64_t ours[5] = { OURS(284, 5), OURS(283, 0, 0), OURS(282, -1, ADDRESS(data), 8), OURS(253), OURS(2, ADDRESS("/dev/null"), 0) };
    int64_t theirs[5] = { real(284, 5, 0, 0, 0), real(283, 0, 0, 0, 0), real(282, -1, ADDRESS(data), 8, 0), real(253, 0, 0, 0, 0), real(2, ADDRESS("/dev/null"), 0, 0, 0) };
    CHECK(real(83, ADDRESS("there"), 0755, 0, 0) == 0 && OURS(83, ADDRESS("there")) == 0);
    for (int i = 0; i < 5; i++) {
        snprintf(step, sizeof(step), "events, special cases of %d", i);
        CHECK(ours[i] >= 0 && theirs[i] >= 0);
        BOTH(72, ours[i], theirs[i], 1, 0);
        if (i < 4) BOTH(72, ours[i], theirs[i], 3, 0);
        if (i > 0 && i < 4) BOTH(1, ours[i], theirs[i], ADDRESS(data), 8);
        if (i < 3) BOTH(0, ours[i], theirs[i], ADDRESS(data), 7);
        if (i != 0) BOTH(17, ours[i], theirs[i], ADDRESS(data), 8, 0);
        if (i < 3) BOTH(0, ours[i], theirs[i], ADDRESS(data), 0);
        BOTH(286, ours[i], theirs[i], 0, ADDRESS(time), 0);
        BOTH(286, ours[i], theirs[i], 9, ADDRESS(time), 0);
        time[3] = 0;
        BOTH(286, ours[i], theirs[i], 0, ADDRESS(time), 0);
        BOTH(286, ours[i], theirs[i], 9, ADDRESS(time), 0);
        BOTH(287, ours[i], theirs[i], ADDRESS(data), 0, 0);
        time[3] = 1000000000;
        if (i != 2) BOTH(289, ours[i], theirs[i], ADDRESS(data), 8, 0);
        BOTH(255, ours[i], theirs[i], 5, 0, 0);
        BOTH(254, ours[i], theirs[i], ADDRESS("there"), 0, 0);
        BOTH(254, ours[i], theirs[i], ADDRESS("there"), 0x30000001, 0);
        BOTH(254, ours[i], theirs[i], ADDRESS("none"), 1, 0);
        CHECK(OURS(5, ours[i], ADDRESS(&info[0])) == 0 && real(5, theirs[i], ADDRESS(&info[1]), 0, 0) == 0);
        if (i < 4) CHECK(info[0].st_mode == info[1].st_mode);
    }

    // a program that waits gets its turn when something happens, and a full list says so
    memset(time, 0, sizeof(time)); time[3] = 20000000;
    uint64_t start = now;
    CHECK(OURS(286, ours[1], 0, ADDRESS(time), 0) == 0 && OURS(0, ours[1], ADDRESS(data), 8) == 8 && data[0] == 1 && now - start == 20);
    clock_seconds++; // a time of the other clock
    time[2] = clock_seconds + 2; time[3] = 0; start = now;
    CHECK(OURS(286, ours[1], 1, ADDRESS(time), 0) == 0 && OURS(0, ours[1], ADDRESS(data), 8) == 8 && now - start == 2000);
    clock_seconds--;
    CHECK(OURS(254, ours[3], ADDRESS("there"), 0x300) == 1);
    for (int i = 0; i < 5000; i++) CHECK(OURS(83 + i % 2, ADDRESS("there/a")) == 0);
    uint32_t size = 0, first[4], last[4] = { 0 };
    static uint8_t all[200000];
    CHECK(OURS(16, ours[3], 0x541B, ADDRESS(&size)) == 0 && OURS(0, ours[3], ADDRESS(all), 20) == -22);
    CHECK(OURS(0, ours[3], ADDRESS(all), sizeof(all)) == size && size == 4096 * 32 + 16);
    memcpy(first, all, 16); memcpy(last, all + size - 16, 16);
    CHECK(first[0] == 1 && first[1] == 0x40000100 && first[3] == 16 && last[0] == UINT32_MAX && last[1] == 0x4000 && last[3] == 0);

    // closing many at once
    int32_t pipes[2], theirs2[2];
    OURS(293, ADDRESS(pipes), 0); real(293, ADDRESS(theirs2), 0, 0, 0);
    BOTH(436, pipes[0], theirs2[0], pipes[0] - 1, 0);
    BOTH(436, pipes[0], theirs2[0], UINT32_MAX, 8);
    BOTH(436, pipes[0], theirs2[0], UINT32_MAX, 4);
    BOTH(72, pipes[1], theirs2[1], 1, 0);
    BOTH(436, pipes[0], theirs2[0], UINT32_MAX, 0);
    BOTH(72, pipes[1], theirs2[1], 1, 0);
    for (int i = 0; i < 5; i++) real(3, theirs[i], 0, 0, 0);
    end_program();
}

static void test_events() {
    int good = 0;
    test_event_cases();
    test_counters();
    test_signals();
    for (int round = 0; round < 60 && good < 25; round++) good += test_timer_round(round);
    CHECK(good >= 10);
}

static void test_list_cases() {
    int32_t ours[2], theirs[2];
    struct epoll_event event = { .events = 1, .data.u64 = 0x123456789ABCDEF0 }, found[4];
    struct stat info[2];
    new_disk();
    snprintf(step, sizeof(step), "lists, special cases");
    same(__LINE__, OURS(213, 0), real(213, 0, 0, 0, 0));
    same(__LINE__, OURS(213, -1), real(213, -1, 0, 0, 0));
    same(__LINE__, OURS(291, 1), real(291, 1, 0, 0, 0));
    int64_t a = OURS(213, 5), b = real(213, 5, 0, 0, 0), a2 = OURS(291, 0), b2 = real(291, 0, 0, 0, 0), a3 = OURS(291, 0), b3 = real(291, 0, 0, 0, 0);
    CHECK(a >= 0 && b >= 0 && a2 >= 0 && b2 >= 0 && a3 >= 0 && b3 >= 0);
    same(__LINE__, OURS(293, ADDRESS(ours), 04000), real(293, ADDRESS(theirs), 04000, 0, 0));
    BOTH(233, a, b, 1, 999, ADDRESS(&event));
    BOTH(233, 999, 999, 1, 1, ADDRESS(&event));
    same(__LINE__, OURS(233, a, 1, a, ADDRESS(&event)), real(233, b, 1, b, ADDRESS(&event)));
    same(__LINE__, OURS(233, ours[0], 1, ours[1], ADDRESS(&event)), real(233, theirs[0], 1, theirs[1], ADDRESS(&event)));
    same(__LINE__, OURS(233, a, 1, ours[0], 0), real(233, b, 1, theirs[0], 0));
    same(__LINE__, OURS(233, a, 2, ours[0], 0), real(233, b, 2, theirs[0], 0));
    same(__LINE__, OURS(233, a, 9, ours[0], ADDRESS(&event)), real(233, b, 9, theirs[0], ADDRESS(&event)));
    event.events = 0x10000001;
    same(__LINE__, OURS(233, a, 1, ours[0], ADDRESS(&event)), real(233, b, 1, theirs[0], ADDRESS(&event)));
    same(__LINE__, OURS(233, a, 3, ours[0], ADDRESS(&event)), real(233, b, 3, theirs[0], ADDRESS(&event)));
    event.events = 1;
    same(__LINE__, OURS(233, a, 3, ours[0], ADDRESS(&event)), real(233, b, 3, theirs[0], ADDRESS(&event)));
    same(__LINE__, OURS(233, a, 2, ours[0], 0), real(233, b, 2, theirs[0], 0));
    same(__LINE__, OURS(233, a, 1, ours[0], ADDRESS(&event)), real(233, b, 1, theirs[0], ADDRESS(&event)));
    BOTH(232, a, b, ADDRESS(found), 0, 0);
    BOTH(232, a, b, ADDRESS(found), -1, 0);
    BOTH(232, 999, 999, ADDRESS(found), 4, 0);
    same(__LINE__, OURS(232, ours[0], ADDRESS(found), 4, 0), real(232, theirs[0], ADDRESS(found), 4, 0));
    BOTH(0, a, b, ADDRESS(found), 4);
    BOTH(1, a, b, ADDRESS(found), 4);
    BOTH(72, a, b, 3, 0);
    BOTH(5, a, b, ADDRESS(&info[0]));
    OURS(5, a, ADDRESS(&info[0])); real(5, b, ADDRESS(&info[1]), 0, 0);
    CHECK(info[0].st_mode == info[1].st_mode);

    // files on the disk can't be in a list
    int64_t file = OURS(2, ADDRESS("x"), 0102), real_file = real(2, ADDRESS("x"), 0102, 0644, 0);
    same(__LINE__, OURS(233, a, 1, file, ADDRESS(&event)), real(233, b, 1, real_file, ADDRESS(&event)));
    real(3, real_file, 0, 0, 0);

    // a list in a list, which poll can wait for too, but not around in a circle
    event.data.u64 = 7;
    same(__LINE__, OURS(233, a2, 1, a, ADDRESS(&event)), real(233, b2, 1, b, ADDRESS(&event)));
    same(__LINE__, OURS(233, a, 1, a2, ADDRESS(&event)), real(233, b, 1, b2, ADDRESS(&event)));
    CHECK(OURS(233, a3, 1, a2, ADDRESS(&event)) == -40 && OURS(233, a, 1, a3, ADDRESS(&event)) == -40); // Linux allows a few more
    for (int i = 0; i < 2; i++) {
        struct pollfd c = { a2, 5, 0 }, d = { b2, 5, 0 };
        same(__LINE__, OURS(7, ADDRESS(&c), 1, 0), real(7, ADDRESS(&d), 1, 0, 0));
        CHECK(c.revents == d.revents);
        memset(found, 0, sizeof(found));
        same(__LINE__, OURS(232, a2, ADDRESS(found), 4, 0), i);
        CHECK(i == 0 || (found[0].events == 1 && found[0].data.u64 == 7));
        same(__LINE__, OURS(1, ours[1], ADDRESS("abc"), 3), real(1, theirs[1], ADDRESS("abc"), 3, 0));
    }
    CHECK(OURS(232, a, ADDRESS(found), 4, -1) == 1 && found[0].data.u64 == 0x123456789ABCDEF0);
    same(__LINE__, OURS(232, a, 0, 4, 0), -14);

    // news, but only once
    event.events = 1 | NEWS | ONCE;
    OURS(233, a, 3, ours[0], ADDRESS(&event)); real(233, b, 3, theirs[0], ADDRESS(&event));
    for (int i = 0; i < 6; i++) {
        if (i == 2) { OURS(1, ours[1], ADDRESS("abc"), 3); real(1, theirs[1], ADDRESS("abc"), 3, 0); }
        if (i == 3) { OURS(233, a, 3, ours[0], ADDRESS(&event)); real(233, b, 3, theirs[0], ADDRESS(&event)); }
        BOTH(232, a, b, ADDRESS(found), 4, 0);
    }

    // waiting for a time
    uint64_t start = now, times[2] = { 0, 20000000 }, wrong[2] = { 0, 1000000000 };
    CHECK(OURS(232, a, ADDRESS(found), 4, 50) == 0 && now - start >= 50 && now - start < 60);
    start = now;
    CHECK(OURS(441, a, ADDRESS(found), 4, ADDRESS(times), 0, 8) == 0 && now - start >= 20 && now - start < 30);
    BOTH(441, a, b, ADDRESS(found), 4, ADDRESS(wrong), 0, 8);
    BOTH(281, a, b, ADDRESS(found), 4, 0, 0, 8);

    // with room for one answer, each file gets its turn
    int32_t pipes[3][2];
    int seen[3] = { 0 };
    for (int i = 0; i < 3; i++) {
        event = (struct epoll_event) { .events = 1, .data.u64 = i };
        CHECK(OURS(22, ADDRESS(pipes[i])) == 0 && OURS(1, pipes[i][1], ADDRESS("a"), 1) == 1);
        CHECK(OURS(233, a3, 1, pipes[i][0], ADDRESS(&event)) == 0);
    }
    for (int i = 0; i < 30; i++) { CHECK(OURS(232, a3, ADDRESS(found), 1, 0) == 1); seen[found[0].data.u64]++; }
    CHECK(seen[0] == 10 && seen[1] == 10 && seen[2] == 10);

    // closing one list, or a file while it is in two
    event.events = 1;
    CHECK(OURS(233, a2, 1, pipes[0][0], ADDRESS(&event)) == 0 && OURS(3, pipes[0][0]) == 0);
    CHECK(OURS(3, a2) == 0 && OURS(232, a3, ADDRESS(found), 4, 0) == 2);
    for (int i = 0; i < 2; i++) real(3, theirs[i], 0, 0, 0);
    real(3, b, 0, 0, 0); real(3, b2, 0, 0, 0); real(3, b3, 0, 0, 0);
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

// The certificates, which aren't on the disk until the user makes that file
static void test_certificates() {
    const char* names[] = { "/etc/ssl/certs/ca-certificates.crt", "/usr/lib/ssl/cert.pem", "/etc/ssl/cert.pem", "/etc/pki/tls/certs/ca-bundle.crt",
        "/etc/ssl/certs/4042bcee.0", "/usr/lib/ssl/certs/0123abcd.0", "/etc/ssl/certs//4042bcee.0" };
    char data[20];
    struct stat info;

    new_disk();
    snprintf(step, sizeof(step), "certificates");
    for (int i = 0; i < 7; i++) {
        int64_t file = OURS(2, ADDRESS(names[i]), 0);
        CHECK(file >= 0 && OURS(0, file, ADDRESS(data), 20) == 12 && memcmp(data, "certificates", 12) == 0 && OURS(0, file, ADDRESS(data), 20) == 0);
        CHECK(OURS(17, file, ADDRESS(data), 20, 5) == 7 && OURS(8, file, 0, 2) == 12 && OURS(1, file, ADDRESS(data), 1) == -9 && OURS(3, file) == 0);
        CHECK(OURS(4, ADDRESS(names[i]), ADDRESS(&info)) == 0 && info.st_size == 12 && S_ISREG(info.st_mode));
        CHECK(OURS(21, ADDRESS(names[i]), 4) == 0 && OURS(21, ADDRESS(names[i]), 2) == -2 && OURS(2, ADDRESS(names[i]), 1) == -2);
    }
    CHECK(OURS(2, ADDRESS("/etc/ssl/certs/4042bcee.1"), 0) == -2 && OURS(2, ADDRESS("/etc/ssl/certs/4042bceg.0"), 0) == -2);
    CHECK(OURS(2, ADDRESS("/etc/ssl/certs/042bcee.0"), 0) == -2 && OURS(2, ADDRESS("/etc/ssl/certs/../4042bcee.0"), 0) == -2);
    CHECK(OURS(2, ADDRESS("/etc/ssl/certs/ca-certificates.crt2"), 0) == -2 && OURS(21, ADDRESS("/etc/other"), 4) == -2);
    CHECK(OURS(83, ADDRESS("/etc"), 0755) == 0 && OURS(83, ADDRESS("/etc/ssl"), 0755) == 0);
    int64_t file = OURS(2, ADDRESS(names[2]), 0102, 0644);
    CHECK(file >= 0 && OURS(1, file, ADDRESS("own"), 3) == 3 && OURS(3, file) == 0);
    file = OURS(2, ADDRESS(names[2]), 0);
    CHECK(file >= 0 && OURS(0, file, ADDRESS(data), 20) == 3 && memcmp(data, "own", 3) == 0);
    end_program();
}

// A program can't become someone else, but it may say that it stays who it is.
static void test_users() {
    uint32_t ids[3] = { 0 }, own, other;

    new_disk();
    snprintf(step, sizeof(step), "users");
    own = OURS(102);
    other = own + 1;
    CHECK(OURS(118, ADDRESS(&ids[0]), ADDRESS(&ids[1]), ADDRESS(&ids[2])) == 0 && ids[0] == own && ids[1] == own && ids[2] == own);
    CHECK(OURS(120, ADDRESS(&ids[0]), 0, ADDRESS(&ids[2])) == -14);
    CHECK(OURS(105, own) == 0 && OURS(106, own) == 0 && OURS(105, other) == -1 && OURS(106, other) == -1);
    CHECK(OURS(113, -1, own) == 0 && OURS(114, own, other) == -1);
    CHECK(OURS(117, own, -1, own) == 0 && OURS(117, -1, -1, other) == -1 && OURS(119, other, -1, -1) == -1);
    CHECK(OURS(115, 0, 0) == 1 && OURS(115, 3, ADDRESS(ids)) == 1 && ids[0] == own && OURS(115, 3, 0) == -14 && OURS(115, -1, 0) == -22);
    CHECK(OURS(116, 0, 0) == 0 && OURS(116, 1, ADDRESS(&own)) == 0 && OURS(116, 1, ADDRESS(&other)) == -1);
    CHECK(OURS(116, 1, 0) == -14 && OURS(116, 1ull << 40, ADDRESS(ids)) == -22);
    end_program();
}

// The first program with a window waits until there is an X11 server.
static void test_x11_server() {
    static const struct Identity service = { 0 };
    struct sockaddr_un path = { .sun_family = AF_UNIX, .sun_path = "/tmp/.X11-unix/X0" }, hidden = { .sun_family = AF_UNIX };
    int size = 2 + strlen(path.sun_path) + 1, hidden_size = 2 + 1 + strlen(path.sun_path);

    strcpy(hidden.sun_path + 1, path.sun_path);
    new_disk();
    snprintf(step, sizeof(step), "x11 server");
    int program = OURS(41, 1, 1, 0);
    num_x11_starts = 0;
    uint64_t start = now;
    CHECK(OURS(42, program, ADDRESS(&path), size) == -111 && now - start < 1000); // no desktop
    has_desktop = true;
    start = now;
    CHECK(OURS(42, program, ADDRESS(&hidden), hidden_size) == -111 && now - start >= 5000 && num_x11_starts > 1); // it never comes
    task.identity = &service;
    num_x11_starts = 0;
    int server = OURS(41, 1, 1, 0);
    CHECK(OURS(42, program, ADDRESS(&path), size) == -111 && OURS(49, server, ADDRESS(&path), size) == -98);
    CHECK(OURS(49, server, ADDRESS(&hidden), hidden_size) == -98 && num_x11_starts == 0);
    task.identity = NULL;
    CHECK(OURS(49, server, ADDRESS(&hidden), hidden_size) == 0 && OURS(50, server, 5) == 0);
    CHECK(OURS(42, program, ADDRESS(&path), size) == 0 && OURS(1, program, ADDRESS("hi"), 2) == 2 && num_x11_starts == 0);
    int client = OURS(43, server, 0, 0);
    char text[3] = "";
    CHECK(client >= 0 && OURS(0, client, ADDRESS(text), 3) == 2 && strcmp(text, "hi") == 0);
    CHECK(OURS(4, ADDRESS("/tmp/.X11-unix/X0"), ADDRESS(disk)) == -2); // it isn't a file
    has_desktop = false;
    end_program();
}

static int64_t date_of(const char* name) {
    struct stat info;
    CHECK(OURS(4, ADDRESS(name), ADDRESS(&info)) == 0 && info.st_mtim.tv_nsec == 0);
    return info.st_mtim.tv_sec;
}

static void test_file_dates() {
    const int64_t start = 1798854900;
    struct timespec times[2] = { { 5, 5 }, { start + 501, 7 } };
    struct stat info;
    char data[4];

    new_disk();
    fat_use_clock(file_date_now);
    clock_seconds = start;
    snprintf(step, sizeof(step), "dates of files");
    CHECK(OURS(83, ADDRESS("/d"), 0755) == 0 && date_of("/d") == start);
    int64_t file = OURS(2, ADDRESS("/a"), 0102, 0644);
    CHECK(file >= 0 && date_of("/a") == start);

    // writing gives a new date, also with the same size, and reading doesn't
    clock_seconds = start + 10;
    CHECK(OURS(1, file, ADDRESS("abc"), 3) == 3 && date_of("/a") == start + 10);
    CHECK(OURS(5, file, ADDRESS(&info)) == 0 && info.st_mtim.tv_sec == start + 10);
    clock_seconds = start + 20;
    CHECK(OURS(17, file, ADDRESS(data), 3, 0) == 3 && OURS(3, file) == 0 && date_of("/a") == start + 10);
    file = OURS(2, ADDRESS("/a"), 2);
    CHECK(OURS(3, file) == 0 && date_of("/a") == start + 10);
    file = OURS(2, ADDRESS("/a"), 2);
    CHECK(OURS(1, file, ADDRESS("xyz"), 3) == 3 && OURS(3, file) == 0 && date_of("/a") == start + 20);
    clock_seconds = start + 30;
    CHECK(OURS(76, ADDRESS("/a"), 2) == 0 && date_of("/a") == start + 30);

    // another name or folder changes nothing, also while it is open
    clock_seconds = start + 41;
    CHECK(OURS(82, ADDRESS("/a"), ADDRESS("/A longer name")) == 0 && date_of("/A longer name") == start + 30);
    file = OURS(2, ADDRESS("/A longer name"), 2);
    CHECK(OURS(1, file, ADDRESS("1"), 1) == 1 && OURS(82, ADDRESS("/A longer name"), ADDRESS("/d/b")) == 0);
    CHECK(OURS(3, file) == 0 && date_of("/d/b") == start + 40);

    // dates that a program chooses
    CHECK(OURS(280, -100, ADDRESS("/d/b"), ADDRESS(times), 0) == 0 && date_of("/d/b") == start + 500);
    file = OURS(2, ADDRESS("/d/b"), 2);
    CHECK(OURS(1, file, ADDRESS("2"), 1) == 1);
    times[1].tv_sec = start - 100000;
    CHECK(OURS(280, file, 0, ADDRESS(times), 0) == 0 && OURS(3, file) == 0 && date_of("/d/b") == start - 100000);
    times[1].tv_nsec = UTIME_OMIT;
    CHECK(OURS(280, -100, ADDRESS("/d/b"), ADDRESS(times), 0) == 0 && date_of("/d/b") == start - 100000);
    times[1].tv_nsec = UTIME_NOW;
    CHECK(OURS(280, -100, ADDRESS("/d/b"), ADDRESS(times), 0) == 0 && date_of("/d/b") == start + 40);
    clock_seconds = start + 60;
    CHECK(OURS(280, -100, ADDRESS("/d"), 0, 0) == 0 && date_of("/d") == start + 60 && date_of("/d/b") == start + 40);
    times[1] = (struct timespec) { -5, 0 };
    CHECK(OURS(280, -100, ADDRESS("/d/b"), ADDRESS(times), 0) == 0 && date_of("/d/b") == 315532800);
    times[1].tv_nsec = 1000000000;
    CHECK(OURS(280, -100, ADDRESS("/d/b"), ADDRESS(times), 0) == -22 && OURS(280, -100, ADDRESS("/d/b"), 8, 0) == -14);
    CHECK(OURS(280, -100, ADDRESS("/none"), 0, 0) == -2 && OURS(280, -100, ADDRESS("/"), 0, 0) == 0);
    fat_use_clock(NULL);
    end_program();

    // every date fits, and comes back the same except for odd seconds
    for (uint64_t seconds = 315532800; seconds < 4354819200; seconds += 40003) {
        struct tm real;
        struct ClockDate ours;
        time_t time = seconds;
        gmtime_r(&time, &real);
        clock_to_date(seconds, &ours);
        CHECK(ours.year == (uint32_t) real.tm_year + 1900 && ours.month == (uint32_t) real.tm_mon + 1 && ours.day == (uint32_t) real.tm_mday);
        CHECK(ours.hour == (uint32_t) real.tm_hour && ours.minute == (uint32_t) real.tm_min && ours.second == (uint32_t) real.tm_sec && ours.week_day == (uint32_t) real.tm_wday);
        CHECK(file_date_to_seconds(file_date_from_seconds(seconds)) == seconds / 2 * 2);
    }
    CHECK(file_date_to_seconds(0) == 315532800 && file_date_to_seconds(0xFFFFFFFF) == 315532800);
    CHECK(file_date_from_seconds(0) == 0x00210000 && file_date_from_seconds(UINT64_MAX / 2000) == file_date_from_seconds(4354819199));
    char text[CLOCK_TEXT_SIZE];
    clock_to_short_text(start, text);
    CHECK(strcmp(text, " 2 Jan 2027  01:55") == 0);
}

static void test_dates() {
    srand(1);
    for (int i = 0; i < 100000; i++) {
        time_t time = (uint64_t) rand() * 2 % 4102444800u;
        struct tm* date = gmtime(&time);
        CHECK(clock_from_date(date->tm_year + 1900, date->tm_mon + 1, date->tm_mday, date->tm_hour, date->tm_min, date->tm_sec) == (uint64_t) time);
    }
}

// ---- Links, owners and permissions ----
// On a drive with ext4 or Btrfs, compared with what Linux does on its own drive.

static const char* const link_names[] = { "a", "b", "c", "d", "e", "d/a", "d/b", "e/a", "e/d", "d/../b", "../out", "./c", "a/b", "d/e/a", "b/", "d/" };
static const char* const link_targets[] = { "a", "b", "d", "e", "../out", "../top/d", "d/a", "../d", "missing", "./c", ".", "..", "../b", "e/a" };
#define NUM_LINK_NAMES ((int) (sizeof(link_names) / sizeof(link_names[0])))

static int link_step;
static int64_t real_top;
static const char* real_folder;
static char drives_folder[250];
static char link_text[200];

static void same_link(int64_t ours, int64_t theirs) {
    if (ours != theirs) {
        printf("FAILED step %d: %s: %ld, and Linux says %ld\n", link_step, link_text, (long) ours, (long) theirs);
        exit(1);
    }
}

// With two paths, several things can be wrong, and it isn't the same one that is found first.
static void same_if_done(int64_t ours, int64_t theirs) {
    if (ours >= 0 || theirs >= 0) same_link(ours, theirs);
}

static void compare_links() {
    static struct stat info[NUM_LINK_NAMES][2][2];
    static int64_t results[NUM_LINK_NAMES][2];
    char before[200];

    memcpy(before, link_text, sizeof(before));
    for (int i = 0; i < NUM_LINK_NAMES; i++) {
        for (int keep = 0; keep < 2; keep++) {
            struct stat* ours = &info[i][keep][0];
            struct stat* theirs = &info[i][keep][1];

            snprintf(link_text, sizeof(link_text), "%.150s, then %s %s", before, keep ? "lstat" : "stat", link_names[i]);
            results[i][keep] = OURS(keep ? 6 : 4, ADDRESS(link_names[i]), ADDRESS(ours));
            same_link(results[i][keep], real(keep ? 6 : 4, ADDRESS(link_names[i]), ADDRESS(theirs), 0, 0));
            if (results[i][keep] != 0) continue;
            same_link(ours->st_mode, theirs->st_mode);
            same_link(ours->st_uid == account.number, theirs->st_uid == getuid());
            if (!S_ISDIR(ours->st_mode)) { same_link(ours->st_nlink, theirs->st_nlink); same_link(ours->st_size, theirs->st_size); }
            for (int j = 0; j < i * 2 + keep; j++) { // which ones are the same file?
                if (results[j / 2][j % 2] == 0) same_link(info[j / 2][j % 2][0].st_ino == ours->st_ino, info[j / 2][j % 2][1].st_ino == theirs->st_ino);
            }
        }
        for (int mode = 0; mode < 8 && link_step % 9 == 0; mode++) {
            snprintf(link_text, sizeof(link_text), "%.150s, then access %s %d", before, link_names[i], mode);
            same_link(OURS(21, ADDRESS(link_names[i]), mode), real(21, ADDRESS(link_names[i]), mode, 0, 0));
        }
    }
}

// We look at the whole path of the current folder each time, and Linux doesn't.
static bool is_above(const char* name) {
    char path[40] = ".";
    struct stat info, above;

    if (syscall(4, name, &info) != 0) return false;
    for (int i = 0; i < 7; i++) {
        CHECK(syscall(4, path, &above) == 0);
        if (above.st_ino == info.st_ino) return true;
        strcpy(path + strlen(path), "/..");
    }
    return false;
}

static void do_link_step() {
    const char* name = link_names[rand() % NUM_LINK_NAMES];
    const char* other = link_names[rand() % NUM_LINK_NAMES];
    const char* target = link_targets[rand() % (sizeof(link_targets) / sizeof(link_targets[0]))];
    char text[2][300] = { "", "" };
    int call = rand() % 15;
    bool is_root = getuid() == 0;
    struct stat info;

#define AS_LINUX(number, a, b, c, d) same_link(OURS(number, a, b, c, d), real(number, a, b, c, d))
#define TELL(...) snprintf(link_text, sizeof(link_text), __VA_ARGS__)
    switch (call) {
        case 0: case 1: TELL("symlink %s at %s", target, name); AS_LINUX(88, ADDRESS(target), ADDRESS(name), 0, 0); break;
        case 2: TELL("link %s at %s", name, other); same_if_done(OURS(86, ADDRESS(name), ADDRESS(other)), real(86, ADDRESS(name), ADDRESS(other), 0, 0)); break;
        case 3: TELL("linkat %s at %s, followed", name, other); same_if_done(OURS(265, -100, ADDRESS(name), -100, ADDRESS(other), 0x400), syscall(265, -100, name, -100, other, 0x400) < 0 ? -errno : 0); break;
        case 4: TELL("rename %s to %s", name, other);
            // we never move a folder to another one
            if (syscall(6, name, &info) == 0 && S_ISDIR(info.st_mode) && (strstr(name, "/") != NULL || strstr(other, "/") != NULL)) break;
            same_if_done(OURS(82, ADDRESS(name), ADDRESS(other)), real(82, ADDRESS(name), ADDRESS(other), 0, 0)); break;
        case 5: TELL("unlink %s", name); AS_LINUX(87, ADDRESS(name), 0, 0, 0); break;
        case 6: TELL("rmdir %s", name); AS_LINUX(84, ADDRESS(name), 0, 0, 0); break;
        case 7: TELL("mkdir %s", name); AS_LINUX(83, ADDRESS(name), link_step % 2 ? 0777 : 0700, 0, 0); break;
        case 8: {
            int mode = rand() % 3 == 0 ? rand() % 01000 : 0700 | rand() % 0100;
            mode |= is_root ? 0200 : rand() % 10 == 0 ? 01000 : 0;
            if (is_above(name)) break;
            TELL("chmod %o %s", mode, name);
            AS_LINUX(90, ADDRESS(name), mode, 0, 0);
            break;
        }
        case 9: {
            int64_t ours, theirs;
            TELL("readlink %s", name);
            ours = OURS(89, ADDRESS(name), ADDRESS(text[0]), 100);
            theirs = real(89, ADDRESS(name), ADDRESS(text[1]), 100, 0);
            same_link(ours, theirs);
            CHECK(strcmp(text[0], text[1]) == 0);
            break;
        }
        case 10: TELL("chdir %s", name); same_link(OURS(80, ADDRESS(name)), real(80, ADDRESS(name), 0, 0, 0));
            CHECK(OURS(80, ADDRESS("/x/x/x/x/x/top")) == 0 && real(81, real_top, 0, 0, 0) == 0);
            break;
        case 11: { // give it to itself, which only its owner may do
            TELL("lchown %s", name);
            same_link(OURS(94, ADDRESS(name), account.number, -1), real(94, ADDRESS(name), getuid(), -1, 0));
            break;
        }
        default: {
            static const int flags[] = { 0, 1, 2, 0101, 0102, 0301, 01101, 01001, 0400000, 0400101, 0200000, 0600000, 02001, 02101 };
            int flag = flags[rand() % (sizeof(flags) / sizeof(flags[0]))], mode = rand() % 2 ? 0666 : 0600;
            TELL("open %s with %o", name, flag);
            int64_t ours = OURS(2, ADDRESS(name), flag, mode), theirs = real(2, ADDRESS(name), flag, mode, 0);
            same_link(ours < 0 ? ours : 0, theirs < 0 ? theirs : 0);
            if (ours < 0) break;
            snprintf(text[0], sizeof(text[0]), "text %d", rand());
            if (flag & 3) same_link(OURS(1, ours, ADDRESS(text[0]), strlen(text[0])), real(1, theirs, ADDRESS(text[0]), strlen(text[0]), 0));
            memset(text, 0, sizeof(text));
            same_link(OURS(0, ours, ADDRESS(text[0]), 200), real(0, theirs, ADDRESS(text[1]), 200, 0));
            CHECK(memcmp(text[0], text[1], 300) == 0);
            if (rand() % 3 == 0 && !is_above(name)) {
                TELL("open %s with %o, and fchmod", name, flag);
                same_link(OURS(91, ours, 0640), real(91, theirs, 0640, 0, 0));
            }
            same_link(OURS(3, ours), real(3, theirs, 0, 0, 0));
        }
    }
}

static int count_allocated;
static bool other_read_many(struct BlockDevice* of, uint64_t sector, uint32_t count, void* data) {
    (void) of;
    CHECK(sector + count <= disk_sectors);
    memcpy(data, disk + sector * SECTOR_SIZE, count * SECTOR_SIZE);
    return true;
}

static void test_links(const char* name, int seed) {
    static struct Drive installed = { .name = "hd9" };
    uint8_t* fat_disk = disk;
    struct BlockDevice fat_device = device;
    char path[300];

    srand(seed);
    snprintf(path, sizeof(path), "%s/%s.drive", drives_folder, name);
    disk = load_drive_image(path, &disk_sectors);
    CHECK(disk != NULL);
    device.num_sectors = disk_sectors;
    device.read_many = other_read_many;
    count_allocated = memory_count_now;
    CHECK(other_mount(&drive.volume, &device, 0, disk_sectors) && drive.volume.can_write);
    memset(&task, 0, sizeof(task));
    task.folder = (struct Location) { .drive = &drive, .path = "/" };
    task.linux_program = calloc(1, sizeof(struct LinuxProgram));
    task.linux_program->input = &window;
    task.linux_program->forbidden = 022;
    task.linux_thread = calloc(1, sizeof(struct LinuxThread));
    has_labels = true;
    account.number = getuid() == 0 ? 0 : getuid();
    permissions_set_user(&installed, "ben", true);
    fat_use_owner(permissions_get_owner);

    // both start in an empty folder
    real(95, 022, 0, 0, 0);
    for (int i = 0; i < 6; i++) { // deep enough that no link leads out of it
        const char* part = i < 5 ? "x" : "top";
        CHECK(OURS(83, ADDRESS(part), 0777) == 0 && OURS(92, ADDRESS(part), account.number, account.number) == 0 && OURS(80, ADDRESS(part)) == 0);
        CHECK(real(83, ADDRESS(part), 0777, 0, 0) == 0 && real(80, ADDRESS(part), 0, 0, 0) == 0);
    }
    CHECK(OURS(90, ADDRESS("/"), 0755) == 0 && OURS(92, ADDRESS("/"), account.number, account.number) == 0);
    permissions_set_user(&installed, "ben", getuid() == 0);
    CHECK((real_top = real(2, ADDRESS("."), 0200000, 0, 0)) >= 0 && real(81, real_top, 0, 0, 0) == 0);

    for (link_step = 0; link_step < 700; link_step++) {
        do_link_step();
        if (link_step % 3 == 0) compare_links(); // it takes a while
        if (rand() % 200 == 0) {
            CHECK(fat_set_clean(&drive.volume));
            other_unmount(&drive.volume);
            CHECK(other_mount(&drive.volume, &device, 0, disk_sectors) && drive.volume.can_write);
        }
    }
    real(3, real_top, 0, 0, 0);
    CHECK(chdir(real_folder) == 0 && system("chmod -R u+rwx x; rm -rf x") == 0);

    // things that only admins can do
    struct stat info;
    permissions_set_user(&installed, "ben", false);
    account.number = 1000;
    permissions_set_user(&installed, "ben", true);
    CHECK(OURS(92, ADDRESS("/"), 1000, 1000) == 0);
    permissions_set_user(&installed, "ben", false);
    CHECK(OURS(2, ADDRESS("/own"), 0101, 0666) >= 0);
    CHECK(OURS(92, ADDRESS("/own"), 1001, -1) == -1);
    permissions_set_user(&installed, "ben", true);
    CHECK(OURS(92, ADDRESS("/own"), 1001, 70000) == 0 && OURS(4, ADDRESS("/own"), ADDRESS(&info)) == 0 && info.st_uid == 1001 && info.st_gid == 70000);
    permissions_set_user(&installed, "ben", false);
    CHECK(OURS(90, ADDRESS("/own"), 0600) == -1 && OURS(2, ADDRESS("/own"), 1) == -13 && OURS(2, ADDRESS("/own"), 0) >= 0);

    linux_close_all(task.linux_program);
    free(task.linux_program);
    free(task.linux_thread);
    CHECK(fat_set_clean(&drive.volume));
    other_unmount(&drive.volume);
    CHECK(memory_count_now == count_allocated);
    fat_use_owner(NULL);
    has_labels = false;
    account.number = 1000;
    free(disk);
    disk = fat_disk;
    disk_sectors = NUM_SECTORS;
    device = fat_device;
}

int main(int argc, char** argv) {
    char folder[] = "/tmp/folf-linux-XXXXXX";
    disk = malloc(NUM_SECTORS * SECTOR_SIZE);
    CHECK(getcwd(drives_folder, 200) != NULL);
    strcpy(drives_folder + strlen(drives_folder), "/tests/drives");
    CHECK(mkdtemp(folder) != NULL && chdir(folder) == 0);
    real_folder = folder;

    bool is_only_links = argc == 4; // linux_test links <first> <count>, to try more of them
    int first = is_only_links ? atoi(argv[2]) : 1;
    for (int seed = first; seed < first + (is_only_links ? atoi(argv[3]) : 1); seed++) {
        test_links("ext4-new", seed);
        test_links("btrfs", seed);
    }
    if (is_only_links) return 0;
    if (argc == 2) { // only this, which is much faster
        test_messages();
        return 0;
    }

    test_locks();
    test_program_locks();
    test_shared_memory();
    test_loaded_files();
    test_special_cases();
    test_program_folders();
    test_read_only();
    test_waiting();
    test_like_linux();
    test_pipes();
    test_sockets();
    test_socket_cases();
    test_sent_files();
    test_messages();
    test_both_families();
    test_lists();
    test_list_cases();
    test_events();
    test_watching();
    test_full();
    test_power_cuts();
    test_dates();
    test_certificates();
    test_users();
    test_x11_server();
    test_file_dates();

    char command[64];
    snprintf(command, sizeof(command), "rm -r %s", folder);
    CHECK(system(command) == 0);
    free(disk);
    printf("linux programs: all tests passed\n");
    return 0;
}
