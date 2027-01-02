#include "files/dialog.h"
#include "files/inspect.h"
#include "files/icons.h"
#include "files/things.h"
#include "files/work.h"
#include "../lib/clipboard.h"
#include "../lib/folder.h"
#include "../lib/links.h"
#include "../lib/paint.h"
#include "../lib/picture.h"
#include "../lib/wave.h"
#include "../lib/words.h"

// The file explorer, a part of Folf-OS.

// What a click or a key gives
#define KEY_BACK 1000
#define KEY_GO_UP 1001
#define KEY_HOME_FOLDER 1002
#define KEY_DRIVES 1003
#define KEY_NEW 1004
#define KEY_CUT 1005
#define KEY_COPY 1006
#define KEY_PASTE 1007
#define KEY_RENAME 1008
#define KEY_REMOVE 1009
#define KEY_VIEW 1010
#define KEY_ADDRESS 1011
#define KEY_ALL 1012
#define KEY_REFRESH 1013
#define KEY_OPEN 1014
#define KEY_INSIDE 1015 // the part with the files
#define KEY_ROW_UP 1016
#define KEY_ROW_DOWN 1017
#define KEY_TRACK 1018 // of the scroll bar
#define KEY_DESKTOP 1019
#define KEY_TO_DESKTOP 1020
#define KEY_PROPERTIES 1021
#define KEY_FIRST_ORDER 1022
#define KEY_FIRST_DRIVE 1030

#define CONTROL(letter) ((letter) - 'a' + 1)

// The parts of the window, in cells
#define TOP_ROWS 4 // buttons, and where we are
#define SIDE_COLUMNS 16 // drives
#define SIDE_MIN_COLUMNS 64 // smaller windows have no side
#define BAR_COLUMNS 2 // scroll bar
#define ICON_COLUMNS 13
#define ICON_ROWS 5
#define NAME_COLUMNS 11 // below an icon
#define SIZE_COLUMNS 11 // in the list
#define DATE_COLUMNS 20

#define MOST_PLACES 32 // to go back to
#define MOST_DRIVES 16
#define NAMES_SIZE (64 * 1024)
#define MESSAGE_SIZE 160

static char folder[PATH_SIZE]; // empty for the list of drives
static char before[MOST_PLACES][PATH_SIZE];
static int num_before;
static const char* folder_problem; // why it can't be shown
static int current; // the thing that the arrows move from
static int top; // the first row that is shown
static bool is_list;
static enum Order order;
static bool is_reversed;
static char message[MESSAGE_SIZE];
static struct DriveDetails drives[MOST_DRIVES];
static int num_drives;
#define LOOK_TIME 1000 // ms until we look for changes
static uint64_t known_state; // of the folder that is shown
static int clicked = -1; // the only one that stays marked if nothing is dragged

// What goes to the clipboard, or comes from there (see clipboard.h).
static char files[1 + PATH_SIZE + NAMES_SIZE];

// ---- Text ----

static void add_count(char* text, size_t size, int count) {
    add_number(text, size, count);
    add_text(text, size, count == 1 ? " thing" : " things");
}

static const char* result_text(int64_t result) {
    return result == WORK_STOPPED ? "stopped" : result == WORK_INSIDE_ITSELF ? "a folder can't go into itself"
        : result == PROBLEM_NO_LINKS ? "only ext4 and Btrfs drives can have links" : problem_name(result);
}

// "cat.png: the disk is full"
static void tell_problem(const char* title, const char* name, int64_t result) {
    char text[PATH_SIZE + 80] = "";

    add_text(text, sizeof(text), name);
    add_text(text, sizeof(text), name[0] != '\0' ? ": " : "");
    add_text(text, sizeof(text), result_text(result));
    dialog_tell(title, text);
}

// ---- Where things are in the window ----

static int first_column() {
    return window_columns >= SIDE_MIN_COLUMNS ? SIDE_COLUMNS : 0;
}

static int across() {
    int columns = (window_columns - first_column() - BAR_COLUMNS) / ICON_COLUMNS;

    return is_list ? 1 : columns > 0 ? columns : 1;
}

static int rows_of_one() {
    return is_list ? 1 : ICON_ROWS;
}

static int first_row() {
    return TOP_ROWS + is_list; // the list has names above it
}

static int rows_shown() {
    int rows = (window_rows - 1 - first_row()) / rows_of_one();

    return rows > 0 ? rows : 1;
}

static int rows_total() {
    return (num_things + across() - 1) / across();
}

// Show this thing, without moving more than needed.
static void scroll_to(int number) {
    int row = number / across();

    top = row < top ? row : row >= top + rows_shown() ? row - rows_shown() + 1 : top;
}

static void limit_top() {
    int last = rows_total() - rows_shown();

    top = top > last ? last : top;
    top = top < 0 ? 0 : top;
}

// ---- Marked things ----

static int count_marked() {
    int count = 0;

    for (int i = 0; i < num_things; i++) {
        count += things[i].is_marked;
    }
    return count;
}

static void mark_all(bool is_marked) {
    for (int i = 0; i < num_things; i++) {
        things[i].is_marked = is_marked;
    }
}

static void mark_only(int number) {
    mark_all(false);
    if (number >= 0 && number < num_things) {
        things[number].is_marked = true;
        current = number;
    }
}

static void mark_until(int number) {
    int step = number < current ? -1 : 1;

    for (int i = current; num_things > 0 && i != number + step; i += step) {
        things[i].is_marked = true;
    }
    current = number;
}

// ---- Drawing ----

static void draw_top() {
    bool is_folder = folder[0] != '\0' && folder_problem == NULL;
    int marked = count_marked();
    const struct { const char* text; int key; bool is_enabled; } buttons[] = {
        { "Back", KEY_BACK, num_before > 0 },
        { "Up", KEY_GO_UP, folder[0] != '\0' },
        { "New folder", KEY_NEW, is_folder },
        { "Cut", KEY_CUT, is_folder && marked > 0 },
        { "Copy", KEY_COPY, is_folder && marked > 0 },
        { "Paste", KEY_PASTE, is_folder && clipboard_get(CLIPBOARD_FILES, NULL, 0) > 0 },
        { "Rename", KEY_RENAME, is_folder && marked == 1 },
        { "Delete", KEY_REMOVE, is_folder && marked > 0 },
        { is_list ? "Icons" : "List", KEY_VIEW, true },
    };
    int column = 0;

    paint_fill(0, 0, paint_width, paint_height, PAINT_FACE);
    for (size_t i = 0; i < sizeof(buttons) / sizeof(buttons[0]); i++) {
        // the menu of the right button has those that don't fit
        if (column + (int) strlen(buttons[i].text) + 2 <= window_columns) {
            column = paint_button(column, 0, buttons[i].text, buttons[i].key, buttons[i].is_enabled);
        }
    }

    int y = 2 * CELL_HEIGHT;
    paint_box(4, y + 2, paint_width - 8, 24, true);
    paint_fill(5, y + 3, paint_width - 10, 22, PAINT_LIGHT);
    icon_draw(8, y + 6, folder[0] == '\0' ? KIND_DRIVE : KIND_FOLDER, 1);
    paint_text_in(30, y + 6, paint_width - 40, folder[0] == '\0' ? "All drives" : folder, PAINT_TEXT);
    paint_spot(0, 2, window_columns, 2, KEY_ADDRESS);
}

