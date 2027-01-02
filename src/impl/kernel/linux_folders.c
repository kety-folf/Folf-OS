#include "linux_calls.h"
#include "console.h"
#include "clock.h"
#include "file_date.h"
#include "folder_call.h"
#include "open_files.h"
#include "permissions.h"
#include "shared_files.h"
#include "streams.h"
#include "string.h"
#include "terminals.h"
#include "user_memory.h"

#define EMPTY_PATH 0x1000 // AT_EMPTY_PATH: it is about the open file itself
#define KEEP_LINK 0x100 // AT_SYMLINK_NOFOLLOW: it is about the link, not where it leads to
#define RENAME_KEEP 1 // don't replace another file

#define TYPE_FOLDER 0040000
#define TYPE_FILE 0100000
#define TYPE_DEVICE 0020000
#define TYPE_PIPE 0010000
#define TYPE_SOCKET 0140000
#define EVERYONE_READ 0555
#define OWNER_READ 0500
#define OWNER_WRITE 0200

#define BLOCK_SIZE 4096
#define KEEPER_DEVICE 0x0502 // /dev/ptmx
#define PROC_DEVICE 0xFFFF // no drive has this number
#define TIME_NOW 0x3FFFFFFF // instead of billionths of a second
#define TIME_KEEP 0x3FFFFFFE

// What Linux programs get about a file
struct Info {
    uint64_t device;
    uint64_t number; // a different one for every file
    uint64_t names;
    uint32_t mode;
    uint32_t user;
    uint32_t group;
    uint32_t unused1;
    uint64_t device_type;
    uint64_t size;
    uint64_t block_size;
    uint64_t blocks; // of 512 bytes
    uint64_t times[6];
    uint64_t unused2[3];
};

// One item in a folder, followed by the name
struct LinuxFolderItem {
    uint64_t number;
    uint64_t next;
    uint16_t size;
    uint8_t type;
} __attribute__((packed));

int64_t linux_problem(enum FatResult result) {
    switch (result) {
        case FAT_OK: return 0;
        case FAT_NOT_FOUND: return LINUX_NOT_FOUND;
        case FAT_EXISTS: return LINUX_EXISTS;
        case FAT_NOT_A_FOLDER: return LINUX_NOT_A_FOLDER;
        case FAT_IS_A_FOLDER: return LINUX_IS_A_FOLDER;
        case FAT_NOT_EMPTY: return LINUX_NOT_EMPTY;
        case FAT_READ_ONLY:
        case FAT_CANT_READ:
        case FAT_NOT_ALLOWED: return LINUX_NO_PERMISSION;
        case FAT_TOO_BIG: return LINUX_FILE_TOO_BIG;
        case FAT_BAD_NAME: return LINUX_BAD_VALUE;
        case FAT_FULL: return LINUX_DISK_FULL;
        default: return LINUX_DEVICE_ERROR;
    }
}

// Many programs put temporary files in /tmp. Everyone has their own, in the folder
// where their files belong, so that nobody else can read or change them.
static bool is_temporary(const char* path) {
    return memcmp(path, "/tmp", 4) == 0 && (path[4] == '\0' || path[4] == '/');
}

static void go_to_temporary() {
    struct Location* location = location_current();
    struct FatEntry entry;

    folder_find_home(location);
    location_add(location->path, "tmp", 3);
    if (fat_find(&location->drive->volume, location->path, &entry) == FAT_NOT_FOUND) {
        fat_make_folder(&location->drive->volume, location->path); // if not, using it gives the problem
    }
}

// Memory that programs share by name (shm_open) is in files of this folder. Those are always
// in memory while a program uses them, and everyone has their own here too.
bool linux_find_shared_name(const char* path, struct Location* location) {
    struct Location start = *location_current();
    struct FatEntry entry;

    go_to_temporary();
    location_add(location_current()->path, "shm", 3);
    if (fat_find(&location_current()->drive->volume, location_current()->path, &entry) == FAT_NOT_FOUND) {
        fat_make_folder(&location_current()->drive->volume, location_current()->path);
    }
    while (*path == '/') {
        path++;
    }
    bool is_found = location_find(path, location) == NULL;
    *location_current() = start;
    return is_found;
}

