#include "desktop_icons.h"
#include "canvas.h"
#include "clipboard.h"
#include "drives.h"
#include "file_icons.h"
#include "folder_call.h"
#include "string.h"
#include "timer.h"
#include "vga.h"

#define MAX_ICONS 96
#define ICON_SIZE 32
#define CELL_WIDTH 104
#define CELL_HEIGHT 84
#define LEFT 4
#define TOP 12
#define BOTTOM 40 // for the bar
#define NAME_TOP 38 // in the cell
#define LINE_LENGTH 12
#define CHECK_TIME 1000

struct Icon {
    char name[FAT_NAME_SIZE];
    enum Kind kind;
};

static struct Icon icons[MAX_ICONS];
static int num_icons;
static int marked;
static struct Location folder;
static uint64_t checked_time;
static uint64_t known_state; // changes with anything in the folder

int desktop_icons_count() {
    int rows = (canvas_height() - TOP - BOTTOM) / CELL_HEIGHT;
    int room = rows * ((canvas_width() - LEFT) / CELL_WIDTH);

    return num_icons < room ? num_icons : room;
}

// ---- Reading the folder ----

static uint64_t add_to_state(uint64_t state, const void* data, size_t size) {
    for (size_t i = 0; i < size; i++) {
        state = (state ^ ((const uint8_t*) data)[i]) * 0x100000001B3;
    }
    return state;
}

static bool find_folder(FatPlace* cluster) {
    struct FatEntry entry;

    if (fat_find(&folder.drive->volume, folder.path, &entry) != FAT_OK || !entry.is_folder) {
        return false;
    }
    *cluster = entry.cluster;
    return true;
}

static uint64_t get_state() {
    uint64_t state = 1;
    FatPlace cluster;
    uint32_t index = 0;
    struct FatEntry entry;

    if (!find_folder(&cluster)) {
        return 0;
    }
    for (int i = 0; i < MAX_ICONS && fat_next_entry(&folder.drive->volume, cluster, &index, &entry) == FAT_OK; i++) {
        state = add_to_state(state, entry.name, strlen(entry.name) + 1);
        state = add_to_state(state, &entry.size, sizeof(entry.size));
        state = add_to_state(state, &entry.changed, sizeof(entry.changed));
        state = add_to_state(state, &entry.cluster, sizeof(entry.cluster));
    }
    return state;
}

static bool is_picture_name(const char* name) {
    const char* dot = "";

    for (; *name != '\0'; name++) {
        dot = *name == '.' ? name : dot;
    }
    return same_name(dot, ".png") || same_name(dot, ".jpg") || same_name(dot, ".jpeg") || same_name(dot, ".bmp");
}

static bool is_sound_name(const char* name) {
    size_t length = strlen(name);

    return length >= 4 && same_name(name + length - 4, ".wav");
}

// What is in a file decides what it is. Only pictures and sounds are known by their name.
static void find_kind(struct Icon* icon, const struct FatEntry* entry) {
    uint8_t data[SECTOR_SIZE];
    struct FatFile file;
    uint32_t length = 0;

    icon->kind = entry->is_folder ? KIND_FOLDER : is_picture_name(entry->name) ? KIND_PICTURE
        : is_sound_name(entry->name) ? KIND_SOUND : KIND_OTHER;
    if (icon->kind != KIND_OTHER) {
        return;
    }
    fat_open(&folder.drive->volume, entry, &file);
    if (fat_read(&file, data, &length) != FAT_OK) {
        return;
    }
    if ((length >= 4 && data[0] == 0x7F && data[1] == 'E' && data[2] == 'L' && data[3] == 'F')
        || (length >= 2 && data[0] == '#' && data[1] == '!')) {
        icon->kind = KIND_PROGRAM;
        return;
    }
    for (uint32_t i = 0; i < length; i++) {
        if (data[i] < ' ' && data[i] != '\n' && data[i] != '\r' && data[i] != '\t') {
            return;
        }
    }
    icon->kind = KIND_TEXT;
}

