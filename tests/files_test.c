// Tests for the file explorer, with the real code of the kernel for files and folders and
// pretend disks. Runs on the build machine: make test
// With the name of a folder, it also saves pictures of the window there.
#define main explorer_main
#include "../programs/built_in/files.c"
#undef main
#include "../src/intf/block.h"

#include <pthread.h>
#include <semaphore.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s (in %s, message: %s)\n", __FILE__, __LINE__, #condition, folder, message); \
        fflush(stdout); \
        _Exit(1); \
    } \
} while (0)

char* strcpy(char* to, const char* from);
char* strstr(const char* text, const char* find);

// From the kernel. Its headers use the same names as those of programs.
extern bool fat_format(struct BlockDevice* device, uint64_t start, uint32_t num_sectors);
extern void test_start_drives(struct BlockDevice* first, struct BlockDevice* second);
extern void test_plug_in_linux(const char* path);
extern void test_pull_out_linux(struct BlockDevice* before);
extern void test_log_in(const char* name, bool is_admin);
extern int64_t labels_call_details(uint64_t path, uint64_t details);
extern int64_t labels_call_link(uint64_t target, uint64_t path, uint64_t is_name);
extern int64_t labels_call_change(uint64_t path, uint64_t what, uint64_t value);
extern int64_t folder_call_next(uint64_t path, uint64_t item);
extern int64_t folder_call_full_path(uint64_t path, uint64_t address, uint64_t size);
extern int64_t folder_call_read(uint64_t path, uint64_t next, uint64_t items);
extern int64_t folder_call_drive(uint64_t number, uint64_t address);
extern int64_t folder_call_free(uint64_t number);
extern int64_t folder_call_make(uint64_t path);
extern int64_t folder_call_remove(uint64_t path);
extern int64_t folder_call_size(uint64_t path);
extern int64_t folder_call_rename(uint64_t from, uint64_t to);
extern int64_t clipboard_call_put(uint64_t kind, uint64_t address, uint64_t size);
extern int64_t clipboard_call_get(uint64_t kind, uint64_t address, uint64_t room);
extern int64_t open_files_open(const char* path);
extern int64_t open_files_create(const char* path);
extern int64_t open_files_read(uint64_t number, uint8_t* data, uint64_t size);
extern int64_t open_files_write(uint64_t number, const uint8_t* data, uint64_t size);
extern int64_t open_files_close(uint64_t number);
extern int64_t open_files_remove(const char* path);

// ---- Pretend disks ----

#define NUM_SECTORS 40960 // 20 MB
static uint8_t disks[2][NUM_SECTORS][SECTOR_SIZE];
static struct BlockDevice devices[2];

static bool disk_read(struct BlockDevice* device, uint64_t sector, void* data) {
    CHECK(sector < NUM_SECTORS);
    memcpy(data, disks[device->id][sector], SECTOR_SIZE);
    return true;
}

static bool disk_write(struct BlockDevice* device, uint64_t sector, const void* data) {
    CHECK(sector < NUM_SECTORS);
    memcpy(disks[device->id][sector], data, SECTOR_SIZE);
    return true;
}

static bool disk_flush(struct BlockDevice* device) {
    (void) device;
    return true;
}

// ---- Pretend to be the kernel ----

static const char* picture_folder; // where to save pictures, or NULL
static int columns_now = 80, rows_now = 25;
static uint32_t* shown;
static int shown_width, shown_height;

static int keys[200], num_keys, next_key;
static uint64_t clicks[200], click;
static bool is_shift_down, is_control_down, is_escape_down;
static char opened_program[PATH_SIZE], opened_file[PATH_SIZE];
static bool has_window_room = true;
static uint64_t now;
static sem_t go, idle;

static int get_key() {
    if (next_key == num_keys) {
        num_keys = next_key = 0;
        sem_post(&idle);
        sem_wait(&go);
    }
    click = clicks[next_key];
    return keys[next_key++];
}

static int64_t show_pixels(const uint32_t* pixels, int place, int size) {
    if (size == 0) return 0;
    CHECK(place == 0 && (size & 0xFFFF) == columns_now && size >> 16 == rows_now);
    shown_width = columns_now * CELL_WIDTH;
    shown_height = rows_now * CELL_HEIGHT;
    free(shown);
    shown = malloc(shown_width * shown_height * 4);
    memcpy(shown, pixels, shown_width * shown_height * 4);
    return 0;
}

extern int num_test_drives;
static bool is_idle = false;

int64_t system_call(uint64_t number, uint64_t a, uint64_t b, uint64_t c) {
    switch (number) {
        case 18: return a == KEY_SHIFT ? is_shift_down : a == KEY_CTRL ? is_control_down : a == KEY_ESCAPE ? is_escape_down : 0;
        case 20: return columns_now | rows_now << 16;
        case 21: return columns_now | rows_now << 16;
        case 22: return get_key();
        case 58: CHECK(a >= 100); return (is_idle = !is_idle) ? 0 : get_key(); // nothing happens now and then
        case 24: return show_pixels((const uint32_t*) a, b, c);
        case 25: return click;
        case 26: return 1024 | 768 << 16;
        case 28: return folder_call_next(a, b);
        case 29: return folder_call_full_path(a, b, c);
        case 48: return folder_call_read(a, b, c);
        case 49: return folder_call_make(a);
        case 50: return folder_call_remove(a);
        case 51: return folder_call_rename(a, b);
        case 52: return folder_call_drive(a, b);
        case 53:
            if (!has_window_room) return -58;
            strcpy(opened_program, (const char*) a);
            strcpy(opened_file, (const char*) b);
            return 0;
        case 54: CHECK(a == 31); return 0;
        case 64: return clipboard_call_put(a, b, c);
        case 65: return clipboard_call_get(a, b, c);
        case 59: return folder_call_free(a);
        case 62: return folder_call_size(a);
        case 75: return labels_call_details(a, b);
        case 76: return labels_call_link(a, b, c);
        case 77: return labels_call_change(a, b, c);
    }
    CHECK(!"a system call");
    return 0;
}

int file_open(const char* path) { return open_files_open(path); }
int file_create(const char* path) { return open_files_create(path); }
int64_t file_read(int file, void* data, size_t size) { return open_files_read(file, data, size); }
int64_t file_write(int file, const void* data, size_t size) { return open_files_write(file, data, size); }
int file_close(int file) { return open_files_close(file); }
int file_remove(const char* path) { return open_files_remove(path); }
uint64_t time_ms() { return now += 7; }
void print(const char* text) { printf("%s", text); }

static uint8_t memory[64 << 20];
static size_t memory_used;
void* memory_grow(size_t size) {
    size = (size + 4095) / 4096 * 4096;
    if (size > sizeof(memory) - memory_used) return NULL;
    memory_used += size;
    return memory + memory_used - size;
}

// ---- Using the explorer ----

static char* start_path; // or NULL
static pthread_t thread;