static bool is_shared_name(const char* path) {
    return strlen(path) >= 8 && memcmp(path, "/dev/shm", 8) == 0 && (path[8] == '\0' || path[8] == '/');
}

bool linux_find_system(const char* path, struct Location* location) {
    // the longer ones first
    static const char* const folders[][2] = {
        { "/usr/lib/x86_64-linux-gnu", "/lib" }, { "/lib/x86_64-linux-gnu", "/lib" }, { "/usr/lib64", "/lib" }, { "/lib64", "/lib" }, { "/lib", "/lib" },
        { "/usr/share/terminfo", "/lib/terminfo" },
        { "/usr/local/bin", LINUX_PROGRAMS }, { "/usr/bin", LINUX_PROGRAMS }, { "/bin", LINUX_PROGRAMS },
        { "/usr/sbin", LINUX_PROGRAMS }, { "/sbin", LINUX_PROGRAMS }, { "/usr/games", LINUX_PROGRAMS },
    };

    for (size_t i = 0; i < sizeof(folders) / sizeof(folders[0]); i++) {
        size_t length = strlen(folders[i][0]);

        if (strlen(path) >= length && memcmp(path, folders[i][0], length) == 0 && (path[length] == '\0' || path[length] == '/')) {
            struct Location start = *location_current();
            const char* rest = path + length;

            while (*rest == '/') {
                rest++;
            }
            folder_find_home(location_current()); // for the drive
            memcpy(location_current()->path, folders[i][1], strlen(folders[i][1]) + 1);
            bool is_found = location_find(rest, location) == NULL;
            *location_current() = start;
            return is_found;
        }
    }

    return false;
}

void linux_find_other_program(struct Location* location) {
    struct Location other = { location->drive, "/programs" };
    struct FatEntry entry;
    size_t length = strlen(LINUX_PROGRAMS);

    if (memcmp(location->path, LINUX_PROGRAMS "/", length + 1) == 0
        && fat_find(&location->drive->volume, location->path, &entry) == FAT_NOT_FOUND
        && location_add(other.path, location->path + length + 1, strlen(location->path + length + 1))
        && fat_find(&other.drive->volume, other.path, &entry) == FAT_OK) {
        *location = other;
    }
}

int64_t linux_find_path(int folder, uint64_t path, struct Location* location) {
    char text[PATH_SIZE] = { 0 };
    const char* rest = text;
    struct Location start = *location_current();

    if (!user_memory_copy_text(path, text, sizeof(text))) {
        return user_memory_check(path, 1, false) ? LINUX_NAME_TOO_LONG : LINUX_BAD_ADDRESS;
    }
    if (text[0] == '\0') {
        return LINUX_NOT_FOUND;
    }

    char name[LINUX_TEXT_SIZE];
    if (linux_proc_find(folder, path, true, name)) {
        location->drive = NULL;
        linux_proc_follow(name, location);
        return location->drive != NULL ? 0 : LINUX_NOT_FOUND;
    }
    if (linux_find_system(text, location)) {
        return 0;
    }
    if (is_shared_name(text)) {
        return linux_find_shared_name(text + 8, location) ? 0 : LINUX_NOT_FOUND;
    }

    if (folder != LINUX_CURRENT_FOLDER && text[0] != '/') {
        struct LinuxFile* file = linux_get_file(folder);

        if (file == NULL) {
            return LINUX_BAD_FILE;
        }
        if (file->kind != LINUX_FOLDER) {
            return LINUX_NOT_A_FOLDER;
        }
        // look from there for a moment
        *location_current() = file->folder;
    } else if (is_temporary(text)) {
        go_to_temporary();
        rest = text + 4;
        while (*rest == '/') {
            rest++;
        }
    }

    const char* problem = location_find(rest, location);
    *location_current() = start;
    return problem == NULL ? 0 : LINUX_NOT_FOUND;
}

