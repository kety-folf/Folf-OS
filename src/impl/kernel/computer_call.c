#include "computer_call.h"
#include "boot_info.h"
#include "built_in.h"
#include "canvas.h"
#include "cpu_info.h"
#include "drives.h"
#include "gui.h"
#include "layout.h"
#include "net.h"
#include "open_files.h"
#include "pages.h"
#include "permissions.h"
#include "processors.h"
#include "string.h"
#include "tasks.h"
#include "timer.h"
#include "user_memory.h"
#include "version.h"

static void copy_text(char* to, const char* from, size_t size) {
    size_t length = strlen(from);

    length = length < size - 1 ? length : size - 1;
    memcpy(to, from, length);
    to[length] = '\0';
}

static void add_disks(struct ComputerDetails* details) {
    int count = drives_disk_count();

    details->num_disks = count < COMPUTER_MOST_DISKS ? count : COMPUTER_MOST_DISKS;
    for (uint32_t i = 0; i < details->num_disks; i++) {
        const struct BlockDevice* disk = drives_get_disk(i);

        copy_text(details->disks[i].name, disk->name, sizeof(details->disks[i].name));
        details->disks[i].size = disk->num_sectors * SECTOR_SIZE;
    }
}

int64_t computer_call_details(uint64_t address, uint64_t size) {
    static struct ComputerDetails details; // too big for the stack
    struct NetworkCard* card = net_card();

    if (size > sizeof(details)) {
        size = sizeof(details);
    }
    if (!user_memory_check(address, size, true)) {
        return PROBLEM_BAD_ADDRESS;
    }

    memset(&details, 0, sizeof(details));
    copy_text(details.version, SYSTEM_VERSION, sizeof(details.version));
    details.version_number = SYSTEM_NUMBER;
    details.has_uefi = boot_info_get_screen(NULL);
    cpu_get_name(details.processor);
    cpu_get_machine(details.machine);
    details.processors = processors_count();
    details.megahertz = tasks_cycles_per_ms() / 1000;
    details.memory = pages_total() * PAGE_SIZE;
    details.kernel_size = kernel_end - kernel_start;
    if (gui_is_open()) {
        details.screen_width = canvas_width();
        details.screen_height = canvas_height();
    }
    if (card != NULL) {
        copy_text(details.network_card, card->name, sizeof(details.network_card));
        memcpy(details.network_number, card->mac, sizeof(card->mac));
        details.has_cable = card->has_link();
        details.address = net_settings.address;
    }
    add_disks(&details);
    if (!permissions_is_portable()) {
        copy_text(details.user, permissions_user(), sizeof(details.user));
    }
    details.is_admin = permissions_is_admin();

    details.time_on = timer_ms();
    details.memory_free = pages_available() * PAGE_SIZE;
    details.cycles = cpu_cycles();
    for (int i = 0; i < processors_count() && i < COMPUTER_MOST_PROCESSORS; i++) {
        details.rest[i] = tasks_resting_cycles(i);
    }
    memcpy((void*) address, &details, size);
    return 0;
}

// The command lines of windows and the desktop are parts of Folf-OS itself.
static bool is_system(const struct Task* task) {
    return tasks_number(task) == 0 || task->is_system;
}

static bool is_listed(const struct Task* task) {
    return task->state != TASK_FREE && task->state != TASK_ENDED && task->program == NULL;
}

// The memory of a program that runs now is only known to its processor.
static uint64_t get_memory(const struct Task* task) {
    return task->state == TASK_RUNNING ? user_memory_of_processor(task->processor) : task->user_memory;
}

int64_t computer_call_programs(uint64_t address, uint64_t room, uint64_t size) {
    uint64_t count = 0;

    if (size > sizeof(struct RunningProgram)) {
        return PROBLEM_BAD_CALL; // it is newer than this Folf-OS
    }
    if (room > MAX_TASKS) {
        room = MAX_TASKS;
    }
    if (!user_memory_check(address, room * size, true)) {
        return PROBLEM_BAD_ADDRESS;
    }
    for (int i = 0; i < MAX_TASKS && count < room; i++) {
        const struct Task* task = tasks_get(i);

        if (!is_listed(task)) {
            continue;
        }
        struct RunningProgram program = {
            .id = task->id,
            .number = i,
            .threads = task->num_threads + 1,
            .is_linux = task->linux_program != NULL,
            .is_system = is_system(task),
            .is_you = task == tasks_program(tasks_current()),
            .work = task->work,
            .memory = user_memory_count(get_memory(task)) * PAGE_SIZE,
            .time = timer_ms() - task->started,
        };
        copy_text(program.name, is_system(task) ? "Folf-OS" : built_in_title(task->name), sizeof(program.name));
        memcpy((void*) (address + count * size), &program, size);
        count++;
    }
    return count;
}

int64_t computer_call_end(uint64_t id, uint64_t is_forced) {
    for (int i = 1; i < MAX_TASKS; i++) {
        struct Task* task = tasks_get(i);

        if (is_listed(task) && !is_system(task) && task->id == id) {
            tasks_interrupt(task, is_forced ? SIGNAL_KILL : SIGNAL_TERMINATE);
            return 0;
        }
    }
    return PROBLEM_NO_PROGRAM;
}
