#include "linux_proc.h"
#include "clock.h"
#include "console.h"
#include "cpu_info.h"
#include "folder_call.h"
#include "linux_calls.h"
#include "memory.h"
#include "pages.h"
#include "processors.h"
#include "string.h"
#include "swap.h"
#include "timer.h"
#include "user_memory.h"
#include "version.h"
#include "terminals.h"

// What is in the files of /proc. The layout of each one is from "man proc". Values that
// Folf-OS doesn't have are 0, or left out.

#define MAX_TEXT (1024 * 1024)
#define TICKS_PER_SECOND 100

// ---- Making text ----

void text_add_data(struct Text* text, const char* data, uint32_t size) {
    if (size > text->room - text->size) {
        uint32_t room = (text->size + size) * 2 + 512;
        char* bigger = room <= MAX_TEXT ? memory_alloc(room) : NULL;

        if (bigger == NULL) {
            return;
        }
        if (text->data != NULL) {
            memcpy(bigger, text->data, text->size);
            memory_free(text->data);
        }
        text->data = bigger;
        text->room = room;
    }
    memcpy(text->data + text->size, data, size);
    text->size += size;
}

void text_add(struct Text* text, const char* part) {
    text_add_data(text, part, strlen(part));
}

static void add_in_base(struct Text* text, uint64_t number, uint32_t base, int width) {
    char digits[24];
    int start = sizeof(digits);

    do {
        digits[--start] = "0123456789abcdef"[number % base];
        number /= base;
        width--;
    } while (number != 0 || width > 0);
    text_add_data(text, digits + start, sizeof(digits) - start);
}

void text_add_number(struct Text* text, uint64_t number) {
    add_in_base(text, number, 10, 1);
}

static void add_space(struct Text* text, uint64_t number) {
    text_add(text, " ");
    text_add_number(text, number);
}

// A line with a name, a number, and what comes after it
void text_add_line(struct Text* text, const char* name, uint64_t number, const char* end) {
    text_add(text, name);
    text_add_number(text, number);
    text_add(text, end);
}

static void add_bits(struct Text* text, const char* name, uint64_t bits) {
    text_add(text, name);
    add_in_base(text, bits, 16, 16);
    text_add(text, "\n");
}

// Like "12.05", from hundredths
static void add_hundredths(struct Text* text, uint64_t number, const char* end) {
    text_add_number(text, number / 100);
    text_add(text, ".");
    add_in_base(text, number % 100, 10, 2);
    text_add(text, end);
}

// ---- The computer ----

static uint64_t to_ticks(uint64_t cycles) {
    uint64_t per_ms = tasks_cycles_per_ms();

    return per_ms == 0 ? 0 : cycles / per_ms * TICKS_PER_SECOND / 1000;
}

static uint64_t ticks_on() {
    return timer_ms() * TICKS_PER_SECOND / 1000;
}

static uint64_t get_rest(int processor) {
    uint64_t rest = to_ticks(tasks_resting_cycles(processor));

    return rest < ticks_on() ? rest : ticks_on();
}

static uint64_t get_all_rest() {
    uint64_t rest = 0;

    for (int i = 0; i < processors_count(); i++) {
        rest += get_rest(i);
    }
    return rest;
}

bool proc_is_shown(const struct Task* task) {
    return tasks_number(task) != 0 && task->state != TASK_FREE && task->program == NULL;
}

static bool is_working(const struct Task* task) {
    return task->state == TASK_RUNNING || task->state == TASK_READY;
}

static int count_tasks(bool (*is_counted)(const struct Task*)) {
    int count = 0;

    for (int i = 1; i < MAX_TASKS; i++) {
        count += tasks_get(i)->state != TASK_FREE && is_counted(tasks_get(i));
    }
    return count;
}

static void write_processors(struct Text* text) {
    char name[CPU_NAME_SIZE];

    cpu_get_name(name);
    for (int i = 0; i < processors_count(); i++) {
        text_add_line(text, "processor\t: ", i, "\nmodel name\t: ");
        text_add(text, name);
        text_add_line(text, "\ncpu MHz\t\t: ", tasks_cycles_per_ms() / 1000, ".000\n");
        text_add_line(text, "siblings\t: ", processors_count(), "\n\n");
    }
}

static void write_load(struct Text* text) {
    for (int i = 0; i < 3; i++) {
        add_hundredths(text, tasks_load(i), " ");
    }
    text_add_number(text, count_tasks(is_working));
    text_add(text, "/");
    text_add_number(text, count_tasks(proc_is_shown));
    add_space(text, tasks_number(tasks_program(tasks_current())));
    text_add(text, "\n");
}

static void write_memory(struct Text* text) {
    uint64_t size = PAGE_SIZE / 1024;

    text_add_line(text, "MemTotal: ", pages_total() * size, " kB\n");
    text_add_line(text, "MemFree: ", pages_available() * size, " kB\n");
    text_add_line(text, "MemAvailable: ", pages_available() * size, " kB\n");
    text_add(text, "Buffers: 0 kB\nCached: 0 kB\nSwapCached: 0 kB\nShmem: 0 kB\nSReclaimable: 0 kB\n");
    text_add_line(text, "SwapTotal: ", swap_total() * size, " kB\n");
    text_add_line(text, "SwapFree: ", (swap_total() - swap_used()) * size, " kB\n");
}