// ---- Information ----

static uint64_t get_number(const struct FatEntry* entry) {
    if (entry->number != 0) {
        return entry->number + 1; // the root folder has 1
    }
    // a folder can be found in several ways, but always has the same cluster
    return entry->is_folder ? (uint64_t) (uint32_t) entry->cluster + 1 : 1ull << 56 | (uint64_t) (uint32_t) entry->folder << 24 | entry->last_index;
}

// The same numbers as on Linux, since programs compare them
static uint64_t get_device_type(enum LinuxFileKind kind, uint64_t terminal) {
    if (kind == LINUX_TERMINAL && terminal != 0) {
        return terminal;
    }
    switch (kind) {
        case LINUX_NULL: return 0x0103;
        case LINUX_ZERO: return 0x0105;
        case LINUX_RANDOM: return 0x0109;
        default: return LINUX_TERMINAL_NUMBER + console_number(console_current());
    }
}

// Nobody else gets anything in the folder of a user (see permissions.h). Some programs only
// put secrets in folders that say so.
static bool is_private(const struct Location* location) {
    return memcmp(location->path, "/home/", 6) == 0 || memcmp(location->path, "/tmp/", 5) == 0;
}

// Without an entry, it is a device. For a terminal, size is the number of the device.
static int64_t give_info(uint64_t address, enum LinuxFileKind kind, const struct Location* location, const struct FatEntry* entry, uint64_t size) {
    struct Info info = { 0 };

    if (!user_memory_check(address, sizeof(info), true)) {
        return LINUX_BAD_ADDRESS;
    }

    info.block_size = BLOCK_SIZE;
    info.names = 1;
    info.user = linux_get_user();
    info.group = info.user;
    if (entry == NULL) {
        bool is_nameless = kind == LINUX_WATCH || kind >= LINUX_COUNTER;
        bool is_device = kind != LINUX_PIPE && kind != LINUX_SOCKET && kind != LINUX_TEXT && !is_nameless;

        info.mode = kind == LINUX_PIPE ? TYPE_PIPE | 0600 : kind == LINUX_SOCKET ? TYPE_SOCKET | 0777
            : kind == LINUX_TEXT ? TYPE_FILE | EVERYONE_READ : is_nameless ? 0600 : TYPE_DEVICE | 0666;
        info.device_type = is_device ? get_device_type(kind, size) : 0;
        info.size = is_device ? 0 : size;
        info.number = is_device ? info.device_type : (uint64_t) kind;
    } else {
        info.device = location->drive->id + 1;
        info.number = get_number(entry);
        info.mode = (entry->is_folder ? TYPE_FOLDER : TYPE_FILE) | (is_private(location) ? OWNER_READ : EVERYONE_READ) | (entry->is_read_only ? 0 : OWNER_WRITE);
        info.size = size;
        info.blocks = (size + SECTOR_SIZE - 1) / SECTOR_SIZE;
        for (int i = 0; i < 6; i += 2) {
            info.times[i] = file_date_to_seconds(entry->changed); // the only one that is kept
        }
    }
    memcpy((void*) address, &info, sizeof(info));
    return 0;
}

int64_t linux_give_proc_info(uint64_t address, uint32_t mode, uint64_t number) {
    struct Info info = { .device = PROC_DEVICE, .number = number, .names = 1, .mode = mode, .block_size = 1024 };

    if (!user_memory_check(address, sizeof(info), true)) {
        return LINUX_BAD_ADDRESS;
    }
    info.user = info.group = linux_get_user();
    for (int i = 0; i < 6; i += 2) {
        info.times[i] = clock_ms() / 1000;
    }
    memcpy((void*) address, &info, sizeof(info));
    return 0;
}

