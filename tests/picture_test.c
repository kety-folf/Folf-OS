// Tests for reading pictures, and for the settings of the desktop. Runs on the
// build machine: make test. With files as arguments, it also breaks those.
#include "folf.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
char* strcpy(char* to, const char* from); // that was the one of the kernel

#include "picture.h"
#include "mouse_options.h"
#include "../programs/lib/sound.h"
#include "room.h"
#include "../programs/lib/picture.c"
#include "../programs/lib/folder.c"
#include "../programs/lib/background.c"
#include "picture_files.h"

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

// ---- Pretend to be room.c and the kernel ----

// Each piece is separate, so that the sanitizer sees anything outside it.
static void* pieces[1000];
static size_t num_pieces, room_left = 1 << 30;

void* room_take(size_t size) {
    if (size > room_left || num_pieces == 1000) return NULL;
    void* piece = pieces[num_pieces++] = malloc(size + !size);
    memset(piece, 0xA5, size);
    return piece;
}
size_t room_used() { return num_pieces; }
void room_reset(size_t used) { while (num_pieces > used) free(pieces[--num_pieces]); }

static uint8_t file_data[100000];
static size_t file_size, file_place;
static char file_path[PATH_SIZE]; // the only file
const char* room_read_file(const char* path, uint8_t** data, size_t* size) {
    if (strcmp(path, file_path) != 0) return "can't open it";
    *data = room_take(file_size); memcpy(*data, file_data, file_size); *size = file_size;
    return NULL;
}
int file_open(const char* path) { file_place = 0; return strcmp(path, file_path) == 0 ? 3 : -1; }
int file_create(const char* path) { if (!strcmp(path, file_path)) return -2; strcpy(file_path, path); file_size = 0; return 4; }
int64_t file_read(int file, void* data, size_t size) {
    CHECK(file == 3); size = size < file_size - file_place ? size : file_size - file_place;
    memcpy(data, file_data + file_place, size); file_place += size; return size;
}
int64_t file_write(int file, const void* data, size_t size) { CHECK(file == 4); memcpy(file_data + file_size, data, size); file_size += size; return size; }
int file_close(int file) { return file > 0 ? 0 : -1; }
int file_remove(const char* path) { if (strcmp(path, file_path)) return -1; file_path[0] = 0; return 0; }
static const char* home = "hd0:/home/kety";
bool full_path(const char* path, char full[PATH_SIZE]) { strcpy(full, path ? path : home); return true; }

static uint32_t desktop[200 * 100], desktop_color; static bool has_pixels;
bool desktop_get_size(int* width, int* height) { *width = 200; *height = 100; return true; }
bool desktop_set_background(uint32_t color, const uint32_t* pixels, int width, int height) {
    desktop_color = color; has_pixels = pixels != NULL;
    if (pixels) { CHECK(width == 200 && height == 100); memcpy(desktop, pixels, sizeof(desktop)); }
    return true;
}

static uint64_t mouse_now[3];
static uint64_t sound_now[2];
bool read_number(const char* text, int64_t* number) { char* end; *number = strtoll(text, &end, 10); return *text != 0 && *end == 0; }
int64_t system_call(uint64_t number, uint64_t a, uint64_t b, uint64_t c) {
    if (number == 89) { CHECK(a < 2 && c == 0); sound_now[a] = b; return 0; }
    CHECK(number == 69); mouse_now[0] = a; mouse_now[1] = b; mouse_now[2] = c; return 0; }

static const char* listing[2000]; static int num_listing;
int64_t folder_next(const char* path, struct FolderItem* item) {
    if (!strcmp(path, "bad")) return -9;
    if (item->next >= (uint32_t) num_listing) return 0;
    const char* name = listing[item->next++];
    item->is_folder = name[0] == '/'; strcpy(item->name, name + item->is_folder);
    return 1;
}

// window.c is not tested here
int window_columns = 80, window_rows = 25;
static const int* keys;
void window_clear(const char* title) { (void) title; }
void window_row(int row, const char* text, enum Color a, enum Color b) { (void) text; (void) a; (void) b; CHECK(row >= 0 && row < 25); }
void window_text(int column, int row, const char* text, enum Color a, enum Color b) { (void) column; (void) row; (void) text; (void) a; (void) b; }
bool window_area(int a, int b, int c, int d, int e) { (void) a; (void) b; (void) c; (void) d; (void) e; return true; }
int window_button(int column, int row, const char* text, int key, bool is_chosen) { (void) row; (void) text; (void) key; (void) is_chosen; return column; }
void window_show() {}
int window_read_key() { return *keys++; }