static void* run_explorer(void* unused) {
    char* words[] = { "files", start_path };
    (void) unused;
    sem_wait(&go);
    explorer_main(start_path != NULL ? 2 : 1, words);
    return NULL;
}

static void add_key(int key) { clicks[num_keys] = click; keys[num_keys++] = key; }
static void run() { sem_post(&go); sem_wait(&idle); }
static void press(int key) { add_key(key); run(); }
static void type(const char* text) { while (*text) add_key((uint8_t) *text++); run(); }
static void erase(int count) { while (count--) press('\b'); }

static void click_at(int column, int row, uint64_t kind) {
    clicks[num_keys] = column | row << 16 | kind;
    keys[num_keys++] = KEY_CLICK;
    run();
}
#define RIGHT (1ull << 32)
#define DOUBLE (1ull << 33)

// Click on something by its name.
static void click_thing(const char* name, uint64_t kind) {
    int number = things_find(name);
    CHECK(number >= 0);
    int row = number / across() - top;
    CHECK(row >= 0 && row < rows_shown());
    click_at(first_column() + number % across() * ICON_COLUMNS + 5, first_row() + row * rows_of_one() + rows_of_one() / 2, kind);
}

static void click_button(int key) {
    for (int column = 0; column < columns_now; column++) {
        static const int order_of_keys[] = { KEY_BACK, KEY_GO_UP, KEY_NEW, KEY_CUT, KEY_COPY, KEY_PASTE, KEY_RENAME, KEY_REMOVE, KEY_VIEW };
        static const char* const texts[] = { "Back", "Up", "New folder", "Cut", "Copy", "Paste", "Rename", "Delete", "List" };
        for (int i = 0; i < 9; i++) {
            if (order_of_keys[i] == key) { click_at(column + 1, 1, 0); return; }
            column += strlen(texts[i]) + 2;
        }
    }
}

static uint32_t crc(const uint8_t* data, size_t size, uint32_t value) {
    value = ~value;
    for (size_t i = 0; i < size; i++) {
        value ^= data[i];
        for (int bit = 0; bit < 8; bit++) value = value >> 1 ^ (value & 1 ? 0xEDB88320 : 0);
    }
    return ~value;
}

static void put32(uint8_t* to, uint32_t value) { for (int i = 0; i < 4; i++) to[i] = value >> (24 - 8 * i); }

static void write_chunk(FILE* file, const char* name, const uint8_t* data, size_t size) {
    uint8_t* chunk = malloc(size + 12);
    put32(chunk, size); memcpy(chunk + 4, name, 4); memcpy(chunk + 8, data, size);
    put32(chunk + 8 + size, crc(chunk + 4, size + 4, 0));
    fwrite(chunk, 1, size + 12, file); free(chunk);
}

// A PNG file without compression
static void save(const char* name) {
    char path[500];
    if (picture_folder == NULL) return;
    snprintf(path, sizeof(path), "%s/%s.png", picture_folder, name);
    FILE* file = fopen(path, "wb");
    int row = 1 + shown_width * 3;
    uint8_t header[13] = { 0 }, *data = malloc((size_t) (row + 5) * shown_height + 6);
    size_t used = 2;
    uint32_t a = 1, b = 0;
    put32(header, shown_width); put32(header + 4, shown_height); header[8] = 8; header[9] = 2;
    data[0] = 0x78; data[1] = 1;
    for (int y = 0; y < shown_height; y++) {
        data[used++] = y == shown_height - 1;
        data[used++] = row; data[used++] = row >> 8; data[used++] = ~row; data[used++] = ~row >> 8;
        for (int i = 0; i < row; i++) {
            uint8_t value = i == 0 ? 0 : shown[y * shown_width + (i - 1) / 3] >> (16 - (i - 1) % 3 * 8);
            data[used++] = value; a = (a + value) % 65521; b = (b + a) % 65521;
        }
    }
    put32(data + used, b << 16 | a);
    fwrite("\x89PNG\r\n\x1A\n", 1, 8, file);
    write_chunk(file, "IHDR", header, 13); write_chunk(file, "IDAT", data, used + 4); write_chunk(file, "IEND", data, 0);
    fclose(file); free(data);
}

// ---- Files to work with ----

static uint8_t big[3000000];

static void make_file(const char* path, const void* data, size_t size) {
    int64_t file = open_files_create(path);
    CHECK(file >= 0);
    CHECK(open_files_write(file, data, size) == (int64_t) size && open_files_close(file) == 0);
}

static bool has_file(const char* path, const void* data, size_t size) {
    static uint8_t found[sizeof(big) + 1];
    int64_t file = open_files_open(path);
    if (file < 0) return false;
    int64_t length = open_files_read(file, found, sizeof(found));
    open_files_close(file);
    return length == (int64_t) size && memcmp(found, data, size) == 0;
}

static bool exists(const char* path) {
    struct FolderItem item = { .next = 0 };
    return folder_call_next((uint64_t) path, (uint64_t) &item) != -1; // other problems mean that it is there
}

static void make(const char* path) { CHECK(folder_call_make((uint64_t) path) == 0); }

static void make_things() {
    for (size_t i = 0; i < sizeof(big); i++) big[i] = i * 7 + (i >> 9);
    make("hd0:/home"); make("hd0:/home/kety"); make("hd0:/home/other"); make("hd0:/boot"); make("hd0:/programs");
    make_file("hd0:/programs/dice", "\x7F" "ELF....", 8);
    make_file("hd0:/home/kety/notes.txt", "Hello\n\tthere\nA long line that goes on and on, much further than the window is wide, so that it has to continue in the next row.\n", 126);
    make_file("hd0:/home/kety/cat.png", "\x89PNG", 4);
    make_file("hd0:/home/kety/big file with a long name.bin", big, sizeof(big));
    make_file("hd0:/home/kety/Empty", "", 0);
    make("hd0:/home/kety/Pictures"); make("hd0:/home/kety/Pictures/Holiday"); make("hd0:/home/kety/Pictures/None");
    make_file("hd0:/home/kety/Pictures/Holiday/sea.jpg", big, 70000);
    make_file("hd0:/home/kety/Pictures/dog.bmp", big, 1000);
}

// ---- Tests of the calls ----

static int64_t rename_to(const char* from, const char* to) { return folder_call_rename((uint64_t) from, (uint64_t) to); }
static int64_t remove_path(const char* path) { return folder_call_remove((uint64_t) path); }

