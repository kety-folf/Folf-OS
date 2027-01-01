#include "shell.h"
#include "download_command.h"
#include "drives.h"
#include "debug_commands.h"
#include "desktop.h"
#include "input.h"
#include "keyboard.h"
#include "network_commands.h"
#include "open_files.h"
#include "location.h"
#include "login.h"
#include "package_command.h"
#include "permissions.h"
#include "power.h"
#include "print.h"
#include "program.h"
#include "string.h"
#include "system_update.h"

#define LINE_SIZE 256
#define LINES_PER_PAGE 23

// Take the next word from a line. Names with spaces can be in "quotes".
static bool next_word(char** line, char** word) {
    char* position = *line;
    char end = ' ';

    while (*position == ' ') {
        position++;
    }
    if (*position == '\0') {
        *line = position;
        return false;
    }
    if (*position == '"') {
        end = '"';
        position++;
    }

    *word = position;
    while (*position != '\0' && *position != end) {
        position++;
    }
    if (*position != '\0') {
        *position++ = '\0';
    }

    *line = position;
    return true;
}

static void print_error(const char* name, const char* message) {
    print_set_color(PRINT_COLOR_LIGHT_RED, PRINT_COLOR_BLACK);
    print_str(name);
    print_str(name[0] != '\0' && name[strlen(name) - 1] == ':' ? " " : ": ");
    print_str(message);
    print_newline();
    print_set_color(PRINT_COLOR_WHITE, PRINT_COLOR_BLACK);
}

static bool check(const char* name, enum FatResult result) {
    if (result != FAT_OK) {
        print_error(name, fat_error(result));
    }

    return result == FAT_OK;
}

static bool find_location(const char* text, struct Location* location, enum Access access) {
    const char* problem = location_find(text, location);

    if (problem != NULL) {
        print_error(text, problem);
        return false;
    }

    return check(text, permissions_check(location, access));
}

static bool find_entry(const char* text, struct Location* location, struct FatEntry* entry, enum Access access) {
    return find_location(text, location, access) && check(text, fat_find(&location->drive->volume, location->path, entry));
}

// Programs in the background may be using a file.
static bool check_unused(const char* text, const struct Location* location, const struct FatEntry* entry) {
    if (open_files_is_used(location, entry)) {
        print_error(text, "a program is using this file");
        return false;
    }

    return true;
}

static void print_padding(size_t used, size_t width) {
    do {
        print_char(' ');
        used++;
    } while (used < width);
}

static size_t count_digits(uint64_t number) {
    size_t digits = 1;

    while (number >= 10) {
        number /= 10;
        digits++;
    }

    return digits;
}

// ---- Commands ----
// Each gets the words after its name, or NULL for words that weren't typed.

static void command_help(char* unused1, char* unused2);

static void command_ls(char* path, char* unused) {
    (void) unused;
    struct Location location;
    struct FatEntry entry;
    uint32_t index = 0;
    enum FatResult result;

    if (path == NULL) {
        path = ".";
    }
    if (!find_entry(path, &location, &entry, ACCESS_READ)) {
        return;
    }
    if (!entry.is_folder) {
        print_error(path, fat_error(FAT_NOT_A_FOLDER));
        return;
    }

    uint32_t folder = entry.cluster;
    int count = 0;
    while ((result = fat_next_entry(&location.drive->volume, folder, &index, &entry)) == FAT_OK) {
        if (entry.is_folder) {
            print_str("  <folder>");
        } else {
            print_padding(count_digits(entry.size), 10);
            print_number(entry.size);
        }
        print_str("  ");
        print_str(entry.name);
        print_newline();
        count++;
    }

    if (result != FAT_NOT_FOUND) {
        check(path, result);
    } else if (count == 0) {
        print_str("(empty)\n");
    }
}

static void command_cat(char* path, char* unused) {
    (void) unused;
    struct Location location;
    struct FatEntry entry;
    struct FatFile file;
    uint8_t data[SECTOR_SIZE];
    uint32_t length;
    int line = 0;
    int column = 0;

    if (!find_entry(path, &location, &entry, ACCESS_READ)) {
        return;
    }
    if (entry.is_folder) {
        print_error(path, fat_error(FAT_IS_A_FOLDER));
        return;
    }

    fat_open(&location.drive->volume, &entry, &file);
    while (check(path, fat_read(&file, data, &length)) && length > 0) {
        for (uint32_t i = 0; i < length; i++) {
            if (data[i] == '\r') {
                continue;
            }

            if (data[i] == '\n') {
                print_newline();
                line++;
                column = 0;
            } else {
                print_char(data[i] == '\t' ? ' ' : data[i] >= ' ' && data[i] < 127 ? data[i] : '.');
                if (++column == 80) {
                    line++;
                    column = 0;
                }
            }

            if (line == LINES_PER_PAGE) {
                print_str("-- any key for more, q to stop --");
                char key = keyboard_read_char();
                print_newline();
                if (key == 'q') {
                    return;
                }
                line = 0;
                column = 0;
            }
        }
    }

    if (column > 0) {
        print_newline();
    }
}

