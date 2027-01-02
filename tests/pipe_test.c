// Tests for pipes, files that programs print to, and splitting a typed line. Runs on
// the build machine: make test
#include "command_line.h"
#include "drives.h"
#include "location.h"
#include "memory.h"
#include "net.h"
#include "open_files.h"
#include "permissions.h"
#include "streams.h"
#include "string.h"
#include "tasks.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

// ---- The rest of the kernel ----

#define NUM_SECTORS 20000
static uint8_t* disk;
static struct Drive drive = { .name = "hd0" };
static struct Task task;
static int memory_count_now = 0;
static int memory_left = -1; // -1 for no limit
static void (*other_program)(); // runs while ours waits
static int rests = 0;

static bool disk_read(struct BlockDevice* device, uint64_t sector, void* data) {
    (void) device;
    memcpy(data, disk + sector * SECTOR_SIZE, SECTOR_SIZE);
    return true;
}
static bool disk_read_many(struct BlockDevice* device, uint64_t sector, uint32_t count, void* data) {
    (void) device;
    memcpy(data, disk + sector * SECTOR_SIZE, count * SECTOR_SIZE);
    return true;
}
static bool disk_write(struct BlockDevice* device, uint64_t sector, const void* data) {
    (void) device;
    memcpy(disk + sector * SECTOR_SIZE, data, SECTOR_SIZE);
    return true;
}
static bool disk_flush(struct BlockDevice* device) { (void) device; return true; }
static struct BlockDevice device = { .num_sectors = NUM_SECTORS, .read = disk_read, .write = disk_write, .flush = disk_flush, .read_many = disk_read_many };

struct Task* tasks_current() { return &task; }
struct Task* tasks_get(int number) { (void) number; return &task; }
void tasks_interrupt(struct Task* to, int signal) { (void) to; (void) signal; }
struct LinuxTerminal;
void linux_terminal_init(struct LinuxTerminal* terminal) { (void) terminal; }
struct Location* location_current() { return &task.folder; }
struct Drive* drives_find(const char* name) { (void) name; return NULL; }
bool tasks_is_interrupted() { return task.is_stop_wanted; }
void tasks_yield() {}
void timer_rest() {
    CHECK(other_program != NULL && rests++ < 100000); // otherwise it would wait forever
    other_program();
}
void* memory_alloc(size_t size) {
    if (memory_left == 0) return NULL;
    memory_left -= memory_left > 0;
    memory_count_now++;
    return calloc(1, size);
}
void memory_free(void* memory) { memory_count_now -= memory != NULL; free(memory); }
static bool is_allowed = true;
enum FatResult permissions_check(const struct Location* location, enum Access access) {
    (void) location;
    return is_allowed || access == ACCESS_READ ? FAT_OK : FAT_NOT_ALLOWED;
}
static bool is_read = false;
bool open_files_is_read(const struct Location* location, const struct FatEntry* entry) { (void) location; (void) entry; return is_read; }
uint64_t timer_ms() { return rests; }
int strcasecmp(const char* a, const char* b);
enum NetResult dhcp_get_address(const uint8_t mac[6]) { (void) mac; return NET_NO_ADDRESS; }
enum NetResult dns_find(const char* name, uint32_t* address) { (void) name; (void) address; return NET_BAD_NAME; }
const char* problem_text(int64_t problem) { return problem == PROBLEM_IN_USE ? "in use" : "no memory"; }

// ---- Pipes ----

static struct Stream* reader;
static struct Stream* writer;
static uint64_t written, was_read;

static uint8_t byte_at(uint64_t position) { return position * 7 + position / 251; }

static void read_some() {
    static uint8_t data[9000];
    int64_t size = stream_read(reader, data, 1 + rand() % sizeof(data), false);

    CHECK(size > 0);
    for (int64_t i = 0; i < size; i++) CHECK(data[i] == byte_at(was_read + i));
    was_read += size;
}

static void write_some(uint64_t size, bool can_wait) {
    static uint8_t data[200000];
    for (uint64_t i = 0; i < size; i++) data[i] = byte_at(written + i);
    uint64_t room = PIPE_SIZE - stream_waiting(reader);
    bool is_cut_short = !can_wait && room < size;
    int64_t result = stream_write(writer, data, size, can_wait);
    if (can_wait || !is_cut_short) CHECK(result == (int64_t) size);
    // a small one is never cut in two
    else CHECK(result == (size <= PIPE_WHOLE || room == 0 ? STREAM_MUST_WAIT : (int64_t) room));
    if (result > 0) written += result;
}

