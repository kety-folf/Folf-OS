#include "shell.h"
#include "clean_drives.h"
#include "clock.h"
#include "command_line.h"
#include "console.h"
#include "download_command.h"
#include "drives.h"
#include "debug_commands.h"
#include "desktop.h"
#include "file_date.h"
#include "gui.h"
#include "input.h"
#include "keyboard.h"
#include "labels.h"
#include "net_user.h"
#include "firewall_call.h"
#include "network_commands.h"
#include "open_files.h"
#include "other_files.h"
#include "location.h"
#include "login.h"
#include "memory.h"
#include "package_command.h"
#include "permissions.h"
#include "power.h"
#include "print.h"
#include "program.h"
#include "shared_files.h"
#include "services.h"
#include "streams.h"
#include "string.h"
#include "swap_call.h"
#include "system_update.h"
#include "tasks.h"
#include "timer.h"
#include "usb.h"

#define LINE_SIZE 256

static void print_error(const char* name, const char* message) {
    // always on the screen, even if the rest goes to a file
    struct Stream* output = tasks_current()->command_output;

    tasks_current()->command_output = NULL;
    print_set_color(PRINT_COLOR_LIGHT_RED, PRINT_COLOR_BLACK);
    print_str(name);
    if (name[0] != '\0') {
        print_str(name[strlen(name) - 1] == ':' ? " " : ": ");
    }
    print_str(message);
    print_newline();
    print_set_color(PRINT_COLOR_WHITE, PRINT_COLOR_BLACK);
    tasks_current()->command_output = output;
}

static bool check(const char* name, enum FatResult result) {
    if (result != FAT_OK) {
        print_error(name, fat_error(result));
    }

    return result == FAT_OK;
}