static void command_write(char* path, char* text) {
    struct Location location;
    struct FatFile file;
    uint8_t data[SECTOR_SIZE];
    size_t length = strlen(text);

    if (!find_location(path, &location, ACCESS_WRITE)) {
        return;
    }

    struct FatVolume* volume = &location.drive->volume;
    if (!check(path, fat_can_create(volume, location.path))) {
        return;
    }

    memcpy(data, text, length); // a typed line always fits in one sector
    data[length++] = '\n';

    fat_create(volume, &file);
    enum FatResult result = fat_write(&file, data, length);
    if (result == FAT_OK) {
        result = fat_finish(&file, location.path);
    }
    if (result != FAT_OK) {
        fat_cancel(&file);
    }
    check(path, result);
}

static void command_rm(char* path, char* unused) {
    (void) unused;
    struct Location location;
    struct FatEntry entry;

    if (find_entry(path, &location, &entry, ACCESS_WRITE)) {
        // The current folder must always exist. (The folders above it can't be
        // deleted anyway, because they aren't empty.)
        struct FatEntry here;
        if (entry.is_folder && location.drive == location_current()->drive
            && fat_find(&location_current()->drive->volume, location_current()->path, &here) == FAT_OK
            && here.cluster == entry.cluster) {
            print_error(path, "you are in this folder");
            return;
        }

        if (check_unused(path, &location, &entry)) {
            check(path, fat_remove(&location.drive->volume, &entry));
        }
    }
}

static void command_mkdir(char* path, char* unused) {
    (void) unused;
    struct Location location;

    if (find_location(path, &location, ACCESS_WRITE)) {
        check(path, fat_make_folder(&location.drive->volume, location.path));
    }
}

static void command_cd(char* path, char* unused) {
    (void) unused;
    struct Location location;
    struct FatEntry entry;

    if (find_entry(path, &location, &entry, ACCESS_READ)) {
        if (entry.is_folder) {
            *location_current() = location;
        } else {
            print_error(path, fat_error(FAT_NOT_A_FOLDER));
        }
    }
}

// Copy a file. If anything goes wrong, nothing is left at the new place.
static bool copy(const char* from, const char* to, struct Location* source, struct FatEntry* entry) {
    struct Location target;
    struct FatEntry folder;
    struct FatFile input;
    struct FatFile output;
    uint8_t data[SECTOR_SIZE];
    uint32_t length;

    if (!find_entry(from, source, entry, ACCESS_READ)) {
        return false;
    }
    if (entry->is_folder) {
        print_error(from, "is a folder; only files can be copied");
        return false;
    }

    // where it really goes is checked below
    const char* problem = location_find(to, &target);
    if (problem != NULL) {
        print_error(to, problem);
        return false;
    }

    // copying to a folder or drive keeps the file's name
    struct FatVolume* volume = &target.drive->volume;
    if (fat_find(volume, target.path, &folder) == FAT_OK && folder.is_folder) {
        if (!location_add(target.path, entry->name, strlen(entry->name))) {
            print_error(to, "path is too long");
            return false;
        }
    }
    if (!check(target.path, permissions_check(&target, ACCESS_WRITE)) || !check(target.path, fat_can_create(volume, target.path))) {
        return false;
    }

    fat_open(&source->drive->volume, entry, &input);
    fat_create(volume, &output);
    while (1) {
        enum FatResult result = fat_read(&input, data, &length);
        if (result != FAT_OK) {
            fat_cancel(&output);
            return check(from, result);
        }

        result = length > 0 ? fat_write(&output, data, length) : fat_finish(&output, target.path);
        if (result != FAT_OK) {
            fat_cancel(&output);
            return check(to, result);
        }

        if (length == 0) {
            return true;
        }
    }
}

