#include "program.h"
#include "services.h"
#include "app_screen.h"
#include "boot_info.h"
#include "built_in.h"
#include "command_line.h"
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
#include "pixel_windows.h"
#include "print.h"
#include "processors.h"
#include "net.h"
#include "streams.h"
#include "sound.h"
#include "string.h"
#include "tasks.h"
#include "timer.h"
#include "user_memory.h"
#include "user_mode.h"

#define PATIENCE 2000 // ms that a program without a window gets to end itself
#define MAX_FILE_SIZE (128 * 1024 * 1024) // it can have more in it than what gets loaded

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

    return permissions_check(location, ACCESS_RUN) == FAT_OK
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

    // ours come before those for Linux
    static const char* const folders[] = { "/programs", LINUX_PROGRAMS };
    for (int i = 0; i < 2; i++) {
        location->drive = location_current()->drive;
        memcpy(location->path, folders[i], strlen(folders[i]) + 1);
        if (location_add(location->path, name, strlen(name)) && is_file(location)) {
            return true;
        }
    }
    return false;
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

    struct FatChain chain = fat_chain_start(volume, &entry);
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

static uint64_t text_size(int argc, char** argv) {
    uint64_t size = 0;

    for (int i = 0; i < argc; i++) {
        size += strlen(argv[i]) + 1;
    }
    return size;
}

