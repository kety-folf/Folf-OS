#include "edit/buffer.h"
#include "../lib/clipboard.h"
#include "../lib/dialog.h"
#include "../lib/folder.h"
#include "../lib/room.h"
#include "../lib/words.h"

// The text editor, a part of Folf-OS.

#define KEY_NEW 1000
#define KEY_OPEN 1001
#define KEY_SAVE 1002
#define KEY_SAVE_AS 1003
#define KEY_UNDO 1004
#define KEY_REDO 1005
#define KEY_CUT 1006
#define KEY_COPY 1007
#define KEY_PASTE 1008
#define KEY_FIND 1009
#define KEY_TEXT 1010 // the part with the text
#define KEY_TRACK 1011 // of the scroll bar

#define CONTROL(letter) ((letter) - 'a' + 1)

#define TITLE "Text editor"
#define TOP_ROWS 2 // buttons
#define BAR_COLUMNS 2 // scroll bar
#define LEFT_COLUMNS 1
#define TAB 4
#define WHEEL_LINES 3
#define MARKED_COLOR 0xF0C8A8

static char path[PATH_SIZE]; // empty for a new text
static size_t cursor;
static int cursor_line; // from 0
static int wanted_column; // for going up and down, or -1 for where the cursor is
static int64_t mark = -1; // the other end of what is marked
static size_t top; // the start of the first line that is shown
static int top_line;
static int left; // the first column that is shown
static char message[160];
static char wanted[80]; // what to find
static int held_key; // where the button of the mouse went down

static void say(const char* text) {
    message[0] = '\0';
    add_text(message, sizeof(message), text);
}

// ---- Letters, which can have several bytes ----

static bool is_middle(size_t place) {
    return place < buffer_size && ((buffer_text[place] & 0xC0) == 0x80
        || (buffer_text[place] == '\n' && place > 0 && buffer_text[place - 1] == '\r'));
}

static size_t next_letter(size_t place) {
    if (place < buffer_size) {
        place++;
    }
    while (is_middle(place)) {
        place++;
    }
    return place;
}

static size_t letter_before(size_t place) {
    if (place > 0) {
        place--;
    }
    while (place > 0 && is_middle(place)) {
        place--;
    }
    return place;
}

static bool is_line_end(size_t place) {
    return place == buffer_size || buffer_text[place] == '\n'
        || (buffer_text[place] == '\r' && place + 1 < buffer_size && buffer_text[place + 1] == '\n');
}

static size_t line_start(size_t place) {
    while (place > 0 && buffer_text[place - 1] != '\n') {
        place--;
    }
    return place;
}

static size_t line_end(size_t place) {
    while (!is_line_end(place)) {
        place = next_letter(place);
    }
    return place;
}

static int width_at(size_t place, int column) {
    return buffer_text[place] == '\t' ? TAB - column % TAB : 1;
}

static int column_of(size_t place) {
    int column = 0;

    for (size_t i = line_start(place); i < place; i = next_letter(i)) {
        column += width_at(i, column);
    }
    return column;
}

static size_t place_in_line(size_t start, int wanted_column_now) {
    int column = 0;

    while (!is_line_end(start)) {
        int width = width_at(start, column);

        if (column + (width + 1) / 2 > wanted_column_now) {
            break;
        }
        column += width;
        start = next_letter(start);
    }
    return start;
}

static bool is_word_letter(size_t place) {
    uint8_t letter = place < buffer_size ? buffer_text[place] : ' ';

    return (letter >= 'a' && letter <= 'z') || (letter >= 'A' && letter <= 'Z') || (letter >= '0' && letter <= '9') || letter == '_' || letter >= 128;
}

// ---- Moving ----

static int rows_shown() {
    return window_rows - TOP_ROWS - 1;
}

static int columns_shown() {
    return window_columns - LEFT_COLUMNS - BAR_COLUMNS;
}

static void scroll(int lines) {
    for (; lines < 0 && top > 0; lines++) {
        top = line_start(top - 1);
        top_line--;
    }
    // the last line can go up until half of the window is empty
    for (; lines > 0 && top_line < buffer_lines - rows_shown() / 2 - 1; lines--) {
        size_t end = line_end(top);

        if (end == buffer_size) {
            return;
        }
        top = next_letter(end);
        top_line++;
    }
}

