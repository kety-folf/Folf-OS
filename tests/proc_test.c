#include "clock.h"
#include "console.h"
#include "cpu_info.h"
#include "folder_call.h"
#include "linux_calls.h"
#include "linux_proc.h"
#include "memory.h"
#include "pages.h"
#include "processors.h"
#include "timer.h"
#include "user_memory.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// our own string.h hides these
char* strcpy(char* to, const char* from);
char* strchr(const char* text, int letter);
char* strrchr(const char* text, int letter);
char* strstr(const char* text, const char* part);
int strncmp(const char* a, const char* b, size_t size);
size_t strcspn(const char* text, const char* letters);

// Tests /proc with a few made-up programs. The layout of the files is compared with the
// real Linux that this runs on.

#define CHECK(condition) do { if (!(condition)) { printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)
#define ADDRESS(pointer) ((uint64_t) (uintptr_t) (pointer))

// ---- What the rest of the kernel does ----

static struct Task tasks[MAX_TASKS];
static struct LinuxInput window = { .users = 1};
static struct LinuxProgram program = { .input = &window };
static struct Drive drive = { .name = "hd0" };
static struct LinuxFile open_files[3];
static int allocations = 0;

void* memory_alloc(uint64_t size) { allocations++; return calloc(1, size); }
void memory_free(void* memory) { allocations -= memory != NULL; free(memory); }
struct Task* tasks_get(int number) { return &tasks[number]; }
int tasks_number(const struct Task* task) { return task - tasks; }
struct Task* tasks_current() { return &tasks[5]; } // a thread of 3
const struct Task* tasks_first(const struct Task* task) { return task; }
uint64_t tasks_memory(const struct Task* task) { return task->user_memory; }
uint64_t tasks_cycles_per_ms() { return 1000; }
uint64_t tasks_resting_cycles(int processor) { return 1000 * 1000 * (processor + 1); }
uint32_t tasks_load(int which) { return which * 105; }
uint32_t tasks_started() { return 12; }
uint64_t timer_ms() { return 20050; }
uint64_t clock_ms() { return 1000020050; }
int processors_count() { return 2; }
bool swap_is_on() { return true; }
uint64_t swap_total() { return 300; }
uint64_t swap_used() { return 100; }
uint64_t pages_total() { return 1000; }
uint64_t pages_available() { return 400; }
uint64_t user_memory_count(uint64_t memory) { return memory; }
void cpu_get_name(char name[CPU_NAME_SIZE]) { strcpy(name, "Test"); }
void folder_find_home(struct Location* location) { location->drive = &drive; }
struct Console* console_current() { return NULL; }
int console_number(const struct Console* console) { return console == NULL ? 2 : 0; }
int64_t linux_get_user() { return 1000; }
struct LinuxFile* linux_get_file(uint64_t number) { return number < LINUX_FILES ? program.numbers[number] : NULL; }
bool user_memory_check(uint64_t address, uint64_t size, bool can_write) { (void) size; (void) can_write; return address != 0; }

bool user_memory_copy_text(uint64_t address, char* text, size_t size) {
    if (address == 0 || strlen((const char*) address) >= size) return false;
    strcpy(text, (const char*) address);
    return true;
}

bool user_memory_next_part(uint64_t memory, struct MemoryPart* part) {
    (void) memory;
    if (part->end == 0) *part = (struct MemoryPart) { 0x400000, 0x403000, true, false, true };
    else if (part->end == 0x403000) *part = (struct MemoryPart) { USER_STACK_END - 0x1000, USER_STACK_END, true, true, false };
    else return false;
    return true;
}

static uint32_t given_mode;
int64_t linux_give_proc_info(uint64_t address, uint32_t mode, uint64_t number) {
    CHECK(address != 0 && number != 0);
    given_mode = mode;
    return 0;
}

static char listed[200][32];
static int types[200];
static int num_listed;
bool linux_add_item(uint64_t address, uint64_t size, uint64_t* used, uint64_t number, uint64_t next, int type, const char* name) {
    (void) address; (void) next;
    CHECK(number != 0 && strlen(name) < 32);
    if (size - *used < 32) return false;
    for (int i = 0; i < num_listed; i++) CHECK(strcmp(listed[i], name) != 0); // only once
    types[num_listed] = type;
    strcpy(listed[num_listed++], name);
    *used += 32;
    return true;
}

// ---- Tests ----

