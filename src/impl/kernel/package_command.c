#include "package_command.h"
#include "fat.h"
#include "http.h"
#include "keyboard.h"
#include "location.h"
#include "memory.h"
#include "net.h"
#include "new_file.h"
#include "open_files.h"
#include "package_key.h"
#include "package_list.h"
#include "permissions.h"
#include "print.h"
#include "sha256.h"
#include "string.h"

#include <stdbool.h>
#include <stddef.h>

// A package is one program in /programs. Which version is there follows from
// its hash, so nothing else has to be remembered.

#define SITE_FILE "/pkgsite.txt"
#define SITE_SIZE 200

static struct PackageList list;

static void print_problem(const char* name, const char* problem) {
    print_set_color(PRINT_COLOR_LIGHT_RED, PRINT_COLOR_BLACK);
    print_str(name);
    print_str(": ");
    print_str(problem);
    print_newline();
    print_set_color(PRINT_COLOR_WHITE, PRINT_COLOR_BLACK);
}

static struct FatVolume* get_volume() {
    struct Drive* drive = permissions_is_portable() ? drives_find("ram") : permissions_installed_drive();

    return &drive->volume;
}

// ---- Small files ----

// Read the start of a file as text. False if there is no such file.
static bool read_text(const char* path, char* text, size_t size) {
    struct FatVolume* volume = get_volume();
    struct FatEntry entry;
    struct FatFile file;
    uint8_t data[SECTOR_SIZE];
    uint32_t length;

    if (fat_find(volume, path, &entry) != FAT_OK || entry.is_folder) {
        return false;
    }
    fat_open(volume, &entry, &file);
    if (fat_read(&file, data, &length) != FAT_OK) {
        return false;
    }

    if (length > size - 1) {
        length = size - 1;
    }
    memcpy(text, data, length);
    text[length] = '\0';
    return true;
}

// Someone could send an old list, with programs that have known problems. So
// remember the highest number, in two files: one is always complete.
static const char* const number_files[2] = { "/boot/packages.a", "/boot/packages.b" };

static uint64_t read_number(const char* path) {
    char text[24];
    uint64_t number = 0;

    if (!read_text(path, text, sizeof(text))) {
        return 0;
    }
    for (int i = 0; i < 18 && text[i] >= '0' && text[i] <= '9'; i++) {
        number = number * 10 + (text[i] - '0');
    }
    return number;
}

static const char* check_number(uint64_t number) {
    struct FatVolume* volume = get_volume();
    struct FatEntry entry;
    char text[24];
    int length = 0;

    if (permissions_is_portable()) {
        return NULL; // everything is forgotten anyway
    }

    uint64_t numbers[2] = { read_number(number_files[0]), read_number(number_files[1]) };
    int older = numbers[0] <= numbers[1] ? 0 : 1;
    if (number < numbers[1 - older]) {
        return "the server sent an old package list";
    }
    if (number == numbers[1 - older]) {
        return NULL;
    }

    char digits[20];
    int count = 0;
    for (uint64_t left = number; left > 0; left /= 10) {
        digits[count++] = '0' + left % 10;
    }
    while (count > 0) {
        text[length++] = digits[--count];
    }
    text[length++] = '\n';

    enum FatResult result = fat_find(volume, number_files[older], &entry);
    if (result == FAT_OK) {
        result = fat_remove(volume, &entry);
    }
    if (result == FAT_OK || result == FAT_NOT_FOUND) {
        result = fat_write_whole(volume, number_files[older], (const uint8_t*) text, length);
    }
    return result == FAT_OK ? NULL : fat_error(result);
}

// ---- Downloading ----

static bool should_stop() {
    return keyboard_take_stop_key();
}

// Get a file from the package site.
static const char* download(const char* folder, const char* name, const char* (*take)(const uint8_t*, uint32_t)) {
    static struct HttpUrl url;
    static char address[SITE_SIZE + 100];
    const struct HttpHandlers handlers = { take, should_stop };
    size_t length = 0;

    if (!read_text(SITE_FILE, address, SITE_SIZE)) {
        memcpy(address, PACKAGE_SITE, sizeof(PACKAGE_SITE));
    }
    while (address[length] > ' ') {
        length++;
    }
    if (length > 0 && address[length - 1] != '/') {
        address[length++] = '/';
    }
    memcpy(address + length, folder, strlen(folder));
    length += strlen(folder);
    memcpy(address + length, name, strlen(name) + 1);

    const char* problem = http_read_url(address, &url);
    return problem != NULL ? problem : http_get(&url, &handlers);
}

static char* list_text;
static uint32_t list_size;