static void command_cp(char* from, char* to) {
    struct Location source;
    struct FatEntry entry;

    if (copy(from, to, &source, &entry)) {
        print_str("Copied\n");
    }
}

static void command_mv(char* from, char* to) {
    struct Location source;
    struct FatEntry entry;

    if (!find_entry(from, &source, &entry, ACCESS_WRITE)) {
        return;
    }
    if (entry.is_read_only) {
        print_error(from, fat_error(FAT_READ_ONLY));
        return;
    }
    if (!check_unused(from, &source, &entry)) {
        return;
    }

    // Adding the copy never moves other entries, so this one is still valid.
    if (copy(from, to, &source, &entry) && check(from, fat_remove(&source.drive->volume, &entry))) {
        print_str("Moved\n");
    }
}

static void print_size(uint64_t num_sectors) {
    uint64_t megabytes = num_sectors / 2048;

    print_padding(count_digits(megabytes), 9);
    print_number(megabytes);
    print_str(" MB  ");
}

static void command_drives(char* unused1, char* unused2) {
    (void) unused1;
    (void) unused2;

    for (int i = 0; i < drives_count(); i++) {
        struct Drive* drive = drives_get(i);
        struct FatVolume* volume = &drive->volume;

        print_str(drive->name);
        print_str(":");
        print_size((uint64_t) volume->num_clusters * volume->sectors_per_cluster);
        print_str(volume->is_fat32 ? "FAT32  " : "FAT16  ");
        print_str(volume->device->name);
        print_newline();
    }

    // show disks we can't use, so it's clear they were seen
    for (int i = 0; i < drives_disk_count(); i++) {
        struct BlockDevice* disk = drives_get_disk(i);
        bool is_used = false;

        for (int j = 0; j < drives_count(); j++) {
            is_used |= drives_get(j)->volume.device == disk;
        }
        if (!is_used) {
            print_str("-   ");
            print_size(disk->num_sectors);
            print_str("no FAT partition: ");
            print_str(disk->name);
            print_newline();
        }
    }
}

static void command_clear(char* unused1, char* unused2) {
    (void) unused1;
    (void) unused2;
    print_clear();
}

static bool is_logged_out = false;

static void command_logout(char* unused1, char* unused2) {
    (void) unused1;
    (void) unused2;

    if (permissions_is_portable()) {
        print_str("There is nobody to log out in portable mode.\n");
        return;
    }
    // or they would keep this person's permissions
    program_stop_all();
    is_logged_out = true;
}

static void command_reboot(char* unused1, char* unused2) {
    (void) unused1;
    (void) unused2;

    print_str("Files on ram: will be lost. Restart? (y/n) ");
    char key = keyboard_read_char();
    print_newline();
    if (key == 'y' || key == 'Y') {
        program_stop_all();
        power_reboot();
    }
}

struct Command {
    const char* name;
    const char* usage;
    const char* description;
    int min_words;
    void (*run)(char* first, char* second);
};

static const struct Command commands[] = {
    { "help", "", "show this list", 0, command_help },
    { "ls", "[folder]", "list files", 0, command_ls },
    { "cat", "<file>", "show a file", 1, command_cat },
    { "write", "<file> <text>", "make a text file", 2, command_write },
    { "rm", "<name>", "delete a file or empty folder", 1, command_rm },
    { "mkdir", "<folder>", "make a folder", 1, command_mkdir },
    { "cd", "<folder>", "go to a folder or drive, like hd0:", 1, command_cd },
    { "cp", "<file> <to>", "copy a file to a folder or drive", 2, command_cp },
    { "mv", "<file> <to>", "move a file to a folder or drive", 2, command_mv },
    { "desktop", "", "start the desktop, or go back to text", 0, command_desktop },
    { "tasks", "", "list running programs", 0, command_tasks },
    { "stop", "<number>", "stop a program", 1, command_stop },
    { "fg", "<number>", "bring a program to the foreground", 1, command_fg },
    { "whoami", "", "show who is logged in", 0, command_whoami },
    { "logout", "", "let someone else log in", 0, command_logout },
    { "passwd", "[name]", "change a password", 0, command_passwd },
    { "users", "", "list accounts", 0, command_users },
    { "adduser", "<name>", "make an account (admin only)", 1, command_adduser },
    { "deluser", "<name>", "delete an account (admin only)", 1, command_deluser },
    { "drives", "", "list drives", 0, command_drives },
    { "net", "", "show network settings", 0, command_net },
    { "ping", "<address>", "check a computer answers, like github.com", 1, command_ping },
    { "get", "<url> [file]", "download a file from the web", 1, command_get },
    { "pkg", "<what> [name]", "get more programs (type pkg to see how)", 0, command_pkg },
    { "update", "[back]", "get a newer Folf-OS, or the old one back", 0, command_update },
    { "hardware", "", "list PCI devices", 0, command_hardware },
    { "memory", "", "show how much memory is used", 0, command_memory },
    { "crash", "<how>", "test the crash screen", 0, command_crash },
    { "clear", "", "clear the screen", 0, command_clear },
    { "reboot", "", "restart the computer", 0, command_reboot },
};
#define NUM_COMMANDS (sizeof(commands) / sizeof(commands[0]))