static void test_calls() {
    struct DriveDetails drive;
    struct FolderDetails items[FOLDER_AT_ONCE];
    char date[DATE_TEXT_SIZE];
    uint32_t next = 0;

    CHECK(drive_details(0, &drive) && strcmp(drive.name, "hd0") == 0 && drive.megabytes == 19 && drive.is_yours && strcmp(drive.device, "Disk 0") == 0);
    CHECK(drive_details(1, &drive) && strcmp(drive.name, "hd1") == 0 && !drive.is_yours && !drive_details(2, &drive));
    CHECK(folder_details("hd0:/home/kety", &next, items) == 5 && folder_details("hd0:/home/kety", &next, items) == 0);
    next = 0;
    CHECK(folder_details("hd0:/home/kety/notes.txt", &next, items) == -3 && folder_details("hd0:/nothing", &next, items) == -1);
    CHECK(folder_details("hd0:/home/other", &next, items) == -11 && folder_details("hd9:/", &next, items) == -54);

    // names that change, and files that move
    CHECK(rename_to("hd0:/home/kety/Empty", "hd0:/home/kety/EMPTY") == 0 && rename_to("hd0:/home/kety/EMPTY", "hd0:/home/kety/Empty") == 0);
    CHECK(rename_to("hd0:/home/kety/Empty", "hd0:/home/kety/notes.txt") == PROBLEM_EXISTS);
    CHECK(rename_to("hd0:/home/kety/Empty", "hd0:/home/kety/Pictures/Empty") == 0 && !exists("hd0:/home/kety/Empty"));
    CHECK(rename_to("hd0:/home/kety/Pictures/Empty", "hd0:/home/kety/Empty") == 0);
    CHECK(rename_to("hd0:/home/kety/Empty", "hd1:/Empty") == PROBLEM_OTHER_PLACE);
    CHECK(rename_to("hd0:/home/kety/Pictures/None", "hd0:/home/kety/None") == PROBLEM_OTHER_PLACE);
    CHECK(rename_to("hd0:/home/kety/Pictures/None", "hd0:/home/kety/Pictures/Nothing") == 0);
    CHECK(rename_to("hd0:/home/kety/Pictures/Nothing", "hd0:/home/kety/Pictures/None") == 0);
    CHECK(rename_to("hd0:/home/kety/Pictures", "hd0:/home/kety/Pictures/None/Pictures") == PROBLEM_OTHER_PLACE);
    CHECK(rename_to("hd0:/home/kety/gone", "hd0:/home/kety/here") == -1 && rename_to("hd0:/home/kety/Empty", "hd0:/home/kety/gone/x") == -1);
    CHECK(rename_to("hd0:/home/kety/Empty", "hd0:/home/kety/a?b") == -7);
    CHECK(rename_to("hd1:/", "hd1:/a") == -54);

    // only in your own folder
    CHECK(rename_to("hd0:/home/kety", "hd0:/home/me") == -11 && rename_to("hd0:/programs/dice", "hd0:/home/kety/dice") == -11);
    CHECK(rename_to("hd0:/home/kety/Empty", "hd0:/programs/Empty") == -11);
    CHECK(remove_path("hd0:/programs/dice") == -11 && remove_path("hd0:/home/kety") == -11);
    CHECK(folder_call_make((uint64_t) "hd0:/new") == -11 && folder_call_make((uint64_t) "hd0:/home/kety/Pictures") == -2);
    CHECK(remove_path("hd0:/home/kety/Pictures") == -5 && remove_path("hd0:/home/kety/gone") == -1 && remove_path("hd1:/") == -5);

    // a file that is in use stays
    int64_t file = open_files_open("hd0:/home/kety/Empty");
    CHECK(remove_path("hd0:/home/kety/Empty") == -55 && rename_to("hd0:/home/kety/Empty", "hd0:/home/kety/x") == -55);
    open_files_close(file);

    file_date_text((2027 - 1980) << 25 | 1 << 21 | 2 << 16 | 3 << 11 | 14 << 5 | 29, date);
    CHECK(strcmp(date, " 2 Jan 2027  03:14") == 0);
    file_date_text(127u << 25 | 12 << 21 | 31 << 16 | 23 << 11 | 59 << 5, date);
    CHECK(strcmp(date, "31 Dec 2107  23:59") == 0);
    file_date_text(0, date);
    CHECK(date[0] == '\0');
}

// ---- Tests of the explorer ----

static void test_looking() {
    CHECK(strcmp(folder, "hd0:/home/kety") == 0 && num_things == 5 && strcmp(things[0].name, "Pictures") == 0);
    CHECK(strcmp(things[1].name, "big file with a long name.bin") == 0 && strcmp(things[4].name, "notes.txt") == 0);
    click_thing("cat.png", 0);
    save("1-icons");
    CHECK(count_marked() == 1 && things[things_find("cat.png")].is_marked);

    // a double click opens
    click_thing("cat.png", DOUBLE);
    CHECK(strcmp(opened_program, "pictures") == 0 && strcmp(opened_file, "hd0:/home/kety/cat.png") == 0);
    click_thing("Pictures", 0); click_thing("Pictures", DOUBLE);
    CHECK(strcmp(folder, "hd0:/home/kety/Pictures") == 0 && num_things == 3);
    press('\b');
    CHECK(strcmp(folder, "hd0:/home/kety") == 0 && things[things_find("pictures")].is_marked);
    click_button(KEY_BACK);
    CHECK(strcmp(folder, "hd0:/home/kety/Pictures") == 0);
    click_button(KEY_BACK);
    CHECK(strcmp(folder, "hd0:/home/kety") == 0);

    // text goes to the editor
    click_thing("notes.txt", 0); press('\n');
    CHECK(strcmp(opened_program, "edit") == 0 && strcmp(opened_file, "hd0:/home/kety/notes.txt") == 0);
    click_thing("Empty", 0); press('\n');
    CHECK(strcmp(opened_file, "hd0:/home/kety/Empty") == 0);
    click_thing("big file with a long name.bin", 0); press('\n');
    save("3-unknown");
    press('\n');

    // the list
    press('\t');
    CHECK(is_list);
    press('n');
    CHECK(things[4].is_marked && count_marked() == 1);
    save("4-list");
    click_at(first_column() + 50, TOP_ROWS, 0); // not the name: it is the date or size
    CHECK(order != ORDER_NAME);
    click_at(first_column() + 2, TOP_ROWS, 0);
    CHECK(order == ORDER_NAME && !is_reversed);
    click_at(first_column() + 2, TOP_ROWS, 0);
    CHECK(is_reversed && strcmp(things[0].name, "Pictures") == 0 && strcmp(things[1].name, "notes.txt") == 0);
    click_at(first_column() + 2, TOP_ROWS, 0);

    // marking several
    press(KEY_HOME); is_shift_down = true; press(KEY_DOWN); press(KEY_DOWN); is_shift_down = false;
    CHECK(count_marked() == 3);
    is_control_down = true; click_thing("Empty", 0); click_thing("Pictures", 0); is_control_down = false;
    CHECK(count_marked() == 3 && !things[0].is_marked);
    press(CONTROL('a')); CHECK(count_marked() == 5);
    press(KEY_ESCAPE); CHECK(count_marked() == 0);
    press('\t');

    // drives, and places that someone may not see
    click_at(5, TOP_ROWS + 5, 0);
    CHECK(folder[0] == '\0' && num_things == 2);
    click_thing("hd1", 0);
    save("5-drives");
    press(KEY_REMOVE); press(CONTROL('c')); press(CONTROL('v')); press(CONTROL('n')); press(CONTROL('r')); press('\b');
    CHECK(folder[0] == '\0' && clipboard_get(CLIPBOARD_FILES, NULL, 0) == 0);
    click_thing("hd1", 0); click_thing("hd1", DOUBLE);
    CHECK(strcmp(folder, "hd1:/") == 0 && num_things == 0);
    press('\n'); press(KEY_DOWN); press(KEY_END); press('x');
    press('\b');
    CHECK(folder[0] == '\0' && things[1].is_marked);
    click_at(5, TOP_ROWS + 7, 0);
    CHECK(strcmp(folder, "hd0:/") == 0);
    press('h'); press('\n'); press('o'); press('\n');
    CHECK(strcmp(folder, "hd0:/home/other") == 0 && folder_problem != NULL && num_things == 0);
    save("6-not-allowed");
    press(CONTROL('n')); press('\b'); press('\b');
    press('p'); press('\n'); press('d');
    CHECK(things[0].kind == KIND_PROGRAM);
    press('\n');
    CHECK(strcmp(opened_program, "hd0:/programs/dice") == 0 && opened_file[0] == '\0');
    has_window_room = false; press('\n'); CHECK(strstr(message, "Couldn't") != NULL); has_window_room = true;
    press('d'); press(KEY_REMOVE); press('\n'); // not allowed
    CHECK(exists("hd0:/programs/dice"));
    save("7-problem");
    press('\n');

    // typing where to go, in any letters
    press(CONTROL('l')); erase(20); type("HD0:/HOME/kety/pictures\n");
    CHECK(strcmp(folder, "hd0:/home/kety/Pictures") == 0);
    press(CONTROL('l')); type("/no such\n"); press('\n');
    CHECK(strcmp(folder, "hd0:/home/kety/Pictures") == 0);
    click_at(20, 2, 0); erase(100); type("hd0:/home/KETY/cat.png\n");
    CHECK(strcmp(opened_file, "hd0:/home/kety/cat.png") == 0);
    click_at(5, TOP_ROWS + 1, 0);
    CHECK(strcmp(folder, "hd0:/home/kety") == 0);
}