// Folders first, and then by name
static bool is_before(const struct Icon* a, const struct Icon* b) {
    const char* x = a->name;
    const char* y = b->name;

    if ((a->kind == KIND_FOLDER) != (b->kind == KIND_FOLDER)) {
        return a->kind == KIND_FOLDER;
    }
    while (*x != '\0' && to_lower(*x) == to_lower(*y)) {
        x++;
        y++;
    }
    return (uint8_t) to_lower(*x) < (uint8_t) to_lower(*y);
}

static void read_folder() {
    static struct Icon icon;
    char marked_name[FAT_NAME_SIZE] = "";
    struct FatEntry entry;
    uint32_t index = 0;
    FatPlace cluster;

    if (marked >= 0) {
        memcpy(marked_name, icons[marked].name, FAT_NAME_SIZE);
    }
    num_icons = 0;
    marked = -1;
    if (!find_folder(&cluster)) {
        return;
    }
    while (num_icons < MAX_ICONS && fat_next_entry(&folder.drive->volume, cluster, &index, &entry) == FAT_OK) {
        int place = num_icons;

        memcpy(icon.name, entry.name, FAT_NAME_SIZE);
        find_kind(&icon, &entry);
        for (; place > 0 && is_before(&icon, &icons[place - 1]); place--) {
            icons[place] = icons[place - 1];
        }
        icons[place] = icon;
        num_icons++;
    }
    for (int i = 0; i < num_icons; i++) {
        marked = strcmp(icons[i].name, marked_name) == 0 ? i : marked;
    }
}

void desktop_icons_start() {
    struct FatEntry entry;

    num_icons = 0;
    marked = -1;
    folder_find_home(&folder);
    location_add(folder.path, "Desktop", 7);
    if (fat_find(&folder.drive->volume, folder.path, &entry) == FAT_NOT_FOUND) {
        fat_make_folder(&folder.drive->volume, folder.path); // without it, there are just no icons
    }
    known_state = get_state();
    checked_time = timer_ms();
    read_folder();
}

bool desktop_icons_update() {
    if (timer_ms() - checked_time < CHECK_TIME) {
        return false;
    }
    checked_time = timer_ms();

    uint64_t state = get_state();
    if (state == known_state) {
        return false;
    }
    known_state = state;
    read_folder();
    return true;
}

// ---- On the screen ----

struct Area desktop_icons_area(int number) {
    int rows = (canvas_height() - TOP - BOTTOM) / CELL_HEIGHT;

    return (struct Area) { LEFT + number / rows * CELL_WIDTH, TOP + number % rows * CELL_HEIGHT, CELL_WIDTH, CELL_HEIGHT };
}

int desktop_icons_find(int x, int y) {
    for (int i = 0; i < desktop_icons_count(); i++) {
        struct Area area = desktop_icons_area(i);

        if (is_inside(&area, x, y)) {
            return i;
        }
    }
    return -1;
}

int desktop_icons_mark(int number) {
    int old = marked;

    marked = number;
    return old;
}

static void draw_line(const struct Area* area, int y, const char* text, int length, bool is_marked) {
    char line[LINE_LENGTH + 1];
    int x = area->x + (CELL_WIDTH - length * FONT_WIDTH) / 2;

    memcpy(line, text, length);
    line[length] = '\0';
    if (is_marked) {
        canvas_fill(x - 2, y, length * FONT_WIDTH + 4, FONT_HEIGHT, COLOR_TITLE);
    } else {
        canvas_text_only(x + 1, y + 1, line, vga_font(), COLOR_EDGE); // the background can have any color
    }
    canvas_text_only(x, y, line, vga_font(), COLOR_TITLE_TEXT);
}