static void show_cursor() {
    int column = column_of(cursor);

    if (cursor_line < top_line || cursor_line >= top_line + 3 * rows_shown()) {
        // far away: put it in the middle
        top = line_start(cursor);
        top_line = cursor_line;
        scroll(-rows_shown() / 2);
    }
    if (cursor_line >= top_line + rows_shown()) {
        int lines = cursor_line - top_line - rows_shown() + 1;

        while (lines-- > 0) {
            top = next_letter(line_end(top));
            top_line++;
        }
    }
    left = column < left ? column : column >= left + columns_shown() ? column - columns_shown() + 1 : left;
}

// Every movement of the cursor comes here.
static void move_to(size_t place, bool is_marking) {
    mark = is_marking ? mark >= 0 ? mark : (int64_t) cursor : -1;
    cursor_line += place > cursor ? buffer_count_lines(cursor, place) : -buffer_count_lines(place, cursor);
    cursor = place;
    wanted_column = -1;
    buffer_end_step();
}

static void move_lines(int lines, bool is_marking) {
    int column = wanted_column >= 0 ? wanted_column : column_of(cursor);
    size_t start = line_start(cursor);

    for (; lines < 0 && start > 0; lines++) {
        start = line_start(start - 1);
    }
    for (; lines > 0 && line_end(start) != buffer_size; lines--) {
        start = next_letter(line_end(start));
    }
    move_to(place_in_line(start, column), is_marking);
    wanted_column = column;
}

static void move_sideways(int direction, bool is_word, bool is_marking) {
    size_t place = cursor;

    if (mark >= 0 && !is_marking && !is_word) {
        // to the end of what is marked
        move_to((direction < 0) == ((size_t) mark < cursor) ? (size_t) mark : cursor, false);
        return;
    }
    if (!is_word) {
        place = direction < 0 ? letter_before(place) : next_letter(place);
    } else if (direction < 0) {
        while (place > 0 && !is_word_letter(letter_before(place))) {
            place = letter_before(place);
        }
        while (place > 0 && is_word_letter(letter_before(place))) {
            place = letter_before(place);
        }
    } else {
        while (is_word_letter(place)) {
            place = next_letter(place);
        }
        while (place < buffer_size && !is_word_letter(place)) {
            place = next_letter(place);
        }
    }
    move_to(place, is_marking);
}

// The place at a cell of the window
static size_t place_at(int column, int row) {
    size_t start = top;

    for (int i = TOP_ROWS; i < row && line_end(start) != buffer_size; i++) {
        start = next_letter(line_end(start));
    }
    column = column - LEFT_COLUMNS + left;
    return place_in_line(start, column > 0 ? column : 0);
}

// ---- Changing ----

static size_t marked_start() {
    return mark >= 0 && (size_t) mark < cursor ? (size_t) mark : cursor;
}

static size_t marked_end() {
    return mark >= 0 && (size_t) mark > cursor ? (size_t) mark : cursor;
}

static bool is_marked() {
    return mark >= 0 && (size_t) mark != cursor;
}

// After the text changed: everything that we know about places is old.
static void look_again(size_t place) {
    cursor = place;
    cursor_line = buffer_count_lines(0, cursor);
    mark = -1;
    wanted_column = -1;
    if (top > buffer_size) {
        top = line_start(buffer_size);
    }
    top = line_start(top);
    top_line = buffer_count_lines(0, top);
}

// Put something in the place of what is between these two.
static void change(size_t start, size_t end, const uint8_t* added, size_t size) {
    int line = cursor_line - buffer_count_lines(start, cursor); // start is never after the cursor

    if (!buffer_change(start, end - start, added, size)) {
        dialog_tell(TITLE, "That is too much text.");
        return;
    }
    if (start < top) {
        look_again(start + size);
        return;
    }
    cursor = start + size;
    cursor_line = line + buffer_count_lines(start, cursor);
    mark = -1;
    wanted_column = -1;
}

static void add(const char* text, size_t size) {
    change(marked_start(), marked_end(), (const uint8_t*) text, size);
}

// A new line, as the others end, and with the same space before it
static void add_line() {
    char text[2 + 80];
    size_t size = 0;
    size_t start = line_start(marked_start());
    size_t first_end = line_end(0);

    if (first_end < buffer_size && buffer_text[first_end] == '\r') {
        text[size++] = '\r';
    }
    text[size++] = '\n';
    while (start < marked_start() && size < sizeof(text) && (buffer_text[start] == ' ' || buffer_text[start] == '\t')) {
        text[size++] = buffer_text[start++];
    }
    buffer_end_step();
    add(text, size);
}