// Make the stack, with the arguments at the end of it:
//   ... | argv[0] argv[1] ... NULL | the text they point to | end
static const char* make_stack(int argc, char** argv, uint64_t* stack, uint64_t* user_argv) {
    uint8_t* last_page = NULL;

    for (uint64_t address = USER_STACK_END - USER_STACK_SIZE; address < USER_STACK_END; address += PAGE_SIZE) {
        last_page = user_memory_add_page(address, true, false);
        if (last_page == NULL) {
            return "not enough memory";
        }
    }

    if (argc > MAX_ARGUMENTS || text_size(argc, argv) > PAGE_SIZE - sizeof(uint64_t) * (MAX_ARGUMENTS + 4)) {
        return "too many arguments";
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
    return NULL;
}

static const char* load_parts(const uint8_t* file, uint64_t base) {
    struct ElfPart part;
    uint32_t index = 0;

    while (elf_next_part(file, &index, &part)) {
        if (part.size / PAGE_SIZE + PROGRAM_KEEP_FREE_PAGES > user_memory_room() || !load_part(&part, base)) {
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

    if (path == NULL || !linux_find_system(path, &location)) {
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

// base is 0 for a program with a fixed address.
static const char* load_linux(struct Task* task, const uint8_t* file, uint32_t size, uint64_t base, const struct ProgramPlan* plan) {
    const char* path;
    uint64_t start = task->start + base;
    bool has_loader = elf_needs_loader(file, size, &path);
    const char* problem = load_parts(file, base);

    task->start = start;
    if (problem == NULL && has_loader) {
        problem = load_loader(path, &task->start);
    }
    if (problem != NULL) {
        return problem;
    }

    const struct LinuxImage image = { file, base, start, has_loader ? USER_LOADER_START : 0 };
    return linux_program_init(task, &image, plan);
}

// Our own programs have a fixed address. Those for Linux are usually movable. If not, they
// get a low part of the memory (see user_memory.h).
static const char* load_file(struct Task* task, const uint8_t* file, uint32_t size, const struct ProgramPlan* plan) {
    const char* problem;

    if (elf_check(file, size, false, USER_START, USER_IMAGE_END, &task->start)) {
        problem = load_parts(file, 0);
        return problem != NULL ? problem : make_stack(plan->count, plan->words, &task->stack, &task->argv);
    }

    if (elf_check(file, size, true, 0, USER_IMAGE_END - USER_START, &task->start)) {
        return load_linux(task, file, size, USER_START, plan);
    }
    if (elf_check(file, size, false, USER_LOW_START, user_memory_low_end(), &task->start)) {
        return user_memory_add_low() ? load_linux(task, file, size, 0, plan) : "not enough memory";
    }
    if (elf_check(file, size, false, 0, USER_START, &task->start)) {
        return "this Linux program has an address that Folf-OS can't give it (see docs/linux.md)";
    }
    return "not a program";
}

// ---- Scripts ----

// A file can start with "#!" and the program that runs it, like "#!/bin/sh".
#define SCRIPT_LINE 128

struct Script {
    char line[SCRIPT_LINE];
    char path[PATH_SIZE + 8]; // of the script itself
    struct ProgramPlan plan;
    char* words[];
};

static bool find_script_program(const char* name, struct Location* location) {
    if (name[0] == '/' && linux_find_system(name, location)) {
        linux_find_other_program(location);
        return is_file(location);
    }
    return program_find(name, location);
}

// Scripts are from Linux, so they want its programs first.
static bool find_by_name(const char* name, struct Location* location) {
    char path[SCRIPT_LINE + sizeof(LINUX_PROGRAMS "/")] = LINUX_PROGRAMS "/";

    if (name[0] == '/') {
        return find_script_program(name, location);
    }
    memcpy(path + strlen(path), name, strlen(name) + 1);
    return (linux_find_system(path, location) && is_file(location)) || program_find(name, location);
}

// Make a plan for the program that runs a script. NULL if it isn't there.
static struct Script* make_script(const struct ProgramPlan* old, const uint8_t* file, uint32_t size) {
    struct Script* script = memory_alloc(sizeof(*script) + (old->count + 2) * sizeof(char*));
    uint32_t length = 0;
    char* rest;
    char* name;
    char* argument;
    int count = 0;

    if (script == NULL) {
        return NULL;
    }
    for (uint32_t i = 2; i < size && file[i] != '\n' && length < SCRIPT_LINE - 1; i++) {
        if (file[i] != '\r') {
            script->line[length++] = file[i] == '\t' ? ' ' : file[i];
        }
    }

    rest = script->line;
    bool has_name = command_line_next_word(&rest, &name);
    bool has_argument = has_name && command_line_next_word(&rest, &argument);
    bool is_by_name = has_argument && (strcmp(name, "/usr/bin/env") == 0 || strcmp(name, "/bin/env") == 0);
    if (is_by_name) {
        name = argument; // that one only looks for the program
        has_argument = command_line_next_word(&rest, &argument);
    }
    script->plan = *old;
    if (!has_name || !(is_by_name ? find_by_name : find_script_program)(name, &script->plan.location)) {
        memory_free(script);
        return NULL;
    }

    uint32_t drive_length = strlen(old->location.drive->name);
    if (old->location.drive != location_current()->drive) {
        memcpy(script->path, old->location.drive->name, drive_length);
        script->path[drive_length++] = ':';
    } else {
        drive_length = 0;
    }
    memcpy(script->path + drive_length, old->location.path, strlen(old->location.path) + 1);

    script->words[count++] = name;
    if (has_argument) {
        script->words[count++] = argument;
    }
    script->words[count++] = script->path;
    for (int i = 1; i < old->count; i++) {
        script->words[count++] = old->words[i];
    }
    script->plan.words = script->words;
    script->plan.count = count;
    return script;
}

// Put a program in memory. Returns what is wrong, or NULL if it worked.
static const char* load(struct Task* task, const struct ProgramPlan* plan, bool can_be_script) {
    const struct Location* location = &plan->location;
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

    if (size > 2 && file[0] == '#' && file[1] == '!' && can_be_script) {
        struct Script* script = make_script(plan, file, size);

        problem = script != NULL ? load(task, &script->plan, false) : "the program that runs this script isn't there";
        memory_free(script);
    } else {
        problem = load_file(task, file, size, plan);
    }
    memory_free(memory);
    return problem;
}

// Prepare a task and its memory. The current memory is replaced, so the caller must
// have put it aside.
static const char* prepare(struct Task* task, const struct ProgramPlan* plan) {
    task->argc = plan->count;
    task->heap_end = USER_HEAP_START;
    task->input = plan->input;
    task->output = plan->output;

    const char* problem = load(task, plan, true);
    if (problem == NULL && task->files == NULL && !open_files_init(task)) {
        problem = "not enough memory";
    }
    if (problem != NULL) {
        linux_program_end(task);
        user_memory_destroy();
    }
    if (problem != NULL || task->linux_program != NULL) {
        task->input = NULL; // a Linux program has them as open files
        task->output = NULL;
    }
    stream_keep(task->input);
    stream_keep(task->output);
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

#define KEEP_FREE_TASKS 8 // that only the user can use, in case programs start too many

// One service can't take the places of everything else.
static bool is_service_full(const struct Identity* identity) {
    int count = 0;

    for (int i = 1; i < MAX_TASKS && identity != NULL; i++) {
        count += tasks_get(i)->state != TASK_FREE && tasks_get(i)->identity == identity;
    }
    return count >= SERVICE_MOST_TASKS;
}

struct Task* program_new_task(struct Task* parent) {
    const struct Identity* identity = tasks_current()->identity;
    bool is_for_user = parent == NULL && identity == NULL;
    struct Task* task = is_for_user || (tasks_count_free() > KEEP_FREE_TASKS && !is_service_full(identity)) ? tasks_new() : NULL;

    if (task != NULL) {
        task->identity = identity;
    }
    if (task != NULL && parent != NULL) {
        task->parent = parent;
        task->group = parent->group;
        task->is_detached = tasks_program(parent)->is_detached;
        memcpy(task->name, parent->name, TASK_NAME_SIZE);
    }
    return task;
}

struct Task* program_new_thread() {
    struct Task* program = tasks_program(tasks_current());
    struct Task* thread = !tasks_current()->is_stop_wanted && tasks_count_free() > KEEP_FREE_TASKS && !is_service_full(program->identity) ? tasks_new() : NULL;

    if (thread != NULL) {
        thread->identity = program->identity;
        thread->program = program;
        thread->linux_program = program->linux_program;
        thread->user_memory = user_memory_current();
        memcpy(thread->name, program->name, TASK_NAME_SIZE);
    }
    return thread;
}

void program_start_thread(struct Task* thread, void (*run)()) {
    thread->files = thread->program->files;
    thread->program->num_threads++;
    thread->program->had_threads = true;
    tasks_start(thread, run);
    thread->color = tasks_current()->color;
    tasks_wake(thread);
}

// Wait until only the first thread is left.
static void wait_for_threads(const struct Task* program) {
    while (program->num_threads > 0) {
        timer_rest();
    }
}

struct Task* program_start(const struct ProgramPlan* plan, const char** problem) {
    struct Task* task = program_new_task(plan->parent);
    struct ProgramPlan normal = *plan;

    if (task == NULL) {
        *problem = "too many programs are running";
        return NULL;
    }
    normal.settings_count = -1;
    program_set_name(task, plan->words[0]);

    // Fill the program's memory from here, then hand it over to the new task.
    // Nothing in between lets other tasks run.
    uint64_t old_memory = user_memory_switch(0);
    user_memory_put_aside(old_memory);
    *problem = prepare(task, &normal);
    task->user_memory = user_memory_switch(old_memory);
    user_memory_put_aside(0);
    if (*problem != NULL) {
        return NULL;
    }

    task->is_detached = plan->parent != NULL && plan->parent->is_detached;
    task->group = plan->group != 0 ? plan->group : tasks_number(task);
    task->job = plan->parent != NULL ? 0 : plan->job != 0 ? plan->job : tasks_number(task);
    tasks_start(task, run);
    return task;
}

enum ProgramResult program_replace(const struct ProgramPlan* plan, const char** problem) {
    struct Task* task = tasks_current();
    struct Task* next = memory_alloc(sizeof(*next)); // only to collect everything

    if (next == NULL) {
        return PROGRAM_NO_MEMORY;
    }
    next->files = task->files;
    uint64_t old_memory = user_memory_switch(0);
    user_memory_put_aside(old_memory);
    *problem = prepare(next, plan);
    uint64_t new_memory = user_memory_switch(old_memory);
    user_memory_put_aside(0);
    if (*problem != NULL) {
        memory_free(next);
        return strcmp(*problem, "not enough memory") == 0 ? PROGRAM_NO_MEMORY
            : strcmp(*problem, "too many arguments") == 0 ? PROGRAM_TOO_LONG
            : strcmp(*problem, "not a program") == 0 ? PROGRAM_IS_NONE : PROGRAM_OTHER_PROBLEM;
    }

    // From here on, nothing can go wrong. Only the first thread can get here.
    task->is_replacing = true;
    tasks_stop_threads(task);
    wait_for_threads(task);
    task->is_replacing = false;
    user_memory_destroy();
    user_memory_switch(new_memory);
    if (next->linux_program != NULL) {
        linux_program_take(next->linux_program, task->linux_program);
    } else {
        task->signals_waiting = 0;
        task->signals_for_any = 0;
        task->signals_blocked = 0; // our own programs know nothing about signals
        task->signals_ignored = 0;
    }
    task->signals_caught = 0;
    linux_program_end(task);

    task->linux_program = next->linux_program;
    task->linux_thread = next->linux_thread;
    task->input = next->input;
    task->output = next->output;
    task->start = next->start;
    task->stack = next->stack;
    task->argc = next->argc;
    task->argv = next->argv;
    task->heap_end = next->heap_end;
    task->wants_control_keys = next->wants_control_keys;
    task->wants_all_keys = false;
    task->wants_stop_keys = false;
    task->thread_pointer = 0;
    user_mode_set_thread_pointer(0);
    program_set_name(task, plan->words[0]);
    memory_free(next);
    return PROGRAM_FINE;
}

void program_enter() {
    uint8_t floats[FLOATS_SIZE] __attribute__((aligned(FLOATS_ALIGNMENT)));

    floats_clear(floats);
    floats_load_unsafe(floats, true);
    run();
    __builtin_unreachable();
}

void program_set_name(struct Task* task, const char* name) {
    size_t length = strlen(name);

    // without the folders
    for (size_t i = 0; name[i] != '\0'; i++) {
        if (name[i] == '/' && name[i + 1] != '\0') {
            program_set_name(task, name + i + 1);
            return;
        }
    }
    memset(task->name, 0, TASK_NAME_SIZE);
    memcpy(task->name, name, length < TASK_NAME_SIZE ? length : TASK_NAME_SIZE - 1);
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
    if (is_background && !task->is_quiet) {
        print_char('[');
        print_number(tasks_number(task));
        print_str("] ");
    }
    if (!task->is_quiet && (is_background || task->ending == STOPPED || (task->ending == ENDED && task->exit_code != 0))) {
        print_message(task->name, message, PRINT_COLOR_YELLOW);
    }

    tasks_free(task);
}

// Go through the tasks that were started together by this command line.
static struct Task* next_in_job(int job, struct Task* last) {
    for (int i = last == NULL ? 1 : tasks_number(last) + 1; i < MAX_TASKS; i++) {
        struct Task* task = tasks_get(i);

        if (task->state != TASK_FREE && task->program == NULL && task->job == job && task->parent == NULL && task->console == console_current()) {
            return task;
        }
    }

    return NULL;
}

static bool is_job_running(int job) {
    for (struct Task* task = next_in_job(job, NULL); task != NULL; task = next_in_job(job, task)) {
        if (task->state != TASK_ENDED) {
            return true;
        }
    }

    return false;
}

// Does nothing in this job run, because of Ctrl+Z?
static bool is_job_paused(int job) {
    bool is_paused = false;

    for (struct Task* task = next_in_job(job, NULL); task != NULL; task = next_in_job(job, task)) {
        if (task->state != TASK_ENDED && !task->is_paused) {
            return false;
        }
        is_paused |= task->state != TASK_ENDED;
    }

    return is_paused;
}

static bool is_here(const struct Task* task) {
    return !task->is_system && !task->is_detached && task->program == NULL && task->console == console_current();
}

// Programs that nobody waits for, because whoever started them is gone.
static void free_forgotten(int job) {
    for (int i = 1; i < MAX_TASKS; i++) {
        struct Task* task = tasks_get(i);

        if (task->state == TASK_ENDED && task->parent == NULL && task->is_quiet && task->job != job && is_here(task)) {
            tasks_free(task);
        }
    }
}

// The one that got the keys before Ctrl+Z, if it is still there
static struct Task* find_reader(struct Task* task) {
    for (int i = 1; i < MAX_TASKS; i++) {
        struct Task* other = tasks_get(i);

        if (other == task->last_reader && other->state != TASK_FREE && other->state != TASK_ENDED && tasks_first(other) == task) {
            return other;
        }
    }

    return task;
}

void program_wait(struct Task* task) {
    int job = task->job;

    for (struct Task* other = next_in_job(job, NULL); other != NULL; other = next_in_job(job, other)) {
        other->is_background = false;
    }
    tasks_set_foreground(find_reader(task));
    program_continue(task);
    game_switch();

    while (is_job_running(job)) {
        free_forgotten(job);
        if (console_current()->is_closing) {
            program_stop_all();
            return;
        } else if (is_job_paused(job)) {
            for (struct Task* other = next_in_job(job, NULL); other != NULL; other = next_in_job(job, other)) {
                other->is_background = true;
            }
            task->last_reader = tasks_foreground();
            tasks_set_foreground(tasks_current());
            game_switch();
            if (task->screen_size != 0) {
                print_clear();
            }
            print_start_line();
            program_print_background(task);
            return;
        }
        net_poll();
        timer_rest();
    }

    // programs that they started may still be there
    tasks_set_foreground(tasks_current());
    for (struct Task* other = next_in_job(job, NULL); other != NULL; other = next_in_job(job, other)) {
        finish(other);
    }
}

void program_continue(struct Task* task) {
    for (struct Task* other = next_in_job(task->job, NULL); other != NULL; other = next_in_job(task->job, other)) {
        if (other->state != TASK_ENDED) {
            tasks_interrupt_group(other, SIGNAL_CONTINUE);
        }
    }
}

bool program_take_foreground() {
    struct Task* old = tasks_foreground();
    struct Task* task = tasks_program(tasks_current());

    if (tasks_current()->own_console != NULL || !tasks_is_foreground()) {
        return false;
    }
    if (old != task) {
        tasks_set_foreground(task);
        if (old->game != NULL || task->game != NULL) {
            game_switch();
        }
    }
    return true;
}

void program_print_background(const struct Task* task) {
    print_char('[');
    print_number(tasks_number(task));
    print_str("] ");
    print_str(task->name);
    print_str(task->is_paused ? " is paused\n" : " is running in the background\n");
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
    free_forgotten(0);
    for (int i = 1; i < MAX_TASKS; i++) {
        if (tasks_get(i)->state == TASK_ENDED && tasks_get(i)->parent == NULL && is_here(tasks_get(i))) {
            return true;
        }
    }

    return false;
}

void program_report_ended() {
    for (int i = 1; i < MAX_TASKS; i++) {
        if (tasks_get(i)->state == TASK_ENDED && tasks_get(i)->parent == NULL && is_here(tasks_get(i))) {
            finish(tasks_get(i));
        }
    }
}

static bool is_started_by(const struct Task* task, const struct Task* first) {
    while (task != NULL && task != first) {
        task = task->parent;
    }
    return task != NULL;
}

void program_stop_task(struct Task* task) {
    for (int i = 1; i < MAX_TASKS; i++) {
        struct Task* other = tasks_get(i);

        if (other->state != TASK_FREE && other->state != TASK_ENDED && other->program == NULL && (tasks_is_same_group(other, task) || is_started_by(other, task))) {
            tasks_interrupt(other, SIGNAL_KILL);
        }
    }
    if (task->console != console_current() || task->parent != NULL) {
        return; // someone else waits for it
    }
    while (task->state != TASK_ENDED) {
        timer_rest();
    }
    finish(task);
}

void program_stop_all() {
    // those that were started by others are passed on to this command line when
    // the others end
    while (program_is_any_left()) {
        for (int i = 1; i < MAX_TASKS; i++) {
            if (tasks_get(i)->state != TASK_FREE && is_here(tasks_get(i))) {
                tasks_interrupt(tasks_get(i), SIGNAL_KILL);
            }
        }
        program_report_ended();
        timer_rest();
    }

    // the others go on without this window
    for (int i = 1; i < MAX_TASKS; i++) {
        struct Task* task = tasks_get(i);

        if (task->state != TASK_FREE && tasks_program(task)->is_detached) {
            if (task->own_console == console_current()) {
                task->own_console = console_background();
            }
            if (task->console == console_current()) {
                task->console = console_background();
            }
        }
    }
}

void program_stop_detached() {
    uint64_t start = timer_ms();
    bool is_any_left = true;

    for (int round = 0; is_any_left; round++) {
        bool is_late = timer_ms() - start > PATIENCE;

        is_any_left = false;
        for (int i = 1; i < MAX_TASKS; i++) {
            struct Task* task = tasks_get(i);

            if (task->state != TASK_FREE && task->state != TASK_ENDED && task->program == NULL && task->is_detached && task->identity == NULL) {
                is_any_left = true;
                if (round == 0 || is_late) {
                    tasks_interrupt(task, is_late ? SIGNAL_KILL : SIGNAL_TERMINATE);
                    tasks_interrupt(task, SIGNAL_CONTINUE);
                }
            }
        }
        net_poll();
        timer_rest();
    }
}

// ---- Programs that start others ----

struct Task* program_next_child(const struct Task* parent, struct Task* last) {
    for (int i = last == NULL ? 1 : tasks_number(last) + 1; i < MAX_TASKS; i++) {
        if (tasks_get(i)->state != TASK_FREE && tasks_get(i)->program == NULL && tasks_get(i)->parent == parent) {
            return tasks_get(i);
        }
    }

    return NULL;
}

// The programs that this one started and didn't wait for now belong to nobody. They end
// with the window.
static void leave_children() {
    for (struct Task* child = program_next_child(tasks_current(), NULL); child != NULL; child = program_next_child(tasks_current(), child)) {
        if (child->state == TASK_ENDED) {
            tasks_free(child);
        } else {
            if (child->is_paused) {
                tasks_interrupt(child, SIGNAL_HANG_UP); // nobody is left who could let it go on
                tasks_interrupt(child, SIGNAL_CONTINUE);
            }
            child->parent = NULL;
            child->job = tasks_number(child);
            child->is_background = true;
            child->is_quiet = true;
        }
    }
}

// ---- Ending ----

__attribute__((noreturn))
static void end_thread() {
    struct Task* task = tasks_current();

    linux_thread_end(task);
    // what it didn't get to, another one can do
    __atomic_or_fetch(&task->program->signals_for_any, task->signals_waiting, __ATOMIC_SEQ_CST);
    task->files = NULL; // those belong to the program
    task->program->num_threads--;
    tasks_end();
}

// Any thread can end the program, but the first one has to clean up. So the others tell
// it how, and it waits until they are gone.
__attribute__((noreturn))
static void end(enum Ending ending, int exit_code) {
    interrupts_enable(); // this may come from an interrupt, and can take a while

    struct Task* program = tasks_program(tasks_current());
    bool is_first = program == tasks_current();
    program->is_paused = false;
    if (!program->is_ending && (is_first || !program->is_replacing)) {
        program->is_ending = true;
        program->ending = ending;
        program->exit_code = exit_code;
        tasks_stop_threads(program);
        program->is_stop_wanted |= !is_first;
    }
    if (!is_first) {
        end_thread();
    }
    wait_for_threads(program);
    if (program->ending == ENDED) {
        program->is_stop_wanted = false; // or saving and closing would hurry
    }

    // a program that ended by itself gets to keep what it was writing
    open_files_end(program->ending == ENDED);
    linux_program_end(tasks_current());
    game_end();
    sound_end(program->ending == ENDED);
    app_screen_end();
    pixel_windows_end();
    stream_release(tasks_current()->input);
    stream_release(tasks_current()->output);
    tasks_current()->input = NULL;
    tasks_current()->output = NULL;
    user_memory_destroy();
    leave_children();
    struct Task* task = tasks_current();
    if (task->parent != NULL && (task->parent->signals_ignored & SIGNAL_BIT(SIGNAL_CHILD))) {
        task->parent = NULL; // it said that it won't wait for any
        task->job = tasks_number(task);
        task->is_quiet = true;
    } else if (task->parent != NULL) {
        tasks_interrupt(task->parent, SIGNAL_CHILD);
    }
    tasks_end();
}

void program_exit(int code) {
    end(ENDED, code);
}

void program_exit_thread(int code) {
    struct Task* task = tasks_current();

    interrupts_enable();
    if (task->program != NULL) {
        end_thread();
    }
    task->signals_blocked = UINT64_MAX; // so the other threads get them
    while (task->num_threads > 0 && !task->is_stop_wanted) {
        timer_rest();
    }
    if (task->is_stop_wanted) {
        program_stop();
    }
    program_exit(code);
}

void program_stop() {
    end(STOPPED, 0);
}

void program_crashed() {
    end(CRASHED, 0);
}

uint64_t program_grow(uint64_t size) {
    struct Task* task = tasks_current();
    uint64_t start = task->heap_end;

    if (size == 0 || size > USER_HEAP_END - start) {
        return 0;
    }

    // whole pages, so that each request starts on a new one
    uint64_t num_pages = (size + PAGE_SIZE - 1) / PAGE_SIZE;
    if (num_pages + num_pages / 512 + PROGRAM_KEEP_FREE_PAGES > user_memory_room()) {
        return 0;
    }
    for (uint64_t i = 0; i < num_pages; i++) {
        // other programs may take memory while this one waits
        if (i % 256 == 255) {
            tasks_yield();
        }
        if (task->is_stop_wanted || user_memory_room() < PROGRAM_KEEP_FREE_PAGES
            || user_memory_add_page(start + i * PAGE_SIZE, true, false) == NULL) {
            return 0;
        }
    }

    task->heap_end += num_pages * PAGE_SIZE;
    return start;
}
