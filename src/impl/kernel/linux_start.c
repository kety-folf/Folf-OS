#include "linux_calls.h"
#include "memory.h"
#include "permissions.h"
#include "print.h"
#include "processors.h"
#include "program.h"
#include "streams.h"
#include "string.h"
#include "timer.h"
#include "user_memory.h"
#include "user_mode.h"

// Linux programs start others in two steps: "fork" makes a copy of the program, and
// the copy then becomes another program with "execve".

// What clone can share. This is only for whole copies; for threads see linux_threads.c.
#define SHARE_MEMORY 0x100
#define SHARE_UNTIL_START 0x4000 // the first program would wait for the copy
#define SAME_PROGRAM 0x10000 // a thread
#define SET_POINTER 0x80000
#define SET_PARENT_NUMBER 0x100000
#define CLEAR_CHILD_NUMBER 0x200000 // when it ends
#define SET_CHILD_NUMBER 0x1000000

#define TEXTS_SIZE (128 * 1024) // for all arguments and settings together
#define MAX_TEXTS 4096
#define HIGHEST_ADDRESS 0x7FFFFFFFF000

// ---- Making a copy ----

void linux_run_copy() {
    struct CpuState state = tasks_current()->linux_thread->start_state;

    kernel_unlock();
    user_continue(&state);
}

int64_t linux_fork(uint64_t flags, uint64_t stack, uint64_t parent_number, uint64_t child_number, uint64_t pointer) {
    struct Task* task = tasks_current();

    if (flags & SAME_PROGRAM) {
        return linux_start_thread(flags, stack, parent_number, child_number, pointer);
    }
    if ((flags & SHARE_MEMORY) && !(flags & SHARE_UNTIL_START)) {
        return LINUX_UNKNOWN_CALL; // another program can't use the same memory
    }

    // this can take a while, so the new task must not be chosen before it
    uint64_t memory = user_memory_copy();
    struct Task* child = memory != 0 ? program_new_task(tasks_program(task)) : NULL;
    if (child == NULL || !linux_program_copy(child, task)) {
        if (child != NULL) {
            tasks_free(child);
        }
        uint64_t old = user_memory_switch(memory);
        user_memory_destroy();
        user_memory_switch(old);
        return memory != 0 && child == NULL ? LINUX_TRY_AGAIN : LINUX_NO_MEMORY;
    }

    int32_t number = tasks_number(child);
    struct LinuxThread* thread = child->linux_thread;
    thread->start_state = *task->linux_thread->state;
    thread->start_state.rax = 0; // that is how it knows that it is the copy
    if (stack != 0) {
        thread->start_state.rsp = stack;
    }
    if ((flags & SET_POINTER) && pointer < HIGHEST_ADDRESS) {
        child->thread_pointer = pointer;
    }
    thread->number_address = flags & CLEAR_CHILD_NUMBER ? child_number : 0;

    if ((flags & SET_PARENT_NUMBER) && user_memory_check(parent_number, sizeof(number), true)) {
        memcpy((void*) parent_number, &number, sizeof(number));
    }
    if (flags & SET_CHILD_NUMBER) {
        uint64_t old = user_memory_switch(memory);
        if (user_memory_check(child_number, sizeof(number), true)) {
            memcpy((void*) child_number, &number, sizeof(number));
        }
        user_memory_switch(old);
    }

    child->user_memory = memory;
    tasks_start(child, linux_run_copy);
    child->color = task->color;
    __asm__ volatile ("fxsave %0" : "=m"(child->float_registers));
    return number;
}

// ---- Becoming another program ----

struct Texts {
    char* data;
    uint32_t used;
    char** list;
    int count;
};

