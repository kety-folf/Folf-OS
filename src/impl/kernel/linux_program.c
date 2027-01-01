#include "linux_program.h"
#include "elf.h"
#include "linux_calls.h"
#include "memory.h"
#include "pages.h"
#include "permissions.h"
#include "program.h"
#include "random.h"
#include "string.h"
#include "timer.h"
#include "user_memory.h"

#define ACCESS_BOTH 2 // reading and writing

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

static bool fill_stack(struct Task* task, const uint8_t* file, uint64_t base, int argc, char** argv) {
    struct Stack stack = { USER_STACK_END, USER_STACK_END - 4 * PAGE_SIZE, false };
    uint64_t list[1 + MAX_ARGUMENTS + 1 + 8 + 32];
    uint32_t count = 0;
    uint32_t num_parts;
    uint8_t random[16];
    char home[PATH_SIZE] = "/";

    if (!permissions_is_portable()) {
        location_add(home, "home", 4);
        location_add(home, permissions_user(), strlen(permissions_user()));
    }
    random_bytes(random, sizeof(random));
    uint64_t random_address = push(&stack, random, sizeof(random));

    list[count++] = argc;
    for (int i = 0; i < argc; i++) {
        list[count++] = push_text(&stack, "", argv[i]);
    }
    uint64_t name = list[1];
    list[count++] = 0;

    list[count++] = push_text(&stack, "HOME=", home);
    list[count++] = push_text(&stack, "USER=", permissions_is_portable() ? "portable" : permissions_user());
    list[count++] = push_text(&stack, "PWD=", location_current()->path);
    list[count++] = push_text(&stack, "PATH=", "/programs");
    list[count++] = push_text(&stack, "TERM=", "dumb"); // promises the least
    list[count++] = 0;

    uint64_t parts = elf_find_part_list(file, &num_parts);
    uint64_t user = linux_get_user();
    const uint64_t values[][2] = {
        { START_PARTS, parts != 0 ? base + parts : 0 },
        { START_PART_SIZE, 56 },
        { START_NUM_PARTS, parts != 0 ? num_parts : 0 },
        { START_PAGE_SIZE, PAGE_SIZE },
        { START_LOADER, 0 },
        { START_ADDRESS, task->start },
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

const char* linux_program_init(struct Task* task, const uint8_t* file, uint64_t base, int argc, char** argv) {
    struct LinuxProgram* program = memory_alloc(sizeof(*program));

    if (program == NULL) {
        return "not enough memory";
    }
    task->linux_program = program;
    if (USER_LINUX_STACK_SIZE / PAGE_SIZE + PROGRAM_KEEP_FREE_PAGES > pages_available() || !add_stack()) {
        return "not enough memory";
    }
    if (!fill_stack(task, file, base, argc, argv)) {
        return "too many arguments";
    }

    // the first three numbers are all the terminal
    program->files[0].kind = LINUX_TERMINAL;
    program->files[0].flags = ACCESS_BOTH;
    program->files[0].users = 3;
    for (int i = 0; i < 3; i++) {
        program->numbers[i] = &program->files[0];
    }
    linux_terminal_init(&program->terminal);
    program->memory_end = USER_HEAP_START;
    program->start_time = timer_ms();
    task->wants_control_keys = true;
    return NULL;
}

void linux_program_end(struct Task* task) {
    if (task->linux_program != NULL) {
        linux_close_all(task->linux_program);
        memory_free(task->linux_program);
        task->linux_program = NULL;
    }
}