// ---- Reading ----

static struct Picture picture;
static const char* read_copy(const uint8_t* data, size_t size) {
    room_reset(0);
    uint8_t* exact = room_take(size);
    if (exact == NULL) return "no memory";
    memcpy(exact, data, size);
    const char* problem = picture_read(exact, size, &picture);
    if (problem == NULL) {
        // every pixel must be there
        static volatile uint32_t sum;
        CHECK(picture.width > 0 && picture.height > 0);
        for (int y = 0; y < picture.height; y++) for (int x = 0; x < picture.width; x++) {
            uint32_t pixel = picture.first[y * picture.step_y + x * picture.step_x];
            CHECK(pixel <= 0xFFFFFF); sum += pixel;
        }
    }
    return problem;
}

static uint32_t at(int x, int y) { return picture.first[y * picture.step_y + x * picture.step_x]; }
static bool is_near(uint32_t a, uint32_t b, int most) {
    for (int shift = 0; shift < 24; shift += 8) if (abs((int) (a >> shift & 255) - (int) (b >> shift & 255)) > most) return false;
    return true;
}
static uint32_t on_white_wanted(uint32_t color, int solid) {
    uint32_t result = 0;
    for (int shift = 0; shift < 24; shift += 8) result |= ((color >> shift & 255) * solid + 255 * (255 - solid) + 127) / 255 << shift;
    return result;
}
static uint32_t wanted(int x, int y) { return (5 * x) << 16 | (6 * y) << 8 | (255 - 2 * x - 3 * y); }

static void test_reading() {
    CHECK(!read_copy(color_png, sizeof(color_png)) && picture.width == 48 && picture.height == 40);
    for (int y = 0; y < 40; y++) for (int x = 0; x < 48; x++) CHECK(at(x, y) == wanted(x, y));
    CHECK(!read_copy(parts_png, sizeof(parts_png)));
    for (int y = 0; y < 40; y++) for (int x = 0; x < 48; x++) CHECK(at(x, y) == on_white_wanted(wanted(x, y), 5 * x));
    CHECK(!read_copy(color_jpeg, sizeof(color_jpeg)) && picture.width == 48 && picture.height == 40);
    for (int y = 0; y < 40; y++) for (int x = 0; x < 48; x++) CHECK(is_near(at(x, y), wanted(x, y), 20));
    CHECK(!read_copy(gray_jpeg, sizeof(gray_jpeg)));
    for (int y = 0; y < 40; y++) for (int x = 0; x < 48; x++) CHECK(is_near(at(x, y), (3 * x + 2 * y) * 0x010101, 6));
    CHECK(read_copy((const uint8_t*) "", 0) && read_copy((const uint8_t*) "GIF89a", 6));
}

// Put what a camera writes about how it was held in a JPEG file.
static void test_turning() {
    for (int is_low = 0; is_low < 2; is_low++) for (int turn = 1; turn <= 8; turn++) {
        uint8_t mark[38] = { 0xFF, 0xE1, 0, 34, 'E', 'x', 'i', 'f', 0, 0, 'M', 'M', 0, 42, 0, 0, 0, 8, 0, 1, 1, 0x12, 0, 3, 0, 0, 0, 1, 0, turn };
        if (is_low) memcpy(mark + 10, (uint8_t[20]) { 'I', 'I', 42, 0, 8, 0, 0, 0, 1, 0, 0x12, 1, 3, 0, 1, 0, 0, 0, turn, 0 }, 20);
        uint8_t file[sizeof(gray_jpeg) + 36];
        memcpy(file, gray_jpeg, 2); memcpy(file + 2, mark, 36); memcpy(file + 38, gray_jpeg + 2, sizeof(gray_jpeg) - 2);
        CHECK(!read_copy(file, sizeof(file)));
        CHECK(picture.width == (turn < 5 ? 48 : 40) && picture.height == (turn < 5 ? 40 : 48));
        for (int y = 0; y < picture.height; y += 7) for (int x = 0; x < picture.width; x += 5) {
            // from the list in the Exif standard
            int r = picture.width - 1 - x, d = picture.height - 1 - y;
            int from_x = (int[]) { x, r, r, x, y, y, d, d }[turn - 1], from_y = (int[]) { y, y, d, d, x, r, r, x }[turn - 1];
            CHECK(is_near(at(x, y), (3 * from_x + 2 * from_y) * 0x010101, 6));
        }
    }
}