static void draw_place(int row, enum Kind kind, const char* name, int key, bool is_here) {
    int y = row * CELL_HEIGHT;

    if (is_here) {
        paint_fill(4, y - 3, SIDE_COLUMNS * CELL_WIDTH - 8, 22, PAINT_CHOSEN);
    }
    icon_draw(8, y, kind, 1);
    paint_text_in(30, y, (SIDE_COLUMNS - 5) * CELL_WIDTH, name, is_here ? PAINT_LIGHT : PAINT_TEXT);
    paint_spot(0, row, SIDE_COLUMNS, 1, key);
}

static bool is_on_drive(const char* name) {
    size_t length = strlen(name);

    return strlen(folder) > length && memcmp(folder, name, length) == 0 && folder[length] == ':';
}

// The folder with what is on the desktop. False if the path is too long.
static bool find_desktop(char path[PATH_SIZE]) {
    return full_path(NULL, path) && folder_go(path, "Desktop");
}

static void draw_side() {
    char home[PATH_SIZE];
    char desktop[PATH_SIZE];
    int row = TOP_ROWS + 1;

    if (first_column() == 0) {
        return;
    }
    bool is_home = full_path(NULL, home) && strcmp(home, folder) == 0;
    draw_place(row, KIND_FOLDER, "Home", KEY_HOME_FOLDER, is_home);
    bool is_desktop = find_desktop(desktop) && same_text(desktop, folder);
    draw_place(row + 2, KIND_FOLDER, "Desktop", KEY_DESKTOP, is_desktop);
    draw_place(row + 4, KIND_DRIVE, "All drives", KEY_DRIVES, folder[0] == '\0');
    row += 6;
    for (int i = 0; i < num_drives && row < window_rows - 2; i++, row += 3) {
        char size[16] = "";

        draw_place(row, KIND_DRIVE, drives[i].name, KEY_FIRST_DRIVE + i, !is_home && !is_desktop && is_on_drive(drives[i].name));
        add_size(size, sizeof(size), (uint64_t) drives[i].megabytes << 20);
        paint_text(30, (row + 1) * CELL_HEIGHT + 2, size, PAINT_WEAK);
    }
}

static void add_thing_size(char* text, size_t size, const struct Thing* thing) {
    if (thing->kind != KIND_FOLDER) {
        add_size(text, size, thing->kind == KIND_DRIVE ? (uint64_t) thing->size << 20 : thing->size);
    }
}

static void draw_list_row(int number, int row) {
    struct Thing* thing = &things[number];
    int x = first_column() * CELL_WIDTH;
    int y = row * CELL_HEIGHT;
    int width = paint_width - x - BAR_COLUMNS * CELL_WIDTH;
    uint32_t color = thing->is_marked ? PAINT_LIGHT : PAINT_TEXT;
    char size[16] = "";
    char date[DATE_TEXT_SIZE] = "";

    if (thing->is_marked) {
        paint_fill(x, y, width, CELL_HEIGHT, PAINT_CHOSEN);
    }
    if (thing->kind != KIND_DRIVE) {
        file_date_text(thing->date, date);
    }
    add_thing_size(size, sizeof(size), thing);
    icon_draw(x + 4, y, things_look(folder, thing), 1);
    paint_text_in(x + 24, y, width - 32 - (SIZE_COLUMNS + DATE_COLUMNS) * CELL_WIDTH, thing->name, color);
    paint_text(x + width - (DATE_COLUMNS + 1 + strlen(size)) * CELL_WIDTH, y, size, color);
    paint_text(x + width - (DATE_COLUMNS - 1) * CELL_WIDTH, y, date, color);
}

// The name in two rows, in the middle
static void draw_icon_name(int x, int y, const struct Thing* thing) {
    uint32_t color = thing->is_marked ? PAINT_LIGHT : PAINT_TEXT;
    int length = strlen(thing->name);
    char line[NAME_COLUMNS + 1];
    int first = length <= NAME_COLUMNS ? length : NAME_COLUMNS;

    // better between words
    for (int i = NAME_COLUMNS; length > NAME_COLUMNS && i > 3; i--) {
        if (thing->name[i] == ' ' || thing->name[i - 1] == '-' || thing->name[i - 1] == '_') {
            first = i;
            break;
        }
    }
    memcpy(line, thing->name, first);
    line[first] = '\0';

    char second[16] = "";
    const char* rest = thing->name + first + (thing->name[first] == ' ');
    if (thing->kind == KIND_DRIVE) {
        add_thing_size(second, sizeof(second), thing);
        rest = second;
    }
    int width = ICON_COLUMNS * CELL_WIDTH;
    int second_length = strlen(rest) < NAME_COLUMNS ? strlen(rest) : NAME_COLUMNS;
    if (thing->is_marked) {
        paint_fill(x + 4, y - 1, width - 8, (second_length > 0 ? 2 : 1) * CELL_HEIGHT + 2, PAINT_CHOSEN);
    }
    paint_text(x + (width - first * CELL_WIDTH) / 2, y, line, color);
    paint_text_in(x + (width - second_length * CELL_WIDTH) / 2, y + CELL_HEIGHT, NAME_COLUMNS * CELL_WIDTH, rest, color);
}