static void write_swap(struct Text* text) {
    uint64_t size = PAGE_SIZE / 1024;

    text_add(text, "Filename\t\t\t\tType\t\tSize\t\tUsed\t\tPriority\n");
    if (swap_is_on()) {
        text_add_line(text, SWAP_PATH "                               file\t\t", swap_total() * size, "\t\t");
        text_add_line(text, "", swap_used() * size, "\t\t-2\n");
    }
}

static void write_mounts(struct Text* text) {
    struct Location home;

    folder_find_home(&home);
    const struct FatVolume* volume = &home.drive->volume;
    text_add(text, home.drive->name);
    text_add(text, volume->other != NULL ? " / btrfs rw 0 0\n" : volume->is_exfat ? " / exfat rw 0 0\n" : " / vfat rw 0 0\n");
    text_add(text, "proc /proc proc rw 0 0\n");
}

static void write_processor_times(struct Text* text, uint64_t work, uint64_t rest) {
    add_space(text, work);
    text_add(text, " 0 0");
    add_space(text, rest);
    text_add(text, " 0 0 0 0 0 0\n");
}

static void write_times(struct Text* text) {
    uint64_t rest = get_all_rest();

    text_add(text, "cpu ");
    write_processor_times(text, ticks_on() * processors_count() - rest, rest);
    for (int i = 0; i < processors_count(); i++) {
        text_add(text, "cpu");
        text_add_number(text, i);
        write_processor_times(text, ticks_on() - get_rest(i), get_rest(i));
    }
    text_add(text, "intr 0\nctxt 0\n");
    text_add_line(text, "btime ", (clock_ms() - timer_ms()) / 1000, "\n");
    text_add_line(text, "processes ", tasks_started(), "\n");
    text_add_line(text, "procs_running ", count_tasks(is_working), "\nprocs_blocked 0\n");
}

static void write_time_on(struct Text* text) {
    add_hundredths(text, ticks_on(), " ");
    add_hundredths(text, get_all_rest(), "\n");
}

// Both the same as in linux_get_names()
static void write_system_kind(struct Text* text) {
    text_add(text, "Linux\n");
}

static void write_system_version(struct Text* text) {
    text_add(text, LINUX_VERSION "\n");
}

static void write_system_name(struct Text* text) {
    text_add(text, "folf-os\n");
}

static void write_last_number(struct Text* text) {
    text_add_number(text, MAX_TASKS);
    text_add(text, "\n");
}

static void write_version(struct Text* text) {
    text_add(text, "Linux version " LINUX_VERSION " (Folf-OS " SYSTEM_VERSION ")\n");
}

const struct SystemFile system_files[NUM_SYSTEM_FILES] = {
    { "cpuinfo", write_processors },
    { "loadavg", write_load },
    { "meminfo", write_memory },
    { "swaps", write_swap },
    { "mounts", write_mounts },
    { "stat", write_times },
    { "sys/kernel/hostname", write_system_name },
    { "sys/kernel/osrelease", write_system_version },
    { "sys/kernel/ostype", write_system_kind },
    { "sys/kernel/pid_max", write_last_number },
    { "uptime", write_time_on },
    { "version", write_version },
};

// ---- Programs ----

static const char* get_name(const struct Task* task) {
    return task->is_system ? "Folf-OS" : task->name;
}

static char get_state(const struct Task* task) {
    return task->state == TASK_ENDED ? 'Z' : task->is_paused ? 'T' : is_working(task) ? 'R' : 'S';
}

static int get_parent(const struct Task* task) {
    return task->parent != NULL ? tasks_number(task->parent) : 0;
}

static uint64_t get_size(const struct Task* task) {
    return task->state == TASK_ENDED ? 0 : user_memory_count(tasks_memory(task));
}

static void write_arguments(struct Text* text, const struct Task* task) {
    if (task->linux_program != NULL) {
        text_add_data(text, task->linux_program->arguments, task->linux_program->arguments_size);
    }
}

static void write_name(struct Text* text, const struct Task* task) {
    text_add(text, get_name(task));
    text_add(text, "\n");
}

static void write_program_mounts(struct Text* text, const struct Task* task) {
    (void) task;
    write_mounts(text);
}

static void write_parts(struct Text* text, const struct Task* task) {
    struct MemoryPart part = { 0 };
    uint64_t memory = tasks_memory(task);

    if (task->state == TASK_ENDED) {
        return;
    }
    while (user_memory_next_part(memory, &part)) {
        add_in_base(text, part.start, 16, 8);
        text_add(text, "-");
        add_in_base(text, part.end, 16, 8);
        text_add(text, part.can_read ? " r" : " -");
        text_add(text, part.can_write ? "w" : "-");
        text_add(text, part.can_run ? "x" : "-");
        text_add(text, "p 00000000 00:00 0");
        text_add(text, part.start >= USER_HEAP_START && part.start < USER_HEAP_END ? " [heap]" : part.end == USER_STACK_END ? " [stack]" : "");
        text_add(text, "\n");
    }
}