static void put32(uint8_t* to, uint32_t value) { for (int i = 0; i < 4; i++) to[i] = value >> (8 * i); }
static void test_bmp() {
    for (int is_top = 0; is_top < 2; is_top++) {
        uint8_t file[54 + 24] = { 'B', 'M' };
        put32(file + 10, 54); put32(file + 14, 40); put32(file + 18, 3); put32(file + 22, is_top ? -2 : 2); file[26] = 1; file[28] = 24;
        for (int i = 0; i < 24; i++) file[54 + i] = i;
        CHECK(!read_copy(file, sizeof(file)) && picture.width == 3 && picture.height == 2);
        CHECK(at(0, is_top ? 0 : 1) == 0x020100 && at(2, is_top ? 1 : 0) == 0x141312);
        CHECK(read_copy(file, sizeof(file) - 1));
        put32(file + 18, 0x7FFFFFFF); CHECK(read_copy(file, sizeof(file)));
        put32(file + 18, 3); put32(file + 22, 0x80000000); CHECK(read_copy(file, sizeof(file)));
    }
}

// Broken files may give a wrong picture, but nothing worse.
static int num_read, num_refused;
static void test_broken(const uint8_t* data, size_t size, int times) {
    uint8_t* copy = malloc(size);
    for (int i = 0; i < times; i++) {
        memcpy(copy, data, size);
        size_t length = rand() % 4 == 0 ? (size_t) rand() % size : size;
        size_t start = rand() % 2 ? 0 : rand() % size; // often in the header
        size_t room = rand() % 2 && size - start > 700 ? 700 : size - start;
        for (int j = rand() % 6; j >= 0; j--) copy[start + rand() % room] = rand() % 3 ? rand() : rand() % 2 ? 255 : 0;
        room_left = rand() % 20 ? 20000000 : rand() % 100000;
        if (read_copy(copy, length)) num_refused++; else num_read++;
    }
    room_left = 1 << 30;
    free(copy);
}

// ---- Sizes ----

static void test_scaling() {
    uint32_t pixels[16], to[64];
    for (int i = 0; i < 16; i++) pixels[i] = i * 0x0A0000 + i;
    picture = (struct Picture) { pixels, 1, 4, 4, 4 };
    picture_scale(&picture, 0, 0, 4, 4, to, 4, 4, 4); CHECK(!memcmp(to, pixels, sizeof(pixels)));
    picture_scale(&picture, 0, 0, 4, 4, to, 2, 2, 2); CHECK(to[0] == 0x190003 && to[3] == 0x7D000D);
    picture_scale(&picture, 0, 0, 4, 4, to, 8, 8, 8); CHECK(to[0] == pixels[0] && to[63] == pixels[15] && to[1] > to[0] && to[2] >= to[1]);
    picture_scale(&picture, 3, 3, 1, 1, to, 8, 8, 8); CHECK(to[63] == pixels[15]);
    CHECK(picture_is_name("a.PNG") && picture_is_name("b.jpeg") && !picture_is_name(".png") && !picture_is_name("a.pngs") && !picture_is_name(""));
}