static void draw_things() {
    int left = first_column();
    int x = left * CELL_WIDTH;
    int width = paint_width - x - BAR_COLUMNS * CELL_WIDTH;

    paint_fill(x, first_row() * CELL_HEIGHT, width, (window_rows - 1 - first_row()) * CELL_HEIGHT, PAINT_LIGHT);
    paint_spot(left, first_row(), window_columns - left - BAR_COLUMNS, window_rows - 1 - first_row(), KEY_INSIDE);
    if (is_list) {
        static const char* const names[] = { "Name", "Size", "Changed" };
        int starts[] = { left, window_columns - BAR_COLUMNS - DATE_COLUMNS - SIZE_COLUMNS, window_columns - BAR_COLUMNS - DATE_COLUMNS, window_columns - BAR_COLUMNS };

        for (int i = 0; i < 3; i++) {
            int start = starts[i] * CELL_WIDTH;

            paint_box(start, TOP_ROWS * CELL_HEIGHT, (starts[i + 1] - starts[i]) * CELL_WIDTH, CELL_HEIGHT, order == (enum Order) i);
            paint_text(start + CELL_WIDTH, TOP_ROWS * CELL_HEIGHT, names[i], PAINT_TEXT);
            paint_spot(starts[i], TOP_ROWS, starts[i + 1] - starts[i], 1, KEY_FIRST_ORDER + i);
        }
    }
    if (folder_problem != NULL || num_things == 0) {
        paint_text_in(x + 16, (first_row() + 1) * CELL_HEIGHT, width - 32,
            folder_problem != NULL ? folder_problem : "This folder is empty.", PAINT_WEAK);
    }

    for (int row = 0; row < rows_shown(); row++) {
        for (int column = 0; column < across(); column++) {
            int number = (top + row) * across() + column;

            if (number >= num_things) {
                return;
            }
            if (is_list) {
                draw_list_row(number, first_row() + row);
                continue;
            }
            int icon_x = x + column * ICON_COLUMNS * CELL_WIDTH;
            int icon_y = (first_row() + row * ICON_ROWS) * CELL_HEIGHT;
            icon_draw(icon_x + (ICON_COLUMNS * CELL_WIDTH - 32) / 2, icon_y + 6, things_look(folder, &things[number]), 2);
            draw_icon_name(icon_x, icon_y + 41, &things[number]);
        }
    }
}

// The track is between the two arrows.
static int track_rows() {
    return window_rows - 1 - TOP_ROWS - 2;
}

static void draw_bar() {
    int column = window_columns - BAR_COLUMNS;
    int x = column * CELL_WIDTH;
    int y = (TOP_ROWS + 1) * CELL_HEIGHT;
    int height = track_rows() * CELL_HEIGHT;
    int total = rows_total();

    paint_fill(x, y, BAR_COLUMNS * CELL_WIDTH, height, 0xE0E0E0);
    paint_box(x, y - CELL_HEIGHT, BAR_COLUMNS * CELL_WIDTH, CELL_HEIGHT, false);
    paint_box(x, y + height, BAR_COLUMNS * CELL_WIDTH, CELL_HEIGHT, false);
    for (int i = 0; i < 4; i++) { // arrows
        paint_fill(x + 7 - i, y - 11 + i, 2 + 2 * i, 1, PAINT_TEXT);
        paint_fill(x + 7 - i, y + height + 10 - i, 2 + 2 * i, 1, PAINT_TEXT);
    }
    paint_spot(column, TOP_ROWS, BAR_COLUMNS, 1, KEY_ROW_UP);
    paint_spot(column, TOP_ROWS + 1 + track_rows(), BAR_COLUMNS, 1, KEY_ROW_DOWN);
    if (total <= rows_shown()) {
        return;
    }
    int thumb = height * rows_shown() / total;
    thumb = thumb > CELL_HEIGHT ? thumb : CELL_HEIGHT;
    paint_box(x, y + (height - thumb) * top / (total - rows_shown()), BAR_COLUMNS * CELL_WIDTH, thumb, false);
    paint_spot(column, TOP_ROWS + 1, BAR_COLUMNS, track_rows(), KEY_TRACK);
}

static void draw_bottom() {
    char text[MESSAGE_SIZE] = "";
    int marked = count_marked();

    if (message[0] != '\0') {
        add_text(text, sizeof(text), message);
    } else {
        add_count(text, sizeof(text), num_things);
        if (marked > 0) {
            uint64_t bytes = 0;

            for (int i = 0; i < num_things; i++) {
                bytes += things[i].is_marked && !is_folder_kind(things[i].kind) ? things[i].size : 0;
            }
            add_text(text, sizeof(text), ", ");
            add_number(text, sizeof(text), marked);
            add_text(text, sizeof(text), " marked");
            if (bytes > 0) {
                add_text(text, sizeof(text), " (");
                add_size(text, sizeof(text), bytes);
                add_text(text, sizeof(text), ")");
            }
        }
        if (folder[0] == '\0' && marked == 1 && current < num_drives) {
            add_text(text, sizeof(text), ": ");
            add_text(text, sizeof(text), drives[current].device);
        }
        if (are_things_missing) {
            add_text(text, sizeof(text), ". There are more, but they don't fit.");
        }
    }
    paint_text_in(CELL_WIDTH, (window_rows - 1) * CELL_HEIGHT, paint_width - 2 * CELL_WIDTH, text, PAINT_TEXT);
}

static void draw() {
    limit_top();
    paint_forget_spots();
    draw_top();
    draw_side();
    draw_things();
    draw_bar();
    draw_bottom();
}

// ---- Folders ----

static void read_drives() {
    num_drives = 0;
    while (num_drives < MOST_DRIVES && drive_details(num_drives, &drives[num_drives])) {
        num_drives++;
    }
}

// A number that changes with anything in the folder
static uint64_t get_state() {
    static struct FolderDetails items[FOLDER_AT_ONCE];
    uint64_t state = 1;
    uint32_t next = 0;
    int64_t count;

    while (folder[0] != '\0' && (count = folder_details(folder, &next, items)) > 0) {
        for (int i = 0; i < count; i++) {
            state = (state ^ items[i].size ^ (uint64_t) items[i].date << 32) * 0x100000001B3;
            for (const char* letter = items[i].name; *letter != '\0'; letter++) {
                state = (state ^ (uint8_t) *letter) * 0x100000001B3;
            }
        }
    }
    return state;
}

// Read the folder again, and mark a thing, or nothing if the name is empty.
static void refresh(const char* name) {
    int64_t result = things_read(folder);

    known_state = get_state();
    clicked = -1;

    folder_problem = result < 0 ? problem_name(result) : NULL;
    if (folder[0] != '\0') {
        things_sort(order, is_reversed);
    }
    read_drives();
    current = current >= num_things ? num_things - 1 : current;
    current = current < 0 ? 0 : current;
    if (name[0] != '\0' && things_find(name) >= 0) {
        mark_only(things_find(name));
        scroll_to(current);
    }
}