static bool is_taken(bool is_moved, const char* from, const char* name) {
    struct Files found;
    return get_files(CLIPBOARD_FILES, &found) && found.is_moved == is_moved && strcmp(found.folder, from) == 0 && strcmp(found.names, name) == 0;
}

static void test_changing() {
    // a new folder, and other names
    press(CONTROL('n'));
    save("8-new-folder");
    erase(20); type("Work\n");
    CHECK(exists("hd0:/home/kety/Work") && things[things_find("Work")].is_marked);
    press(CONTROL('n')); erase(20); type("work\n"); press('\n'); // it is there already
    press(CONTROL('n')); erase(20); type("a/b\n"); press('\n');
    press(CONTROL('n')); erase(20); type("..\n"); press('\n');
    press(CONTROL('n')); erase(20); type("a*\n"); press('\n');
    press(CONTROL('n')); press(KEY_ESCAPE);
    CHECK(num_things == 6);
    click_thing("Empty", 0); press(CONTROL('r')); press(KEY_HOME); press(KEY_DELETE); type("e"); press(KEY_RIGHT); press(KEY_END); type(" one\n");
    CHECK(strcmp(things[current].name, "empty one") == 0 && exists("hd0:/home/kety/empty one"));
    press(CONTROL('r')); erase(20); type("cat.png\n"); press('\n');
    CHECK(exists("hd0:/home/kety/empty one") && has_file("hd0:/home/kety/cat.png", "\x89PNG", 4));

    // copies in the same folder get a number
    press(KEY_ESCAPE); is_control_down = true; click_thing("cat.png", 0); click_thing("Pictures", 0); is_control_down = false;
    press(CONTROL('c')); press(CONTROL('v')); press(CONTROL('v'));
    CHECK(has_file("hd0:/home/kety/cat (2).png", "\x89PNG", 4) && has_file("hd0:/home/kety/cat (3).png", "\x89PNG", 4));
    CHECK(has_file("hd0:/home/kety/Pictures (3)/Holiday/sea.jpg", big, 70000) && exists("hd0:/home/kety/Pictures (2)/None"));
    CHECK(strcmp(message, "2 things copied here.") == 0);
    save("9-copied");

    // a folder can't go into itself
    click_thing("Pictures", 0); press(CONTROL('c')); press('\n'); press('H'); press('\n'); press(CONTROL('v'));
    save("10-itself");
    press('\n');
    CHECK(num_things == 1);
    press('\b'); press('\b'); press(CONTROL('x')); press('\n'); press(CONTROL('v')); press('\n'); press('\b');
    CHECK(exists("hd0:/home/kety/Pictures/Holiday/sea.jpg"));
    click_thing("Pictures", 0); press(CONTROL('x')); press(CONTROL('v')); // it stays where it is
    CHECK(exists("hd0:/home/kety/Pictures/Holiday/sea.jpg") && !exists("hd0:/home/kety/Pictures (4)"));

    // to another drive, and back with the menu
    press(CONTROL('a')); press(CONTROL('c')); click_at(5, TOP_ROWS + 10, 0);
    CHECK(strcmp(folder, "hd1:/") == 0);
    press(CONTROL('v'));
    CHECK(num_things == 10 && has_file("hd1:/big file with a long name.bin", big, sizeof(big)) && has_file("hd1:/Pictures/dog.bmp", big, 1000));
    CHECK(has_file("hd0:/home/kety/big file with a long name.bin", big, sizeof(big)));
    click_thing("Work", RIGHT);
    save("11-menu");
    CHECK(count_marked() == 1);
    press(KEY_DOWN); press(KEY_DOWN); press('\n'); // Cut
    CHECK(is_taken(true, "hd1:/", "Work/"));
    press(KEY_ESCAPE); click_thing("Pictures", 0); press('\n');
    click_at(70, 20, RIGHT); click_at(1, 1, 0); // away from the menu: closes it
    int count = num_things;
    click_at(40, 12, RIGHT); click_at(42, 12 + 3, 0); // Paste
    CHECK(num_things == count + 1 && exists("hd1:/Pictures/Work") && !exists("hd1:/Work") && clipboard_get(CLIPBOARD_FILES, NULL, 0) == 0);

    // a file moves on its own drive at once, and is copied to another
    press('\b'); click_thing("big file with a long name.bin", 0); press(CONTROL('x')); click_at(5, TOP_ROWS + 1, 0); press(CONTROL('v'));
    CHECK(has_file("hd0:/home/kety/big file with a long name (2).bin", big, sizeof(big)) && !exists("hd1:/big file with a long name.bin"));
    press(CONTROL('x')); // nothing is marked
    click_thing("cat (3).png", 0); press(CONTROL('x')); click_thing("Work", 0); press('\n'); press(CONTROL('v'));
    CHECK(has_file("hd0:/home/kety/Work/cat (3).png", "\x89PNG", 4) && !exists("hd0:/home/kety/cat (3).png"));
    press('\b');

    // Esc stops, and half a file doesn't stay
    press(KEY_ESCAPE); click_thing("big file with a long name.bin", 0); press(CONTROL('c')); click_thing("Work", 0); press('\n');
    is_escape_down = true; press(CONTROL('v')); is_escape_down = false;
    save("12-stopped");
    press('\n');
    CHECK(num_things == 1);
    press('\b');

    // deleting asks first
    press(KEY_ESCAPE); is_control_down = true; click_thing("Pictures (2)", 0); click_thing("cat (2).png", 0); is_control_down = false;
    press(KEY_DELETE);
    save("13-delete");
    press(KEY_ESCAPE);
    CHECK(exists("hd0:/home/kety/Pictures (2)") && count_marked() == 2);
    click_button(KEY_REMOVE); press('\n');
    CHECK(!exists("hd0:/home/kety/Pictures (2)") && !exists("hd0:/home/kety/cat (2).png") && exists("hd0:/home/kety/Pictures"));
    CHECK(strcmp(message, "2 things deleted.") == 0);

    // a file that is gone meanwhile, and a full disk
    click_thing("cat.png", 0);
    CHECK(remove_path("hd0:/home/kety/cat.png") == 0);
    press('\n'); press('\n'); press(KEY_DELETE); press('\n'); press('\n');
    CHECK(things_find("cat.png") < 0);
    click_thing("big file with a long name.bin", 0); press(CONTROL('c')); click_at(5, TOP_ROWS + 10, 0);
    for (int i = 0; i < 20 && strstr(message, "copied here"); i++) press(CONTROL('v'));
    press(CONTROL('v'));
    for (int i = 0; i < 8; i++) press(CONTROL('v'));
    save("14-full");
    press('\n');
    for (int i = 0; i < num_things; i++) {
        CHECK(strstr(things[i].name, ".bin") == NULL || things[i].size == sizeof(big));
    }
}