static void test_background() {
    static uint32_t gray[400 * 100];
    struct Background background = { .color = 0x123456 };
    for (int i = 0; i < 400 * 100; i++) gray[i] = (i % 400 / 2) * 0x010101;
    picture = (struct Picture) { gray, 1, 400, 400, 100 };
    room_reset(0);
    uint32_t* pixels = background_draw(&background, &picture, 200, 100); // the middle
    CHECK(pixels[0] == 50 * 0x010101 && pixels[199] == 149 * 0x010101 && pixels[99 * 200] == 50 * 0x010101);
    background.size = SIZE_CENTER;
    CHECK(!memcmp(background_draw(&background, &picture, 200, 100), pixels, 200 * 100 * 4));
    background.size = SIZE_FIT;
    pixels = background_draw(&background, &picture, 200, 100);
    CHECK(pixels[0] == 0x123456 && pixels[24 * 200] == 0x123456 && pixels[25 * 200] == 0 && pixels[74 * 200 + 199] == 199 * 0x010101 && pixels[75 * 200] == 0x123456);
    for (int size = 0; size < NUM_SIZES; size++) for (int i = 0; i < 300; i++) {
        // strange shapes
        picture = (struct Picture) { gray, 1, 1, 1 + rand() % (i % 2 ? 400 : 3), 1 + rand() % (i % 3 ? 99 : 2) };
        background.size = size; CHECK(background_draw(&background, &picture, 1 + rand() % 200, 1 + rand() % 99)); room_reset(0);
    }
}

static void test_settings() {
    struct Background background;
    file_path[0] = 0;
    background_load(&background);
    CHECK(background.color == NORMAL_COLOR && !background.picture[0] && background.size == SIZE_FILL);
    background = (struct Background) { .color = 0xA1B2C3, .picture = "hd0:/home/kety/my cat.png", .size = SIZE_FIT };
    for (int i = 0; i < 2; i++) CHECK(background_save(&background)); // also when there is one
    CHECK(!strcmp(file_path, "hd0:/home/kety/settings.txt"));
    file_data[file_size] = 0; CHECK(!strcmp((char*) file_data, "color A1B2C3\nsize fit\npicture /home/kety/my cat.png\n"));
    home = "hd1:/home/kety"; strcpy(file_path, "hd1:/home/kety/settings.txt"); // the disk got another name
    background_load(&background);
    CHECK(background.color == 0xA1B2C3 && background.size == SIZE_FIT && !strcmp(background.picture, "hd1:/home/kety/my cat.png"));
    strcpy(background.picture, "hd0:/x.png"); CHECK(background_save(&background)); background_load(&background); CHECK(!strcmp(background.picture, "hd0:/x.png"));
    CHECK(background_apply_saved() == false && desktop_color == 0xA1B2C3 && !has_pixels); // no such picture

    // the mouse is in the same file, and each leaves the lines of the other alone
    struct MouseOptions mouse;
    background = (struct Background) { .color = 0xA1B2C3, .picture = "hd1:/cat.png" };
    CHECK(background_save(&background)); mouse_load(&mouse); CHECK(mouse.speed == 3 && !mouse.is_wheel_reversed && !mouse.is_left_handed);
    mouse = (struct MouseOptions) { 5, true, true }; CHECK(mouse_save(&mouse)); background.color = 0; CHECK(background_save(&background));
    file_data[file_size] = 0; CHECK(!strcmp((char*) file_data, "mouse_speed 5\nmouse_wheel other\nmouse_hand left\ncolor 000000\nsize fill\npicture /cat.png\n"));
    memset(&mouse, 0, sizeof(mouse)); mouse_load(&mouse); CHECK(mouse.speed == 5 && mouse.is_wheel_reversed && mouse.is_left_handed);
    CHECK(mouse_use(&mouse) && mouse_now[0] == 5 && mouse_now[1] == 1 && mouse_now[2] == 1);

    // and so is the volume
    struct SoundOptions sound;
    sound_load(&sound); CHECK(sound.volume == 70 && !sound.is_muted);
    sound = (struct SoundOptions) { 100, true }; CHECK(sound_save(&sound)); sound.volume = 0; sound.is_muted = false; sound_load(&sound); CHECK(sound.volume == 100 && sound.is_muted);
    CHECK(sound_use(&sound) && sound_now[0] == 100 && sound_now[1] == 1); mouse_load(&mouse); CHECK(mouse.speed == 5);
    sound = (struct SoundOptions) { 0, false }; CHECK(sound_save(&sound)); sound.volume = 9; sound_load(&sound); CHECK(sound.volume == 0 && !sound.is_muted);
    mouse.is_left_handed = false; CHECK(mouse_save(&mouse)); mouse_load(&mouse); CHECK(!mouse.is_left_handed && mouse.is_wheel_reversed);
    strcpy((char*) file_data, "mouse_speed 9\nmy own line\r\ncolor 123456"); file_size = strlen((char*) file_data); mouse_load(&mouse); CHECK(mouse.speed == 3);
    background_load(&background); CHECK(background.color == 0x123456 && mouse_save(&mouse)); file_data[file_size] = 0;
    CHECK(!strcmp((char*) file_data, "my own line\ncolor 123456\nmouse_speed 3\n"));

    for (int i = 0; i < 20000; i++) {
        file_size = rand() % 1200;
        for (size_t j = 0; j < file_size; j++) file_data[j] = "color size picture/\n\n \0fit0"[rand() % 28];
        if (i % 9 == 0) { mouse_load(&mouse); CHECK(mouse.speed >= 1 && mouse.speed <= 5 && mouse_save(&mouse) && file_size <= 1024); }
        background_load(&background); CHECK(strlen(background.picture) < PATH_SIZE && background.size < NUM_SIZES);
    }
    uint32_t color; CHECK(read_color("00fFa9", &color) && color == 0x00FFA9 && !read_color("12345", &color) && !read_color("1234567", &color) && !read_color("12345g", &color));
}