// Like refresh, but when other things are shown
static void show_folder(const char* path, const char* name) {
    char kept[PATH_SIZE]; // the path and name can be in what changes

    memcpy(kept, name, strlen(name) + 1);
    memmove(folder, path, strlen(path) + 1);
    message[0] = '\0';
    current = 0;
    top = 0;
    refresh(kept);
}

// Is the open folder on a drive that is still there?
static bool has_folder_drive() {
    for (int i = 0; i < num_drives; i++) {
        size_t length = strlen(drives[i].name);

        if (memcmp(folder, drives[i].name, length) == 0 && folder[length] == ':') {
            return true;
        }
    }
    return folder[0] == '\0';
}

// Was something plugged in or pulled out?
static void look_for_drives() {
    static struct DriveDetails drive;
    int count = 0;
    bool is_same = true;

    while (count < MOST_DRIVES && is_same && drive_details(count, &drive)) {
        is_same = count < num_drives && memcmp(&drive, &drives[count], sizeof(drive)) == 0;
        count++;
    }
    if (is_same && count == num_drives) {
        return;
    }

    read_drives();
    if (!has_folder_drive()) {
        show_folder("", "");
        add_text(message, sizeof(message), "The drive was pulled out.");
    } else if (folder[0] == '\0') {
        refresh("");
    }
}

// Did another window or program change something here? What is marked stays marked.
static void look_for_changes() {
    static char names[NAMES_SIZE];
    size_t size = 0;
    int number = current;

    if (folder[0] == '\0' || get_state() == known_state) {
        return;
    }
    for (int i = 0; i < num_things; i++) {
        size_t length = strlen(things[i].name) + 1;

        if (things[i].is_marked && size + length <= sizeof(names)) {
            memcpy(names + size, things[i].name, length);
            size += length;
        }
    }
    refresh("");
    for (size_t place = 0; place < size; place += strlen(names + place) + 1) {
        int found = things_find(names + place);

        if (found >= 0) {
            things[found].is_marked = true;
            number = found;
        }
    }
    current = number < num_things ? number : current;
}

static void go_to(const char* path, const char* name) {
    if (strcmp(path, folder) != 0) {
        if (num_before == MOST_PLACES) {
            memmove(before[0], before[1], (MOST_PLACES - 1) * PATH_SIZE);
            num_before--;
        }
        memcpy(before[num_before++], folder, PATH_SIZE);
    }
    show_folder(path, name);
}

static void go_up() {
    char path[PATH_SIZE];
    char name[PATH_SIZE];

    if (folder[0] == '\0') {
        return;
    }
    memcpy(path, folder, PATH_SIZE);
    memcpy(name, path_name(folder), strlen(path_name(folder)) + 1);
    if (name[0] == '\0') {
        // the top of a drive, like "hd0:/"
        memcpy(name, folder, strlen(folder) - 2);
        name[strlen(folder) - 2] = '\0';
    }
    folder_go(path, "..");
    go_to(path, name);
}

// Write a path the way it is on the drive: with the same capital letters, and not a second,
// shorter name. False if something in it doesn't exist. Then is_file says if the last part
// is a file.
static bool find_real_path(const char* text, char path[PATH_SIZE], bool* is_file) {
    static struct FolderDetails items[FOLDER_AT_ONCE];
    char full[PATH_SIZE];
    size_t start = 0;

    if (!full_path(text, full)) {
        return false;
    }
    while (full[start] != '/') {
        start++;
    }
    memcpy(path, full, ++start);
    path[start] = '\0';
    *is_file = false;
    while (full[start] != '\0') {
        size_t end = start;
        uint32_t next = 0;
        int64_t count;
        bool is_found = false;

        while (full[end] != '\0' && full[end] != '/') {
            end++;
        }
        bool is_last = full[end] == '\0';
        full[end] = '\0';
        while (!is_found && (count = folder_details(path, &next, items)) > 0) {
            for (int i = 0; i < count && !is_found; i++) {
                if (same_text(items[i].name, full + start)) {
                    is_found = true;
                    *is_file = !items[i].is_folder;
                    if (!folder_go(path, items[i].name)) {
                        return false;
                    }
                }
            }
        }
        if (!is_found || (*is_file && !is_last)) {
            return false;
        }
        start = is_last ? end : end + 1;
    }
    return true;
}

static void open_file(const char* path, const char* name);

static void ask_address() {
    char text[PATH_SIZE];
    char path[PATH_SIZE];
    bool is_file;

    memcpy(text, folder, PATH_SIZE);
    if (!dialog_ask("Go to a folder", text, sizeof(text))) {
        return;
    }
    if (!find_real_path(text, path, &is_file)) {
        dialog_tell("Go to a folder", "There is no such place, or you may not look there.");
    } else if (is_file) {
        open_file(path, path_name(path));
    } else {
        go_to(path, "");
    }
}

// ---- Opening ----

static void open_window(const char* program, const char* file, const char* name) {
    message[0] = '\0';
    if (window_open(program, file)) {
        add_text(message, sizeof(message), "Opening ");
        add_text(message, sizeof(message), name);
        add_text(message, sizeof(message), " in a new window.");
    } else {
        add_text(message, sizeof(message), "Couldn't open a new window.");
    }
}

static uint8_t start[START_SIZE]; // of a file

// Returns how much there is, or a problem.
static int64_t read_start(const char* path) {
    int file = file_open(path);
    int64_t size = file;

    if (file >= 0) {
        size = file_read(file, start, sizeof(start));
        file_close(file);
    }
    return size;
}

// What is in a file decides what it is, and not its name.
static void open_file(const char* path, const char* name) {
    int64_t size = read_start(path);

    if (size < 0) {
        tell_problem("Can't open this", name, size);
    } else if (kind_of_start(start, size) == KIND_PROGRAM) {
        open_window(path, "", name);
    } else if (picture_is_name(name)) {
        open_window("pictures", path, name);
    } else if (wave_is_name(name)) {
        open_window("play", path, name);
    } else if (kind_of_start(start, size) == KIND_TEXT) {
        open_window("edit", path, name);
    } else {
        dialog_tell(name, "Folf-OS doesn't know how to show this kind of file.");
    }
}

static void open_thing(int number) {
    char path[PATH_SIZE];

    if (number >= num_things) {
        return;
    }
    memcpy(path, folder, PATH_SIZE);
    if (!folder_go(path, things[number].name)) {
        tell_problem("Can't open this", things[number].name, -54);
    } else if (is_folder_kind(things[number].kind)) {
        go_to(path, "");
    } else {
        open_file(path, things[number].name);
    }
}