int64_t linux_find_entry(const struct Location* location, struct FatEntry* entry) {
    enum FatResult result = permissions_check(location, ACCESS_READ);

    if (result == FAT_OK) {
        result = fat_find(&location->drive->volume, location->path, entry);
    }
    return linux_problem(result);
}

static int64_t give_open_info(const struct LinuxFile* file, uint64_t address) {
    if (file->is_proc) {
        return linux_proc_get_info(file->text, address);
    }
    if (file->kind == LINUX_FILE) {
        return give_info(address, file->kind, &file->folder, shared_file_entry(file->file), shared_file_size(file->file));
    }
    if (file->kind == LINUX_FOLDER) {
        struct FatEntry entry;
        int64_t result = linux_find_entry(&file->folder, &entry);
        return result == 0 ? give_info(address, file->kind, &file->folder, &entry, 0) : result;
    }
    uint64_t size = file->kind == LINUX_TEXT ? file->size : 0;
    if (file->kind == LINUX_TERMINAL && file->stream != NULL) {
        bool is_keeper = file->stream->terminal_end == TERMINAL_KEEPER;
        size = is_keeper ? KEEPER_DEVICE : LINUX_TERMINAL_NUMBER + terminal_number(file->stream->terminal);
    } else if (file->kind == LINUX_TERMINAL) {
        size = LINUX_TERMINAL_NUMBER + console_number(file->input->console);
    }
    return give_info(address, file->kind, NULL, NULL, size);
}

int64_t linux_get_info(int folder, uint64_t path, uint64_t address, int flags) {
    struct Location location;
    struct FatEntry entry;
    char proc_name[LINUX_TEXT_SIZE];

    if ((flags & EMPTY_PATH) && user_memory_check(path, 1, false) && *(const char*) path == '\0') {
        return linux_get_open_info(folder, address);
    }

    if (linux_proc_find(folder, path, !(flags & KEEP_LINK), proc_name)) {
        const struct LinuxFile* same = NULL;

        if (linux_proc_kind(proc_name) != PROC_LINK || (flags & KEEP_LINK)) {
            return linux_proc_get_info(proc_name, address);
        }
        same = linux_proc_follow(proc_name, &location);
        if (same != NULL) {
            return give_open_info(same, address);
        }
    }

    int64_t result = linux_find_path(folder, path, &location);
    if (result == 0) {
        result = linux_find_entry(&location, &entry);
    }
    if (result != 0) {
        struct SocketAddress name;
        char text[SOCKET_NAME_SIZE + 1];
        if (user_memory_copy_text(path, text, sizeof(text)) && linux_find_socket_name(text, &name) && socket_has_name(name.name, name.name_length)) {
            return give_info(address, LINUX_SOCKET, NULL, NULL, 0);
        }

        // looking must not open these, because that would tell the other end
        if (user_memory_copy_text(path, text, sizeof(text))) {
            int number = linux_terminal_number(text);

            if (strcmp(text, "/dev/ptmx") == 0 || (number >= 0 && terminal_find(number) != NULL)) {
                return give_info(address, LINUX_TERMINAL, NULL, NULL, number >= 0 ? LINUX_TERMINAL_NUMBER + number : KEEPER_DEVICE);
            }
        }

        // the devices only exist by name
        int64_t number = linux_open(folder, path, 0);
        if (number < 0) {
            return result;
        }
        result = linux_get_open_info(number, address);
        linux_close(number);
        return result;
    }

    // it may be open, and bigger than on the disk
    uint64_t size = entry.size;
    enum FatResult open_result;
    struct SharedFile* file = entry.is_folder ? NULL : shared_file_open(&location, &open_result);
    if (file != NULL) {
        size = shared_file_size(file);
        entry.changed = shared_file_entry(file)->changed;
        shared_file_close(file);
    }
    return give_info(address, entry.is_folder ? LINUX_FOLDER : LINUX_FILE, &location, &entry, size);
}