// Where something is in the window now
static int column_of(const char* name) { return first_column() + things_find(name) % across() * ICON_COLUMNS + 5; }
static int row_of(const char* name) { return first_row() + (things_find(name) / across() - top) * rows_of_one() + rows_of_one() / 2; }
#define DROP (1ull << 35)
#define ON_DESKTOP (1ull << 36)
static void drop_at(int column, int row, uint64_t kind) { clicks[num_keys] = column | row << 16 | kind | DROP; keys[num_keys++] = KEY_DROP; run(); }

static void test_dragging() {
    make("hd0:/home/kety/drag"); make("hd0:/home/kety/drag/in"); make("hd0:/home/kety/drag/in/deep");
    for (int i = 0; i < 4; i++) { char path[60]; snprintf(path, sizeof(path), "hd0:/home/kety/drag/%d.txt", i); make_file(path, "abcd", i + 1); }
    go_to("hd0:/home/kety/drag", ""); press(KEY_REFRESH);
    CHECK(num_things == 5);

    // one file on a folder
    click_thing("0.txt", 0); drop_at(column_of("in"), row_of("in"), 0);
    CHECK(!exists("hd0:/home/kety/drag/0.txt") && has_file("hd0:/home/kety/drag/in/0.txt", "a", 1) && strcmp(message, "1 thing moved to in.") == 0 && num_things == 4);
    // where it is already, or nowhere
    click_thing("1.txt", 0); drop_at(70, 20, 0); CHECK(num_things == 4 && exists("hd0:/home/kety/drag/1.txt"));
    click_thing("in", 0); drop_at(column_of("in") + 1, row_of("in"), 0); CHECK(num_things == 4 && exists("hd0:/home/kety/drag/in"));
    drop_at(0, 20, 0); drop_at(3, TOP_ROWS + 6, 0); CHECK(num_things == 4);

    // several: a click on one of them only chooses it when nothing was dragged
    is_control_down = true; click_thing("1.txt", 0); click_thing("2.txt", 0); click_thing("in", 0); is_control_down = false;
    CHECK(count_marked() == 2);
    click_thing("2.txt", 0); CHECK(count_marked() == 2); press(KEY_LET_GO); CHECK(count_marked() == 1 && things[things_find("2.txt")].is_marked);
    is_control_down = true; click_thing("1.txt", 0); is_control_down = false;
    click_thing("1.txt", 0);
    is_control_down = true; drop_at(column_of("in"), row_of("in"), 0); is_control_down = false; // a copy
    CHECK(has_file("hd0:/home/kety/drag/in/1.txt", "ab", 2) && has_file("hd0:/home/kety/drag/in/2.txt", "abc", 3) && num_things == 4 && strcmp(message, "2 things copied to in.") == 0);

    // another drive gets a copy, except with Shift
    click_thing("1.txt", 0); drop_at(3, TOP_ROWS + 10, 0);
    CHECK(has_file("hd1:/1.txt", "ab", 2) && exists("hd0:/home/kety/drag/1.txt"));
    click_thing("3.txt", 0); is_shift_down = true; drop_at(3, TOP_ROWS + 10, 0); is_shift_down = false;
    CHECK(has_file("hd1:/3.txt", "abcd", 4) && !exists("hd0:/home/kety/drag/3.txt"));
    CHECK(file_remove("hd1:/1.txt") == 0 && file_remove("hd1:/3.txt") == 0);
    // the home folder, and the desktop
    click_thing("1.txt", 0); drop_at(3, TOP_ROWS + 1, 0); CHECK(exists("hd0:/home/kety/1.txt"));
    click_thing("2.txt", 0); drop_at(0, 0, ON_DESKTOP); CHECK(exists("hd0:/home/kety/Desktop/2.txt") && strcmp(message, "1 thing moved to Desktop.") == 0);
    CHECK(num_things == 1);

    // from another window, and its folder changed meanwhile
    static const char other[] = "\0hd0:/home/kety\0" "1.txt";
    clipboard_put(CLIPBOARD_DRAGGED, other, sizeof(other));
    click_at(70, 20, 0); drop_at(70, 20, 0);
    CHECK(exists("hd0:/home/kety/drag/1.txt") && num_things == 2);
    click_thing("1.txt", 0);
    make_file("hd0:/home/kety/drag/0 new.txt", "x", 1);
    press(KEY_LET_GO); press(KEY_LET_GO);
    CHECK(num_things == 3 && count_marked() == 1 && things[things_find("1.txt")].is_marked && current == things_find("1.txt"));

    // a folder into what is inside it, and what other programs may put there
    click_thing("in", 0); press('\n');
    static const char itself[] = "\0hd0:/home/kety/drag\0" "in/";
    clipboard_put(CLIPBOARD_DRAGGED, itself, sizeof(itself));
    drop_at(column_of("deep"), row_of("deep"), 0); save("20-itself"); press('\n');
    CHECK(exists("hd0:/home/kety/drag/in/deep"));
    srand(7);
    for (int i = 0; i < 3000; i++) {
        static char data[700];
        size_t size = rand() % sizeof(data);
        for (size_t j = 0; j < size; j++) data[j] = rand() % 4 ? "/ab:\0."[rand() % 6] : rand();
        struct Files found;
        clipboard_put(CLIPBOARD_FILES, data, size);
        if (get_files(CLIPBOARD_FILES, &found)) CHECK(found.size > 0 && found.size < size);
    }
    clipboard_put(CLIPBOARD_FILES, NULL, 0);
    press(KEY_WHEEL_DOWN); press(KEY_WHEEL_UP); CHECK(top == 0);
    go_to("hd0:/home/kety", ""); mark_only(things_find("drag")); press(KEY_DELETE); press('\n');
    CHECK(!exists("hd0:/home/kety/drag") && file_remove("hd0:/home/kety/Desktop/2.txt") == 0 && remove_path("hd0:/home/kety/Desktop") == 0);
    press(KEY_REFRESH);
    press(KEY_ESCAPE);
}

