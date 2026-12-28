#include "program.h"
#include "boot_info.h"
#include "elf.h"
#include "memory.h"
#include "open_files.h"
#include "keyboard.h"
#include "pages.h"
#include "permissions.h"
#include "print.h"
#include "string.h"
#include "user_memory.h"
#include "user_mode.h"

#define MAX_FILE_SIZE (16 * 1024 * 1024)
#define KEEP_FREE_PAGES 256 // 1 MB that programs can't take from the kernel

enum Ending {
    ENDED,
    STOPPED,
    CRASHED,
};

static const char* running_name = "";
static int exit_code = 0;
static uint64_t heap_end = USER_HEAP_START;

// ---- Finding programs ----

enum FatResult program_copy_all(struct FatVolume* volume) {
    struct BootFile file;
    const char* name;
    uint32_t index = 0;
    enum FatResult result = fat_make_folder(volume, "/programs");

    while (result == FAT_OK && boot_info_next_program(&index, &name, &file)) {
        char path[PATH_SIZE] = "/programs";

        if (!location_add(path, name, strlen(name))) {
            return FAT_BAD_NAME;
        }
        result = fat_write_whole(volume, path, file.data, file.size);
    }

    return result;
}

static bool is_file(const struct Location* location) {
    struct FatEntry entry;

    return permissions_check(location, ACCESS_READ) == FAT_OK
        && fat_find(&location->drive->volume, location->path, &entry) == FAT_OK && !entry.is_folder;
}

bool program_find(const char* name, struct Location* location) {
    if (location_find(name, location) == NULL && is_file(location)) {
        return true;
    }

    // a path means exactly that file
    for (const char* character = name; *character != '\0'; character++) {
        if (*character == '/' || *character == ':') {
            return false;
        }
    }

    location->drive = location_current.drive;
    memcpy(location->path, "/programs", sizeof("/programs"));
    return location_add(location->path, name, strlen(name)) && is_file(location);
}

// ---- Loading ----

// Read a whole file into memory, or return NULL and say why.
static uint8_t* read_file(const struct Location* location, uint32_t* size, const char** problem) {
    struct FatVolume* volume = &location->drive->volume;
    struct FatEntry entry;
    struct FatFile file;
    enum FatResult result = fat_find(volume, location->path, &entry);

    if (result != FAT_OK) {
        *problem = fat_error(result);
        return NULL;
    }
    if (entry.size == 0 || entry.size > MAX_FILE_SIZE) {
        *problem = "not a program";
        return NULL;
    }

    uint8_t* data = memory_alloc(entry.size);
    if (data == NULL) {
        *problem = "not enough memory";
        return NULL;
    }

    fat_open(volume, &entry, &file);
    for (uint32_t done = 0; done < entry.size;) {
        uint8_t sector[SECTOR_SIZE];
        uint32_t length;

        result = fat_read(&file, sector, &length);
        if (result != FAT_OK || length == 0) {
            memory_free(data);
            *problem = fat_error(result == FAT_OK ? FAT_DAMAGED : result);
            return NULL;
        }
        memcpy(data + done, sector, length);
        done += length;
    }

    *size = entry.size;
    return data;
}

static bool load_part(const struct ElfPart* part) {
    uint64_t end = part->address + part->size;

    for (uint64_t address = part->address; address < end;) {
        uint8_t* page = user_memory_add_page(address, part->can_write, part->can_run);
        uint64_t offset = address % PAGE_SIZE;
        uint64_t length = PAGE_SIZE - offset;
        uint64_t done = address - part->address;

        if (page == NULL) {
            return false;
        }

        // new pages are already zeros, so only copy the data
        if (length > end - address) {
            length = end - address;
        }
        if (done < part->data_size) {
            uint64_t left = part->data_size - done;
            memcpy(page + offset, part->data + done, left < length ? left : length);
        }
        address += length;
    }

    return true;
}

