#include "program.h"
#include "app_screen.h"
#include "boot_info.h"
#include "built_in.h"
#include "console.h"
#include "elf.h"
#include "game.h"
#include "interrupts.h"
#include "linux_program.h"
#include "memory.h"
#include "open_files.h"
#include "keyboard.h"
#include "pages.h"
#include "permissions.h"
#include "print.h"
#include "processors.h"
#include "net_user.h"
#include "string.h"
#include "tasks.h"
#include "timer.h"
#include "user_memory.h"
#include "user_mode.h"

#define MAX_FILE_SIZE (16 * 1024 * 1024)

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

void program_find_built_in(const char* name, struct Location* location) {
    location->drive = NULL;
    memcpy(location->path, name, strlen(name) + 1);
}

static bool is_file(const struct Location* location) {
    struct FatEntry entry;

    return permissions_check(location, ACCESS_READ) == FAT_OK
        && fat_find(&location->drive->volume, location->path, &entry) == FAT_OK && !entry.is_folder;
}

bool program_find(const char* name, struct Location* location) {
    const uint8_t* data;
    uint32_t size;

    if (built_in_find(name, &data, &size)) {
        program_find_built_in(name, location);
        return true;
    }
    if (location_find(name, location) == NULL && is_file(location)) {
        return true;
    }

    // a path means exactly that file
    for (const char* character = name; *character != '\0'; character++) {
        if (*character == '/' || *character == ':') {
            return false;
        }
    }

    location->drive = location_current()->drive;
    memcpy(location->path, "/programs", sizeof("/programs"));
    return location_add(location->path, name, strlen(name)) && is_file(location);
}

// ---- Loading ----

// Read a whole file into memory, or return NULL and say why.
static uint8_t* read_file(const struct Location* location, uint32_t* size, const char** problem) {
    struct FatVolume* volume = &location->drive->volume;
    struct FatEntry entry;
    enum FatResult result = fat_find(volume, location->path, &entry);

    if (result != FAT_OK) {
        *problem = fat_error(result);
        return NULL;
    }
    if (entry.size == 0 || entry.size > MAX_FILE_SIZE) {
        *problem = "not a program";
        return NULL;
    }

    // whole sectors are read, also at the end
    uint32_t num_sectors = (entry.size + SECTOR_SIZE - 1) / SECTOR_SIZE;
    uint8_t* data = memory_alloc(num_sectors * SECTOR_SIZE);
    if (data == NULL) {
        *problem = "not enough memory";
        return NULL;
    }

    struct FatChain chain = { .volume = volume, .first_cluster = entry.cluster };
    result = fat_chain_read_many(&chain, 0, num_sectors, data);
    if (result != FAT_OK) {
        memory_free(data);
        *problem = fat_error(result);
        return NULL;
    }

    *size = entry.size;
    return data;
}