static const char* take_list(const uint8_t* data, uint32_t length) {
    if (length > PACKAGE_LIST_SIZE - list_size) {
        return "the package list is too big";
    }
    memcpy(list_text + list_size, data, length);
    list_size += length;
    return NULL;
}

static const char* download_list() {
    list_size = 0;
    list_text = memory_alloc(PACKAGE_LIST_SIZE);
    if (list_text == NULL) {
        return "not enough memory";
    }

    const char* problem = download("", "packages.txt", take_list);
    if (problem == NULL) {
        problem = package_list_read(list_text, list_size, package_key, &list);
    }
    memory_free(list_text);
    return problem != NULL ? problem : check_number(list.number);
}

// Get the newest list. False if that didn't work.
static bool get_list() {
    static const uint8_t no_key[sizeof(package_key)] = { 0 };

    if (memcmp(package_key, no_key, sizeof(no_key)) == 0) {
        print_problem("pkg", "this Folf-OS was built without a package key (see docs/packages.md)");
        return false;
    }

    keyboard_take_stop_key(); // forget earlier ones
    print_str("Getting the package list...");
    enum NetResult connected = net_connect();
    const char* problem = connected == NET_OK ? download_list() : net_error(connected);
    print_erase_line();
    if (problem != NULL) {
        print_problem("Package list", problem);
    }
    return problem == NULL;
}

// The package that is being downloaded
static const struct Package* wanted;
static struct NewFile new_file;
static struct Sha256 new_hash;

static const char* take_package(const uint8_t* data, uint32_t length) {
    if (length > wanted->size - new_file.size) {
        return "the file is not the one in the package list";
    }

    sha256_add(&new_hash, data, length);
    enum FatResult result = new_file_add(&new_file, data, length);
    return result == FAT_OK ? NULL : fat_error(result);
}

static const char* download_package() {
    char name[2 * SHA256_SIZE + 1];
    uint8_t hash[SHA256_SIZE];

    for (int i = 0; i < 2 * SHA256_SIZE; i++) {
        name[i] = "0123456789abcdef"[wanted->hash[i / 2] >> (i % 2 == 0 ? 4 : 0) & 15];
    }
    name[2 * SHA256_SIZE] = '\0';

    sha256_start(&new_hash);
    const char* problem = download("files/", name, take_package);
    if (problem != NULL) {
        return problem;
    }
    sha256_finish(&new_hash, hash);
    if (new_file.size != wanted->size || memcmp(hash, wanted->hash, SHA256_SIZE) != 0) {
        return "the file is not the one in the package list";
    }
    return NULL;
}

// ---- What is installed ----

static void make_path(const char* name, char path[PATH_SIZE]) {
    memcpy(path, "/programs", sizeof("/programs"));
    location_add(path, name, strlen(name));
}

enum PackageState {
    NOT_INSTALLED,
    INSTALLED,
    DIFFERENT, // an older version
};

static enum FatResult get_state(const struct Package* package, enum PackageState* state) {
    struct FatVolume* volume = get_volume();
    struct FatEntry entry;
    struct FatFile file;
    struct Sha256 sha;
    uint8_t hash[SHA256_SIZE];
    char path[PATH_SIZE];

    make_path(package->name, path);
    enum FatResult result = fat_find(volume, path, &entry);
    if (result == FAT_NOT_FOUND) {
        *state = NOT_INSTALLED;
        return FAT_OK;
    }
    if (result != FAT_OK) {
        return result;
    }
    if (entry.is_folder) {
        return FAT_IS_A_FOLDER;
    }

    *state = DIFFERENT;
    if (entry.size != package->size) {
        return FAT_OK;
    }

    sha256_start(&sha);
    fat_open(volume, &entry, &file);
    while (1) {
        uint8_t data[SECTOR_SIZE];
        uint32_t length;

        result = fat_read(&file, data, &length);
        if (result != FAT_OK) {
            return result;
        }
        if (length == 0) {
            break;
        }
        sha256_add(&sha, data, length);
    }
    sha256_finish(&sha, hash);
    if (memcmp(hash, package->hash, SHA256_SIZE) == 0) {
        *state = INSTALLED;
    }
    return FAT_OK;
}

// Remove a program, unless it is being read. Nothing happens if there is none.
static const char* remove_program(const char* name, bool* was_there) {
    struct Location location = { .drive = permissions_is_portable() ? drives_find("ram") : permissions_installed_drive() };
    struct FatEntry entry;

    make_path(name, location.path);
    enum FatResult result = fat_find(&location.drive->volume, location.path, &entry);
    *was_there = result == FAT_OK;
    if (result == FAT_NOT_FOUND) {
        return NULL;
    }
    if (result == FAT_OK && entry.is_folder) {
        result = FAT_IS_A_FOLDER;
    }
    if (result == FAT_OK && open_files_is_used(&location, &entry)) {
        return "a program is using this file";
    }
    if (result == FAT_OK) {
        result = fat_remove(&location.drive->volume, &entry);
    }
    return result == FAT_OK ? NULL : fat_error(result);
}

