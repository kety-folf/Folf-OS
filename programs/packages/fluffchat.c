#include "../lib/clipboard.h"
#include "connect.h"
#include "date.h"
#include "dialog.h"
#include "fluffchat/message.h"
#include "settings_file.h"
#include "words.h"

// Fluffchat: chat with everyone on a Fluffchat server, also those with the Python version
// (https://github.com/kety-folf/fluffchat-client). "chat" is another program, without a server.

#define KEY_SEND 1000
#define KEY_CONNECT 1001
#define KEY_ENTRY 1002
#define KEY_PASTE 22 // Ctrl+V

#define PORT 5002
#define TITLE "Fluffchat"
#define SETTINGS_NAME "fluffchat.txt"
#define SERVER_SETTING "server"
#define NAME_SETTING "name"
#define KEY_SETTING "key:" // and then the server, because each can have its own
#define SERVER_SIZE 100

#define BACK_COLOR 0x36393F // like the Python version
#define ENTRY_COLOR 0x40444B
#define TEXT_COLOR 0xFFFFFF
#define WEAK_COLOR 0xA0A4AA

#define TOP_ROWS 2
#define BOTTOM_ROWS 2
#define SEND_COLUMNS 6 // the button
#define WHEEL_ROWS 3

#define NUM_LINES 300 // what is remembered
#define LINE_SIZE (MESSAGE_PLAIN_SIZE + 1)
#define ARRIVED_SIZE (8 * MESSAGE_SIZE)
#define LOOK_TIME 50 // look if something arrived this often (ms)
#define WAIT_FOR_REST 1000 // for the rest of a message (ms)

static char server[SERVER_SIZE];
static char name[MESSAGE_NAME_SIZE];
static char key_text[MESSAGE_KEY_SIZE];
static int connection = -1;

static char lines[NUM_LINES][LINE_SIZE]; // used in a circle
static int num_lines;
static int first_line;
static int rows_up; // how far up someone is looking. 0 always shows the newest.

static char entry[MESSAGE_TEXT_SIZE];
static size_t cursor;

static uint8_t arrived[ARRIVED_SIZE];
static size_t num_arrived;
static uint64_t arrived_at; // when the last of it came

// ---- Lines ----

static const char* get_line(int number) {
    return lines[(first_line + number) % NUM_LINES];
}

// How much of a text fits in one row. Breaks it between words if that is possible.
static int row_length(const char* text) {
    int room = window_columns > 3 ? window_columns - 2 : 1;
    int length = strlen(text);

    if (length <= room) {
        return length;
    }
    for (int i = room; i > room / 2; i--) {
        if (text[i] == ' ') {
            return i;
        }
    }
    return room;
}

static const char* next_row(const char* text) {
    text += row_length(text);
    return *text == ' ' ? text + 1 : text;
}

static int count_rows(const char* text) {
    int count = 1;

    while (*(text = next_row(text)) != '\0') {
        count++;
    }
    return count;
}

static int rows_shown() {
    return window_rows - TOP_ROWS - BOTTOM_ROWS;
}

static void scroll(int rows) {
    int most = -rows_shown();

    for (int i = 0; i < num_lines; i++) {
        most += count_rows(get_line(i));
    }
    rows_up += rows;
    rows_up = rows_up < most ? rows_up : most;
    rows_up = rows_up > 0 ? rows_up : 0;
}

static void add_line(const char* text) {
    if (num_lines == NUM_LINES) {
        first_line = (first_line + 1) % NUM_LINES; // forget the oldest
        num_lines--;
    }
    char* line = lines[(first_line + num_lines++) % NUM_LINES];
    line[0] = '\0';
    add_text(line, LINE_SIZE, text);
    scroll(rows_up > 0 ? count_rows(line) : 0); // what someone is reading stays where it is
}

// ---- The window ----

static void draw_lines() {
    int row = rows_shown() + rows_up; // after the last one

    for (int i = num_lines - 1; i >= 0 && row > 0; i--) {
        const char* text = get_line(i);

        row -= count_rows(text);
        for (int at = row; *text != '\0'; at++, text = next_row(text)) {
            if (at >= 0 && at < rows_shown()) {
                char shown[LINE_SIZE];
                int length = row_length(text);

                memcpy(shown, text, length);
                shown[length] = '\0';
                paint_text(CELL_WIDTH, (TOP_ROWS + at) * CELL_HEIGHT, shown, TEXT_COLOR);
            }
        }
    }
}