// Copy a list of texts, which ends with a zero. The program's memory is gone when the
// new one gets them.
static int64_t copy_list(struct Texts* texts, uint64_t address, int* count) {
    int start = texts->count;

    for (; address != 0; address += sizeof(uint64_t)) {
        uint64_t text;

        if (!user_memory_check(address, sizeof(text), false)) {
            return LINUX_BAD_ADDRESS;
        }
        memcpy(&text, (const void*) address, sizeof(text));
        if (text == 0) {
            break;
        }
        if (texts->count == MAX_TEXTS - 1 || texts->used == TEXTS_SIZE) {
            return LINUX_TOO_LONG;
        }

        char* copy = texts->data + texts->used;
        if (!user_memory_copy_text(text, copy, TEXTS_SIZE - texts->used)) {
            return user_memory_check(text, 1, false) ? LINUX_TOO_LONG : LINUX_BAD_ADDRESS;
        }
        texts->list[texts->count++] = copy;
        texts->used += strlen(copy) + 1;
    }

    *count = texts->count - start;
    return 0;
}

static int64_t find_file(uint64_t path, struct Location* location) {
    struct FatEntry entry;
    int64_t result = linux_find_path(LINUX_CURRENT_FOLDER, path, location);

    if (result == 0) {
        linux_find_other_program(location);
        result = linux_problem(permissions_check(location, ACCESS_READ));
    }
    if (result == 0) {
        result = linux_problem(fat_find(&location->drive->volume, location->path, &entry));
    }
    return result == 0 && entry.is_folder ? LINUX_NO_PERMISSION : result;
}

// A stream for one of our own programs, from an open file number.
static struct Stream* make_stream(uint64_t number, bool is_output) {
    const struct LinuxFile* file = linux_get_file(number);

    if (file != NULL && file->kind == LINUX_TERMINAL) {
        return NULL;
    }
    if (file != NULL && file->stream != NULL && (is_output ? linux_can_write(file) : linux_can_read(file))) {
        return stream_keep(file->stream);
    }
    return stream_make_nothing(); // without memory it is the screen, which does no harm
}

static int64_t replace(uint64_t path, uint64_t arguments, uint64_t settings, struct Texts* texts) {
    struct ProgramPlan plan = { .settings_count = -1 };
    const char* problem;
    int64_t result = find_file(path, &plan.location);

    if (result == 0) {
        result = copy_list(texts, arguments, &plan.count);
    }
    if (result == 0) {
        result = copy_list(texts, settings, &plan.settings_count);
    }
    if (result != 0) {
        return result;
    }
    plan.words = texts->list;
    plan.settings = texts->list + plan.count;
    if (plan.count == 0) {
        return LINUX_BAD_VALUE; // the first one is its name
    }

    plan.input = make_stream(0, false);
    plan.output = make_stream(1, true);
    enum ProgramResult replaced = program_replace(&plan, &problem);
    stream_release(plan.input);
    stream_release(plan.output);
    switch (replaced) {
        case PROGRAM_FINE: return 0;
        case PROGRAM_NO_MEMORY: return LINUX_NO_MEMORY;
        case PROGRAM_TOO_LONG: return LINUX_TOO_LONG;
        case PROGRAM_IS_NONE: return LINUX_NOT_A_PROGRAM;
        default:
            // Linux has no number that explains this
            print_set_color(PRINT_COLOR_LIGHT_RED, PRINT_COLOR_BLACK);
            print_str(plan.words[0]);
            print_str(": ");
            print_str(problem);
            print_newline();
            print_set_color(PRINT_COLOR_WHITE, PRINT_COLOR_BLACK);
            return LINUX_BAD_VALUE;
    }
}

int64_t linux_replace(uint64_t path, uint64_t arguments, uint64_t settings) {
    if (tasks_current()->program != NULL) {
        return LINUX_NOT_SUPPORTED; // others know the program by the number of its first thread
    }

    struct Texts texts = { .data = memory_alloc(TEXTS_SIZE), .list = memory_alloc(MAX_TEXTS * sizeof(char*)) };
    int64_t result = texts.data != NULL && texts.list != NULL ? replace(path, arguments, settings, &texts) : LINUX_NO_MEMORY;

    memory_free(texts.data);
    memory_free(texts.list);
    if (result == 0) {
        program_enter(); // the old program is gone, so there is nothing to go back to
    }
    return result;
}