int64_t linux_get_open_info(uint64_t number, uint64_t address) {
    const struct LinuxFile* file = linux_get_file(number);

    return file != NULL ? give_open_info(file, address) : LINUX_BAD_FILE;
}

int64_t linux_check_access(int folder, uint64_t path, int access) {
    struct Location location;
    struct FatEntry entry;
    int64_t result = linux_find_path(folder, path, &location);

    if (result == 0) {
        result = linux_find_entry(&location, &entry);
    }
    if (result == LINUX_NOT_FOUND && !(access & 2)) {
        int64_t number = linux_open(folder, path, 0); // it may not be on the disk

        return number < 0 ? result : linux_close(number);
    }
    if (result == 0 && (access & 2)) { // writing
        result = linux_problem(entry.is_read_only ? FAT_READ_ONLY : permissions_check(&location, ACCESS_WRITE));
    }
    return result;
}

// Which date the program wants. False to change nothing.
static bool read_times(const int64_t times[4], uint32_t* date) {
    if (times[3] == TIME_KEEP) {
        return false;
    }
    *date = times[3] == TIME_NOW ? file_date_now() : file_date_from_seconds(times[2] > 0 ? times[2] : 0);
    return true;
}

int64_t linux_set_times(int folder, uint64_t path, uint64_t address) {
    int64_t times[4] = { 0, TIME_NOW, 0, TIME_NOW }; // last used, which isn't kept, and changed
    struct Location location;
    struct FatEntry entry;
    uint32_t date;
    int64_t result;

    if (address != 0) {
        if (!user_memory_check(address, sizeof(times), false)) {
            return LINUX_BAD_ADDRESS;
        }
        memcpy(times, (const void*) address, sizeof(times));
    }
    for (int i = 1; i < 4; i += 2) {
        if (times[i] != TIME_NOW && times[i] != TIME_KEEP && (times[i] < 0 || times[i] > 999999999)) {
            return LINUX_BAD_VALUE;
        }
    }

    if (path == 0) {
        const struct LinuxFile* file = linux_get_file(folder);

        if (file == NULL) {
            return LINUX_BAD_FILE;
        }
        if (file->kind != LINUX_FILE) {
            return 0;
        }
        return !read_times(times, &date) ? 0
            : linux_problem(shared_files_set_date(shared_file_drive(file->file), shared_file_entry(file->file), date));
    }

    result = linux_find_path(folder, path, &location);
    if (result == 0) {
        result = linux_find_entry(&location, &entry);
    }
    if (result == 0) {
        result = linux_problem(entry.is_read_only ? FAT_READ_ONLY : permissions_check(&location, ACCESS_WRITE));
    }
    return result != 0 || !read_times(times, &date) ? result : linux_problem(shared_files_set_date(location.drive, &entry, date));
}

// ---- Folders ----

// Positions in a folder: 0 is ".", 1 is "..", and then the entries on the disk.
#define NUM_DOTS 2

// The disk only knows if a file can be changed, and not by whom. Folders have no such
// label, so nothing happens there.
int64_t linux_set_access(int folder, uint64_t path, uint32_t mode) {
    struct Location location;
    struct FatEntry entry;
    int64_t result = linux_find_path(folder, path, &location);

    if (result == 0) {
        result = linux_find_entry(&location, &entry);
    }
    if (result == 0) {
        result = linux_problem(permissions_check(&location, ACCESS_WRITE));
    }
    if (result == 0 && !entry.is_folder && entry.is_read_only != !(mode & OWNER_WRITE)) {
        result = linux_problem(shared_files_set_read_only(location.drive, &entry, !(mode & OWNER_WRITE)));
    }
    return result;
}