extern void test_desktop();
extern void test_desktop_expect(int number, const char* name_program, const char* file);
extern int test_desktop_count();

// ---- Properties ----

static void count_all(const char* path, uint64_t* files, uint64_t* folders) {
    struct FolderItem item = { .next = 0 };
    (*folders)++;
    while (folder_next(path, &item) == 1) {
        char inside[PATH_SIZE];
        snprintf(inside, sizeof(inside), "%s/%.200s", path, item.name);
        if (item.is_folder) count_all(inside, files, folders); else (*files)++;
    }
}

static struct Details found;

static const char* detail(const char* name) {
    for (int i = 0; i < found.count; i++) {
        if (strcmp(found.rows[i].name, name) == 0) return found.rows[i].text;
    }
    return "(nothing)";
}

static void look_into(const void* data, size_t size) {
    make_file("hd0:/home/kety/inspected", data, size);
    found.count = 0;
    CHECK(inspect("hd0:/home/kety/inspected", size, &found) == 0 && found.count >= 1 && found.count <= MOST_DETAILS);
    CHECK(file_remove("hd0:/home/kety/inspected") == 0);
}

static void expect(const char* name, const char* text) {
    if (strcmp(detail(name), text) != 0) printf("%s: %s, and not %s\n", name, detail(name), text);
    CHECK(strcmp(detail(name), text) == 0);
}

static void put(uint8_t* to, uint64_t value, int size) { for (int i = 0; i < size; i++) to[i] = value >> 8 * i; }

static size_t make_program(uint8_t* data, int type, uint64_t address, bool has_loader) {
    memset(data, 0, 2000);
    memcpy(data, "\x7F" "ELF\2\1\1", 7);
    put(data + 16, type, 2); put(data + 18, 62, 2); put(data + 32, 64, 8); put(data + 54, 56, 2); put(data + 56, 3, 2);
    put(data + 64, 1, 4); put(data + 64 + 16, address, 8); put(data + 64 + 40, 300000, 8);
    put(data + 120, has_loader ? 3 : 4, 4);
    put(data + 176, 1, 4); put(data + 176 + 16, address + 0x100000, 8); put(data + 176 + 40, 7200, 8);
    return 2000;
}

static void test_inspect() {
    static uint8_t data[200000];

    look_into("", 0); expect("Kind", "Empty file");
    look_into("Hello big world\nand  more", 25); expect("Kind", "Text"); expect("Lines", "2"); expect("Words", "5");
    look_into("one\n", 4); expect("Lines", "1"); expect("Words", "1");
    look_into("#! /programs/lua -x\nprint(1)\n", 29); expect("Kind", "Script"); expect("Runs with", "/programs/lua -x"); expect("Lines", "2");
    look_into("\0\1\2\3", 4); expect("Kind", "Unknown");
    look_into("PK\3\4zz", 6); expect("Kind", "ZIP, or a document that is packed like one");
    look_into("%PDF-1.7\n", 9); expect("Kind", "PDF document");

    memcpy(data, "\x89PNG\r\n\x1A\n\0\0\0\rIHDR\0\0\2\x80\0\0\1\x90\x08\6", 26);
    look_into(data, 40); expect("Kind", "PNG picture"); expect("Width, height", "640 x 400 pixels"); expect("Colors", "32 bits for each pixel, with see-through parts");
    data[25] = 200; look_into(data, 40); CHECK(strcmp(detail("Colors"), "(nothing)") == 0);
    look_into(data, 9); expect("Width, height", "0 x 0 pixels");

    memset(data, 0, sizeof(data));
    memcpy(data, "BM", 2); put(data + 14, 40, 4); put(data + 18, 320, 4); put(data + 22, (uint32_t) -200, 4); put(data + 28, 24, 2);
    look_into(data, 100); expect("Kind", "BMP picture"); expect("Width, height", "320 x 200 pixels"); expect("Colors", "24 bits for each pixel");

    // a JPEG with a part that is longer than what is read at once
    memset(data, 0, sizeof(data));
    memcpy(data, "\xFF\xD8\xFF\xE1\xFF\xFF", 6);
    size_t at = 4 + 65535;
    memcpy(data + at, "\xFF\xFF\xFF\xE2\xFF\xF0", 6); at += 4 + 65520;
    memcpy(data + at, "\xFF\xC2\0\x11\x08\x04\x38\x07\x80\x03", 10);
    look_into(data, at + 30); expect("Kind", "JPEG picture"); expect("Width, height", "1920 x 1080 pixels"); expect("Colors", "24 bits for each pixel");
    look_into(data, at + 5); CHECK(strcmp(detail("Width, height"), "(nothing)") == 0);
    look_into(data, 3); expect("Kind", "JPEG picture");

    look_into(data, make_program(data, 2, 0x8000000000, false)); expect("Kind", "Program"); expect("Made for", "Folf-OS"); expect("Memory", "300 KB to start");
    look_into(data, make_program(data, 3, 0, true)); expect("Made for", "Linux"); expect("Libraries", "Shared, from /lib");
    look_into(data, make_program(data, 3, 0, false)); expect("Libraries", "In the program itself");
    data[18] = 40; look_into(data, 2000); expect("Made for", "another kind of computer");

    memset(data, 0, 100);
    memcpy(data, "RIFF....WAVEfmt ", 16); put(data + 22, 2, 2); put(data + 24, 44100, 4); put(data + 28, 176400, 4); put(data + 34, 16, 2);
    look_into(data, 100); expect("Kind", "WAV sound"); expect("Sound", "44100 Hz, 16 bits, stereo");

    // damaged files of every kind
    static const char* const starts[] = { "\x89PNG\r\n\x1A\n", "\xFF\xD8\xFF\xE0", "BM", "\x7F" "ELF\2", "#!", "RIFF....WAVE", "GIF89a", "" };
    srand(5);
    for (int i = 0; i < 2000; i++) {
        const char* first = starts[i % 8];
        size_t size = rand() % 400;
        for (size_t j = 0; j < size; j++) data[j] = rand() % 3 ? rand() : 0xFF;
        if (size > strlen(first)) memcpy(data, first, strlen(first));
        look_into(data, size);
    }

    struct Details missing = { .count = 0 };
    CHECK(inspect("hd0:/not there", 1, &missing) == -1 && missing.count == 1);
    missing.count = 0;
    CHECK(inspect("hd0:/home/other", 1, &missing) < 0);
    for (int i = 0; i < 20; i++) details_add(&missing, "x");
    CHECK(missing.count == MOST_DETAILS);
}

