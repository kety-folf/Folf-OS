#include "console.h"
#include "linux_program.h"
#include "desktop.h"
#include "elf.h"
#include "folder_call.h"
#include "linux_calls.h"
#include "memory.h"
#include "open_files.h"
#include "pages.h"
#include "permissions.h"
#include "program.h"
#include "random.h"
#include "string.h"
#include "terminals.h"
#include "timer.h"
#include "x11.h"
#include "user_memory.h"

#define TEXTS_SIZE (40 * PAGE_SIZE) // of the stack, for arguments and settings
#define NORMAL_SETTINGS 6

// What the kernel tells a program when it starts, as pairs of a number and a value
enum StartValue {
    START_END = 0,
    START_PARTS = 3, // where its list of parts is
    START_PART_SIZE = 4,
    START_NUM_PARTS = 5,
    START_PAGE_SIZE = 6,
    START_LOADER = 7,
    START_ADDRESS = 9,
    START_USER = 11,
    START_REAL_USER = 12,
    START_GROUP = 13,
    START_REAL_GROUP = 14,
    START_CPU = 16,
    START_TICKS = 17,
    START_IS_SECURE = 23,
    START_RANDOM = 25,
    START_NAME = 31,
};

// The start of the stack is made from the end: first the texts, then what points to
// them.
struct Stack {
    uint64_t position;
    uint64_t lowest;
    bool is_full;
};

static uint64_t push(struct Stack* stack, const void* data, uint64_t size) {
    if (size > stack->position - stack->lowest) {
        stack->is_full = true;
        return 0;
    }
    stack->position -= size;
    memcpy((void*) stack->position, data, size);
    return stack->position;
}

static uint64_t push_text(struct Stack* stack, const char* name, const char* text) {
    uint8_t zero = 0;

    push(stack, &zero, 1);
    push(stack, text, strlen(text));
    return push(stack, name, strlen(name));
}

static bool add_stack() {
    for (uint64_t address = USER_STACK_END - USER_LINUX_STACK_SIZE; address < USER_STACK_END; address += PAGE_SIZE) {
        if (user_memory_add_page(address, true, false) == NULL) {
            return false;
        }
    }

    return true;
}