int64_t linux_set_open_access(uint64_t number, uint32_t mode) {
    struct LinuxFile* file = linux_get_file(number);

    if (file == NULL) {
        return LINUX_BAD_FILE;
    }
    if (file->kind != LINUX_FILE || shared_file_entry(file->file)->is_read_only == !(mode & OWNER_WRITE)) {
        return 0;
    }
    if ((file->flags & 3) == 0) {
        return LINUX_NOT_PERMITTED; // only open for reading, so maybe this user can't change it
    }
    return linux_problem(shared_file_set_read_only(file->file, !(mode & OWNER_WRITE)));
}

int64_t linux_read_link(int folder, uint64_t path, uint64_t address, uint64_t size) {
    char name[LINUX_TEXT_SIZE];

    if (linux_proc_find(folder, path, false, name)) {
        return linux_proc_read_link(name, address, size);
    }
    int64_t result = linux_check_access(folder, path, 0);

    return result == 0 ? LINUX_BAD_VALUE : result; // it exists, but isn't a link
}

bool linux_add_item(uint64_t address, uint64_t size, uint64_t* used, uint64_t number, uint64_t next, int type, const char* name) {
    size_t length = strlen(name) + 1;
    uint64_t item_size = (sizeof(struct LinuxFolderItem) + length + 7) / 8 * 8;
    struct LinuxFolderItem item = { number, next, item_size, type };
    uint8_t* place = (uint8_t*) address + *used;

    if (item_size > size - *used) {
        return false;
    }
    memset(place, 0, item_size);
    memcpy(place, &item, sizeof(item));
    memcpy(place + sizeof(item), name, length);
    *used += item_size;
    return true;
}

int64_t linux_list_folder(uint64_t number, uint64_t address, uint64_t size) {
    struct LinuxFile* file = linux_get_file(number);
    struct FatEntry folder;
    uint64_t used = 0;

    if (file == NULL) {
        return LINUX_BAD_FILE;
    }
    if (file->kind != LINUX_FOLDER && file->kind != LINUX_PROC_FOLDER) {
        return LINUX_NOT_A_FOLDER;
    }
    if (!user_memory_check(address, size, true)) {
        return LINUX_BAD_ADDRESS;
    }
    if (file->kind == LINUX_PROC_FOLDER) {
        return linux_proc_list(file, address, size);
    }
    int64_t problem = linux_find_entry(&file->folder, &folder);
    if (problem != 0) {
        return problem;
    }

    linux_tell_folder(file, FAT_WAS_READ);
    while (!tasks_current()->is_stop_wanted) {
        struct FatEntry entry = folder;
        uint64_t next = file->position + 1;
        const char* name = file->position == 0 ? "." : "..";

        if (file->position >= NUM_DOTS) {
            uint32_t index = file->position < UINT32_MAX ? file->position - NUM_DOTS : UINT32_MAX - NUM_DOTS;
            enum FatResult result = fat_next_entry(&file->folder.drive->volume, folder.cluster, &index, &entry);

            if (result == FAT_NOT_FOUND) {
                break;
            }
            if (result != FAT_OK) {
                return used > 0 ? (int64_t) used : linux_problem(result);
            }
            next = (uint64_t) index + NUM_DOTS;
            name = entry.name;
        }

        if (!linux_add_item(address, size, &used, get_number(&entry), next, entry.is_folder ? 4 : 8, name)) {
            return used > 0 ? (int64_t) used : LINUX_BAD_VALUE;
        }
        file->position = next;
    }

    return used;
}

int64_t linux_make_folder(int folder, uint64_t path) {
    struct Location location;
    struct FatEntry entry;
    int64_t result = linux_find_path(folder, path, &location);

    if (result != 0) {
        return result;
    }
    if (linux_find_entry(&location, &entry) == 0) {
        return LINUX_EXISTS;
    }
    result = linux_problem(permissions_check(&location, ACCESS_WRITE));
    return result == 0 ? linux_problem(fat_make_folder(&location.drive->volume, location.path)) : result;
}