static void test_pipes() {
    uint8_t byte;

    CHECK(stream_make_pipe(&reader, &writer));
    CHECK(!stream_can_read(reader) && stream_can_write(writer) && stream_read(reader, &byte, 1, false) == STREAM_MUST_WAIT);
    for (int i = 0; i < 20000; i++) {
        if (rand() % 2) write_some(rand() % (rand() % 3 ? 5000 : 90000), false);
        else if (stream_waiting(reader) > 0) read_some();
        CHECK(written - was_read == stream_waiting(reader) && stream_can_read(reader) == (written != was_read));
    }

    // writing more than fits waits for the reader
    other_program = read_some;
    for (int i = 0; i < 50; i++) write_some(200000, true);
    other_program = NULL;
    while (written > was_read) read_some();

    // a stop ends the waiting
    task.is_stop_wanted = true;
    CHECK(stream_read(reader, &byte, 1, true) == STREAM_INTERRUPTED);
    task.is_stop_wanted = false;

    // the end comes when the last writer is gone, after everything was read
    stream_keep(writer);
    CHECK(stream_write(writer, (const uint8_t*) "end", 3, true) == 3);
    stream_release(writer);
    CHECK(!stream_is_cut(reader));
    stream_release(writer);
    uint8_t end[10];
    CHECK(stream_is_cut(reader) && stream_read(reader, end, 10, true) == 3 && memcmp(end, "end", 3) == 0);
    CHECK(stream_can_read(reader) && stream_read(reader, end, 10, true) == 0 && stream_read(reader, end, 10, true) == 0);
    stream_release(reader);

    CHECK(stream_make_pipe(&reader, &writer));
    stream_release(reader);
    CHECK(stream_is_cut(writer) && stream_can_write(writer) && stream_write(writer, end, 1, true) == STREAM_NO_READER);
    stream_release(writer);
    CHECK(memory_count_now == 0);

    for (memory_left = 0; memory_left < 3; memory_left++) {
        int left = memory_left;
        CHECK(!stream_make_pipe(&reader, &writer) && memory_count_now == 0);
        memory_left = left;
    }
    memory_left = -1;
    stream_release(NULL);
    CHECK(stream_keep(NULL) == NULL);
}

// ---- Files ----

static struct Stream* open_it(const char* path, enum StreamUse use, const char* wanted) {
    struct Location location = { .drive = &drive };
    struct Stream* stream = NULL;
    memcpy(location.path, path, strlen(path) + 1);
    const char* problem = stream_open(&location, use, &stream);
    CHECK(wanted == NULL ? problem == NULL && stream != NULL : problem != NULL && strcmp(problem, wanted) == 0);
    return stream;
}

static void check_file(const char* path, const char* wanted) {
    char data[200] = { 0 };
    struct Stream* stream = open_it(path, STREAM_READ, NULL);
    CHECK(stream_read(stream, (uint8_t*) data, sizeof(data) - 1, true) == (int64_t) strlen(wanted) && strcmp(data, wanted) == 0);
    CHECK(stream_read(stream, (uint8_t*) data, 1, true) == 0);
    stream_release(stream);
}

static void put(struct Stream* stream, const char* text) {
    CHECK(stream_write(stream, (const uint8_t*) text, strlen(text), true) == (int64_t) strlen(text));
}

static void test_files() {
    disk = calloc(NUM_SECTORS, SECTOR_SIZE);
    CHECK(fat_format(&device, 0, NUM_SECTORS) && fat_mount(&drive.volume, &device, 0, NUM_SECTORS));
    task.folder = (struct Location) { .drive = &drive, .path = "/" };

    struct Stream* first = open_it("/a list.txt", STREAM_REPLACE, NULL);
    put(first, "one\n");
    struct Stream* second = open_it("/a list.txt", STREAM_ADD, NULL);
    put(second, "two\n");
    put(first, "three\n"); // after what the other one wrote
    CHECK(stream_release(first) == FAT_OK && stream_release(second) == FAT_OK);
    check_file("/a list.txt", "one\ntwo\nthree\n");
    first = open_it("/a list.txt", STREAM_ADD, NULL);
    put(first, "four\n");
    stream_release(first);
    check_file("/a list.txt", "one\ntwo\nthree\nfour\n");
    stream_release(open_it("/a list.txt", STREAM_REPLACE, NULL));
    check_file("/a list.txt", "");

    CHECK(fat_make_folder(&drive.volume, "/folder") == FAT_OK);
    open_it("/folder", STREAM_REPLACE, fat_error(FAT_IS_A_FOLDER));
    open_it("/folder", STREAM_READ, fat_error(FAT_IS_A_FOLDER));
    open_it("/none", STREAM_READ, fat_error(FAT_NOT_FOUND));
    open_it("/none/x", STREAM_REPLACE, fat_error(FAT_NOT_FOUND));
    is_allowed = false;
    open_it("/new", STREAM_REPLACE, fat_error(FAT_NOT_ALLOWED));
    is_allowed = true;
    is_read = true;
    open_it("/a list.txt", STREAM_ADD, "in use");
    is_read = false;

    // a full disk is remembered until the end
    static uint8_t data[1000000];
    int64_t result;
    first = open_it("/big", STREAM_REPLACE, NULL);
    while ((result = stream_write(first, data, sizeof(data), true)) == (int64_t) sizeof(data)) { }
    CHECK(result < (int64_t) sizeof(data) && first->problem == FAT_FULL);
    CHECK(stream_write(first, data, 100000, true) == -(int64_t) FAT_FULL);
    stream_release(first);

    struct Stream* nothing = stream_make_nothing();
    CHECK(stream_read(nothing, data, 10, true) == 0 && stream_write(nothing, data, 10, true) == 10);
    stream_release(nothing);
    CHECK(memory_count_now == 0);
}