static void draw_icon(const struct Icon* icon, const struct Area* area, bool is_marked) {
    int scale = ICON_SIZE / 16;
    int left = area->x + (CELL_WIDTH - ICON_SIZE) / 2;
    int length = strlen(icon->name);
    int first = length < LINE_LENGTH ? length : LINE_LENGTH;

    for (int row = 0; row < 16; row++) {
        for (int column = 0; column < 16; column++) {
            char color = file_icons[icon->kind][row][column];

            if (color != ' ') {
                canvas_fill(left + column * scale, area->y + 4 + row * scale, scale, scale, file_icon_colors[color - 'a']);
            }
        }
    }

    // two lines, if possible broken at a space
    for (int i = LINE_LENGTH; length > LINE_LENGTH && i > 3; i--) {
        if (icon->name[i] == ' ') {
            first = i;
            break;
        }
    }
    draw_line(area, area->y + NAME_TOP, icon->name, first, is_marked);
    const char* rest = icon->name + first + (icon->name[first] == ' ');
    int rest_length = strlen(rest);
    if (rest_length > LINE_LENGTH) {
        char line[LINE_LENGTH + 1];

        memcpy(line, rest, LINE_LENGTH - 2);
        memcpy(line + LINE_LENGTH - 2, "..", 3);
        draw_line(area, area->y + NAME_TOP + FONT_HEIGHT, line, LINE_LENGTH, is_marked);
    } else if (rest_length > 0) {
        draw_line(area, area->y + NAME_TOP + FONT_HEIGHT, rest, rest_length, is_marked);
    }
}

void desktop_icons_draw(const struct Area* area) {
    for (int i = 0; i < desktop_icons_count(); i++) {
        struct Area place = desktop_icons_area(i);

        if (place.x < area->x + area->width && area->x < place.x + place.width
            && place.y < area->y + area->height && area->y < place.y + place.height) {
            draw_icon(&icons[i], &place, i == marked);
        }
    }
}

// ---- Opening and dragging ----

// Write a path with its drive, or as much as fits. Returns its length.
static size_t write_path(char path[PATH_SIZE], const struct Location* place) {
    size_t length = strlen(place->drive->name);
    size_t rest = strlen(place->path);

    memcpy(path, place->drive->name, length);
    path[length] = ':';
    rest = rest < PATH_SIZE - length - 2 ? rest : PATH_SIZE - length - 2;
    memcpy(path + length + 1, place->path, rest);
    path[length + 1 + rest] = '\0';
    return length + 1 + rest;
}

void desktop_icons_take(int number) {
    static char files[1 + PATH_SIZE + FAT_NAME_SIZE + 1];
    size_t used = 1;

    files[0] = 0;
    used += write_path(files + used, &folder) + 1;
    memcpy(files + used, icons[number].name, strlen(icons[number].name));
    used += strlen(icons[number].name);
    if (icons[number].kind == KIND_FOLDER) {
        files[used++] = '/';
    }
    files[used++] = '\0';
    clipboard_keep(CLIPBOARD_DRAGGED, files, used);
}

void desktop_icons_open(int number, char program[PATH_SIZE], char file[PATH_SIZE]) {
    char path[PATH_SIZE];
    struct Location place = folder;
    bool is_program = number >= 0 && icons[number].kind == KIND_PROGRAM;
    enum Kind kind = number >= 0 ? icons[number].kind : KIND_FOLDER;
    const char* name = kind == KIND_PICTURE ? "pictures" : kind == KIND_SOUND ? "play" : kind == KIND_TEXT ? "edit" : "files";

    if (number >= 0 && !location_add(place.path, icons[number].name, strlen(icons[number].name))) {
        place = folder; // the path is too long, so show where it is
        is_program = false;
        name = "files";
    }
    write_path(path, &place);

    memcpy(program, is_program ? path : name, strlen(is_program ? path : name) + 1);
    memcpy(file, is_program ? "" : path, is_program ? 1 : strlen(path) + 1);
}