static int entry_columns() {
    return window_columns - SEND_COLUMNS - 4;
}

// The first letter of the entry that is shown
static size_t entry_start() {
    size_t room = entry_columns() > 1 ? entry_columns() : 1;

    return cursor >= room ? cursor - room + 1 : 0;
}

static void draw_entry() {
    int row = window_rows - BOTTOM_ROWS;
    int y = row * CELL_HEIGHT + 4;
    int width = (entry_columns() + 1) * CELL_WIDTH;

    paint_fill(CELL_WIDTH, y, width, 24, ENTRY_COLOR);
    if (entry[0] == '\0') {
        paint_text_in(CELL_WIDTH + 8, y + 4, width - 12, "Type message here", WEAK_COLOR);
    }
    for (int i = 0; i < entry_columns() && entry_start() + i < strlen(entry); i++) {
        char letter[2] = { entry[entry_start() + i], '\0' };

        paint_text(CELL_WIDTH + 4 + i * CELL_WIDTH, y + 4, letter, TEXT_COLOR);
    }
    paint_fill(CELL_WIDTH + 4 + (int) (cursor - entry_start()) * CELL_WIDTH, y + 3, 2, 18, TEXT_COLOR);
    paint_spot(1, row, entry_columns() + 1, BOTTOM_ROWS, KEY_ENTRY);
    paint_button(window_columns - SEND_COLUMNS - 1, row, "Send", KEY_SEND, connection >= 0);
}

static void draw() {
    const char* button = connection >= 0 ? "Change" : "Connect";
    int column = window_columns - (int) strlen(button) - 3;
    char status[SERVER_SIZE + MESSAGE_NAME_SIZE + 40] = TITLE;

    if (connection >= 0) {
        add_text(status, sizeof(status), "  ");
        add_text(status, sizeof(status), name);
        add_text(status, sizeof(status), " on ");
        add_text(status, sizeof(status), server);
    } else {
        add_text(status, sizeof(status), "  not connected");
    }
    paint_forget_spots();
    paint_fill(0, 0, paint_width, paint_height, BACK_COLOR);
    draw_lines();
    paint_text_in(CELL_WIDTH, 8, (column - 2) * CELL_WIDTH, status, TEXT_COLOR);
    paint_button(column, 0, button, KEY_CONNECT, true);
    draw_entry();
}

// ---- The server ----

static void disconnect() {
    if (connection >= 0) {
        file_close(connection);
    }
    connection = -1;
    num_arrived = 0;
}

static void remove_spaces(char* text) {
    size_t length = 0;

    for (const char* from = text; *from != '\0'; from++) {
        if (*from != ' ') {
            text[length++] = *from;
        }
    }
    text[length] = '\0';
}

static void key_setting(char* setting, size_t size, const char* of_server) {
    setting[0] = '\0';
    add_text(setting, size, KEY_SETTING);
    add_text(setting, size, of_server);
}

// The key from last time, or the usual one
static void find_key(const char* of_server, char found[MESSAGE_KEY_SIZE]) {
    static struct SettingsFile file;
    char setting[SERVER_SIZE + 10];

    key_setting(setting, sizeof(setting), of_server);
    if (!settings_open_own(&file, SETTINGS_NAME) || !settings_get(&file, setting, found, MESSAGE_KEY_SIZE)
        || strlen(found) < MESSAGE_KEY_MIN) {
        found[0] = '\0';
        add_text(found, MESSAGE_KEY_SIZE, MESSAGE_USUAL_KEY);
    }
}

static bool ask_key(char key[MESSAGE_KEY_SIZE]) {
    while (dialog_ask_about("Connect", "The key of this server. Everyone there needs the same one, so ask who runs it.", key, MESSAGE_KEY_SIZE)) {
        if (strlen(key) >= MESSAGE_KEY_MIN) {
            return true;
        }
        dialog_tell("Connect", "A key needs at least 4 letters.");
    }
    return false;
}

// False if they don't want to.
static bool ask_who() {
    char new_key[MESSAGE_KEY_SIZE];
    char new_server[SERVER_SIZE];
    char new_name[MESSAGE_NAME_SIZE];

    memcpy(new_server, server, sizeof(server));
    memcpy(new_name, name, sizeof(name));
    if (!dialog_ask_about("Connect", "Which Fluffchat server? Type its name or address, like 192.168.1.2", new_server, sizeof(new_server))) {
        return false;
    }
    remove_spaces(new_server);
    if (new_server[0] == '\0' || !dialog_ask_about("Connect", "What is your name? Everyone there will see it.", new_name, sizeof(new_name))) {
        return false;
    }
    find_key(new_server, new_key);
    if (!ask_key(new_key)) {
        return false;
    }
    memcpy(server, new_server, sizeof(server));
    memcpy(name, new_name, sizeof(name));
    memcpy(key_text, new_key, sizeof(key_text));
    return true;
}