// ---- Changing things ----

static bool is_changeable() {
    return folder[0] != '\0' && folder_problem == NULL;
}

// Write down which things are marked. False if there are too many.
static bool take_names(char* names, size_t* used) {
    *used = 0;
    for (int i = 0; i < num_things; i++) {
        size_t length = strlen(things[i].name);

        if (!things[i].is_marked) {
            continue;
        }
        if (*used + length + 2 > NAMES_SIZE) {
            *used = 0;
            dialog_tell("Too much at once", "That are too many things. Mark fewer of them.");
            return false;
        }
        memcpy(names + *used, things[i].name, length);
        *used += length;
        if (is_real_folder(&things[i])) {
            names[(*used)++] = '/';
        }
        names[(*used)++] = '\0';
    }
    return *used > 0;
}

// Give what is marked to the clipboard. False if that didn't work.
static bool give(int kind, bool is_moved) {
    size_t length = strlen(folder) + 1;
    size_t size;

    if (!take_names(files + 1 + length, &size)) {
        return false;
    }
    files[0] = is_moved;
    memcpy(files + 1, folder, length);
    return clipboard_put(kind, files, 1 + length + size) == 0;
}

static void take(bool is_cutting) {
    int count = count_marked();

    if (!is_changeable() || count == 0 || !give(CLIPBOARD_FILES, is_cutting)) {
        return;
    }
    message[0] = '\0';
    add_count(message, sizeof(message), count);
    add_text(message, sizeof(message), is_cutting ? " cut. Go to another folder, and paste." : " copied. Go to a folder, and paste.");
}

enum Job {
    JOB_COUNT_BYTES,
    JOB_COUNT,
    JOB_COPY,
    JOB_MOVE,
    JOB_REMOVE,
};

// Do something with each of these names. Tells about the first problem, and stops then.
// Returns how many were done, or -1.
static int work(enum Job job, const char* title, const char* from, const char* names, size_t size, const char* to) {
    int count = 0;

    for (size_t place = 0; place < size;) {
        char name[PATH_SIZE + 1];
        char path[PATH_SIZE];
        size_t length = strlen(names + place);
        int64_t result = -54;

        memcpy(name, names + place, length + 1);
        place += length + 1;
        bool is_folder = name[length - 1] == '/';
        name[length - is_folder] = '\0';
        memcpy(path, from, PATH_SIZE);
        if (folder_go(path, name)) {
            result = job == JOB_COUNT_BYTES || job == JOB_COUNT ? work_count(path, is_folder, job == JOB_COUNT_BYTES)
                : job == JOB_COPY ? work_copy(path, is_folder, to)
                : job == JOB_MOVE ? work_move(path, is_folder, to) : work_remove(path, is_folder);
        }
        if (result != 0) {
            if (result == WORK_STOPPED) {
                name[0] = '\0';
            }
            refresh("");
            tell_problem(title, name, result);
            return -1;
        }
        count++;
    }
    return count;
}

static void tell_done(int count, const char* text) {
    message[0] = '\0';
    add_count(message, sizeof(message), count);
    add_text(message, sizeof(message), text);
}

// Returns how many were done, or -1.
static int bring(bool is_moving, const char* from, const char* names, size_t size, const char* to) {
    const char* title = is_moving ? "Moving" : "Copying";

    work_start(title);
    if (work(JOB_COUNT_BYTES, title, from, names, size, to) < 0) {
        return -1;
    }
    return work(is_moving ? JOB_MOVE : JOB_COPY, title, from, names, size, to);
}

struct Files {
    bool is_moved;
    const char* folder;
    const char* names;
    size_t size;
};

// Get files from the clipboard. Any program can put something there, so make sure that it is
// right. False if there is nothing.
static bool get_files(int kind, struct Files* found) {
    int64_t size = clipboard_get(kind, files, sizeof(files));

    if (size < 4 || size > (int64_t) sizeof(files) || files[size - 1] != '\0') {
        return false;
    }
    found->is_moved = files[0] == 1;
    found->folder = files + 1;
    found->names = files + 1 + strlen(files + 1) + 1;
    found->size = files + size - found->names;
    if (strlen(found->folder) >= PATH_SIZE || found->size == 0) {
        return false;
    }
    for (const char* name = found->names; name < files + size; name += strlen(name) + 1) {
        if (name[0] == '\0' || name[0] == '/' || strlen(name) > PATH_SIZE) {
            return false;
        }
    }
    return true;
}

static void paste() {
    struct Files found;

    if (!is_changeable() || !get_files(CLIPBOARD_FILES, &found)) {
        return;
    }
    bool is_cut = found.is_moved;
    int count = bring(is_cut, found.folder, found.names, found.size, folder);
    if (is_cut && count >= 0) {
        clipboard_put(CLIPBOARD_FILES, NULL, 0);
    }
    refresh("");
    if (count >= 0) {
        tell_done(count, is_cut ? " moved here." : " copied here.");
    }
}

static char names_now[NAMES_SIZE]; // what is marked, while working on it

static void copy_to_desktop() {
    char desktop[PATH_SIZE];
    size_t size;

    if (!is_changeable() || !find_desktop(desktop) || same_text(desktop, folder) || !take_names(names_now, &size)) {
        return;
    }
    folder_make(desktop); // it is normally there already
    int count = bring(false, folder, names_now, size, desktop);
    refresh("");
    if (count >= 0) {
        tell_done(count, " copied to the desktop.");
    }
}

static bool is_same_drive(const char* a, const char* b) {
    size_t length = 0;

    while (a[length] != '\0' && a[length] == b[length] && a[length] != ':') {
        length++;
    }
    return a[length] == ':' && b[length] == ':';
}

// Files were dropped on a folder. They move on the same drive, and are copied to another one.
static void drop_on(const char* target) {
    char to[PATH_SIZE];
    struct Files found;

    memcpy(to, target, strlen(target) + 1);
    if (!get_files(CLIPBOARD_DRAGGED, &found)) {
        return;
    }
    bool is_moved = !key_is_down(KEY_CTRL) && (key_is_down(KEY_SHIFT) || is_same_drive(found.folder, to));
    if (is_moved && same_text(found.folder, to)) {
        return; // it is there already
    }
    int count = bring(is_moved, found.folder, found.names, found.size, to);
    refresh("");
    if (count >= 0) {
        tell_done(count, is_moved ? " moved to " : " copied to ");
        add_text(message, sizeof(message), path_name(to)[0] != '\0' ? path_name(to) : to);
        add_text(message, sizeof(message), ".");
    }
}