// The name of a socket isn't on the disk, but programs remove it like a file.
static bool forget_socket(uint64_t path) {
    char text[SOCKET_NAME_SIZE + 1];
    struct SocketAddress address;

    return user_memory_copy_text(path, text, sizeof(text)) && linux_find_socket_name(text, &address)
        && socket_forget_name(address.name, address.name_length);
}

// On Linux, a file that can't be written to can still be removed or get another name. Here
// it has to be writable for a moment.
static enum FatResult make_writable(struct Drive* drive, struct FatEntry* entry) {
    if (!entry->is_read_only) {
        return FAT_OK;
    }

    enum FatResult result = shared_files_set_read_only(drive, entry, false);
    if (result == FAT_OK) {
        entry->is_read_only = false;
    }
    return result;
}

int64_t linux_remove(int folder, uint64_t path, bool is_folder) {
    struct Location location;
    struct FatEntry entry;
    int64_t result = linux_find_path(folder, path, &location);

    if (result == 0) {
        result = linux_find_entry(&location, &entry);
    }
    if (result == LINUX_NOT_FOUND && !is_folder && forget_socket(path)) {
        return 0;
    }
    if (result == 0) {
        result = linux_problem(permissions_check(&location, ACCESS_WRITE));
    }
    if (result != 0) {
        return result;
    }
    if (entry.is_folder != is_folder) {
        return is_folder ? LINUX_NOT_A_FOLDER : LINUX_IS_A_FOLDER;
    }
    if (!is_folder && open_files_is_read(&location, &entry)) {
        return LINUX_BUSY;
    }
    enum FatResult removed = make_writable(location.drive, &entry);
    if (removed == FAT_OK) {
        removed = shared_files_remove(location.drive, &entry);
    }
    return linux_problem(removed);
}

static const char* last_part(const char* path) {
    const char* name = path + strlen(path);

    while (name > path && name[-1] != '/') {
        name--;
    }
    return name;
}

static bool is_inside(const char* path, const char* folder) {
    while (*folder != '\0' && to_lower(*path) == to_lower(*folder)) {
        path++;
        folder++;
    }

    return *folder == '\0' && *path == '/';
}