static bool is_usual_key() {
    return strcmp(key_text, MESSAGE_USUAL_KEY) == 0;
}

static void remember() {
    static struct SettingsFile file;
    char setting[SERVER_SIZE + 10];
    char saved[MESSAGE_KEY_SIZE] = "";

    key_setting(setting, sizeof(setting), server);
    if (settings_open_own(&file, SETTINGS_NAME)) {
        settings_set(&file, SERVER_SETTING, server);
        settings_set(&file, NAME_SETTING, name);
        settings_set(&file, setting, is_usual_key() ? NULL : key_text);
        if (settings_save(&file)) {
            settings_get(&file, setting, saved, sizeof(saved));
        }
    }
    if (!is_usual_key() && strcmp(saved, key_text) != 0) {
        add_line("The key couldn't be saved, so you have to type it again next time.");
    }
}

static const char* connect_problem(int problem) {
    switch (problem) { // from net.h and open_files.h in the kernel
        case -101: return "there is no network card";
        case -102: return "the network cable isn't connected";
        case -103: return "this computer has no network address";
        case -104: case -105: case -106: return "no computer with that name was found";
        case -107: case -108: return "it doesn't answer";
        case -110: return "no Fluffchat server is running there";
        default: return "it didn't work";
    }
}

static void try_to_connect() {
    char text[SERVER_SIZE + 100] = "Connecting to ";

    disconnect();
    message_start(key_text);
    add_text(text, sizeof(text), server);
    add_text(text, sizeof(text), "...");
    add_line(text);
    draw();
    paint_show();
    connection = connect_to(server, PORT);
    if (connection >= 0) {
        add_line(is_usual_key() ? "Connected with the usual key. Messages aren't private: everyone has that key."
            : "Connected with this server's own key.");
        remember();
        return;
    }
    text[0] = '\0';
    add_text(text, sizeof(text), "Couldn't connect: ");
    add_text(text, sizeof(text), connect_problem(connection));
    add_line(text);
    connection = -1;
}

static void lost_connection() {
    disconnect();
    add_line("The connection to the server is gone. Click Connect to try again.");
}

static void show_arrived(bool is_over) {
    static char text[ARRIVED_SIZE];
    size_t place = 0;

    while (place < num_arrived) {
        size_t used = message_open(arrived + place, num_arrived - place, text);

        if (used == 0) {
            break;
        }
        char line[LINE_SIZE];
        message_show(text, line, sizeof(line));
        add_line(line);
        place += used;
    }
    if (place < num_arrived && (is_over || num_arrived - place >= MESSAGE_SIZE)) {
        add_line("(Something arrived that can't be read. Maybe it has another key: click Change.)");
        place = num_arrived;
    }
    num_arrived -= place;
    memmove(arrived, arrived + place, num_arrived);
}

// Returns true if there is something new to show.
static bool look_for_messages() {
    if (connection < 0) {
        return false;
    }
    if (file_can_read(connection)) {
        int64_t size = file_read(connection, arrived + num_arrived, sizeof(arrived) - num_arrived);

        if (size <= 0) {
            lost_connection();
            return true;
        }
        num_arrived += size;
        arrived_at = time_ms();
        show_arrived(false);
        return true;
    }
    if (num_arrived > 0 && time_ms() - arrived_at >= WAIT_FOR_REST) {
        show_arrived(true);
        return true;
    }
    return false;
}

static void add_two_digits(char* text, size_t size, uint32_t number) {
    add_text(text, size, number < 10 ? "0" : "");
    add_number(text, size, number);
}