static void remove_marked() {
    char* names = names_now;
    char text[PATH_SIZE + 80] = "";
    size_t size;
    int count = count_marked();

    if (!is_changeable() || count == 0 || !take_names(names, &size)) {
        return;
    }
    if (count == 1) {
        bool is_folder = names[strlen(names) - 1] == '/';

        add_text(text, sizeof(text), names);
        text[strlen(text) - is_folder] = '\0';
        add_text(text, sizeof(text), is_folder ? " and everything in it will be gone." : " will be gone.");
    } else {
        add_count(text, sizeof(text), count);
        add_text(text, sizeof(text), " will be gone, with everything in the folders.");
    }
    add_text(text, sizeof(text), " They can't come back.");
    if (!dialog_confirm("Delete", text, "Delete")) {
        return;
    }

    work_start("Deleting");
    count = work(JOB_COUNT, "Deleting", folder, names, size, "") >= 0 ? work(JOB_REMOVE, "Deleting", folder, names, size, "") : -1;
    refresh("");
    if (count >= 0) {
        tell_done(count, " deleted.");
    }
}

// Put a name that someone typed after the folder. False if it can't be one.
static bool make_path(const char* title, const char* name, char path[PATH_SIZE]) {
    bool has_slash = false;

    for (const char* letter = name; *letter != '\0'; letter++) {
        has_slash |= *letter == '/';
    }
    memcpy(path, folder, PATH_SIZE);
    if (has_slash || strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
        tell_problem(title, name, -7);
        return false;
    }
    if (!folder_go(path, name)) {
        tell_problem(title, name, -54);
        return false;
    }
    return true;
}

static void make_new_folder() {
    char name[PATH_SIZE] = "New folder";
    char path[PATH_SIZE];

    if (!is_changeable() || !dialog_ask("Name of the new folder", name, sizeof(name)) || !make_path("New folder", name, path)) {
        return;
    }
    int64_t result = folder_make(path);
    refresh(name);
    if (result != 0) {
        tell_problem("New folder", name, result);
    }
}

static void rename_marked() {
    char name[PATH_SIZE];
    char from[PATH_SIZE];
    char to[PATH_SIZE];
    int number = 0;

    if (!is_changeable() || count_marked() != 1) {
        return;
    }
    while (!things[number].is_marked) {
        number++;
    }
    memcpy(name, things[number].name, strlen(things[number].name) + 1);
    memcpy(from, folder, PATH_SIZE);
    if (!folder_go(from, name)) {
        tell_problem("Rename", name, -54);
        return;
    }
    if (!dialog_ask("New name", name, sizeof(name)) || !make_path("Rename", name, to)) {
        return;
    }
    int64_t result = path_rename(from, to);
    refresh(result == 0 ? name : "");
    if (result != 0) {
        tell_problem("Rename", name, result);
    }
}

// ---- Properties ----

static void add_bytes(char* text, uint64_t bytes) {
    add_size(text, PATH_SIZE, bytes);
    if (bytes >= 1024) {
        add_text(text, PATH_SIZE, " (");
        add_long_number(text, PATH_SIZE, bytes);
        add_text(text, PATH_SIZE, " bytes)");
    }
}

static void add_contents(struct Details* details, const struct Contents* contents, int64_t result) {
    char* text = details_add(details, "Contains");

    if (result != 0) {
        add_text(text, PATH_SIZE, result == WORK_STOPPED ? "not counted" : result_text(result));
        return;
    }
    add_long_number(text, PATH_SIZE, contents->files);
    add_text(text, PATH_SIZE, contents->files == 1 ? " file and " : " files and ");
    add_long_number(text, PATH_SIZE, contents->folders);
    add_text(text, PATH_SIZE, contents->folders == 1 ? " folder" : " folders");
    add_bytes(details_add(details, "Size"), contents->bytes);
}

static void add_where(struct Details* details, const char* path) {
    add_text(details_add(details, "Where"), PATH_SIZE, path);
}

static void show_drive(int number) {
    struct Details details = { .count = 0 };
    const struct DriveDetails* drive = &drives[number];
    int64_t num_free = drive_free(number);

    add_text(details_add(&details, "Kind"), PATH_SIZE, strcmp(drive->name, "ram") == 0 ? "Drive in memory. It is empty after a restart." : "Drive");
    add_text(details_add(&details, "Device"), PATH_SIZE, drive->device);
    add_size(details_add(&details, "Size"), PATH_SIZE, (uint64_t) drive->megabytes << 20);
    char* text = details_add(&details, "Free");
    if (num_free < 0) {
        add_text(text, PATH_SIZE, problem_name(num_free));
    } else {
        add_bytes(text, num_free);
    }
    if (drive->is_yours) {
        add_text(details_add(&details, "Used for"), PATH_SIZE, "Your home folder");
    }
    dialog_details(drive->name, &details);
}

// Whose it is, and what the owner, the group and others can do
static void add_access(struct Details* details, const char* path, bool is_folder) {
    static struct PathDetails access;

    if (path_details(path, &access) != 0) {
        return;
    }
    if (access.is_link) {
        add_text(details_add(details, "Link to"), PATH_SIZE, access.target);
    }
    if (!access.has_access) {
        return;
    }
    add_text(details_add(details, "Owner"), PATH_SIZE, access.user_name);
    if (!access.is_link) {
        static const char letters[] = "rwxrwxrwx";
        char text[12] = "";
        int length = 0;

        for (int i = 0; i < 9; i++) {
            text[length++] = access.mode >> (8 - i) & 1 ? letters[i] : '-';
            if (i % 3 == 2 && i < 8) {
                text[length++] = ' ';
            }
        }
        add_text(details_add(details, "Access"), PATH_SIZE, text);
    }
    if (access.names > 1 && !access.is_link && !is_folder) {
        add_number(details_add(details, "Names"), PATH_SIZE, access.names);
    }
}