static void erase(bool is_before) {
    if (is_marked()) {
        add("", 0);
    } else if (is_before) {
        change(letter_before(cursor), cursor, (const uint8_t*) "", 0);
    } else {
        change(cursor, next_letter(cursor), (const uint8_t*) "", 0);
    }
}

static void undo(bool is_redo) {
    int64_t place = is_redo ? buffer_redo() : buffer_undo();

    if (place >= 0) {
        look_again(place);
    }
}

static void copy(bool is_cutting) {
    if (!is_marked()) {
        return;
    }
    int64_t result = clipboard_put(CLIPBOARD_TEXT, buffer_text + marked_start(), marked_end() - marked_start());
    if (result != 0) {
        dialog_tell(TITLE, "That is too much to copy.");
        return;
    }
    if (is_cutting) {
        buffer_end_step();
        add("", 0);
    }
}

static void paste() {
    int64_t size = clipboard_get(CLIPBOARD_TEXT, NULL, 0);

    if (size <= 0) {
        return;
    }
    // it waits behind the text, where nothing of this moves over it
    if (!buffer_make_room(2 * size)) {
        dialog_tell(TITLE, "There isn't enough memory.");
        return;
    }
    uint8_t* copied = buffer_text + buffer_size + size;
    clipboard_get(CLIPBOARD_TEXT, copied, size);
    buffer_end_step();
    add((const char*) copied, size);
    buffer_end_step();
}

// ---- Finding ----

static uint8_t small(uint8_t letter) {
    return letter >= 'A' && letter <= 'Z' ? letter + 32 : letter;
}

static bool is_at(size_t place, size_t length) {
    for (size_t i = 0; i < length; i++) {
        if (place + i >= buffer_size || small(buffer_text[place + i]) != small(wanted[i])) {
            return false;
        }
    }
    return true;
}

static void find_next() {
    size_t length = strlen(wanted);
    size_t start = marked_start() + is_marked();

    if (length == 0) {
        return;
    }
    for (size_t i = 0; i <= buffer_size; i++) {
        size_t place = (start + i) % (buffer_size + 1);

        if (is_at(place, length)) {
            move_to(place, false);
            move_to(place + length, true);
            return;
        }
    }
    say("Not found.");
}

static void find() {
    if (dialog_ask("Find", wanted, sizeof(wanted))) {
        find_next();
    }
}

// ---- Files ----

static void tell_problem(const char* name, int64_t problem) {
    char text[PATH_SIZE + 80] = "";

    add_text(text, sizeof(text), name);
    add_text(text, sizeof(text), ": ");
    add_text(text, sizeof(text), problem_name(problem));
    dialog_tell(TITLE, text);
}

static const char* text_name() {
    return path[0] != '\0' ? path_name(path) : "New text";
}

static bool write_file(const char* to) {
    int file = file_create(to);
    int64_t result = file;

    // the old file stays until the new one is complete
    for (size_t done = 0; result >= 0 && done < buffer_size;) {
        size_t size = buffer_size - done < 65536 ? buffer_size - done : 65536;

        result = file_write(file, buffer_text + done, size);
        done += size;
    }
    if (file >= 0) {
        int64_t closed = file_close(file);
        result = result < 0 ? result : closed;
    }
    if (result < 0) {
        tell_problem(path_name(to), result);
        return false;
    }
    buffer_set_saved();
    say("Saved.");
    return true;
}

static bool exists(const char* file_path) {
    int file = file_open(file_path);

    if (file >= 0) {
        file_close(file);
    }
    return file >= 0;
}

static bool save_as() {
    char name[PATH_SIZE];
    char to[PATH_SIZE];

    memcpy(name, path, PATH_SIZE);
    if (!dialog_ask("Save as", name, sizeof(name))) {
        return false;
    }
    if (!full_path(name, to)) {
        dialog_tell(TITLE, "There is no such place.");
        return false;
    }
    if (strcmp(to, path) != 0 && exists(to) && !dialog_confirm("Save as", "This file exists already, and will be replaced.", "Replace")) {
        return false;
    }
    if (!write_file(to)) {
        return false;
    }
    memcpy(path, to, PATH_SIZE);
    return true;
}

static bool save() {
    return path[0] != '\0' ? write_file(path) : save_as();
}