// The server sends it back to everyone, so it is shown when it arrives.
static void send() {
    uint8_t message[MESSAGE_SIZE];
    char when[MESSAGE_DATE_SIZE] = "";
    struct Date date;

    if (entry[0] == '\0' || connection < 0) {
        return;
    }
    if (date_now(&date)) { // and otherwise it goes without
        add_two_digits(when, sizeof(when), date.day);
        add_text(when, sizeof(when), "/");
        add_two_digits(when, sizeof(when), date.month);
        add_text(when, sizeof(when), "/");
        add_number(when, sizeof(when), date.year);
        add_text(when, sizeof(when), " ");
        add_two_digits(when, sizeof(when), date.hour);
        add_text(when, sizeof(when), ":");
        add_two_digits(when, sizeof(when), date.minute);
    }
    size_t size = message_make(message, when, name, entry);
    if (file_write(connection, message, size) != (int64_t) size) {
        lost_connection(); // what they typed stays there
        return;
    }
    entry[0] = '\0';
    cursor = 0;
    rows_up = 0;
}

// ---- Keys ----

static void type(char letter) {
    size_t length = strlen(entry);

    if (length + 1 < sizeof(entry)) {
        memmove(entry + cursor + 1, entry + cursor, length - cursor + 1);
        entry[cursor++] = letter;
    }
}

static void paste() {
    static char copied[MESSAGE_TEXT_SIZE];
    int64_t size = clipboard_get(CLIPBOARD_TEXT, copied, sizeof(copied));

    size = size < (int64_t) sizeof(copied) ? size : (int64_t) sizeof(copied);
    for (int64_t i = 0; i < size; i++) {
        if (copied[i] >= ' ' && copied[i] < 127) {
            type(copied[i]);
        } else if (copied[i] == '\n' || copied[i] == '\t') {
            type(' ');
        }
    }
}

static void erase(size_t place) {
    size_t length = strlen(entry);

    if (place < length) {
        memmove(entry + place, entry + place + 1, length - place);
        cursor = place;
    }
}

static void click_entry() {
    size_t place = entry_start() + window_last_click().column - 1;

    cursor = place < strlen(entry) ? place : strlen(entry);
}

static void handle_key(int key) {
    switch (key) {
        case KEY_CHANGED:
            if (!paint_start()) {
                exit(1);
            }
            scroll(0);
            return;
        case KEY_CONNECT:
            if (ask_who()) {
                try_to_connect();
            }
            return;
        case '\n': case KEY_SEND: send(); return;
        case KEY_ENTRY: click_entry(); return;
        case KEY_PASTE: paste(); return;
        case KEY_UP: scroll(1); return;
        case KEY_DOWN: scroll(-1); return;
        case KEY_WHEEL_UP: scroll(WHEEL_ROWS); return;
        case KEY_WHEEL_DOWN: scroll(-WHEEL_ROWS); return;
        case KEY_PAGE_UP: scroll(rows_shown() - 1); return;
        case KEY_PAGE_DOWN: scroll(-rows_shown() + 1); return;
        case KEY_LEFT: cursor -= cursor > 0; return;
        case KEY_RIGHT: cursor += cursor < strlen(entry); return;
        case KEY_HOME: cursor = 0; return;
        case KEY_END: cursor = strlen(entry); return;
        case KEY_DELETE: erase(cursor); return;
        case '\b':
            if (cursor > 0) {
                erase(cursor - 1);
            }
            return;
    }
    if (key >= ' ' && key < 127) {
        type(key);
    }
}

// From the command line, or from last time
static void find_settings(int argc, char** argv) {
    static struct SettingsFile file;

    if (settings_open_own(&file, SETTINGS_NAME)) {
        settings_get(&file, SERVER_SETTING, server, sizeof(server));
        settings_get(&file, NAME_SETTING, name, sizeof(name));
    }
    if (argc > 1) {
        server[0] = '\0';
        add_text(server, sizeof(server), argv[1]);
    }
    if (argc > 2) {
        name[0] = '\0';
        add_text(name, sizeof(name), argv[2]);
    }
    find_key(server, key_text);
}

int main(int argc, char** argv) {
    int width;
    int height;

    if (!desktop_get_size(&width, &height) || !window_start() || !window_ask_for(ASK_CONTROL_KEYS | ASK_WHEEL)) {
        print("Fluffchat only works on the desktop of Folf-OS 2.8 or newer. To start it, type: desktop\n");
        return 1;
    }
    if (!paint_start()) {
        print("There isn't enough memory.\n");
        return 1;
    }
    dialog_start(draw);
    find_settings(argc, argv);
    if ((server[0] != '\0' && name[0] != '\0') || ask_who()) {
        try_to_connect();
    }

    while (true) {
        draw();
        paint_show();

        int key;
        do {
            key = paint_read_key_within(LOOK_TIME);
        } while (!look_for_messages() && key == 0);
        handle_key(key);
    }
}