static void show_folder_properties(const char* path, const struct Thing* thing) {
    struct Details details = { .count = 0 };
    struct Contents contents = { .bytes = 0 };
    char date[DATE_TEXT_SIZE] = "";

    work_start("Counting");
    int64_t result = work_look(path, &contents);
    contents.folders -= result == 0; // not the folder itself
    add_text(details_add(&details, "Kind"), PATH_SIZE, "Folder");
    add_where(&details, folder);
    add_contents(&details, &contents, result);
    if (thing != NULL) {
        file_date_text(thing->date, date);
    }
    if (date[0] != '\0') {
        add_text(details_add(&details, "Changed"), PATH_SIZE, date + (date[0] == ' '));
    }
    add_access(&details, path, true);
    dialog_details(thing != NULL ? thing->name : path_name(path)[0] != '\0' ? path_name(path) : path, &details);
}

static void show_file_properties(const char* path, const struct Thing* thing) {
    struct Details details = { .count = 0 };
    char date[DATE_TEXT_SIZE];

    inspect(path, thing->size, &details);
    add_where(&details, folder);
    add_bytes(details_add(&details, "Size"), thing->size);
    file_date_text(thing->date, date);
    if (date[0] != '\0') {
        add_text(details_add(&details, "Changed"), PATH_SIZE, date + (date[0] == ' '));
    }
    if (thing->is_read_only) {
        add_text(details_add(&details, "Read-only"), PATH_SIZE, "Yes, so it can't be changed");
    }
    add_access(&details, path, false);
    dialog_details(thing->name, &details);
}

static void show_many_properties(int count) {
    struct Details details = { .count = 0 };
    struct Contents contents = { .bytes = 0 };
    char title[40] = "";
    int64_t result = 0;

    work_start("Counting");
    for (int i = 0; i < num_things && result == 0; i++) {
        char path[PATH_SIZE];

        if (!things[i].is_marked) {
            continue;
        }
        if (!is_real_folder(&things[i])) {
            contents.files++;
            contents.bytes += things[i].size;
            continue;
        }
        memcpy(path, folder, PATH_SIZE);
        result = folder_go(path, things[i].name) ? work_look(path, &contents) : -54;
    }
    add_where(&details, folder);
    add_contents(&details, &contents, result);
    add_count(title, sizeof(title), count);
    dialog_details(title, &details);
}

// About what is marked, or about this folder if that is nothing.
static void show_properties() {
    char path[PATH_SIZE];
    int count = count_marked();
    int number = 0;

    if (count > 1 && folder[0] != '\0') {
        show_many_properties(count);
        return;
    }
    if (count == 0) {
        if (is_changeable()) {
            show_folder_properties(folder, NULL);
        }
        return;
    }
    while (!things[number].is_marked) {
        number++;
    }
    memcpy(path, folder, PATH_SIZE);
    if (folder[0] == '\0') {
        if (number < num_drives) {
            show_drive(number);
        }
    } else if (!folder_go(path, things[number].name)) {
        tell_problem("Properties", things[number].name, -54);
    } else if (things[number].kind == KIND_FOLDER) {
        show_folder_properties(path, &things[number]);
    } else {
        show_file_properties(path, &things[number]);
    }
}

// ---- The mouse and keys ----

// Which thing is at a place of the window? -1 for none
static int find_thing(int column, int row) {
    int place = (column - first_column()) / (is_list ? window_columns : ICON_COLUMNS);
    int number = (top + (row - first_row()) / rows_of_one()) * across() + place;

    return place < across() && number < num_things && (row - first_row()) / rows_of_one() < rows_shown() ? number : -1;
}

// The folder at a place on the left side. False if there is none.
static bool find_side_folder(int row, char path[PATH_SIZE]) {
    int drive = (row - TOP_ROWS - 7) / 3;

    if (row == TOP_ROWS + 1) {
        return full_path(NULL, path);
    }
    if (row == TOP_ROWS + 3) {
        return find_desktop(path) && folder_make(path) != -54; // it is normally there already
    }
    path[0] = '\0';
    return row >= TOP_ROWS + 7 && drive < num_drives && folder_go(path, drives[drive].name);
}

static void drop() {
    struct Click click = window_last_click();
    bool is_side = click.column < first_column();
    bool is_inside = !is_side && click.row >= first_row() && click.row < window_rows - 1;
    int number = is_inside ? find_thing(click.column, click.row) : -1;
    char path[PATH_SIZE];

    if (clipboard_is_on_desktop()) {
        if (find_desktop(path)) {
            folder_make(path);
            drop_on(path);
        }
    } else if (is_side) {
        if (find_side_folder(click.row, path)) {
            drop_on(path);
        }
    } else if (number >= 0 && is_folder_kind(things[number].kind)) {
        struct Files found;

        memcpy(path, folder, PATH_SIZE);
        // a small movement on a folder doesn't put it into itself
        if (!(things[number].is_marked && get_files(CLIPBOARD_DRAGGED, &found) && strcmp(found.folder, folder) == 0)
            && folder_go(path, things[number].name)) {
            drop_on(path);
        }
    } else if (is_changeable()) {
        drop_on(folder);
    }
}

static int show_menu(struct Click click) {
    int marked = count_marked();
    const struct Choice choices[] = {
        { "Open", "Enter", KEY_OPEN, marked == 1 },
        { "Cut", "Ctrl+X", KEY_CUT, is_changeable() && marked > 0 },
        { "Copy", "Ctrl+C", KEY_COPY, is_changeable() && marked > 0 },
        { "Paste", "Ctrl+V", KEY_PASTE, is_changeable() && clipboard_get(CLIPBOARD_FILES, NULL, 0) > 0 },
        { "Rename", "Ctrl+R", KEY_RENAME, is_changeable() && marked == 1 },
        { "Delete", "Del", KEY_REMOVE, is_changeable() && marked > 0 },
        { "Copy to desktop", "", KEY_TO_DESKTOP, is_changeable() && marked > 0 },
        { "New folder", "Ctrl+N", KEY_NEW, is_changeable() },
        { "Mark all", "Ctrl+A", KEY_ALL, num_things > 0 },
        { "Refresh", "", KEY_REFRESH, true },
        { "Properties", "Ctrl+P", KEY_PROPERTIES, is_changeable() || marked == 1 },
    };

    return dialog_menu(click.column, click.row, choices, sizeof(choices) / sizeof(choices[0]));
}