// Before this text goes away. False if it must stay.
static bool ask_to_save() {
    static const char* const buttons[] = { "Save", "Don't save" };
    char text[PATH_SIZE + 40] = "";

    if (buffer_is_saved()) {
        return true;
    }
    add_text(text, sizeof(text), text_name());
    add_text(text, sizeof(text), " has changes that aren't saved.");
    int choice = dialog_choose(TITLE, text, buttons, 2);
    return choice == 1 || (choice == 0 && save());
}

static void start_text() {
    cursor = 0;
    cursor_line = 0;
    mark = -1;
    wanted_column = -1;
    top = 0;
    top_line = 0;
    left = 0;
}

// A file that doesn't exist yet is one when it is saved.
static void open_text(const char* name) {
    char full[PATH_SIZE];

    start_text();
    path[0] = '\0';
    buffer_start();
    if (!full_path(name, full)) {
        dialog_tell(TITLE, "There is no such place.");
        return;
    }
    int64_t result = buffer_read(full);
    if (result == BUFFER_TOO_BIG) {
        dialog_tell(TITLE, "This file is too big for the editor.");
    } else if (result < 0 && result != -1) {
        tell_problem(path_name(full), result);
    } else {
        memcpy(path, full, PATH_SIZE);
        say(result == -1 ? "A new file." : "");
    }
}

static void ask_to_open() {
    char name[PATH_SIZE];

    if (!ask_to_save()) {
        return;
    }
    memcpy(name, path, PATH_SIZE);
    if (path[0] != '\0') {
        folder_go(name, ".."); // most likely from the same folder
        if (name[0] != '\0' && name[strlen(name) - 1] != '/') {
            add_text(name, sizeof(name), "/");
        }
    }
    if (dialog_ask("Open", name, sizeof(name))) {
        open_text(name);
    }
}

static void open_dropped() {
    static char files[PATH_SIZE * 3];
    char file[PATH_SIZE];
    int64_t size = clipboard_get(CLIPBOARD_DRAGGED, files, sizeof(files) - 1);

    size = size < (int64_t) sizeof(files) ? size : (int64_t) sizeof(files) - 1;
    files[size > 0 ? size : 0] = '\0';
    const char* name = files + 1 + strlen(files + 1) + 1; // the first one
    if (size <= 1 || name >= files + size || name[0] == '\0' || strlen(files + 1) >= PATH_SIZE || !ask_to_save()) {
        return;
    }
    if (name[strlen(name) - 1] == '/') {
        dialog_tell(TITLE, "That is a folder.");
        return;
    }
    memcpy(file, files + 1, strlen(files + 1) + 1);
    if (folder_go(file, name)) {
        open_text(file);
    }
}

// ---- Drawing ----

static void draw_line(size_t place, int row) {
    int column = 0;
    int y = row * CELL_HEIGHT;
    int end = left + columns_shown();

    while (true) {
        int x = (LEFT_COLUMNS + column - left) * CELL_WIDTH;
        bool is_end = is_line_end(place);
        int width = is_end ? 1 : width_at(place, column);

        if (column >= end) {
            return;
        }
        if (is_marked() && place >= marked_start() && place < marked_end() && column + width > left) {
            int first = column > left ? column : left;

            paint_fill((LEFT_COLUMNS + first - left) * CELL_WIDTH, y, (column + width - first) * CELL_WIDTH, CELL_HEIGHT, MARKED_COLOR);
        }
        if (place == cursor && column >= left) {
            paint_fill(x, y, 2, CELL_HEIGHT, PAINT_CHOSEN);
        }
        if (is_end) {
            return;
        }
        uint8_t letter = buffer_text[place];
        if (column >= left && letter != ' ' && letter != '\t') {
            // the font doesn't have letters outside ASCII
            char shown[2] = { letter < ' ' || letter == 127 ? '.' : letter < 127 ? letter : '?', '\0' };

            paint_text(x, y, shown, PAINT_TEXT);
        }
        column += width;
        place = next_letter(place);
    }
}

static void draw_buttons() {
    const struct { const char* text; int key; bool is_enabled; } buttons[] = {
        { "New", KEY_NEW, true },
        { "Open", KEY_OPEN, true },
        { "Save", KEY_SAVE, !buffer_is_saved() || path[0] == '\0' },
        { "Save as", KEY_SAVE_AS, true },
        { "Undo", KEY_UNDO, buffer_can_undo() },
        { "Redo", KEY_REDO, buffer_can_redo() },
        { "Cut", KEY_CUT, is_marked() },
        { "Copy", KEY_COPY, is_marked() },
        { "Paste", KEY_PASTE, clipboard_get(CLIPBOARD_TEXT, NULL, 0) > 0 },
        { "Find", KEY_FIND, true },
    };
    int column = 0;

    for (size_t i = 0; i < sizeof(buttons) / sizeof(buttons[0]); i++) {
        if (column + (int) strlen(buttons[i].text) + 2 <= window_columns) { // the others only have keys
            column = paint_button(column, 0, buttons[i].text, buttons[i].key, buttons[i].is_enabled);
        }
    }
}