// ---- Commands ----

static bool install(const struct Package* package) {
    struct FatVolume* volume = get_volume();
    char path[PATH_SIZE];
    bool was_there;

    print_str("Downloading ");
    print_str(package->name);
    print_str("...");

    // the old version stays until the new one is complete and checked
    wanted = package;
    new_file_start(&new_file, volume);
    const char* problem = download_package();
    if (problem == NULL) {
        enum FatResult result = fat_make_folder(volume, "/programs");
        problem = result == FAT_OK || result == FAT_EXISTS ? remove_program(package->name, &was_there) : fat_error(result);
    }
    if (problem == NULL) {
        make_path(package->name, path);
        enum FatResult result = new_file_finish(&new_file, path);
        problem = result == FAT_OK ? NULL : fat_error(result);
    }

    print_erase_line();
    if (problem != NULL) {
        new_file_cancel(&new_file);
        print_problem(package->name, problem);
        return false;
    }
    print_str(was_there ? "Updated " : "Installed ");
    print_str(package->name);
    print_char(' ');
    print_str(package->version);
    print_newline();
    return true;
}

static bool check_state(const struct Package* package, enum PackageState* state) {
    enum FatResult result = get_state(package, state);

    if (result != FAT_OK) {
        print_problem(package->name, fat_error(result));
    }
    return result == FAT_OK;
}

static void print_column(const char* text, size_t width) {
    print_str(text);
    for (size_t i = strlen(text); i < width; i++) {
        print_char(' ');
    }
}

static void show_list() {
    if (!get_list()) {
        return;
    }

    for (int i = 0; i < list.count; i++) {
        const struct Package* package = &list.packages[i];
        enum PackageState state;

        if (check_state(package, &state)) {
            print_column(package->name, 10);
            print_column(package->version, 10);
            print_column(state == INSTALLED ? "installed" : state == DIFFERENT ? "update" : "", 11);
            print_str(package->description);
            print_newline();
        }
    }
    if (list.count == 0) {
        print_str("There are no packages yet\n");
    }
}

static void install_by_name(const char* name) {
    enum PackageState state;

    if (!get_list()) {
        return;
    }
    const struct Package* package = package_list_find(&list, name);
    if (package == NULL) {
        print_problem(name, "there is no package with this name (see: pkg list)");
    } else if (check_state(package, &state)) {
        if (state == INSTALLED) {
            print_str("The newest version is already installed\n");
        } else {
            install(package);
        }
    }
}

static void update_all() {
    int updates = 0;

    if (!get_list()) {
        return;
    }
    for (int i = 0; i < list.count; i++) {
        enum PackageState state;

        if (check_state(&list.packages[i], &state) && state == DIFFERENT) {
            updates++;
            if (!install(&list.packages[i])) {
                return;
            }
        }
    }
    if (updates == 0) {
        print_str("Everything is up to date\n");
    }
}

static void remove_by_name(const char* name) {
    bool was_there;

    for (const char* character = name; *character != '\0'; character++) {
        bool is_letter = to_lower(*character) >= 'a' && to_lower(*character) <= 'z';

        if ((!is_letter && (*character < '0' || *character > '9')) || character - name >= 8) {
            print_problem(name, "not the name of a package");
            return;
        }
    }

    const char* problem = remove_program(name, &was_there);
    if (problem != NULL) {
        print_problem(name, problem);
    } else if (!was_there) {
        print_problem(name, "not installed");
    } else {
        print_str("Removed\n");
    }
}

void command_pkg(char* action, char* name) {
    if (action == NULL) {
        action = ""; // shows the usage
    }
    if (same_name(action, "list") && name == NULL) {
        show_list();
        return;
    }

    bool is_update = same_name(action, "update") && name == NULL;
    bool is_install = same_name(action, "install") && name != NULL;
    bool is_remove = same_name(action, "remove") && name != NULL;
    if (!is_update && !is_install && !is_remove) {
        print_str("Usage: pkg list, pkg install <name>, pkg update, pkg remove <name>\n");
        return;
    }
    if (!permissions_is_portable() && !permissions_is_admin()) {
        print_problem("pkg", "only admins can change programs");
        return;
    }

    if (is_update) {
        update_all();
    } else if (is_install) {
        install_by_name(name);
    } else {
        remove_by_name(name);
    }
}