static void command_help(char* unused1, char* unused2) {
    (void) unused1;
    (void) unused2;

    for (size_t i = 0; i < NUM_COMMANDS; i++) {
        if (i == LINES_PER_PAGE - 1) {
            print_str("-- any key for more --");
            keyboard_read_char();
            print_newline();
        }
        print_str(commands[i].name);
        print_padding(strlen(commands[i].name), 10);
        print_str(commands[i].usage);
        print_padding(strlen(commands[i].usage), 16);
        print_str(commands[i].description);
        print_newline();
    }
    print_str("\nTo run a program, type its name. To see them, type: ls /programs\n");
    print_str("Ctrl+C stops it. Ctrl+Z, or & after the name, runs it in the background.\n");
}

// Run a program with everything on the line as its arguments, in the background
// if the last one is &. False if there is no program with that name.
static bool run_program(char* line) {
    struct Location location;
    char* words[MAX_ARGUMENTS];
    int count = 0;
    bool is_background = false;

    while (count < MAX_ARGUMENTS && next_word(&line, &words[count])) {
        count++;
    }
    if (count > 1 && strcmp(words[count - 1], "&") == 0) {
        is_background = true;
        count--;
    }
    if (count == 0 || !program_find(words[0], &location)) {
        return false;
    }

    struct Task* task = program_start(&location, count, words);
    if (task != NULL && is_background) {
        task->is_background = true;
        program_print_background(task);
    } else if (task != NULL) {
        program_wait(task);
    }
    return true;
}

static void run_line(char* line) {
    char copy[LINE_SIZE]; // next_word changes the line
    char* name;
    char* words[2] = { NULL, NULL };
    int num_words = 0;

    memcpy(copy, line, LINE_SIZE);
    if (!next_word(&line, &name)) {
        return;
    }

    for (size_t i = 0; i < NUM_COMMANDS; i++) {
        const struct Command* command = &commands[i];

        if (!same_name(command->name, name)) {
            continue;
        }

        if (next_word(&line, &words[0])) {
            num_words++;
            if (command->run == command_write) {
                // the text is the whole rest of the line
                while (*line == ' ') {
                    line++;
                }
                words[1] = line;
                num_words += *line != '\0';
            } else if (next_word(&line, &words[1])) {
                num_words++;
            }
        }

        if (num_words < command->min_words) {
            print_str("Usage: ");
            print_str(command->name);
            print_char(' ');
            print_str(command->usage);
            print_newline();
            return;
        }

        command->run(words[0], words[1]);
        return;
    }

    if (!run_program(copy)) {
        print_error(name, "unknown command or program (type help for a list)");
    }
}

static void print_prompt() {
    program_report_ended();
    print_start_line();
    print_set_color(PRINT_COLOR_LIGHT_CYAN, PRINT_COLOR_BLACK);
    print_str(location_current()->drive->name);
    print_char(':');
    print_str(location_current()->path);
    print_str("> ");
    print_set_color(PRINT_COLOR_WHITE, PRINT_COLOR_BLACK);
}

void shell_idle() {
    if (program_has_ended()) {
        input_make_room();
    }
    input_idle();
}

void shell_run(struct Drive* start) {
    char line[LINE_SIZE];

    location_current()->drive = start;
    memcpy(location_current()->path, "/", 2);
    if (!permissions_is_portable()) {
        struct FatEntry entry;
        struct Location home = { .drive = start, .path = "/home" };

        location_add(home.path, permissions_user(), strlen(permissions_user()));
        if (fat_find(&start->volume, home.path, &entry) == FAT_OK && entry.is_folder) {
            *location_current() = home;
        }
    }

    is_logged_out = false;
    while (!is_logged_out) {
        input_read_command(line, LINE_SIZE, print_prompt);
        run_line(line);
    }
}