static void draw_bar() {
    int column = window_columns - BAR_COLUMNS;
    int height = rows_shown() * CELL_HEIGHT;
    int thumb = height * rows_shown() / (buffer_lines + rows_shown());
    int last = buffer_lines > 1 ? buffer_lines - 1 : 1;

    thumb = thumb > CELL_HEIGHT ? thumb : CELL_HEIGHT;
    paint_fill(column * CELL_WIDTH, TOP_ROWS * CELL_HEIGHT, BAR_COLUMNS * CELL_WIDTH, height, 0xE0E0E0);
    paint_box(column * CELL_WIDTH, TOP_ROWS * CELL_HEIGHT + (int) ((int64_t) (height - thumb) * top_line / last), BAR_COLUMNS * CELL_WIDTH, thumb, false);
    paint_spot(column, TOP_ROWS, BAR_COLUMNS, rows_shown(), KEY_TRACK);
}

static void draw_bottom() {
    char text[PATH_SIZE + 120] = "";
    char where[60] = "";
    int y = (window_rows - 1) * CELL_HEIGHT;

    add_text(where, sizeof(where), "Line ");
    add_number(where, sizeof(where), cursor_line + 1);
    add_text(where, sizeof(where), " of ");
    add_number(where, sizeof(where), buffer_lines);
    add_text(where, sizeof(where), ", column ");
    add_number(where, sizeof(where), column_of(cursor) + 1);
    int column = window_columns - (int) strlen(where) - 1;

    add_text(text, sizeof(text), text_name());
    add_text(text, sizeof(text), buffer_is_saved() ? "" : " *");
    add_text(text, sizeof(text), message[0] != '\0' ? "  " : "");
    add_text(text, sizeof(text), message);
    paint_text_in(CELL_WIDTH, y, (column - 2) * CELL_WIDTH, text, PAINT_TEXT);
    paint_text(column * CELL_WIDTH, y, where, PAINT_TEXT);
}

static void draw() {
    size_t place = top;

    paint_forget_spots();
    paint_fill(0, 0, paint_width, paint_height, PAINT_FACE);
    draw_buttons();
    paint_fill(0, TOP_ROWS * CELL_HEIGHT, paint_width, rows_shown() * CELL_HEIGHT, PAINT_LIGHT);
    for (int row = 0; row < rows_shown(); row++) {
        draw_line(place, TOP_ROWS + row);
        place = line_end(place);
        if (place == buffer_size) {
            break;
        }
        place = next_letter(place);
    }
    paint_spot(0, TOP_ROWS, window_columns - BAR_COLUMNS, rows_shown(), KEY_TEXT);
    draw_bar();
    draw_bottom();
}

// ---- The mouse and keys ----

static void click_track(int row) {
    int line = (int) ((int64_t) (row - TOP_ROWS) * (buffer_lines - 1) / (rows_shown() > 1 ? rows_shown() - 1 : 1));

    scroll(line - top_line);
}

static void click_text(struct Click click) {
    size_t place = place_at(click.column, click.row);

    if (!click.is_double) {
        move_to(place, key_is_down(KEY_SHIFT));
        return;
    }
    size_t end = place;
    while (place > 0 && is_word_letter(letter_before(place))) {
        place = letter_before(place);
    }
    while (is_word_letter(end)) {
        end = next_letter(end);
    }
    move_to(place, false);
    move_to(end, true);
}

static void move_held() {
    struct Click click = window_last_click();

    if (held_key == KEY_TRACK) {
        click_track(click.row < TOP_ROWS ? TOP_ROWS : click.row);
    } else if (held_key == KEY_TEXT) {
        int last = TOP_ROWS + rows_shown() - 1;

        scroll(click.row < TOP_ROWS ? -1 : click.row > last ? 1 : 0);
        move_to(place_at(click.column, click.row < TOP_ROWS ? TOP_ROWS : click.row > last ? last : click.row), true);
    }
}