// ---- Waiting for others ----

#define WAIT_NOT 1 // only look

static bool is_wanted(const struct Task* child, int64_t which) {
    return which == -1 || (which > 0 ? tasks_number(child) == which : child->group == (which == 0 ? tasks_program(tasks_current())->group : -which));
}

int64_t linux_wait_child(int64_t which, uint64_t address, int options, uint64_t usage) {
    const struct Task* program = tasks_program(tasks_current());

    if ((address != 0 && !user_memory_check(address, sizeof(int32_t), true))) {
        return LINUX_BAD_ADDRESS;
    }

    while (true) {
        bool is_any = false;

        for (struct Task* child = program_next_child(program, NULL); child != NULL; child = program_next_child(program, child)) {
            if (!is_wanted(child, which)) {
                continue;
            }
            is_any = true;
            if (child->state != TASK_ENDED) {
                continue;
            }

            int32_t status = child->ending == ENDED ? (child->exit_code & 0xFF) << 8 : child->signal;
            int64_t number = tasks_number(child);
            if (usage != 0) {
                int64_t result = linux_get_usage(usage);
                if (result != 0) {
                    return result;
                }
            }
            if (address != 0) {
                memcpy((void*) address, &status, sizeof(status));
            }
            tasks_free(child);
            return number;
        }

        if (!is_any) {
            return LINUX_NO_CHILD;
        }
        if (options & WAIT_NOT) {
            return 0;
        }
        if (tasks_is_interrupted()) {
            return LINUX_INTERRUPTED;
        }
        timer_rest();
    }
}

// ---- Groups ----

static struct Task* find_program(int64_t number) {
    struct Task* task = number == 0 ? tasks_program(tasks_current()) : number > 0 && number < MAX_TASKS ? tasks_get(number) : NULL;

    return task != NULL && task->state != TASK_FREE && task->program == NULL && !task->is_system && task->console == tasks_current()->console ? task : NULL;
}

int64_t linux_get_group(int64_t number) {
    const struct Task* task = find_program(number);

    return task != NULL ? task->group : LINUX_NO_PROGRAM;
}

static bool is_group(int64_t group) {
    for (int i = 1; i < MAX_TASKS; i++) {
        if (find_program(i) != NULL && tasks_get(i)->group == group) {
            return true;
        }
    }

    return false;
}

int64_t linux_set_group(int64_t number, int64_t group) {
    struct Task* task = find_program(number);
    const struct Task* program = tasks_program(tasks_current());

    if (task == NULL || (task != program && task->parent != program)) {
        return LINUX_NO_PROGRAM;
    }
    if (group == 0) {
        group = tasks_number(task);
    }
    if (group < 0) {
        return LINUX_BAD_VALUE;
    }
    if (group != tasks_number(task) && !is_group(group)) {
        return LINUX_NOT_PERMITTED;
    }
    task->group = group;
    return 0;
}

int64_t linux_leave_group() {
    struct Task* task = tasks_program(tasks_current());

    if (task->group == tasks_number(task)) {
        return LINUX_NOT_PERMITTED; // as on Linux, if it is the first one
    }
    task->group = tasks_number(task);
    return task->group;
}

int64_t linux_set_foreground(int32_t group) {
    struct Task* old = tasks_foreground();

    // A program in the background can't take the keys from the command line, or from
    // another program that the user started.
    if (old->is_system || tasks_first(old) != tasks_first(tasks_program(tasks_current()))) {
        return LINUX_NOT_PERMITTED;
    }
    if (old->group == group) {
        return 0;
    }
    for (int i = 1; i < MAX_TASKS; i++) {
        struct Task* task = find_program(i);

        if (task != NULL && task->group == group && task->state != TASK_ENDED && tasks_first(task) == tasks_first(tasks_program(tasks_current()))) {
            tasks_set_foreground(task);
            return 0;
        }
    }
    return LINUX_NOT_PERMITTED;
}