static bool find_location(const char* text, struct Location* location, enum Access access) {
    bool is_about_name = access == ACCESS_NAME || access == ACCESS_OWN; // of a link itself
    const char* problem = is_about_name ? location_find_name(text, location) : location_find(text, location);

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

static void print_in(const char* text, size_t width) {
    print_str(text);
    print_padding(strlen(text), width);
}

// Who can do what with it, and whose it is
static void print_labels(const struct FatEntry* entry) {
    char mode[MODE_TEXT_SIZE], user[USER_TEXT_SIZE], group[USER_TEXT_SIZE];

    if (!entry->has_access) {
        print_in(entry->is_read_only ? "read-only" : "", 29);
        return;
    }
    labels_mode_text(entry, mode);
    labels_user_text(entry->user, user);
    labels_user_text(entry->group, group);
    print_in(mode, 11);
    print_in(user, 9);
    print_in(group, 9);
}

static void command_ls(char* path, char* second) {
    bool is_long = (path != NULL && strcmp(path, "-l") == 0) || (second != NULL && strcmp(second, "-l") == 0);
    char target[FAT_NAME_SIZE];
    struct Location location;
    struct FatEntry entry;
    uint32_t index = 0;
    char date[CLOCK_TEXT_SIZE];
    enum FatResult result;

    if (path != NULL && strcmp(path, "-l") == 0) {
        path = second;
    }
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

    FatPlace folder = entry.cluster;
    int count = 0;
    while ((result = fat_next_entry(&location.drive->volume, folder, &index, &entry)) == FAT_OK) {
        if (is_long) {
            print_labels(&entry);
        }
        if (entry.is_folder || entry.is_link) {
            print_str(entry.is_folder ? "  <folder>" : "    <link>");
        } else {
            print_padding(count_digits(entry.size), 10);
            print_number(entry.size);
        }
        clock_to_short_text(file_date_to_seconds(entry.changed), date);
        print_str("  ");
        print_str(date);
        print_str("  ");
        print_str(entry.name);
        if (entry.is_link && fat_read_link(&location.drive->volume, &entry, target) == FAT_OK) {
            print_str(" -> ");
            print_str(target);
        }
        print_newline();
        count++;
    }

    if (result != FAT_NOT_FOUND) {
        check(path, result);
    } else if (count == 0) {
        print_str("(empty)\n");
    }
}

// Leaves room for the question and the line before.
static int lines_per_page() {
    return console_current()->rows - 2;
}

static bool ask_for_more() {
    if (tasks_current()->command_output != NULL) {
        return true; // nobody is reading along
    }
    print_str("-- any key for more, q to stop --");
    char key = keyboard_read_char();
    print_newline();
    return key != 'q' && key != KEY_STOP;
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
                if (++column == console_current()->columns) {
                    line++;
                    column = 0;
                }
            }

            if (line == lines_per_page()) {
                if (!ask_for_more()) {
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

    if (find_entry(path, &location, &entry, ACCESS_NAME)) {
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

    if (find_location(path, &location, ACCESS_NAME)) {
        check(path, fat_make_folder(&location.drive->volume, location.path));
    }
}

static void command_cd(char* path, char* unused) {
    (void) unused;
    struct Location location;
    struct FatEntry entry;

    if (find_entry(path, &location, &entry, ACCESS_RUN)) {
        if (entry.is_folder) {
            *location_current() = location;
        } else {
            print_error(path, fat_error(FAT_NOT_A_FOLDER));
        }
    }
}

// "ln file name" gives a file a second name, and "ln -s path name" makes a link to a path.
static void command_ln(char* first, char* second) {
    struct Location file, location;
    char* name;
    bool is_link = strcmp(first, "-s") == 0;

    if (is_link) {
        first = second;
        command_line_next_word(&second, &first);
    }
    if (!command_line_next_word(&second, &name)) {
        print_str("Usage: ln [-s] <file> <new name>\n");
        return;
    }
    if (!is_link && !find_location(first, &file, ACCESS_SEE)) {
        return;
    }
    if (find_location(name, &location, ACCESS_NAME)) {
        check(name, is_link ? labels_make_link(&location, first) : labels_add_name(&file, &location));
    }
}

static void command_chmod(char* mode, char* path) {
    struct Location location;
    uint32_t number = 0;

    for (const char* digit = mode; *digit != '\0'; digit++) {
        if (*digit < '0' || *digit > '7' || number > 0777) {
            print_error(mode, "use three digits, like 644 or 755");
            return;
        }
        number = number * 8 + *digit - '0';
    }
    const char* problem = location_find(path, &location); // what a link leads to
    if (problem != NULL) {
        print_error(path, problem);
    } else {
        check(path, labels_set_mode(&location, number));
    }
}

static bool find_user(const char* name, uint32_t* number) {
    const struct Account* account = permissions_is_portable() ? NULL : accounts_find(name);

    if (account != NULL || strcmp(name, "root") == 0) {
        *number = account != NULL ? account->number : USER_ROOT;
        return true;
    }
    *number = 0;
    for (const char* digit = name; *digit != '\0'; digit++) {
        if (*digit < '0' || *digit > '9' || *number >= UINT32_MAX / 10) {
            return false;
        }
        *number = *number * 10 + *digit - '0';
    }
    return *name != '\0';
}

static void command_chown(char* name, char* path) {
    struct Location location;
    uint32_t number;

    if (!find_user(name, &number)) {
        print_error(name, "there is no such account");
        return;
    }
    const char* problem = location_find(path, &location);
    if (problem != NULL) {
        print_error(path, problem);
    } else {
        check(path, labels_set_owner(&location, number, number));
    }
}

#define COPY_SIZE 65536

// Others keep running meanwhile, because a big file takes long. An open file can't be deleted.
static bool copy_data(const char* from, const char* to, struct SharedFile* input, uint8_t* data, const struct Location* target) {
    struct FatFile output;
    uint64_t position = 0;

    fat_create(&target->drive->volume, &output);
    keyboard_take_stop_key();
    while (1) {
        uint32_t length;
        enum FatResult result = shared_file_read(input, position, data, COPY_SIZE, &length);

        if (result != FAT_OK) {
            fat_cancel(&output);
            return check(from, result);
        }
        result = fat_write_many(&output, data, length);
        position += length;
        if (result == FAT_OK && length < COPY_SIZE) {
            result = fat_finish(&output, target->path);
            if (result == FAT_OK) {
                return true;
            }
        }
        if (result != FAT_OK) {
            fat_cancel(&output);
            return check(to, result);
        }

        tasks_yield();
        if (keyboard_take_stop_key()) {
            fat_cancel(&output);
            print_str("Stopped\n");
            return false;
        }
    }
}

// Copy a file. If anything goes wrong, nothing is left at the new place.
static bool copy(const char* from, const char* to, struct Location* source, struct FatEntry* entry) {
    struct Location target;
    struct FatEntry folder;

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

    enum FatResult result;
    uint8_t* data = memory_alloc(COPY_SIZE);
    struct SharedFile* input = data != NULL ? shared_file_open(source, &result) : NULL;
    bool is_done = false;

    if (input != NULL) {
        is_done = copy_data(from, to, input, data, &target);
        shared_file_close(input);
    } else if (data == NULL || check(from, result)) {
        print_error(from, "not enough memory");
    }
    memory_free(data);
    return is_done;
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

    if (!find_entry(from, &source, &entry, ACCESS_NAME)) {
        return;
    }
    if (entry.is_link) {
        print_error(from, "is a link; make a new one with ln -s, and delete this one");
        return;
    }
    if (entry.is_read_only) {
        print_error(from, fat_error(FAT_READ_ONLY));
        return;
    }
    if (!check_unused(from, &source, &entry)) {
        return;
    }

    // something else may have changed it meanwhile
    struct FatEntry now;
    if (!copy(from, to, &source, &entry) || !find_entry(from, &source, &now, ACCESS_NAME) || !check_unused(from, &source, &now)) {
        return;
    }
    if (now.size != entry.size || now.changed != entry.changed || now.cluster != entry.cluster) {
        print_error(from, "changed while it was copied, so it is still there");
    } else if (check(from, fat_remove(&source.drive->volume, &now))) {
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
        print_str(strlen(drive->name) < 4 ? ": " : ":");
        print_size((uint64_t) volume->num_clusters * volume->sectors_per_cluster);
        const char* kind = volume->other != NULL ? volume->other->name : volume->is_exfat ? "exFAT" : volume->is_fat32 ? "FAT32" : "FAT16";
        print_str(kind);
        print_padding(strlen(kind), 7);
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
            print_str("-    ");
            print_size(disk->num_sectors);
            print_str("nothing we can read: ");
            print_str(disk->name);
            print_newline();
        }
    }
}

static void command_usb(char* unused1, char* unused2) {
    static const char* const kinds[] = { "keyboard", "mouse", "drive", "hub", "network" };
    static const char* const speeds[] = { "", "12 Mbit/s", "1.5 Mbit/s", "480 Mbit/s", "5 Gbit/s", "10 Gbit/s" };
    const struct UsbDevice* device;
    int position = 0;
    bool has_any = false;
    (void) unused1;
    (void) unused2;

    while ((device = usb_next(&position)) != NULL) {
        bool has_kind = false;

        has_any = true;
        print_str(device->name[0] != '\0' ? device->name : "No name");
        print_str(" (");
        for (int i = 0; i < 4; i++) {
            if (device->kinds & 1 << i) {
                print_str(has_kind ? ", " : "");
                print_str(kinds[i]);
                has_kind = true;
            }
        }
        print_str(has_kind ? ", " : "no driver, ");
        print_str(speeds[device->speed <= 5 ? device->speed : 5]);
        print_str(")\n");
    }
    if (!has_any) {
        print_str("Nothing is plugged in.\n");
    }
}

static void command_clear(char* unused1, char* unused2) {
    (void) unused1;
    (void) unused2;
    print_clear();
}

static bool is_logged_out = false;

// Save everything, and end what is running.
static void stop_everything() {
    program_stop_all();
    program_stop_detached();
    services_end();
    clean_drives_now();
    for (int i = 0; i < drives_disk_count(); i++) {
        struct BlockDevice* disk = drives_get_disk(i);
        disk->flush(disk);
    }
}

static void shut_down() {
    stop_everything();
    print_str("Shutting down...\n");
    power_off();

    print_clear();
    print_str("It is now safe to switch off your computer.\n\nOr press any key to restart. ");
    keyboard_forget_typed();
    keyboard_read_char();
    power_reboot();
}

void shell_leave(enum DesktopEnd end) {
    if (end == DESKTOP_SIGN_OUT) {
        // or they would keep this person's permissions
        program_stop_all();
        program_stop_detached();
        is_logged_out = true;
    } else if (end == DESKTOP_RESTART) {
        stop_everything();
        power_reboot();
    } else if (end == DESKTOP_SHUT_DOWN) {
        shut_down();
    }
}

// In a window, the desktop has to end first.
static void leave_from_here(enum DesktopEnd end) {
    if (desktop_is_running()) {
        desktop_end(end);
        console_current()->is_closing = true;
    } else {
        shell_leave(end);
    }
}

static void command_desktop(char* unused1, char* unused2) {
    (void) unused1;
    (void) unused2;
    enum DesktopEnd end;

    if (desktop_is_running()) {
        print_str("This is already on the desktop. To leave it, use its menu.\n");
        return;
    }
    const char* problem = desktop_run(&end);
    if (problem != NULL) {
        print_error("Can't start the desktop", problem);
    } else {
        shell_leave(end);
    }
}

static void command_exit(char* unused1, char* unused2) {
    (void) unused1;
    (void) unused2;

    if (desktop_is_running()) {
        console_current()->is_closing = true;
    } else {
        print_str("This only closes windows of the desktop. See also: logout, shutdown\n");
    }
}

static void command_logout(char* unused1, char* unused2) {
    (void) unused1;
    (void) unused2;

    if (permissions_is_portable()) {
        print_str("There is nobody to log out in portable mode.\n");
        return;
    }
    leave_from_here(DESKTOP_SIGN_OUT);
}

static bool is_sure(const char* question) {
    print_str(question);

    char key = keyboard_read_char();
    print_newline();
    return key == 'y' || key == 'Y';
}

static void command_reboot(char* unused1, char* unused2) {
    (void) unused1;
    (void) unused2;

    if (is_sure("Files on ram: will be lost. Restart? (y/n) ")) {
        leave_from_here(DESKTOP_RESTART);
    }
}

static void command_shutdown(char* unused1, char* unused2) {
    (void) unused1;
    (void) unused2;

    if (is_sure("Files on ram: will be lost. Shut down? (y/n) ")) {
        leave_from_here(DESKTOP_SHUT_DOWN);
    }
}

struct Command {
    const char* name;
    const char* usage;
    const char* description;
    int min_words;
    void (*run)(char* first, char* second);
    bool uses_network;
};

static const struct Command commands[] = {
    { "help", "", "show this list", 0, command_help, false },
    { "ls", "[-l] [folder]", "list files. -l also shows who can use them", 0, command_ls, false },
    { "cat", "<file>", "show a file", 1, command_cat, false },
    { "write", "<file> <text>", "make a text file", 2, command_write, false },
    { "rm", "<name>", "delete a file or empty folder", 1, command_rm, false },
    { "mkdir", "<folder>", "make a folder", 1, command_mkdir, false },
    { "cd", "<folder>", "go to a folder or drive, like hd0:", 1, command_cd, false },
    { "cp", "<file> <to>", "copy a file to a folder or drive", 2, command_cp, false },
    { "mv", "<file> <to>", "move a file to a folder or drive", 2, command_mv, false },
    { "ln", "<file> <name>", "give a file one more name. ln -s makes a link", 2, command_ln, false },
    { "chmod", "<mode> <name>", "set who can use a file, like 644", 2, command_chmod, false },
    { "chown", "<user> <name>", "give a file to someone (admin only)", 2, command_chown, false },
    { "desktop", "", "start the desktop", 0, command_desktop, false },
    { "tasks", "", "list running programs", 0, command_tasks, false },
    { "stop", "<number>", "stop a program", 1, command_stop, false },
    { "fg", "[number]", "go on with a program after Ctrl+Z", 0, command_fg, false },
    { "bg", "[number]", "the same, but in the background", 0, command_bg, false },
    { "service", "<what> [name]", "programs that always run (type service help)", 0, command_service, false },
    { "whoami", "", "show who is logged in", 0, command_whoami, false },
    { "logout", "", "let someone else log in", 0, command_logout, false },
    { "passwd", "[name]", "change a password", 0, command_passwd, false },
    { "users", "", "list accounts", 0, command_users, false },
    { "adduser", "<name>", "make an account (admin only)", 1, command_adduser, false },
    { "deluser", "<name>", "delete an account (admin only)", 1, command_deluser, false },
    { "drives", "", "list drives", 0, command_drives, false },
    { "usb", "", "list what is plugged in with USB", 0, command_usb, false },
    { "net", "[auto|manual]", "show or change the network settings", 0, command_net, true },
    { "firewall", "<what> [rule]", "what may come in (type firewall help)", 0, command_firewall, false },
    { "ping", "<address>", "check a computer answers, like github.com", 1, command_ping, true },
    { "get", "<url> [file]", "download a file from the web", 1, command_get, true },
    { "pkg", "<what> [name]", "get more programs (type pkg to see how)", 0, command_pkg, true },
    { "update", "[back]", "get a newer Folf-OS, or the old one back", 0, command_update, true },
    { "hardware", "", "list PCI devices", 0, command_hardware, false },
    { "memory", "", "show how much memory is used", 0, command_memory, false },
    { "swap", "[on|off]", "use the disk when the memory is full", 0, command_swap, false },
    { "crash", "<how>", "test the crash screen", 0, command_crash, false },
    { "clear", "", "clear the screen", 0, command_clear, false },
    { "exit", "", "close this window", 0, command_exit, false },
    { "reboot", "", "restart the computer", 0, command_reboot, false },
    { "shutdown", "", "switch the computer off", 0, command_shutdown, false },
};
#define NUM_COMMANDS (sizeof(commands) / sizeof(commands[0]))

static void command_help(char* unused1, char* unused2) {
    (void) unused1;
    (void) unused2;
    int line = 1; // the command itself

    for (size_t i = 0; i < NUM_COMMANDS; i++) {
        if (line++ == lines_per_page()) {
            if (!ask_for_more()) {
                return;
            }
            line = 2;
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
    print_str("one | two gives what one prints to two. ls > list.txt puts it in a file.\n");
}

// Run a built-in command with the rest of its line.
static void run_command(const struct Command* command, char* line) {
    char* words[2] = { NULL, NULL };
    int num_words = 0;

    if (command_line_next_word(&line, &words[0])) {
        num_words++;
        if (command->run == command_write || command->run == command_service || command->run == command_ln || command->run == command_firewall) {
            // the text is the whole rest of the line
            while (*line == ' ') {
                line++;
            }
            words[1] = line;
            num_words += *line != '\0';
        } else if (command_line_next_word(&line, &words[1])) {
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

    if (command->uses_network && !net_take()) {
        print_error(command->name, "another window is using the network");
        return;
    }
    command->run(words[0], words[1]);
    if (command->uses_network) {
        net_release();
    }
}

static const struct Command* find_command(const char* name) {
    for (size_t i = 0; i < NUM_COMMANDS; i++) {
        if (same_name(commands[i].name, name)) {
            return &commands[i];
        }
    }

    return NULL;
}

// Everything that one line starts
struct Job {
    const struct Command* command; // a built-in one at the start, or NULL
    char* rest; // of its line
    int count;
    struct ProgramPlan plans[MAX_PROGRAMS_IN_LINE];
    char* words[MAX_PROGRAMS_IN_LINE][MAX_ARGUMENTS];
    struct Stream* input;
    struct Stream* output;
};

// Find everything before starting anything.
static bool prepare(struct Job* job, struct CommandLine* line) {
    struct Location location;
    const char* problem = NULL;

    for (int i = 0; i < line->count; i++) {
        struct ProgramPlan* plan = &job->plans[job->count];
        char* name;
        char* rest = line->parts[i];

        command_line_next_word(&rest, &name);
        const struct Command* command = find_command(name);
        if (command != NULL && i == 0) {
            job->command = command;
            job->rest = rest;
            continue;
        }
        if (command != NULL) {
            print_error(name, "only programs can be after |");
            return false;
        }

        plan->words = job->words[job->count++];
        plan->words[plan->count++] = name;
        while (plan->count < MAX_ARGUMENTS && command_line_next_word(&rest, &plan->words[plan->count])) {
            plan->count++;
        }
        if (!program_find(name, &plan->location)) {
            print_error(name, "unknown command or program (type help for a list)");
            return false;
        }
    }

    if (job->command != NULL && (line->input != NULL || line->is_background)) {
        print_error(job->command->name, line->input != NULL ? "only programs can read with <" : "only programs can run in the background");
        return false;
    }
    if (line->input != NULL) {
        problem = location_find(line->input, &location);
        problem = problem != NULL ? problem : stream_open(&location, STREAM_READ, &job->input);
        if (problem != NULL) {
            print_error(line->input, problem);
            return false;
        }
    }
    if (line->output != NULL) {
        problem = location_find(line->output, &location);
        problem = problem != NULL ? problem : stream_open(&location, line->is_adding ? STREAM_ADD : STREAM_REPLACE, &job->output);
        if (problem != NULL) {
            print_error(line->output, problem);
            return false;
        }
    }
    return true;
}

// Start the programs, each reading what the one before it prints. Returns the last one
// that started, or NULL.
static struct Task* start_programs(struct Job* job, struct Stream* input, bool is_background) {
    struct Task* last = NULL;
    int group = 0;

    stream_keep(input);
    for (int i = 0; i < job->count; i++) {
        struct ProgramPlan* plan = &job->plans[i];
        struct Stream* next = NULL;
        const char* problem = NULL;
        struct Task* task = NULL;

        plan->input = input;
        plan->group = group;
        plan->job = group;
        if (i == job->count - 1) {
            plan->output = stream_keep(job->output);
        } else if (!stream_make_pipe(&next, &plan->output)) {
            problem = "not enough memory";
        }
        if (problem == NULL) {
            task = program_start(plan, &problem);
        }
        stream_release(input);
        stream_release(plan->output);
        input = next;

        if (task == NULL) {
            // the others end by themselves, because their pipe is cut
            print_error(plan->words[0], problem);
            break;
        }
        group = group != 0 ? group : tasks_number(task);
        task->is_background = is_background;
        task->is_quiet = i < job->count - 1;
        last = task;
    }
    if (input != NULL && (last == NULL || job->count == 0)) {
        stream_release(input);
    }
    return last;
}

static void run_job(struct Job* job, bool is_background) {
    struct Task* task = tasks_current();
    struct Task* last;

    if (job->command == NULL) {
        last = start_programs(job, job->input, is_background);
    } else if (job->count == 0) {
        task->command_output = job->output;
        run_command(job->command, job->rest);
        task->command_output = NULL;
        return;
    } else {
        struct Stream* reader;
        struct Stream* writer;

        if (!stream_make_pipe(&reader, &writer)) {
            print_error(job->command->name, "not enough memory");
            return;
        }
        last = start_programs(job, reader, false);
        stream_release(reader);
        if (last != NULL) {
            tasks_set_foreground(last); // for Ctrl+C
            task->command_output = writer;
            run_command(job->command, job->rest);
            task->command_output = NULL;
        }
        stream_release(writer);
    }

    if (last != NULL && is_background) {
        program_print_background(last);
    } else if (last != NULL) {
        program_wait(last);
    }
}

static void run_line(char* text) {
    char copy[LINE_SIZE]; // looking for words changes the line
    char* name;
    char* rest = copy;
    struct CommandLine line;

    // what is written can have any sign in it
    memcpy(copy, text, LINE_SIZE);
    copy[LINE_SIZE - 1] = '\0'; // the line of a new window can be longer
    if (command_line_next_word(&rest, &name) && same_name(name, "write")) {
        run_command(find_command(name), rest);
        return;
    }

    const char* problem = command_line_split(text, &line);
    if (problem != NULL) {
        print_error("", problem);
        return;
    }
    if (line.count == 0) {
        return;
    }

    struct Job* job = memory_alloc(sizeof(*job));
    if (job == NULL) {
        print_error("", "not enough memory");
        return;
    }
    if (prepare(job, &line)) {
        run_job(job, line.is_background);
    }

    // programs in the background may still use the files
    if (job->output != NULL && job->output->problem != FAT_OK) {
        print_error(line.output, fat_error(job->output->problem));
    }
    stream_release(job->input);
    check(line.output != NULL ? line.output : "", stream_release(job->output));
    memory_free(job);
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

static void go_home(struct Drive* drive) {
    location_current()->drive = drive;
    memcpy(location_current()->path, "/", 2);
    if (!permissions_is_portable()) {
        struct FatEntry entry;
        struct Location home = { .drive = drive, .path = "/home" };

        location_add(home.path, permissions_user(), strlen(permissions_user()));
        if (fat_find(&drive->volume, home.path, &entry) == FAT_OK && entry.is_folder) {
            *location_current() = home;
        }
    }
}

// The desktop opens by itself, but not everyone can use it: some computers show
// nothing in graphics mode. What is typed now isn't lost.
static void offer_desktop() {
    print_str("Starting the desktop. To stay here, press any key now.\n");
    bool is_refused = input_wait_for_key(DESKTOP_WAIT);

    print_newline();
    if (!is_refused) {
        command_desktop(NULL, NULL);
    }
}

static void run_lines() {
    char line[LINE_SIZE];

    while (!is_logged_out && !console_current()->is_closing) {
        input_read_command(line, LINE_SIZE, print_prompt);
        run_line(line);
    }
}

void shell_run(struct Drive* start) {
    go_home(start);
    is_logged_out = false;
    if (gui_is_open()) {
        command_desktop(NULL, NULL); // after the login screen
    } else if (permissions_is_portable()) {
        offer_desktop();
    } else {
        print_str("To open the desktop, type: desktop\n\n");
    }
    run_lines();
}

// In quotes, because there may be spaces in the name
static size_t add_word(char* line, size_t length, const char* word) {
    line[length++] = '"';
    memcpy(line + length, word, strlen(word));
    length += strlen(word);
    memcpy(line + length, "\" ", 3);
    return length + 2;
}

void shell_run_window(const char* program, const char* file) {
    char line[2 * PATH_SIZE + 8] = ""; // each can be as long as a path

    go_home(permissions_is_portable() ? drives_get(0) : permissions_installed_drive());
    if (program[0] != '\0') {
        size_t length = add_word(line, 0, program);

        if (file[0] != '\0') {
            add_word(line, length, file);
        }
        run_line(line);
    } else {
        print_str("Type help for a list of commands.\n\n");
    }

    // a game or an app is over, but other programs leave something to read
    if (!console_current()->had_game || program_is_any_left()) {
        run_lines();
    }
    program_stop_all();
}