int64_t linux_rename(int old_folder, uint64_t old_path, int new_folder, uint64_t new_path, uint32_t flags) {
    struct Location old, new;
    struct FatEntry entry, replaced;
    int64_t result = linux_find_path(old_folder, old_path, &old);

    if (flags & ~RENAME_KEEP) {
        return LINUX_BAD_VALUE;
    }
    if (result == 0) {
        result = linux_find_path(new_folder, new_path, &new);
    }
    if (result == 0) {
        result = linux_find_entry(&old, &entry);
    }
    if (result == 0) {
        result = linux_problem(permissions_check(&old, ACCESS_WRITE));
    }
    if (result == 0) {
        result = linux_problem(permissions_check(&new, ACCESS_WRITE));
    }
    if (result != 0) {
        return result;
    }
    if (old.drive != new.drive) {
        return LINUX_OTHER_DRIVE;
    }
    if (strcmp(old.path, "/") == 0 || strcmp(new.path, "/") == 0) {
        return LINUX_BUSY;
    }

    result = linux_find_entry(&new, &replaced);
    if ((result == 0 || result == LINUX_NOT_FOUND) && entry.is_folder && is_inside(new.path, old.path)) {
        return LINUX_BAD_VALUE;
    }
    if (result != 0 && result != LINUX_NOT_FOUND) {
        return result;
    }
    bool is_replacing = result == 0;
    if (is_replacing && fat_is_same(&replaced, &entry)) {
        if (strcmp(last_part(new.path), entry.name) == 0) {
            return flags & RENAME_KEEP ? LINUX_EXISTS : 0; // it has that name already
        }
        is_replacing = false; // only other capital letters
    }
    if (is_replacing) {
        if (flags & RENAME_KEEP) {
            return LINUX_EXISTS;
        }
        if (replaced.is_folder != entry.is_folder) {
            return replaced.is_folder ? LINUX_IS_A_FOLDER : LINUX_NOT_A_FOLDER;
        }
        if (!entry.is_folder && open_files_is_read(&new, &replaced)) {
            return LINUX_BUSY;
        }
    }
    if (entry.is_folder) {
        struct FatEntry parent;

        // Moving a folder would also change what is inside it. Programs copy it
        // instead if this says that it is another drive.
        location_add(new.path, "..", 2);
        result = linux_find_entry(&new, &parent);
        if (result != 0) {
            return result;
        }
        if (!fat_is_in(&parent, &entry)) {
            return LINUX_OTHER_DRIVE;
        }
        linux_find_path(new_folder, new_path, &new);

        // only an empty one can be replaced
        if (is_replacing) {
            result = linux_problem(make_writable(new.drive, &replaced));
            if (result == 0) {
                result = linux_problem(fat_remove(&new.drive->volume, &replaced));
            }
            if (result != 0) {
                return result;
            }
            is_replacing = false;
        }
    }
    if (!entry.is_folder && open_files_is_read(&old, &entry)) {
        return LINUX_BUSY;
    }

    bool was_read_only = entry.is_read_only;
    enum FatResult renamed = make_writable(old.drive, &entry);
    if (renamed == FAT_OK && is_replacing) {
        renamed = make_writable(new.drive, &replaced);
    }
    if (renamed == FAT_OK) {
        renamed = shared_files_rename(old.drive, &entry, new.path, is_replacing ? &replaced : NULL);
    }
    if (was_read_only && !entry.is_read_only) { // also if it didn't work
        enum FatResult result = shared_files_set_read_only(old.drive, &entry, true);
        renamed = renamed == FAT_OK ? result : renamed;
    }
    return linux_problem(renamed);
}

int64_t linux_add_name(int old_folder, uint64_t old_path, int new_folder, uint64_t new_path) {
    char old[10] = { 0 }, new[10] = { 0 };

    user_memory_copy_text(old_path, old, sizeof(old) - 1); // the start is enough
    user_memory_copy_text(new_path, new, sizeof(new) - 1);
    old[8] = old[8] == '/' ? '\0' : old[8];
    new[8] = new[8] == '/' ? '\0' : new[8];
    return is_shared_name(old) && is_shared_name(new) ? linux_rename(old_folder, old_path, new_folder, new_path, RENAME_KEEP) : LINUX_NOT_PERMITTED;
}

int64_t linux_get_folder(uint64_t address, uint64_t size) {
    const char* path = location_current()->path;
    size_t length = strlen(path) + 1;

    if (length > size) {
        return LINUX_RESULT_TOO_BIG;
    }
    if (!user_memory_check(address, length, true)) {
        return LINUX_BAD_ADDRESS;
    }
    memcpy((void*) address, path, length);
    return length;
}

static int64_t enter(const struct Location* location) {
    struct FatEntry entry;
    int64_t result = linux_find_entry(location, &entry);

    if (result == 0 && !entry.is_folder) {
        result = LINUX_NOT_A_FOLDER;
    }
    if (result == 0) {
        *location_current() = *location;
    }
    return result;
}

int64_t linux_change_folder(uint64_t path) {
    struct Location location;
    int64_t result = linux_find_path(LINUX_CURRENT_FOLDER, path, &location);

    return result == 0 ? enter(&location) : result;
}

int64_t linux_change_open_folder(uint64_t number) {
    struct LinuxFile* file = linux_get_file(number);

    if (file == NULL) {
        return LINUX_BAD_FILE;
    }
    return file->kind == LINUX_FOLDER ? enter(&file->folder) : LINUX_NOT_A_FOLDER;
}