// Make the stack, with the arguments at the end of it:
//   ... | argv[0] argv[1] ... NULL | the text they point to | end
static bool make_stack(int argc, char** argv, uint64_t* stack, uint64_t* user_argv) {
    uint8_t* last_page = NULL;

    for (uint64_t address = USER_STACK_END - USER_STACK_SIZE; address < USER_STACK_END; address += PAGE_SIZE) {
        last_page = user_memory_add_page(address, true, false);
        if (last_page == NULL) {
            return false;
        }
    }

    // a typed line and its list always fit in one page
    uint64_t base = USER_STACK_END - PAGE_SIZE;
    uint64_t position = PAGE_SIZE;
    uint64_t list[MAX_ARGUMENTS + 1] = { 0 };

    for (int i = 0; i < argc; i++) {
        size_t size = strlen(argv[i]) + 1;
        position -= size;
        memcpy(last_page + position, argv[i], size);
        list[i] = base + position;
    }

    position = (position - sizeof(list)) / 16 * 16;
    memcpy(last_page + position, list, sizeof(list));
    *user_argv = base + position;

    // functions expect the stack to be 8 off a multiple of 16, as if called
    *stack = base + position - 8;
    return true;
}

// Put a program in memory. Returns what is wrong, or NULL if it worked.
static const char* load(const struct Location* location, int argc, char** argv, uint64_t* start, uint64_t* stack, uint64_t* user_argv) {
    const char* problem = NULL;
    uint32_t size;
    uint8_t* file = read_file(location, &size, &problem);

    if (file == NULL) {
        return problem;
    }

    if (!elf_check(file, size, USER_START, USER_IMAGE_END, start)) {
        problem = "not a program";
    } else {
        struct ElfPart part;
        uint32_t index = 0;

        while (problem == NULL && elf_next_part(file, &index, &part)) {
            if (part.size / PAGE_SIZE + KEEP_FREE_PAGES > pages_available() || !load_part(&part)) {
                problem = "not enough memory";
            }
        }
        if (problem == NULL && !make_stack(argc, argv, stack, user_argv)) {
            problem = "not enough memory";
        }
    }

    memory_free(file);
    return problem;
}

// ---- Running ----

static void print_message(const char* message, uint8_t color) {
    print_set_color(color, PRINT_COLOR_BLACK);
    print_start_line();
    print_str(running_name);
    print_str(": ");
    print_str(message);
    print_newline();
}

void program_run(const struct Location* location, int argc, char** argv) {
    uint64_t start;
    uint64_t stack;
    uint64_t user_argv;

    running_name = argv[0];
    heap_end = USER_HEAP_START;
    exit_code = 0;
    keyboard_clear_stop();

    user_memory_create();
    const char* problem = load(location, argc, argv, &start, &stack, &user_argv);

    if (problem != NULL) {
        print_message(problem, PRINT_COLOR_LIGHT_RED);
    } else {
        enum Ending ending = user_enter(start, stack, argc, user_argv);

        // a program that ended by itself gets to keep what it was writing
        open_files_close_all(ending == ENDED);
        if (ending == STOPPED) {
            print_message("stopped", PRINT_COLOR_YELLOW);
        } else if (ending == ENDED && exit_code != 0) {
            print_message("ended with a problem", PRINT_COLOR_YELLOW);
        }
    }

    user_memory_destroy();
    print_set_color(PRINT_COLOR_WHITE, PRINT_COLOR_BLACK);
    print_start_line();
}

void program_exit(int code) {
    exit_code = code;
    user_leave(ENDED);
}

void program_stop() {
    user_leave(STOPPED);
}

void program_crashed() {
    user_leave(CRASHED);
}

const char* program_name() {
    return running_name;
}

uint64_t program_grow(uint64_t size) {
    uint64_t start = heap_end;

    if (size == 0 || size > USER_HEAP_END - heap_end) {
        return 0;
    }

    // whole pages, so that each request starts on a new one
    uint64_t num_pages = (size + PAGE_SIZE - 1) / PAGE_SIZE;
    if (num_pages + num_pages / 512 + KEEP_FREE_PAGES > pages_available()) {
        return 0;
    }
    for (uint64_t i = 0; i < num_pages; i++) {
        if (user_memory_add_page(start + i * PAGE_SIZE, true, false) == NULL) {
            return 0;
        }
    }

    heap_end += num_pages * PAGE_SIZE;
    return start;
}