static void write_program_times(struct Text* text, const struct Task* task) {
    const struct Task* foreground = task->console != NULL ? task->console->foreground : NULL;
    const struct LinuxProgram* program = task->linux_program;
    bool has_window = program == NULL || program->session == 0;
    const struct Terminal* terminal = program != NULL ? program->terminal : NULL;
    uint64_t pages = get_size(task);

    text_add_number(text, tasks_number(task));
    text_add(text, " (");
    text_add(text, get_name(task));
    text_add(text, ") ");
    text_add_data(text, (const char[]) { get_state(task) }, 1);
    add_space(text, get_parent(task));
    add_space(text, task->group);
    add_space(text, program != NULL && program->session != 0 ? program->session : tasks_number(tasks_first(task)));
    add_space(text, terminal != NULL ? LINUX_TERMINAL_NUMBER + terminal_number(terminal) : has_window ? LINUX_TERMINAL_NUMBER + console_number(task->console) : 0);
    add_space(text, terminal != NULL ? terminal_group(terminal) : has_window && foreground != NULL ? foreground->group : 0);
    text_add(text, " 0 0 0 0 0"); // flags, and pages that had to be loaded
    add_space(text, to_ticks(task->work));
    text_add(text, " 0 0 0 20 0"); // the kernel and children; then the priority
    add_space(text, task->num_threads + 1);
    text_add(text, " 0");
    add_space(text, task->started * TICKS_PER_SECOND / 1000);
    add_space(text, pages * PAGE_SIZE);
    add_space(text, pages);
    text_add(text, " 18446744073709551615 0 0 0 0 0"); // no limit, and places in memory
    add_space(text, task->signals_waiting | task->signals_for_any);
    add_space(text, task->signals_blocked);
    add_space(text, task->signals_ignored);
    add_space(text, task->signals_caught);
    text_add(text, " 0 0 0 17"); // the signal when it ends
    add_space(text, task->processor);
    text_add(text, " 0 0 0 0 0 0 0 0 0 0 0 0 0\n");
}

static void write_program_size(struct Text* text, const struct Task* task) {
    uint64_t pages = get_size(task);

    text_add_number(text, pages);
    add_space(text, pages);
    text_add(text, " 0 0 0");
    add_space(text, pages);
    text_add(text, " 0\n");
}

static void write_status(struct Text* text, const struct Task* task) {
    uint64_t size = get_size(task) * PAGE_SIZE / 1024;
    const char* state = get_state(task) == 'Z' ? "Z (zombie)" : get_state(task) == 'R' ? "R (running)" : "S (sleeping)";

    text_add(text, "Name:\t");
    text_add(text, get_name(task));
    text_add(text, "\nState:\t");
    text_add(text, state);
    text_add_line(text, "\nTgid:\t", tasks_number(task), "\n");
    text_add_line(text, "Pid:\t", tasks_number(task), "\n");
    text_add_line(text, "PPid:\t", get_parent(task), "\nTracerPid:\t0\n");
    for (int i = 0; i < 2; i++) {
        text_add(text, i == 0 ? "Uid:" : "Gid:");
        for (int j = 0; j < 4; j++) {
            text_add_line(text, "\t", linux_get_user(), "");
        }
        text_add(text, "\n");
    }
    text_add_line(text, "FDSize:\t", LINUX_FILES, "\nGroups:\t\n");
    text_add_line(text, "VmPeak:\t", size, " kB\n");
    text_add_line(text, "VmSize:\t", size, " kB\n");
    text_add_line(text, "VmLck:\t", 0, " kB\n");
    text_add_line(text, "VmRSS:\t", size, " kB\n");
    text_add_line(text, "VmSwap:\t", 0, " kB\n");
    text_add_line(text, "Threads:\t", task->num_threads + 1, "\n");
    add_bits(text, "SigPnd:\t", task->signals_waiting);
    add_bits(text, "ShdPnd:\t", task->signals_for_any);
    add_bits(text, "SigBlk:\t", task->signals_blocked);
    add_bits(text, "SigIgn:\t", task->signals_ignored);
    add_bits(text, "SigCgt:\t", task->signals_caught);
}

const struct ProgramFile program_files[NUM_PROGRAM_FILES] = {
    { "cmdline", write_arguments, false },
    { "comm", write_name, false },
    { "cwd", NULL, false },
    { "exe", NULL, false },
    { "fd", NULL, true },
    { "maps", write_parts, false },
    { "mounts", write_program_mounts, false },
    { "root", NULL, false },
    { "stat", write_program_times, false },
    { "statm", write_program_size, false },
    { "status", write_status, false },
};