static void test_folders() {
    char path[PATH_SIZE] = "";
    CHECK(folder_go(path, "hd0") && !strcmp(path, "hd0:/") && folder_go(path, "a") && folder_go(path, "b") && !strcmp(path, "hd0:/a/b"));
    CHECK(folder_go(path, "..") && !strcmp(path, "hd0:/a") && folder_go(path, "..") && !strcmp(path, "hd0:/") && folder_go(path, "..") && !path[0]);
    memset(path, 'a', 250); memcpy(path, "hd0:/", 5); path[250] = 0; CHECK(!folder_go(path, "abcd") && folder_go(path, "abc"));
    listing[0] = "b.png"; listing[1] = "x.txt"; listing[2] = "/Zoo"; listing[3] = "A.JPG"; listing[4] = "/art"; num_listing = 5;
    CHECK(!folder_read("hd0:/") && num_folder_items == 4);
    const char* order[] = { "art", "Zoo", "A.JPG", "b.png" };
    for (int i = 0; i < 4; i++) CHECK(!strcmp(folder_items[i].name, order[i]));
    strcpy(path, "hd0:/home/b.png");
    keys = (const int[]) { '\n' }; CHECK(folder_choose("", path) && !strcmp(path, "hd0:/home/b.png"));
    strcpy(path, "hd0:/home"); // into art, up (on art again), and two down
    keys = (const int[]) { '\n', '\b', KEY_DOWN, KEY_DOWN, '\n' }; CHECK(folder_choose("", path) && !strcmp(path, "hd0:/home/A.JPG"));
    strcpy(path, "hd0:/"); keys = (const int[]) { KEY_HOME, '\n', KEY_ESCAPE }; CHECK(!folder_choose("", path) && !path[0]);
    num_listing = 0; strcpy(path, "bad"); keys = (const int[]) { KEY_DOWN, KEY_END, KEY_PAGE_UP, KEY_ESCAPE }; CHECK(!folder_choose("", path));
    static char many[2000][40]; num_listing = 2000;
    for (int i = 0; i < 2000; i++) { sprintf(many[i], "a picture with a longer name %d.png", i * 7919 % 2000); listing[i] = many[i]; }
    CHECK(!folder_read("hd0:/") && num_folder_items > 500 && num_folder_items <= MAX_FOLDER_ITEMS);
}

int main(int argc, char** argv) {
    srand(1);
    test_reading();
    test_turning();
    test_bmp();
    test_scaling();
    test_background();
    test_settings();
    test_folders();
    test_broken(color_png, sizeof(color_png), 4000);
    test_broken(parts_png, sizeof(parts_png), 4000);
    test_broken(color_jpeg, sizeof(color_jpeg), 6000);
    test_broken(gray_jpeg, sizeof(gray_jpeg), 6000);
    for (int i = 1; i < argc; i++) {
        FILE* file = fopen(argv[i], "rb"); static uint8_t data[300000];
        size_t size = fread(data, 1, sizeof(data), file); fclose(file);
        if (size < sizeof(data)) test_broken(data, size, 200);
    }
    room_reset(0);
    printf("All picture tests passed (%d broken pictures shown, %d refused)\n", num_read, num_refused);
}