static uint32_t get_cpu_abilities() {
    uint32_t a = 1, b, c, d;
    __asm__ volatile ("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
    return d;
}

static bool fill_stack(struct Task* task, const struct LinuxImage* image, const struct ProgramPlan* plan, uint64_t* list) {
    struct Stack stack = { USER_STACK_END, USER_STACK_END - TEXTS_SIZE, false };
    uint32_t count = 0;
    uint32_t num_parts;
    uint8_t random[16];
    struct Location home;

    folder_find_home(&home);
    random_bytes(random, sizeof(random));
    uint64_t random_address = push(&stack, random, sizeof(random));

    list[count++] = plan->count;
    for (int i = 0; i < plan->count; i++) {
        list[count++] = push_text(&stack, "", plan->words[i]);
    }
    uint64_t name = list[1];
    list[count++] = 0;

    for (int i = 0; i < plan->settings_count; i++) {
        list[count++] = push_text(&stack, "", plan->settings[i]);
    }
    if (plan->settings_count < 0) {
        list[count++] = push_text(&stack, "HOME=", home.path);
        list[count++] = push_text(&stack, "USER=", permissions_is_portable() ? "portable" : permissions_user());
        list[count++] = push_text(&stack, "PWD=", location_current()->path);
        list[count++] = push_text(&stack, "PATH=", LINUX_PROGRAMS ":/programs");
        list[count++] = push_text(&stack, "TERM=", "linux"); // see linux_screen.c
        if (desktop_is_running() && x11_is_allowed()) {
            list[count++] = push_text(&stack, "DISPLAY=", ":0"); // see x11.h
        }
    }
    list[count++] = 0;

    uint64_t parts = elf_find_part_list(image->file, &num_parts);
    uint64_t user = linux_get_user();
    const uint64_t values[][2] = {
        { START_PARTS, parts != 0 ? image->base + parts : 0 },
        { START_PART_SIZE, 56 },
        { START_NUM_PARTS, parts != 0 ? num_parts : 0 },
        { START_PAGE_SIZE, PAGE_SIZE },
        { START_LOADER, image->loader },
        { START_ADDRESS, image->start },
        { START_USER, user },
        { START_REAL_USER, user },
        { START_GROUP, user },
        { START_REAL_GROUP, user },
        { START_CPU, get_cpu_abilities() },
        { START_TICKS, 100 },
        { START_IS_SECURE, 0 },
        { START_RANDOM, random_address },
        { START_NAME, name },
        { START_END, 0 },
    };
    memcpy(list + count, values, sizeof(values));
    count += sizeof(values) / sizeof(list[0]);

    // the number of arguments has to be at a multiple of 16
    stack.position = (stack.position - count * 8) / 16 * 16 + count * 8;
    task->stack = push(&stack, list, count * 8);
    return !stack.is_full;
}

static const char* make_stack(struct Task* task, const struct LinuxImage* image, const struct ProgramPlan* plan) {
    if (USER_LINUX_STACK_SIZE / PAGE_SIZE + PROGRAM_KEEP_FREE_PAGES > user_memory_room() || !add_stack()) {
        return "not enough memory";
    }

    int num_settings = plan->settings_count < 0 ? NORMAL_SETTINGS : plan->settings_count;
    uint64_t* list = memory_alloc((plan->count + num_settings + 3 + 32) * sizeof(*list));
    if (list == NULL) {
        return "not enough memory";
    }
    bool is_done = fill_stack(task, image, plan, list);
    memory_free(list);
    return is_done ? NULL : "too many arguments";
}

// Others can read them in /proc.
static bool keep_arguments(struct LinuxProgram* program, const struct ProgramPlan* plan) {
    uint32_t size = 0;

    for (int i = 0; i < plan->count; i++) {
        size += strlen(plan->words[i]) + 1;
    }
    program->file = plan->location;
    program->arguments = memory_alloc(size + 1);
    if (program->arguments == NULL) {
        return false;
    }
    for (int i = 0; i < plan->count; i++) {
        size_t length = strlen(plan->words[i]) + 1;

        memcpy(program->arguments + program->arguments_size, plan->words[i], length);
        program->arguments_size += length;
    }
    return true;
}

const char* linux_program_init(struct Task* task, const struct LinuxImage* image, const struct ProgramPlan* plan) {
    struct LinuxProgram* program = memory_alloc(sizeof(*program));

    if (program == NULL) {
        return "not enough memory";
    }
    task->linux_program = program;
    task->linux_thread = memory_alloc(sizeof(*task->linux_thread));
    program->input = memory_alloc(sizeof(*program->input));
    if (task->linux_thread == NULL || program->input == NULL || !keep_arguments(program, plan)) {
        return "not enough memory";
    }
    program->input->users = 1;
    program->input->console = console_current();
    program->input->console_id = console_current()->id;
    linux_terminal_init(&program->input->terminal);
    linux_screen_init(&program->input->screen);
    if (!linux_open_first(program, task)) {
        return "not enough memory";
    }
    program->memory_end = USER_HEAP_START;
    program->forbidden = NEW_FILE_LIMITS;
    program->start_time = timer_ms();
    task->wants_control_keys = true;
    return make_stack(task, image, plan);
}

bool linux_program_copy(struct Task* child, const struct Task* parent) {
    const struct Task* whole = tasks_program(parent);
    struct LinuxProgram* program = memory_alloc(sizeof(*program));

    char* arguments = memory_alloc(parent->linux_program->arguments_size + 1);

    child->linux_thread = memory_alloc(sizeof(*child->linux_thread));
    if (program == NULL || arguments == NULL || child->linux_thread == NULL || !open_files_init(child)) {
        memory_free(program);
        memory_free(arguments);
        memory_free(child->linux_thread);
        return false;
    }

    *program = *parent->linux_program;
    program->arguments = arguments;
    memcpy(arguments, parent->linux_program->arguments, program->arguments_size);
    program->is_memory_changing = false;
    for (int i = 0; i < LINUX_FILES; i++) {
        if (program->numbers[i] != NULL) {
            program->numbers[i]->users++;
        }
    }
    program->input->users++;
    terminal_join(program->terminal);
    program->start_time = timer_ms();
    child->linux_program = program;
    if (parent->linux_thread != NULL) {
        child->linux_thread->signal_stack = parent->linux_thread->signal_stack;
        child->linux_thread->signal_stack_size = parent->linux_thread->signal_stack_size;
        child->linux_thread->signal_stack_flags = parent->linux_thread->signal_stack_flags;
    }
    child->heap_end = whole->heap_end;
    child->thread_pointer = parent->thread_pointer;
    child->wants_control_keys = true;
    child->wants_all_keys = whole->wants_all_keys;
    child->signals_blocked = parent->signals_blocked;
    child->signals_caught = whole->signals_caught;
    child->signals_ignored = whole->signals_ignored;
    return true;
}

void linux_program_take(struct LinuxProgram* to, struct LinuxProgram* from) {
    linux_close_all(to);
    linux_release_input(to->input);
    linux_close_on_start(from);
    memcpy(to->numbers, from->numbers, sizeof(to->numbers));
    memset(from->numbers, 0, sizeof(from->numbers));
    to->input = from->input;
    from->input = NULL;
    to->session = from->session;
    to->forbidden = from->forbidden;
    to->terminal = from->terminal;
    from->terminal = NULL;
    linux_move_locks(to, from);
    for (int i = 0; i < LINUX_SIGNALS; i++) {
        // the functions are gone, but what is ignored stays ignored
        to->actions[i].function = from->actions[i].function == 1;
    }
}

void linux_thread_end(struct Task* task) {
    if (task->linux_thread != NULL) {
        linux_release_files(task->linux_thread);
        memory_free(task->linux_thread);
        task->linux_thread = NULL;
    }
}

void linux_program_end(struct Task* task) {
    linux_thread_end(task);
    if (task->linux_program != NULL) {
        linux_terminal_leave(task->linux_program, tasks_number(task));
        linux_close_all(task->linux_program);
        linux_release_input(task->linux_program->input);
        memory_free(task->linux_program->arguments);
        memory_free(task->linux_program);
        task->linux_program = NULL;
    }
}