static void make_programs() {
    tasks[1] = (struct Task) { .state = TASK_RESTING, .is_system = true, .name = "nothing" };
    tasks[3] = (struct Task) { .state = TASK_RUNNING, .parent = &tasks[1], .group = 3, .num_threads = 1, .name = "a (b) c", .user_memory = 7,
        .work = 250 * 1000, .started = 5000, .linux_program = &program, .folder = { &drive, "/home" } };
    tasks[4] = (struct Task) { .state = TASK_READY, .name = "ours", .folder = { &drive, "/" } };
    tasks[5] = (struct Task) { .state = TASK_RUNNING, .program = &tasks[3], .name = "a (b) c" };
    tasks[6] = (struct Task) { .state = TASK_ENDED, .parent = &tasks[3], .name = "done" };
    program.file = (struct Location) { &drive, "/programs/abc" };
    program.arguments = "abc\0one two";
    program.arguments_size = 12;
    open_files[0] = (struct LinuxFile) { .kind = LINUX_TERMINAL, .input = &window };
    open_files[1] = (struct LinuxFile) { .kind = LINUX_FILE, .folder = { &drive, "/home/x.txt" } };
    open_files[2] = (struct LinuxFile) { .kind = LINUX_PIPE };
    program.numbers[0] = &open_files[0];
    program.numbers[4] = &open_files[1];
    program.numbers[17] = &open_files[2];
}

static void test_finding() {
    static const struct { const char* path; const char* name; enum LinuxProcKind kind; } cases[] = {
        { "/proc", "", PROC_FOLDER }, { "/proc/", "", PROC_FOLDER }, { "/proc/.", "", PROC_FOLDER }, { "/proc/..", "", PROC_FOLDER },
        { "/proc/stat", "stat", PROC_FILE }, { "/proc//sys/./kernel/../kernel/ostype", "sys/kernel/ostype", PROC_FILE },
        { "/proc/sys", "sys", PROC_FOLDER }, { "/proc/sys/kernel/", "sys/kernel", PROC_FOLDER }, { "/proc/sy", "sy", PROC_NOTHING },
        { "/proc/stat/x", "stat/x", PROC_NOTHING }, { "/proc/self/stat", "3/stat", PROC_FILE }, { "/proc/1/stat", "1/stat", PROC_FILE },
        { "/proc/3", "3", PROC_FOLDER }, { "/proc/03", "03", PROC_NOTHING }, { "/proc/5", "5", PROC_NOTHING }, { "/proc/0", "0", PROC_NOTHING },
        { "/proc/9", "9", PROC_NOTHING }, { "/proc/99999999999", "99999999999", PROC_NOTHING }, { "/proc/3x", "3x", PROC_NOTHING },
        { "/proc/3/exe", "3/exe", PROC_LINK }, { "/proc/4/exe", "4/exe", PROC_NOTHING }, { "/proc/4/fd/0", "4/fd/0", PROC_NOTHING },
        { "/proc/3/fd/4", "3/fd/4", PROC_LINK }, { "/proc/3/fd/5", "3/fd/5", PROC_NOTHING }, { "/proc/3/fd/128", "3/fd/128", PROC_NOTHING },
        { "/proc/3/stat/x", "3/stat/x", PROC_NOTHING }, { "/dev/fd", "3/fd", PROC_FOLDER }, { "/dev/fd/17", "3/fd/17", PROC_LINK },
        { "/dev/stdin", "3/fd/0", PROC_LINK }, { "/dev/stdout", "3/fd/1", PROC_NOTHING },
    };
    char name[LINUX_TEXT_SIZE];

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        if (!linux_proc_find(LINUX_CURRENT_FOLDER, ADDRESS(cases[i].path), true, name) || strcmp(name, cases[i].name) != 0 || linux_proc_kind(name) != cases[i].kind) {
            printf("FAILED: %s is %s, kind %d\n", cases[i].path, name, linux_proc_kind(name));
            exit(1);
        }
    }
    static const char* const others[] = { "/process", "/", "proc", "/dev/fdx", "/home/proc", "", "/dev/null" };
    for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); i++) CHECK(!linux_proc_find(LINUX_CURRENT_FOLDER, ADDRESS(others[i]), true, name));
    CHECK(!linux_proc_find(LINUX_CURRENT_FOLDER, 0, true, name));

    // the link itself, and where it leads to
    CHECK(linux_proc_find(LINUX_CURRENT_FOLDER, ADDRESS("/proc/self"), false, name) && strcmp(name, "self") == 0);
    CHECK(linux_proc_get_info(name, 1) == 0 && given_mode == 0120777);
    CHECK(linux_proc_find(LINUX_CURRENT_FOLDER, ADDRESS("/proc/self"), true, name) && strcmp(name, "3") == 0);
    CHECK(linux_proc_get_info(name, 1) == 0 && given_mode == 0040555);
    CHECK(linux_proc_get_info("nothing", 1) == LINUX_NOT_FOUND);

    // from an open folder
    struct LinuxFile folder = { .kind = LINUX_PROC_FOLDER, .text = "3/fd" };
    program.numbers[9] = &folder;
    CHECK(linux_proc_find(9, ADDRESS("../stat"), true, name) && strcmp(name, "3/stat") == 0);
    CHECK(linux_proc_find(9, ADDRESS("../../self/stat"), true, name) && strcmp(name, "3/stat") == 0);
    CHECK(!linux_proc_find(4, ADDRESS("stat"), true, name) && !linux_proc_find(9, ADDRESS(""), true, name));
    program.numbers[9] = NULL;
}