// ---- Typed lines ----

// wanted is like "part|part<input>output&", or what is wrong
static void split(const char* typed, const char* wanted) {
    char line[256], text[600] = "";
    struct CommandLine result;
    snprintf(line, sizeof(line), "%s", typed);
    const char* problem = command_line_split(line, &result);

    if (problem != NULL) {
        snprintf(text, sizeof(text), "%s", problem);
    } else {
        int length = 0;
        for (int i = 0; i < result.count; i++) {
            char* rest = result.parts[i];
            char* word;
            length += snprintf(text + length, sizeof(text) - length, i > 0 ? "|" : "");
            while (command_line_next_word(&rest, &word)) length += snprintf(text + length, sizeof(text) - length, "[%s]", word);
        }
        if (result.input != NULL) length += snprintf(text + length, sizeof(text) - length, "<%s", result.input);
        if (result.output != NULL) length += snprintf(text + length, sizeof(text) - length, "%s%s", result.is_adding ? ">>" : ">", result.output);
        if (result.is_background) snprintf(text + length, sizeof(text) - length, "&");
    }
    if (strcmp(text, wanted) != 0) {
        printf("FAILED \"%s\": got \"%s\", not \"%s\"\n", typed, text, wanted);
        exit(1);
    }
}

static void test_lines() {
    static const char* const late = "a file name after < or > must come last";
    static const char* const empty = "there must be a program on both sides of |";
    static const char* const no_name = "there is no file name after < or >";

    split("", "");
    split("   ", "");
    split("ls", "[ls]");
    split(" cat  \"my notes.txt\" ", "[cat][my notes.txt]");
    split("ls | sort|find x", "[ls]|[sort]|[find][x]");
    split("ls>a", "[ls]>a");
    split("ls>>a", "[ls]>>a");
    split("ls >> \"a b\" ", "[ls]>>a b");
    split("sort < in > out", "[sort]<in>out");
    split("sort>out<in", "[sort]<in>out");
    split("sort <in | count >out &", "[sort]|[count]<in>out&");
    split("sort<in|count", "[sort]|[count]<in");
    split("sort<\"in\"|count", "[sort]|[count]<in");
    split("say \"a | b > c\"", "[say][a | b > c]");
    split("primes &", "[primes]&");
    split("primes&", "[primes&]");
    split("&", "[&]");
    split("a | | b", empty);
    split("| b", empty);
    split("a |", empty);
    split("> x", empty);
    split("a >", no_name);
    split("a > | b", no_name);
    split("a > \"\"", no_name);
    split("a >>> b", no_name);
    split("a > b c", late);
    split("a > b > c", "only one file can be read, and one written");
    split("a > b | c", "> can only be after the last program");
    split("a | b < c", "< can only be after the first program");
    split("1|2|3|4|5|6|7|8", "[1]|[2]|[3]|[4]|[5]|[6]|[7]|[8]");
    split("1|2|3|4|5|6|7|8|9", "too many programs in one line");

    // nothing may be read or written outside the line
    for (int i = 0; i < 300000; i++) {
        size_t length = rand() % 20;
        char* line = malloc(length + 1);
        struct CommandLine result;
        for (size_t j = 0; j < length; j++) line[j] = "ab |<>\"& "[rand() % 9];
        line[length] = '\0';
        if (command_line_split(line, &result) == NULL) {
            CHECK(result.count <= MAX_PROGRAMS_IN_LINE);
            for (int j = 0; j < result.count; j++) {
                char* rest = result.parts[j];
                char* word;
                while (command_line_next_word(&rest, &word)) CHECK(word >= line && word + strlen(word) <= line + length);
            }
        }
        free(line);
    }
}

int main() {
    srand(1);
    test_pipes();
    test_files();
    test_lines();
    printf("All pipe tests passed\n");
    return 0;
}