// Returns a key that was chosen in the menu, or 0.
static int click_inside() {
    struct Click click = window_last_click();
    int number = find_thing(click.column, click.row);

    if (click.is_right) {
        if (number < 0) {
            mark_all(false);
        } else if (!things[number].is_marked) {
            mark_only(number);
        }
        return show_menu(click);
    }
    clicked = -1;
    if (number < 0) {
        mark_all(false);
    } else if (key_is_down(KEY_CTRL)) {
        things[number].is_marked = !things[number].is_marked;
        current = number;
    } else if (key_is_down(KEY_SHIFT)) {
        mark_until(number);
    } else if (click.is_double && things[number].is_marked) {
        return KEY_OPEN;
    } else if (things[number].is_marked) {
        clicked = number; // maybe all that is marked will be dragged
    } else {
        mark_only(number);
    }
    if (number >= 0 && things[number].is_marked && is_changeable()) {
        give(CLIPBOARD_DRAGGED, false);
    }
    return 0;
}

static void move_to(int number) {
    if (num_things == 0) {
        return;
    }
    number = number >= num_things ? num_things - 1 : number < 0 ? 0 : number;
    if (key_is_down(KEY_SHIFT)) {
        mark_until(number);
    } else {
        // the first key only marks where we are
        mark_only(count_marked() == 0 && number != 0 && number != num_things - 1 ? current : number);
    }
    scroll_to(current);
}

// Go to the next thing that starts with this letter.
static void find_letter(char letter) {
    for (int i = 1; i <= num_things; i++) {
        int number = (current + i) % num_things;

        if (small_letter(things[number].name[0]) == small_letter(letter)) {
            mark_only(number);
            scroll_to(number);
            return;
        }
    }
}

static void choose_order(enum Order new_order) {
    is_reversed = order == new_order ? !is_reversed : new_order != ORDER_NAME; // the newest and biggest first
    order = new_order;
    if (folder[0] != '\0') {
        things_sort(order, is_reversed);
        current = 0;
        top = 0;
    }
}

static void click_track() {
    int place = window_last_click().row - TOP_ROWS - 1;

    // the first row of the track is the start, and the last one the end
    top = place * (rows_total() - rows_shown()) / (track_rows() - 1);
}

static void open_marked() {
    for (int i = 0; i < num_things; i++) {
        if (things[i].is_marked) {
            open_thing(i);
            return;
        }
    }
}

static void handle_key(int key) {
    char path[PATH_SIZE];

    switch (key) {
        case KEY_CHANGED:
            if (!paint_start()) {
                exit(1);
            }
            break;
        case KEY_ESCAPE: mark_all(false); break;
        case '\n': case KEY_OPEN: open_marked(); break;
        case '\b': case KEY_GO_UP: go_up(); break;
        case KEY_BACK:
            if (num_before > 0) {
                num_before--;
                show_folder(before[num_before], "");
            }
            break;
        case KEY_HOME_FOLDER:
            if (full_path(NULL, path)) {
                go_to(path, "");
            }
            break;
        case KEY_DESKTOP:
            if (find_desktop(path)) {
                folder_make(path);
                go_to(path, "");
            }
            break;
        case KEY_TO_DESKTOP: copy_to_desktop(); break;
        case KEY_DRIVES: go_to("", ""); break;
        case KEY_ADDRESS: case CONTROL('l'): ask_address(); break;
        case KEY_NEW: case CONTROL('n'): make_new_folder(); break;
        case KEY_CUT: case CONTROL('x'): take(true); break;
        case KEY_COPY: case CONTROL('c'): take(false); break;
        case KEY_PASTE: case CONTROL('v'): paste(); break;
        case KEY_RENAME: case CONTROL('r'): rename_marked(); break;
        case KEY_REMOVE: case KEY_DELETE: remove_marked(); break;
        case KEY_ALL: case CONTROL('a'): mark_all(true); break;
        case KEY_PROPERTIES: case CONTROL('p'): show_properties(); break;
        case KEY_REFRESH: refresh(""); break;
        case KEY_VIEW: case '\t':
            is_list = !is_list;
            scroll_to(current);
            break;
        case KEY_UP: move_to(current - across()); break;
        case KEY_DOWN: move_to(current + across()); break;
        case KEY_LEFT: move_to(current - 1); break;
        case KEY_RIGHT: move_to(current + 1); break;
        case KEY_PAGE_UP: move_to(current - across() * rows_shown()); break;
        case KEY_PAGE_DOWN: move_to(current + across() * rows_shown()); break;
        case KEY_HOME: move_to(0); break;
        case KEY_END: move_to(num_things - 1); break;
        case KEY_LET_GO:
            if (clicked >= 0) {
                mark_only(clicked);
            }
            clicked = -1;
            break;
        case KEY_DROP: drop(); break;
        case KEY_WHEEL_UP: top -= is_list ? 3 : 1; break;
        case KEY_WHEEL_DOWN: top += is_list ? 3 : 1; break;
        case KEY_ROW_UP: top--; break;
        case KEY_ROW_DOWN: top++; break;
        case KEY_TRACK: click_track(); break;
        default:
            if (key >= KEY_FIRST_ORDER && key <= KEY_FIRST_ORDER + ORDER_DATE) {
                choose_order(key - KEY_FIRST_ORDER);
            } else if (key >= KEY_FIRST_DRIVE && key < KEY_FIRST_DRIVE + num_drives) {
                path[0] = '\0';
                folder_go(path, drives[key - KEY_FIRST_DRIVE].name);
                go_to(path, "");
            } else if (key > ' ' && key < 127) {
                find_letter(key);
            }
    }
}

int main(int argc, char** argv) {
    char path[PATH_SIZE];
    int width;
    int height;
    bool is_file = false;

    if (!desktop_get_size(&width, &height) || !window_start() || !window_ask_for(ASK_RIGHT_CLICKS | ASK_CONTROL_KEYS | ASK_WHEEL | ASK_DROPS | ASK_HELD)) {
        print("Files only works on the desktop. To start it, type: desktop\n");
        return 1;
    }
    if (!paint_start()) {
        print("There isn't enough memory.\n");
        return 1;
    }
    if (!find_real_path(argc > 1 ? argv[1] : NULL, path, &is_file)) {
        print("There is no such place.\n");
        return 1;
    }
    if (is_file) {
        // show where it is
        memcpy(folder, path, PATH_SIZE);
        folder_go(folder, "..");
        show_folder(folder, path_name(path));
    } else {
        show_folder(path, "");
    }
    dialog_start(draw);
    while (true) {
        draw();
        paint_show();

        int key = paint_read_key_within(LOOK_TIME);
        if (key == 0) {
            look_for_drives();
            look_for_changes();
            continue;
        }
        if (key != KEY_CHANGED && key != KEY_HELD && key != KEY_LET_GO) {
            message[0] = '\0';
        }
        if (key == KEY_INSIDE) {
            key = click_inside();
        }
        handle_key(key);
    }
}