static void test_properties() {
    struct Contents contents = { .bytes = 0 };

    test_inspect();
    press(KEY_ESCAPE); click_at(5, TOP_ROWS + 1, 0);
    click_thing("cat.png", RIGHT); click_at(50, 5, 0); press(KEY_ESCAPE);
    click_thing("cat.png", 0); press(CONTROL('p')); save("p1-file"); press('\n');
    CHECK(things[things_find("cat.png")].is_marked);
    click_thing("Pictures", 0); press(CONTROL('p')); save("p2-folder"); press(KEY_ESCAPE);
    press(KEY_ESCAPE); press(CONTROL('p')); save("p3-this"); press('\n'); // nothing marked
    press(CONTROL('a')); press(CONTROL('p')); save("p4-many"); press('\n');
    CHECK(count_marked() == num_things);
    uint64_t files = 0, folders = 0;
    count_all("hd0:/home/kety/Pictures", &files, &folders);
    CHECK(work_look("hd0:/home/kety/Pictures", &contents) == 0 && contents.folders == folders && contents.files == files && files > 0);
    is_escape_down = true; now += 1000; press(CONTROL('p')); save("p5-stopped"); is_escape_down = false; press('\n');
    click_at(5, TOP_ROWS + 5, 0); // all drives
    press(CONTROL('p')); click_thing("hd0", 0); press(CONTROL('p')); save("p6-drive"); press('\n');

    int64_t before_it = folder_call_free(1);
    make_file("hd1:/three", big, 3000000);
    CHECK(before_it > 0 && before_it - folder_call_free(1) >= 3000000 && before_it - folder_call_free(1) < 3000000 + 65536);
    CHECK(file_remove("hd1:/three") == 0 && folder_call_free(1) == before_it && folder_call_free(2) < 0);
    columns_now = 40; rows_now = 12; press(KEY_CHANGED);
    click_at(5, 7, 0); press(CONTROL('p')); save("p7-small"); press('\n');
    columns_now = 80; rows_now = 25; press(KEY_CHANGED);
    click_at(5, TOP_ROWS + 1, 0);
}

static void test_pulled_out() {
    go_to("hd1:/", "");
    num_test_drives = 1;
    press(KEY_CHANGED); press(KEY_CHANGED);
    CHECK(num_drives == 1 && folder[0] == '\0' && num_things == 1 && strstr(message, "pulled out"));
    save("u1-pulled-out");
    num_test_drives = 2;
    press(KEY_CHANGED); press(KEY_CHANGED);
    CHECK(num_drives == 2 && num_things == 2);
    go_to("hd0:/home/kety", "");
    mark_only(0);
    num_test_drives = 1;
    press(KEY_CHANGED); press(KEY_CHANGED);
    CHECK(num_drives == 1 && strcmp(folder, "hd0:/home/kety") == 0 && count_marked() == 1);
    num_test_drives = 2;
    press(KEY_CHANGED); press(KEY_CHANGED);
}

static void test_on_desktop() {
    click_at(5, TOP_ROWS + 1, 0);
    test_desktop();
    CHECK(exists("hd0:/home/kety/Desktop") && test_desktop_count() == 0);
    press(CONTROL('l')); erase(40); type("hd0:/programs\n"); press('d');
    click_thing("dice", RIGHT); click_at(things_find("dice") + first_column() + 7, first_row() + 2 + 6, 0); // Copy to desktop
    CHECK(has_file("hd0:/home/kety/Desktop/dice", "\x7F" "ELF....", 8) && strstr(message, "copied to the desktop"));
    click_at(5, TOP_ROWS + 3, 0);
    CHECK(strcmp(folder, "hd0:/home/kety/Desktop") == 0 && num_things == 1);
    make_file("hd0:/home/kety/Desktop/my holiday photo.JPG", "x", 1);
    make_file("hd0:/home/kety/Desktop/script with a very long name that ends.sh", "#!/bin/sh\n", 10);
    make_file("hd0:/home/kety/Desktop/Letter", "Hello\n", 6);
    make_file("hd0:/home/kety/Desktop/data.bin", "\0\1\2", 3);
    make("hd0:/home/kety/Desktop/Work");
    test_desktop();
    CHECK(test_desktop_count() == 6);
    test_desktop_expect(-1, "files", "hd0:/home/kety/Desktop");
    test_desktop_expect(0, "files", "hd0:/home/kety/Desktop/Work");
    test_desktop_expect(1, "files", "hd0:/home/kety/Desktop/data.bin");
    test_desktop_expect(2, "hd0:/home/kety/Desktop/dice", "");
    test_desktop_expect(3, "edit", "hd0:/home/kety/Desktop/Letter");
    test_desktop_expect(4, "pictures", "hd0:/home/kety/Desktop/my holiday photo.JPG");
    test_desktop_expect(5, "hd0:/home/kety/Desktop/script with a very long name that ends.sh", "");
    press(KEY_REFRESH); press('\b');
}