static void check_link(const char* name, const char* expected) {
    char text[64] = { 0 };
    int64_t length = strlen(expected);

    CHECK(linux_proc_read_link(name, ADDRESS(text), sizeof(text)) == length && strcmp(text, expected) == 0);
    memset(text, 0, sizeof(text));
    CHECK(linux_proc_read_link(name, ADDRESS(text), 1) == 1 && text[0] == expected[0] && text[1] == '\0');
}

static void test_links() {
    struct Location location = { 0 };

    check_link("self", "3");
    check_link("3/exe", "/programs/abc");
    check_link("3/cwd", "/home");
    check_link("3/root", "/");
    check_link("3/fd/0", "/dev/pts/2");
    check_link("3/fd/4", "/home/x.txt");
    check_link("3/fd/17", "pipe:[17]");
    CHECK(linux_proc_read_link("stat", 1, 10) == LINUX_BAD_VALUE && linux_proc_read_link("3/fd/5", 1, 10) == LINUX_NOT_FOUND);
    CHECK(linux_proc_read_link("self", 1, 0) == LINUX_BAD_VALUE && linux_proc_read_link("self", 0, 10) == LINUX_BAD_ADDRESS);

    CHECK(linux_proc_follow("3/fd/4", &location) == &open_files[1] && location.drive == NULL);
    CHECK(linux_proc_follow("3/exe", &location) == NULL && location.drive == &drive && strcmp(location.path, "/programs/abc") == 0);
    // not what another program has open
    struct Task other = tasks[3];
    tasks[7] = other;
    location.drive = NULL;
    CHECK(linux_proc_follow("7/fd/4", &location) == NULL && location.drive == NULL);
    tasks[7].state = TASK_FREE;
}

static int list(const char* name, uint64_t size) {
    struct LinuxFile file = { .kind = LINUX_PROC_FOLDER };
    int64_t result;

    strcpy(file.text, name);
    num_listed = 0;
    while ((result = linux_proc_list(&file, 1, size)) > 0) { }
    CHECK(result == 0);
    return num_listed;
}

static void test_lists() {
    static const char* const folders[] = { "", "sys", "sys/kernel", "3", "4", "3/fd" };
    static const int counts[] = { 2 + 9 + 1 + 4, 3, 6, 13, 9, 5 };

    for (int i = 0; i < 6; i++) {
        CHECK(list(folders[i], 32) == counts[i]); // one at a time
        CHECK(list(folders[i], 100000) == counts[i]);
        for (int j = 2; j < num_listed; j++) {
            char name[100];
            snprintf(name, sizeof(name), "%s%s%s", folders[i], i == 0 ? "" : "/", listed[j]);
            enum LinuxProcKind kind = linux_proc_kind(name);
            CHECK(types[j] == (kind == PROC_FOLDER ? 4 : kind == PROC_FILE ? 8 : kind == PROC_LINK ? 10 : -1));
        }
    }
    struct LinuxFile file = { .kind = LINUX_PROC_FOLDER, .text = "3" };
    CHECK(linux_proc_list(&file, 1, 10) == LINUX_BAD_VALUE);
    strcpy(file.text, "9");
    CHECK(linux_proc_list(&file, 1, 100) == LINUX_NOT_FOUND);
}

static char* read_ours(const char* name) {
    static char text[20000];
    struct LinuxFile file = { .kind = LINUX_TEXT, .is_proc = true };

    strcpy(file.text, name);
    CHECK(linux_proc_fill(&file) == 0 && linux_proc_fill(&file) == 0 && file.size < sizeof(text)); // the old one is freed
    if (file.size > 0) memcpy(text, file.data, file.size);
    text[file.size] = '\0';
    memory_free(file.made);
    return text;
}

