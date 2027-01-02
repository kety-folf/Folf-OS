#include "console.h"
#include "print.h"
#include "processors.h"
#include "program.h"

#include <stddef.h>

// Get a running program from its number, or say what is wrong.
static struct Task* find_task(const char* number) {
    int value = 0;

    // one or two digits
    for (int i = 0; i < 2 && number[i] >= '0' && number[i] <= '9'; i++) {
        value = value * 10 + (number[i] - '0');
        if (number[i + 1] == '\0' && value >= 1 && value < MAX_TASKS && tasks_get(value)->state != TASK_FREE
            && !tasks_get(value)->is_system && tasks_get(value)->program == NULL) {
            return tasks_get(value);
        }
    }

    print_set_color(PRINT_COLOR_LIGHT_RED, PRINT_COLOR_BLACK);
    print_str("There is no program with that number (type tasks for a list)\n");
    print_set_color(PRINT_COLOR_WHITE, PRINT_COLOR_BLACK);
    return NULL;
}

// A thread of this program that runs now, or NULL.
static const struct Task* find_running(const struct Task* program) {
    for (int i = 1; i < MAX_TASKS; i++) {
        if (tasks_get(i)->state == TASK_RUNNING && tasks_program(tasks_get(i)) == program) {
            return tasks_get(i);
        }
    }

    return NULL;
}

void command_tasks(char* unused1, char* unused2) {
    (void) unused1;
    (void) unused2;
    int count = 0;

    for (int i = 1; i < MAX_TASKS; i++) {
        const struct Task* task = tasks_get(i);

        if (task->state != TASK_FREE && !task->is_system && task->program == NULL) {
            const struct Task* running = find_running(task);

            print_number(i);
            print_str("  ");
            print_str(task->name);
            if (running != NULL) {
                print_str("  running on processor ");
                print_number(running->processor + 1);
            } else {
                print_str(task->is_paused ? "  paused" : "  waiting");
            }
            if (task->num_threads > 0) {
                print_str(", ");
                print_number(task->num_threads + 1);
                print_str(" threads");
            }
            print_newline();
            count++;
        }
    }
    if (count == 0) {
        print_str("No programs are running\n");
    }
    print_str("Processors: ");
    print_number(processors_count());
    print_newline();
}

void command_stop(char* number, char* unused) {
    (void) unused;
    struct Task* task = find_task(number);

    if (task != NULL && task->identity != NULL) {
        print_str("That is a service. To stop it, type: service stop <name>\n");
    } else if (task != NULL) {
        program_stop_task(task);
    }
}

// The program that the user means for fg and bg: the newest one if there is no number. NULL
// if there is none, which the user knows by then.
static struct Task* find_job(const char* number) {
    struct Task* task = NULL;

    if (number != NULL && number[0] != '\0') {
        task = find_task(number);
    } else {
        for (int i = 1; i < MAX_TASKS; i++) {
            struct Task* other = tasks_get(i);

            if (other->state != TASK_FREE && !other->is_system && other->program == NULL && other->parent == NULL && other->console == console_current()
                && !other->is_quiet && (task == NULL || other->id > task->id)) {
                task = other;
            }
        }
        if (task == NULL) {
            print_str("No programs are running\n");
        }
    }

    while (task != NULL && task->parent != NULL) {
        task = task->parent; // the command line can only wait for what it started
    }
    if (task != NULL && task->console != console_current()) {
        print_str("That program is in another window\n");
        return NULL;
    }
    return task;
}

void command_fg(char* number, char* unused) {
    (void) unused;
    struct Task* task = find_job(number);

    if (task != NULL) {
        program_wait(task);
    }
}

void command_bg(char* number, char* unused) {
    (void) unused;
    struct Task* task = find_job(number);

    if (task != NULL) {
        program_continue(task);
        program_print_background(task);
    }
}