static void test_sizes() {
    press(KEY_ESCAPE); click_at(5, TOP_ROWS + 1, 0); click_thing("Work", 0); press('\n');
    for (int i = 0; i < 150; i++) {
        char path[PATH_SIZE];
        snprintf(path, sizeof(path), "hd0:/home/kety/Work/file %d%s", i, i % 3 ? ".txt" : i % 2 ? "" : " with-quite-a-long-name-that-goes-on.jpg");
        make_file(path, "x", 1);
    }
    click_at(50, 10, RIGHT); click_at(51, 10 + 9, 0); // Refresh
    CHECK(num_things == 151);
    static const int sizes[][2] = { { 40, 12 }, { 63, 15 }, { 64, 30 }, { 160, 64 }, { 80, 25 } };
    for (int list = 0; list < 2; list++) {
        for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
            columns_now = sizes[i][0]; rows_now = sizes[i][1];
            press(KEY_CHANGED); press(KEY_END);
            CHECK(things[150].is_marked && top == rows_total() - rows_shown());
            press(KEY_HOME); press(KEY_PAGE_DOWN); press(KEY_PAGE_DOWN); press(KEY_PAGE_UP);
            CHECK(current == across() * rows_shown() || 2 * across() * rows_shown() > 150);
            click_at(columns_now - 1, rows_now - 2, 0);
            click_at(columns_now - 1, TOP_ROWS, 0);
            click_at(columns_now - 1, rows_now - 3, 0);
            CHECK(top == rows_total() - rows_shown() || rows_total() <= rows_shown());
            click_at(columns_now - 1, TOP_ROWS + 1, 0);
            CHECK(top == 0);
            press(CONTROL('n')); press(KEY_ESCAPE);
            click_at(columns_now - 4, rows_now - 2, RIGHT); press(KEY_UP); press(KEY_ESCAPE);
            save(list ? (const char*[]) { "s1", "s2", "s3", "s4", "s5" }[i] : (const char*[]) { "i1", "i2", "i3", "i4", "i5" }[i]);
        }
        press('\t');
    }

    // anything at all, but without opening windows that never end
    srand(1);
    press(KEY_ESCAPE); click_at(5, TOP_ROWS + 5, 0);
    for (int i = 0; i < 3000; i++) {
        static const int some[] = { KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT, KEY_PAGE_UP, KEY_PAGE_DOWN, KEY_HOME, KEY_END, KEY_DELETE, KEY_BACK_TAB,
            '\n', '\b', '\t', 27, 1, 3, 12, 14, 16, 18, 22, 24, 'a', 'p', '(', 200, 255 };
        is_shift_down = rand() % 5 == 0; is_control_down = rand() % 5 == 0; is_escape_down = rand() % 9 == 0;
        if (rand() % 40 == 0) { columns_now = 40 + rand() % 121; rows_now = 12 + rand() % 53; press(KEY_CHANGED); }
        else if (rand() % 2) press(some[rand() % (sizeof(some) / sizeof(some[0]))]);
        else click_at(rand() % columns_now, rand() % rows_now, (uint64_t) (rand() % 3) << 32);
    }
    CHECK(exists("hd0:/programs/dice") && exists("hd0:/home/other"));
}

static bool is_there(const char* path) { struct PathDetails details; return path_details(path, &details) == 0; }

static void save_text(const char* path, const char* text) {
    int file = file_create(path);
    CHECK(file >= 0 && file_write(file, text, strlen(text)) == (int64_t) strlen(text) && file_close(file) == 0);
}

// What a link leads to must stay when the link, or the folder that it is in, is removed.
static void test_links(const char* drive) {
    struct PathDetails details;
    struct Contents contents = { .files = 0 };

    test_plug_in_linux(drive);
    test_log_in("kety", true);
    CHECK(folder_make("hd1:/keep") == 0 && folder_make("hd1:/keep/more") == 0 && folder_make("hd1:/work") == 0 && folder_make("hd1:/to") == 0);
    save_text("hd1:/keep/a.txt", "keep me");
    save_text("hd1:/work/b.txt", "b");
    CHECK(link_make("../keep", "hd1:/work/folder") == 0 && link_make("../keep/a.txt", "hd1:/work/file") == 0);
    CHECK(link_make("..", "hd1:/work/round") == 0 && link_make("missing", "hd1:/work/broken") == 0 && link_make("x", "hd1:/work/file") == PROBLEM_EXISTS);

    // shown as what they lead to
    CHECK(things_read("hd1:/work") == 0 && num_things == 5);
    for (int i = 0; i < num_things; i++) {
        bool is_folder = strcmp(things[i].name, "folder") == 0 || strcmp(things[i].name, "round") == 0;

        CHECK((things[i].kind == KIND_FOLDER) == is_folder && !is_real_folder(&things[i]));
        CHECK(things[i].is_link == (strcmp(things[i].name, "b.txt") != 0));
        CHECK(strcmp(things[i].name, "file") != 0 || things[i].size == 7);
    }
    CHECK(work_look("hd1:/work", &contents) == 0 && contents.files == 5 && contents.folders == 1);

    // copies are links too, and on a drive without links they are what the links lead to
    CHECK(work_copy("hd1:/work", true, "hd1:/to") == 0);
    CHECK(path_details("hd1:/to/work/round", &details) == 0 && details.is_link && strcmp(details.target, "..") == 0);
    CHECK(work_copy("hd1:/work/file", false, "hd0:/home/kety") == 0 && path_details("hd0:/home/kety/file", &details) == 0 && !details.is_link && !details.has_access);
    CHECK(file_size("hd0:/home/kety/file") == 7 && work_remove("hd0:/home/kety/file", false) == 0);

    CHECK(work_move("hd1:/work/folder", false, "hd1:/to") == 0 && !is_there("hd1:/work/folder") && is_there("hd1:/to/folder") && is_there("hd1:/keep/more"));
    CHECK(work_remove("hd1:/to/folder", false) == 0 && is_there("hd1:/keep/a.txt"));
    CHECK(work_remove("hd1:/to", true) == 0 && !is_there("hd1:/to") && work_remove("hd1:/work", true) == 0 && !is_there("hd1:/work"));
    CHECK(is_there("hd1:/keep/a.txt") && is_there("hd1:/keep/more"));

    // one more name, and who it belongs to
    CHECK(path_add_name("hd1:/keep/a.txt", "hd1:/keep/c.txt") == 0 && path_details("hd1:/keep/c.txt", &details) == 0 && details.names == 2);
    CHECK(path_set_mode("hd1:/keep/c.txt", 0640) == 0 && path_set_user("hd1:/keep/c.txt", 1005) == 0 && path_set_group("hd1:/keep/c.txt", 0) == 0);
    CHECK(path_details("hd1:/keep/a.txt", &details) == 0 && details.mode == 0640 && strcmp(details.user_name, "1005") == 0 && strcmp(details.group_name, "root") == 0);
    test_log_in("kety", false);
    CHECK(file_open("hd1:/keep/a.txt") == -11 && path_set_mode("hd1:/keep/a.txt", 0644) == -11 && work_remove("hd1:/keep/a.txt", false) == -11);
    CHECK(link_make("a", "hd0:/home/kety/link") == PROBLEM_NO_LINKS);
    test_pull_out_linux(&devices[1]);
}

int main(int argc, char** argv) {
    picture_folder = argc > 1 ? argv[1] : NULL;
    for (int i = 0; i < 2; i++) {
        devices[i] = (struct BlockDevice) { .name = { 'D', 'i', 's', 'k', ' ', '0' + i }, .num_sectors = NUM_SECTORS, .id = i,
            .read = disk_read, .write = disk_write, .flush = disk_flush };
        CHECK(fat_format(&devices[i], 0, NUM_SECTORS));
    }
    test_start_drives(&devices[0], &devices[1]);
    make_things();
    test_log_in("kety", false);
    test_calls();

    sem_init(&go, 0, 0);
    sem_init(&idle, 0, 0);
    pthread_create(&thread, NULL, run_explorer, NULL);
    run();
    test_looking();
    test_properties();
    test_dragging();
    test_changing();
    test_pulled_out();
    test_on_desktop();
    test_sizes();
    num_test_drives = 2; // the explorer waits for a key meanwhile
    test_links("tests/drives/ext4-new.drive");
    test_links("tests/drives/btrfs.drive");
    printf("All file explorer tests passed\n");
    fflush(stdout);
    _Exit(0);
}