static char* read_real(const char* path) {
    static char text[200000];
    FILE* file = fopen(path, "r");
    CHECK(file != NULL);
    text[fread(text, 1, sizeof(text) - 1, file)] = '\0';
    fclose(file);
    return text;
}

// Every line must start with a name that Linux also has.
static void compare_names(const char* ours, const char* real_path) {
    const char* theirs = read_real(real_path);

    for (const char* line = ours; *line != '\0'; line = strchr(line, '\n') + 1) {
        size_t length = strcspn(line, ":\n");
        bool is_found = length == 0;
        for (const char* other = theirs; !is_found && other != NULL && *other != '\0'; other = strchr(other, '\n'), other += other != NULL) {
            is_found = strncmp(line, other, length + 1) == 0;
        }
        if (!is_found) { printf("FAILED: %s has no %.*s\n", real_path, (int) length, line); exit(1); }
    }
}

static int count_words(const char* text) {
    int count = 0;
    for (; *text != '\0'; text++) count += *text != ' ' && *text != '\n' && (text[1] == ' ' || text[1] == '\n' || text[1] == '\0');
    return count;
}

static void test_files() {
    compare_names(read_ours("3/status"), "/proc/self/status");
    compare_names(read_ours("meminfo"), "/proc/meminfo");
    CHECK(count_words(strrchr(read_ours("3/stat"), ')')) == count_words(strrchr(read_real("/proc/self/stat"), ')')));
    CHECK(count_words(read_ours("3/statm")) == count_words(read_real("/proc/self/statm")));
    CHECK(count_words(read_ours("loadavg")) == count_words(read_real("/proc/loadavg")));
    CHECK(count_words(read_ours("uptime")) == count_words(read_real("/proc/uptime")));

    // number, name, state, parent, group and session; then the time it ran and its start in
    // hundredths of a second
    unsigned long work, start, size;
    int number, parent, group;
    char state;
    CHECK(sscanf(read_ours("3/stat"), "%d (a (b) c) %c %d %d 3 34818 0 0 0 0 0 0 %lu 0 0 0 20 0 2 0 %lu %lu 7 ", &number, &state, &parent, &group, &work, &start, &size) == 7);
    CHECK(number == 3 && state == 'R' && parent == 1 && group == 3 && work == 25 && start == 500 && size == 7 * 4096);
    CHECK(strstr(read_ours("6/stat"), "6 (done) Z 3 ") != NULL && strstr(read_ours("1/stat"), "1 (Folf-OS) S 0 ") != NULL);

    CHECK(strcmp(read_ours("uptime"), "20.05 3.00\n") == 0);
    CHECK(strcmp(read_ours("loadavg"), "0.00 1.05 2.10 3/4 3\n") == 0);
    // 2005 hundredths on each, which rested 100 and 200
    CHECK(strstr(read_ours("stat"), "cpu  3710 0 0 300 0 0 0 0 0 0\ncpu0 1905 0 0 100 0 0 0 0 0 0\ncpu1 1805 0 0 200 ") != NULL);
    CHECK(strstr(read_ours("stat"), "\nbtime 1000000\nprocesses 12\n") != NULL);
    CHECK(strstr(read_ours("meminfo"), "MemTotal: 4000 kB\nMemFree: 1600 kB\n") != NULL);
    CHECK(strcmp(read_ours("3/comm"), "a (b) c\n") == 0);
    CHECK(memcmp(read_ours("3/cmdline"), "abc\0one two", 12) == 0 && read_ours("4/cmdline")[0] == '\0');
    CHECK(strstr(read_ours("3/maps"), " rw-p 00000000 00:00 0 [stack]\n") != NULL);
    CHECK(strstr(read_ours("3/maps"), "00400000-00403000 r-xp 00000000 00:00 0\n") != NULL && read_ours("6/maps")[0] == '\0');

    for (int i = 0; i < NUM_SYSTEM_FILES; i++) CHECK(strlen(read_ours(system_files[i].name)) > 2);

    struct LinuxFile file = { .kind = LINUX_TEXT, .text = "9/stat" };
    CHECK(linux_proc_fill(&file) == LINUX_NO_PROGRAM);
}

int terminal_number(const struct Terminal* terminal) { (void) terminal; return 12; }
int terminal_group(const struct Terminal* terminal) { (void) terminal; return 34; }

int main() {
    make_programs();
    test_finding();
    test_links();
    test_lists();
    test_files();
    CHECK(allocations == 0);
    printf("All /proc tests passed.\n");
}