// Put a part in memory. Addresses in movable programs are counted from base.
static bool load_part(const struct ElfPart* part, uint64_t base) {
    uint64_t start = base + part->address;
    uint64_t end = start + part->size;

    for (uint64_t address = start; address < end;) {
        uint8_t* page = user_memory_add_page(address, part->can_write, part->can_run);
        uint64_t offset = address % PAGE_SIZE;
        uint64_t length = PAGE_SIZE - offset;
        uint64_t done = address - start;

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

static const char* load_parts(const uint8_t* file, uint64_t base) {
    struct ElfPart part;
    uint32_t index = 0;

    while (elf_next_part(file, &index, &part)) {
        if (part.size / PAGE_SIZE + PROGRAM_KEEP_FREE_PAGES > pages_available() || !load_part(&part, base)) {
            return "not enough memory";
        }
    }

    return NULL;
}

// Put the loader of a Linux program in memory. It starts first, and then reads the
// shared libraries itself.
static const char* load_loader(const char* path, uint64_t* start) {
    struct Location location;
    const char* problem = NULL;
    const char* other_path;
    uint32_t size;

    if (path == NULL || !linux_find_library(path, &location)) {
        return "not a program";
    }
    if (!is_file(&location)) {
        return "the shared libraries for this Linux program aren't in /lib (see docs/linux.md)";
    }

    uint8_t* file = read_file(&location, &size, &problem);
    if (file == NULL) {
        return problem;
    }
    if (!elf_check(file, size, true, 0, USER_LOADER_END - USER_LOADER_START, start) || elf_needs_loader(file, size, &other_path)) {
        problem = "its loader in /lib is not the right kind of file";
    } else {
        *start += USER_LOADER_START;
        problem = load_parts(file, USER_LOADER_START);
    }
    memory_free(file);
    return problem;
}

static const char* load_linux(struct Task* task, const uint8_t* file, uint32_t size, int argc, char** argv) {
    const char* path;
    uint64_t start = task->start + USER_START;
    bool has_loader = elf_needs_loader(file, size, &path);
    const char* problem = load_parts(file, USER_START);

    task->start = start;
    if (problem == NULL && has_loader) {
        problem = load_loader(path, &task->start);
    }
    if (problem != NULL) {
        return problem;
    }

    const struct LinuxImage image = { file, USER_START, start, has_loader ? USER_LOADER_START : 0 };
    return linux_program_init(task, &image, argc, argv);
}

// Our own programs have a fixed address. Those for Linux must be movable, because the
// kernel is at the address that they normally have.
static const char* load_file(struct Task* task, const uint8_t* file, uint32_t size, int argc, char** argv) {
    const char* problem;

    if (elf_check(file, size, false, USER_START, USER_IMAGE_END, &task->start)) {
        problem = load_parts(file, 0);
        if (problem == NULL && !make_stack(argc, argv, &task->stack, &task->argv)) {
            problem = "not enough memory";
        }
        return problem;
    }

    if (elf_check(file, size, true, 0, USER_IMAGE_END - USER_START, &task->start)) {
        return load_linux(task, file, size, argc, argv);
    }
    if (elf_check(file, size, false, 0, USER_START, &task->start)) {
        return "this Linux program must be built with -pie or -static-pie (see docs/linux.md)";
    }
    return "not a program";
}

// Put a program in memory. Returns what is wrong, or NULL if it worked.
static const char* load(struct Task* task, const struct Location* location, int argc, char** argv) {
    const char* problem = NULL;
    uint32_t size;
    const uint8_t* file;
    uint8_t* memory = NULL;

    if (location->drive != NULL) {
        file = memory = read_file(location, &size, &problem);
        if (file == NULL) {
            return problem;
        }
    } else if (!built_in_find(location->path, &file, &size)) {
        return "not a program";
    }

    problem = load_file(task, file, size, argc, argv);
    memory_free(memory);
    return problem;
}

// ---- Running ----

static void print_message(const char* name, const char* message, uint8_t color) {
    print_set_color(color, PRINT_COLOR_BLACK);
    print_str(name);
    print_str(": ");
    print_str(message);
    print_newline();
    print_set_color(PRINT_COLOR_WHITE, PRINT_COLOR_BLACK);
}

// Every program's task starts here.
static void run() {
    const struct Task* task = tasks_current();

    kernel_unlock();
    user_enter(task->start, task->stack, task->argc, task->argv);
}

struct Task* program_start(const struct Location* location, int argc, char** argv) {
    struct Task* task = tasks_new();
    const char* problem = NULL;

    if (task == NULL) {
        print_message(argv[0], "too many programs are running", PRINT_COLOR_LIGHT_RED);
        return NULL;
    }

    size_t length = strlen(argv[0]);
    memcpy(task->name, argv[0], length < TASK_NAME_SIZE ? length : TASK_NAME_SIZE - 1);
    task->argc = argc;
    task->heap_end = USER_HEAP_START;

    // Fill the program's memory from here, then hand it over to the new task.
    // Nothing in between lets other tasks run.
    user_memory_create();
    problem = load(task, location, argc, argv);
    if (problem == NULL && !open_files_init(task)) {
        problem = "not enough memory";
    }
    if (problem != NULL) {
        linux_program_end(task);
        user_memory_destroy();
        print_message(argv[0], problem, PRINT_COLOR_LIGHT_RED);
        return NULL;
    }

    task->user_memory = user_memory_switch(0);
    tasks_start(task, run);
    return task;
}

// Tell the user how a program ended, and make room for another.
static void finish(struct Task* task) {
    const char* message = task->ending == STOPPED ? "stopped"
        : task->ending == CRASHED ? "crashed"
        : task->exit_code != 0 ? "ended with a problem" : "done";
    bool is_background = task->is_background;

    // one that was stopped leaves its last picture
    if (!is_background && task->screen_size != 0 && task->ending != ENDED) {
        print_clear();
    }

    // for a program in the foreground, only say what isn't clear already
    print_start_line();
    if (is_background) {
        print_char('[');
        print_number(tasks_number(task));
        print_str("] ");
    }
    if (is_background || task->ending == STOPPED || (task->ending == ENDED && task->exit_code != 0)) {
        print_message(task->name, message, PRINT_COLOR_YELLOW);
    }

    tasks_free(task);
}

void program_wait(struct Task* task) {
    task->is_background = false;
    keyboard_take_background_key(); // forget earlier ones
    tasks_set_foreground(task);
    game_switch();

    while (task->state != TASK_ENDED) {
        if (console_current()->is_closing) {
            task->is_stop_wanted = true;
        } else if (keyboard_take_background_key()) {
            task->is_background = true;
            tasks_set_foreground(tasks_current());
            game_switch();
            if (task->screen_size != 0) {
                print_clear();
            }
            print_start_line();
            program_print_background(task);
            return;
        }
        net_idle();
        timer_rest();
    }

    finish(task);
}

void program_print_background(const struct Task* task) {
    print_char('[');
    print_number(tasks_number(task));
    print_str("] ");
    print_str(task->name);
    print_str(" is running in the background\n");
}

static bool is_here(const struct Task* task) {
    return !task->is_system && task->console == console_current();
}

bool program_is_any_left() {
    for (int i = 1; i < MAX_TASKS; i++) {
        if (tasks_get(i)->state != TASK_FREE && is_here(tasks_get(i))) {
            return true;
        }
    }

    return false;
}

bool program_has_ended() {
    for (int i = 1; i < MAX_TASKS; i++) {
        if (tasks_get(i)->state == TASK_ENDED && is_here(tasks_get(i))) {
            return true;
        }
    }

    return false;
}

void program_report_ended() {
    for (int i = 1; i < MAX_TASKS; i++) {
        if (tasks_get(i)->state == TASK_ENDED && is_here(tasks_get(i))) {
            finish(tasks_get(i));
        }
    }
}

void program_stop_task(struct Task* task) {
    task->is_stop_wanted = true;
    if (task->console != console_current()) {
        return; // its own command line waits for it
    }
    while (task->state != TASK_ENDED) {
        timer_rest();
    }
    finish(task);
}

void program_stop_all() {
    for (int i = 1; i < MAX_TASKS; i++) {
        if (tasks_get(i)->state != TASK_FREE && is_here(tasks_get(i))) {
            program_stop_task(tasks_get(i));
        }
    }
}

// ---- Ending ----

__attribute__((noreturn))
static void end(enum Ending ending) {
    interrupts_enable(); // this may come from an interrupt, and can take a while

    tasks_current()->ending = ending;
    // a program that ended by itself gets to keep what it was writing
    open_files_end(ending == ENDED);
    linux_program_end(tasks_current());
    game_end();
    app_screen_end();
    user_memory_destroy();
    tasks_end();
}

void program_exit(int code) {
    tasks_current()->exit_code = code;
    end(ENDED);
}

void program_stop() {
    end(STOPPED);
}

void program_crashed() {
    end(CRASHED);
}

uint64_t program_grow(uint64_t size) {
    struct Task* task = tasks_current();
    uint64_t start = task->heap_end;

    if (size == 0 || size > USER_HEAP_END - start) {
        return 0;
    }

    // whole pages, so that each request starts on a new one
    uint64_t num_pages = (size + PAGE_SIZE - 1) / PAGE_SIZE;
    if (num_pages + num_pages / 512 + PROGRAM_KEEP_FREE_PAGES > pages_available()) {
        return 0;
    }
    for (uint64_t i = 0; i < num_pages; i++) {
        // other programs may take memory while this one waits
        if (i % 256 == 255) {
            tasks_yield();
        }
        if (task->is_stop_wanted || pages_available() < PROGRAM_KEEP_FREE_PAGES
            || user_memory_add_page(start + i * PAGE_SIZE, true, false) == NULL) {
            return 0;
        }
    }

    task->heap_end += num_pages * PAGE_SIZE;
    return start;
}