// Also says if the window may close.
static void ask_for_keys() {
    static bool was_saved;
    static bool was_asked = false;

    if (!was_asked || was_saved != buffer_is_saved()) {
        was_asked = true;
        was_saved = buffer_is_saved();
        window_ask_for(ASK_CONTROL_KEYS | ASK_WHEEL | ASK_DROPS | ASK_HELD | (was_saved ? 0 : ASK_CLOSE));
    }
}

static void handle_key(int key) {
    bool is_shift = key_is_down(KEY_SHIFT);
    bool is_control = key_is_down(KEY_CTRL);

    switch (key) {
        case KEY_CHANGED:
            if (!paint_start()) {
                exit(1);
            }
            return;
        case KEY_ASK_CLOSE:
            if (ask_to_save()) {
                exit(0);
            }
            return;
        case KEY_NEW: case CONTROL('n'):
            if (ask_to_save()) {
                path[0] = '\0';
                buffer_start();
                start_text();
            }
            return;
        case KEY_OPEN: case CONTROL('o'): ask_to_open(); return;
        case KEY_DROP: open_dropped(); return;
        case KEY_SAVE: case CONTROL('s'): save(); return;
        case KEY_SAVE_AS: save_as(); return;
        case KEY_UNDO: case CONTROL('z'): undo(false); return;
        case KEY_REDO: case CONTROL('y'): undo(true); return;
        case KEY_CUT: case CONTROL('x'): copy(true); return;
        case KEY_COPY: case CONTROL('c'): copy(false); return;
        case KEY_PASTE: case CONTROL('v'): paste(); return;
        case KEY_FIND: case CONTROL('f'): find(); return;
        case CONTROL('g'): find_next(); return;
        case CONTROL('a'):
            move_to(0, false);
            move_to(buffer_size, true);
            return;
        case KEY_ESCAPE: move_to(cursor, false); return;
        case KEY_LEFT: move_sideways(-1, is_control, is_shift); return;
        case KEY_RIGHT: move_sideways(1, is_control, is_shift); return;
        case KEY_UP: move_lines(-1, is_shift); return;
        case KEY_DOWN: move_lines(1, is_shift); return;
        case KEY_PAGE_UP: move_lines(-rows_shown() + 1, is_shift); return;
        case KEY_PAGE_DOWN: move_lines(rows_shown() - 1, is_shift); return;
        case KEY_HOME: move_to(is_control ? 0 : line_start(cursor), is_shift); return;
        case KEY_END: move_to(is_control ? buffer_size : line_end(cursor), is_shift); return;
        case KEY_DELETE: erase(false); return;
        case '\b': erase(true); return;
        case '\n': add_line(); return;
    }
    if ((key >= ' ' && key < 127) || key == '\t') {
        char letter = key;

        add(&letter, 1);
    }
}

// The mouse can look at another part, without moving the cursor. Returns true if it did.
static bool handle_mouse(int key) {
    switch (key) {
        case KEY_TEXT:
            held_key = key;
            click_text(window_last_click());
            return true;
        case KEY_TRACK:
            held_key = key;
            click_track(window_last_click().row);
            return true;
        case KEY_HELD: move_held(); return true;
        case KEY_LET_GO: return true;
        case KEY_WHEEL_UP: scroll(-WHEEL_LINES); return true;
        case KEY_WHEEL_DOWN: scroll(WHEEL_LINES); return true;
        case PAINT_NOTHING: held_key = 0; return true;
    }
    return false;
}

int main(int argc, char** argv) {
    int width;
    int height;

    if (!desktop_get_size(&width, &height) || !window_start() || !window_ask_for(ASK_CONTROL_KEYS)) {
        print("The editor only works on the desktop. To start it, type: desktop\n");
        return 1;
    }
    // Everything that is drawn, for a window as big as the screen. From then on, only the text needs more
    // memory, so that it is always in one piece.
    if (room_take((size_t) width * height * sizeof(uint32_t)) == NULL || !paint_start() || !buffer_start()) {
        print("There isn't enough memory.\n");
        return 1;
    }
    dialog_start(draw);
    start_text();
    if (argc > 1) {
        open_text(argv[1]);
    }
    while (true) {
        ask_for_keys();
        draw();
        paint_show();

        int key = paint_read_key();
        if (key != KEY_CHANGED) {
            message[0] = '\0';
        }
        if (!handle_mouse(key)) {
            held_key = 0;
            handle_key(key);
            show_cursor();
        }
    }
}
