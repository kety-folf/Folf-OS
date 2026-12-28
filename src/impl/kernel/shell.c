#include "shell.h"
#include "drives.h"
#include "debug_commands.h"
#include "input.h"
#include "keyboard.h"
#include "network_commands.h"
#include "power.h"
#include "print.h"
#include "string.h"

#define LINE_SIZE 256
#define PATH_SIZE 256
#define LINES_PER_PAGE 23

// A place on a drive. The path always starts with "/" and has no "." or "..".
struct Location {
    struct Drive* drive;
    char path[PATH_SIZE];
};

static struct Location current;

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

// Add one name to a path. "." does nothing and ".." goes up a folder.
static bool add_to_path(char path[PATH_SIZE], const char* name, size_t name_length) {
    size_t length = strlen(path);

    if (name_length == 0 || (name_length == 1 && name[0] == '.')) {
        return true;
    }

    if (name_length == 2 && name[0] == '.' && name[1] == '.') {
        while (length > 1 && path[length - 1] != '/') {
            length--;
        }
        if (length > 1) {
            length--; // the slash
        }
        path[length] = '\0';
        return true;
    }

    if (length + 1 + name_length >= PATH_SIZE) {
        return false;
    }
    if (length > 1) {
        path[length++] = '/';
    }
    memcpy(path + length, name, name_length);
    path[length + name_length] = '\0';
    return true;
}

// Turn what was typed ("notes.txt", "../a", "hd0:/games") into a location.
static bool find_location(const char* text, struct Location* location) {
    const char* rest = text;
    size_t colon = 0;

    while (text[colon] != '\0' && text[colon] != ':') {
        colon++;
    }

    *location = current;
    if (text[colon] == ':') {
        char name[8] = { 0 };

        if (colon < sizeof(name)) {
            memcpy(name, text, colon);
        }
        location->drive = drives_find(name);
        if (location->drive == NULL) {
            print_error(text, "no such drive (type drives to list them)");
            return false;
        }
        memcpy(location->path, "/", 2);
        rest = text + colon + 1;
    }

    if (*rest == '/') {
        memcpy(location->path, "/", 2);
    }

    while (*rest != '\0') {
        size_t length = 0;

        while (rest[length] != '\0' && rest[length] != '/') {
            length++;
        }
        if (!add_to_path(location->path, rest, length)) {
            print_error(text, "path is too long");
            return false;
        }
        rest += length;
        if (*rest == '/') {
            rest++;
        }
    }

    return true;
}

static bool find_entry(const char* text, struct Location* location, struct FatEntry* entry) {
    return find_location(text, location) && check(text, fat_find(&location->drive->volume, location->path, entry));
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
    if (!find_entry(path, &location, &entry)) {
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

    if (!find_entry(path, &location, &entry)) {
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

    if (!find_location(path, &location)) {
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

    if (find_entry(path, &location, &entry)) {
        // The current folder must always exist. (The folders above it can't be
        // deleted anyway, because they aren't empty.)
        struct FatEntry here;
        if (entry.is_folder && location.drive == current.drive
            && fat_find(&current.drive->volume, current.path, &here) == FAT_OK
            && here.cluster == entry.cluster) {
            print_error(path, "you are in this folder");
            return;
        }

        check(path, fat_remove(&location.drive->volume, &entry));
    }
}

static void command_mkdir(char* path, char* unused) {
    (void) unused;
    struct Location location;

    if (find_location(path, &location)) {
        check(path, fat_make_folder(&location.drive->volume, location.path));
    }
}

static void command_cd(char* path, char* unused) {
    (void) unused;
    struct Location location;
    struct FatEntry entry;

    if (find_entry(path, &location, &entry)) {
        if (entry.is_folder) {
            current = location;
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

    if (!find_entry(from, source, entry)) {
        return false;
    }
    if (entry->is_folder) {
        print_error(from, "is a folder; only files can be copied");
        return false;
    }
    if (!find_location(to, &target)) {
        return false;
    }

    // copying to a folder or drive keeps the file's name
    struct FatVolume* volume = &target.drive->volume;
    if (fat_find(volume, target.path, &folder) == FAT_OK && folder.is_folder) {
        if (!add_to_path(target.path, entry->name, strlen(entry->name))) {
            print_error(to, "path is too long");
            return false;
        }
    }
    if (!check(target.path, fat_can_create(volume, target.path))) {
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

    if (!find_entry(from, &source, &entry)) {
        return;
    }
    if (entry.is_read_only) {
        print_error(from, fat_error(FAT_READ_ONLY));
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

static void command_reboot(char* unused1, char* unused2) {
    (void) unused1;
    (void) unused2;

    print_str("Files on ram: will be lost. Restart? (y/n) ");
    char key = keyboard_read_char();
    print_newline();
    if (key == 'y' || key == 'Y') {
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
    { "drives", "", "list drives", 0, command_drives },
    { "net", "", "show network settings", 0, command_net },
    { "ping", "<address>", "check a computer answers, like github.com", 1, command_ping },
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
        print_str(commands[i].name);
        print_padding(strlen(commands[i].name), 10);
        print_str(commands[i].usage);
        print_padding(strlen(commands[i].usage), 16);
        print_str(commands[i].description);
        print_newline();
    }
}

static void run_line(char* line) {
    char* name;
    char* words[2] = { NULL, NULL };
    int num_words = 0;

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

    print_error(name, "unknown command (type help for a list)");
}

void shell_run(struct Drive* start) {
    char line[LINE_SIZE];

    current.drive = start;
    memcpy(current.path, "/", 2);

    while (1) {
        print_set_color(PRINT_COLOR_LIGHT_CYAN, PRINT_COLOR_BLACK);
        print_str(current.drive->name);
        print_char(':');
        print_str(current.path);
        print_str("> ");
        print_set_color(PRINT_COLOR_WHITE, PRINT_COLOR_BLACK);

        input_read_line(line, LINE_SIZE);
        run_line(line);
    }
}
