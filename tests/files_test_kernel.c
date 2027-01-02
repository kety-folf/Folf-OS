// The part of files_test.c that uses the headers of the kernel
#include "account_call.h"
#include "canvas.h"
#include "desktop_icons.h"
#include "drives.h"
#include "font.h"
#include "memory.h"
#include "net.h"
#include "open_files.h"
#include "permissions.h"
#include "streams.h"
#include "string.h"
#include "tasks.h"
#include "timer.h"
#include "user_memory.h"
#include "vga.h"
#include "other_files.h"
#include "drive_image.h"

#include <assert.h>


static struct Drive drives[2] = { { .name = "hd0" }, { .name = "hd1" } };
static struct Task task = { .state = TASK_RUNNING };
static struct Task nobody;

int num_test_drives = 2;
int drives_count() { return num_test_drives; }
struct Drive* drives_get(int number) { return &drives[number]; }
struct Drive* drives_find(const char* name) {
    return same_name(name, "hd0") ? &drives[0] : same_name(name, "hd1") ? &drives[1] : NULL;
}

struct Task* tasks_current() { return &task; }
struct Task* tasks_get(int number) { return number == 0 ? &task : &nobody; }

void tasks_yield() {}

struct Location* location_current() { return &task.folder; }
void* memory_alloc(size_t size) { return calloc(1, size); }
void memory_free(void* memory) { free(memory); }
const struct Account* accounts_find(const char* name) { (void) name; return NULL; }
const struct Account* accounts_find_number(uint32_t number) { (void) number; return NULL; }
const char* net_error(enum NetResult result) { (void) result; return "net"; }

// Not used here
enum FatResult stream_release(struct Stream* stream) { (void) stream; return FAT_OK; }
bool stream_make_pipe(struct Stream** reader, struct Stream** writer) { (void) reader; (void) writer; return false; }

bool user_memory_check(uint64_t address, uint64_t size, bool is_writing) {
    (void) size;
    (void) is_writing;
    return address != 0;
}

bool user_memory_copy_text(uint64_t address, char* text, size_t size) {
    size_t length = strlen((const char*) address);

    if (length >= size) {
        return false;
    }
    memcpy(text, (const char*) address, length + 1);
    return true;
}

void test_start_drives(struct BlockDevice* first, struct BlockDevice* second) {
    assert(fat_mount(&drives[0].volume, first, 0, first->num_sectors));
    assert(fat_mount(&drives[1].volume, second, 0, second->num_sectors));
    assert(open_files_init(&task));
    task.folder = (struct Location) { .drive = &drives[0], .path = "/" };
}

// Use a drive of Linux as hd1 for a while.
static uint8_t* linux_disk;
static uint64_t linux_sectors;
static bool linux_read(struct BlockDevice* device, uint64_t sector, void* data) { (void) device; assert(sector < linux_sectors); memcpy(data, linux_disk + sector * 512, 512); return true; }
static bool linux_write(struct BlockDevice* device, uint64_t sector, const void* data) { (void) device; assert(sector < linux_sectors); memcpy(linux_disk + sector * 512, data, 512); return true; }
static bool linux_read_many(struct BlockDevice* device, uint64_t sector, uint32_t count, void* data) {
    for (uint32_t i = 0; i < count; i++) { linux_read(device, sector + i, (uint8_t*) data + i * 512); }
    return true;
}
static bool linux_write_many(struct BlockDevice* device, uint64_t sector, uint32_t count, const void* data) {
    for (uint32_t i = 0; i < count; i++) { linux_write(device, sector + i, (const uint8_t*) data + i * 512); }
    return true;
}
static bool linux_flush(struct BlockDevice* device) { (void) device; return true; }
static struct BlockDevice linux_device = { .name = "Linux", .read = linux_read, .write = linux_write, .flush = linux_flush,
    .read_many = linux_read_many, .write_many = linux_write_many };
uint64_t clock_ms() { return 1798854900000; }

void test_plug_in_linux(const char* path) {
    linux_disk = load_drive_image(path, &linux_sectors);
    assert(linux_disk != NULL);
    linux_device.num_sectors = linux_sectors;
    assert(other_mount(&drives[1].volume, &linux_device, 0, linux_sectors) && drives[1].volume.can_write);
}

void test_pull_out_linux(struct BlockDevice* before) {
    assert(fat_set_clean(&drives[1].volume));
    other_unmount(&drives[1].volume);
    free(linux_disk);
    assert(fat_mount(&drives[1].volume, before, 0, before->num_sectors));
}

void test_log_in(const char* name, bool is_admin) {
    permissions_set_user(&drives[0], name, is_admin);
}

// ---- The icons on the desktop ----

static uint64_t now;
static int width = 800, height = 600;

uint64_t timer_ms() { return now; }
int canvas_width() { return width; }
int canvas_height() { return height; }
const uint8_t (*vga_font())[16] { return built_in_font; }
void canvas_fill(int x, int y, int w, int h, uint32_t color) { (void) color; assert(x >= 0 && y >= 0 && x + w <= width && y + h <= height - 32); }
void canvas_text_only(int x, int y, const char* text, Font font, uint32_t color) {
    (void) font;
    (void) color;
    assert(x >= 0 && y >= 0 && x + (int) strlen(text) * 8 <= width && y + 16 <= height);
}

void test_desktop() {
    struct Area all = { 0, 0, width, height };

    desktop_icons_start();
    assert(!desktop_icons_update());
    desktop_icons_draw(&all);
    for (int i = 0; i < desktop_icons_count(); i++) {
        struct Area area = desktop_icons_area(i);

        assert(desktop_icons_find(area.x + 50, area.y + 20) == i);
        desktop_icons_mark(i);
        desktop_icons_draw(&all);
        assert(desktop_icons_mark(-1) == i);
    }
    assert(desktop_icons_find(790, 560) == -1);

    // a change is seen after a while, and the same one stays marked
    if (desktop_icons_count() > 0) {
        struct Location place = { .drive = &drives[0], .path = "/home/kety/Desktop/AAA" };
        struct FatEntry entry;
        int count = desktop_icons_count();

        desktop_icons_mark(count - 1);
        assert(fat_make_folder(&place.drive->volume, place.path) == FAT_OK);
        assert(!desktop_icons_update());
        now += 1000;
        assert(desktop_icons_update() && desktop_icons_count() == count + 1 && desktop_icons_mark(-1) == count);
        now += 1000;
        assert(!desktop_icons_update());
        assert(fat_find(&place.drive->volume, place.path, &entry) == FAT_OK && fat_remove(&place.drive->volume, &entry) == FAT_OK);
        now += 1000;
        assert(desktop_icons_update() && desktop_icons_count() == count);
    }
}

void test_desktop_expect(int number, const char* expected_program, const char* expected_file) {
    char program[PATH_SIZE], file[PATH_SIZE];

    desktop_icons_open(number, program, file);
    assert(strcmp(program, expected_program) == 0 && strcmp(file, expected_file) == 0);
}

int test_desktop_count() { return desktop_icons_count(); }
