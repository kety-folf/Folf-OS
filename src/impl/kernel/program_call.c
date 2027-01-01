#include "program_call.h"
#include "input.h"
#include "keyboard.h"
#include "memory.h"
#include "open_files.h"
#include "print.h"
#include "processors.h"
#include "program.h"
#include "streams.h"
#include "string.h"
#include "tasks.h"
#include "timer.h"
#include "user_memory.h"

#define LETTERS_PER_TURN 1024 // then let others run
#define TEXT_SIZE 4096
#define SAME -1

// How programs/lib/start.c asks for it
struct StartRequest {
    uint64_t words;
    int32_t count;
    int32_t input; // the number of a pipe, or SAME for the same as this program
    int32_t output;
};

// ---- Printing ----

int64_t program_call_print_on_screen(uint64_t address, uint64_t size) {
    if (!user_memory_check(address, size, false)) {
        return PROBLEM_BAD_ADDRESS;
    }

    for (uint64_t i = 0; i < size && !tasks_current()->is_stop_wanted; i++) {
        if (i % LETTERS_PER_TURN == LETTERS_PER_TURN - 1) {
            tasks_yield();
        }
        if (i % LETTERS_PER_TURN == 0 && !tasks_is_foreground()) {
            input_make_room();
        }

        char character = ((const char*) address)[i];

        if (character == '\b') {
            print_backspace();
        } else if (character == '\n' || (character >= ' ' && character < 127)) {
            print_char(character);
        } else if (character == '\t') {
            print_str("    ");
        }
    }

    return size;
}

// Translate what went wrong with a stream.
static int64_t get_result(int64_t result) {
    return result == STREAM_NO_READER ? PROBLEM_NO_READER : result == STREAM_INTERRUPTED ? 0 : result;
}

int64_t program_call_print(uint64_t address, uint64_t size) {
    struct Stream* output = tasks_current()->output;

    if (output == NULL) {
        return program_call_print_on_screen(address, size);
    }
    if (!user_memory_check(address, size, false)) {
        return PROBLEM_BAD_ADDRESS;
    }

    int64_t result = stream_write(output, (const uint8_t*) address, size, true);
    if (result == STREAM_NO_READER) {
        // Few programs would check this, and some would print forever.
        tasks_current()->signal = SIGNAL_PIPE;
        program_stop();
    }
    return get_result(result);
}

// ---- Reading ----

int64_t program_call_read_key() {
    struct Task* task = tasks_current();
    uint8_t key;

    if (task->input == NULL) {
        return keyboard_read_char();
    }
    if (stream_read(task->input, &key, 1, true) == 1) {
        return (char) key;
    }

    // The end looks like one more Enter. A program that still wants more after that
    // would wait for keys that never come.
    if (task->had_end && !task->is_stop_wanted) {
        program_exit(1);
    }
    task->had_end = true;
    return '\n';
}

int64_t program_call_read_input(uint64_t address, uint64_t size) {
    struct Task* task = tasks_current();

    if (size < 2) {
        return PROBLEM_BAD_CALL; // there must be room for a letter and Enter
    }
    if (!user_memory_check(address, size, true)) {
        return PROBLEM_BAD_ADDRESS;
    }
    if (task->input != NULL) {
        return get_result(stream_read(task->input, (uint8_t*) address, size, true));
    }
    task->wants_control_keys = true; // for Ctrl+D
    return input_read_text((char*) address, size, true);
}

int64_t program_call_connections() {
    return (tasks_current()->input == NULL ? 1 : 0) | (tasks_current()->output == NULL ? 2 : 0);
}

// ---- Starting others ----

int64_t program_call_make_pipe(uint64_t address) {
    int32_t ends[2];

    if (!user_memory_check(address, sizeof(ends), true)) {
        return PROBLEM_BAD_ADDRESS;
    }
    int64_t result = open_files_make_pipe(&ends[0], &ends[1]);
    if (result == 0) {
        memcpy((void*) address, ends, sizeof(ends));
    }
    return result;
}

// Copy the words of the new program, because its own memory is made while this one's
// can't be seen.
static int64_t copy_words(const struct StartRequest* request, char* text, char** words) {
    uint64_t used = 0;

    if (request->count < 1 || request->count > MAX_ARGUMENTS) {
        return PROBLEM_BAD_CALL;
    }
    if (!user_memory_check(request->words, request->count * sizeof(uint64_t), false)) {
        return PROBLEM_BAD_ADDRESS;
    }
    for (int i = 0; i < request->count; i++) {
        uint64_t word;

        memcpy(&word, (const uint64_t*) request->words + i, sizeof(word));
        if (used == TEXT_SIZE || !user_memory_copy_text(word, text + used, TEXT_SIZE - used)) {
            return PROBLEM_BAD_ADDRESS;
        }
        words[i] = text + used;
        used += strlen(text + used) + 1;
    }
    return 0;
}

static int64_t start(const struct StartRequest* request, char* text) {
    struct Task* task = tasks_current();
    char* words[MAX_ARGUMENTS];
    struct ProgramPlan plan = {
        .count = request->count, .words = words, .input = task->input, .output = task->output, .parent = task, .group = task->group,
    };
    const char* problem;
    int64_t result = copy_words(request, text, words);

    if (result != 0) {
        return result;
    }
    if (request->input != SAME) {
        plan.input = open_files_get_pipe(request->input, false);
    }
    if (request->output != SAME) {
        plan.output = open_files_get_pipe(request->output, true);
    }
    if ((request->input != SAME && plan.input == NULL) || (request->output != SAME && plan.output == NULL)) {
        return PROBLEM_BAD_FILE;
    }
    if (!program_find(words[0], &plan.location)) {
        return PROBLEM_NO_PROGRAM;
    }

    struct Task* started = program_start(&plan, &problem);
    return started != NULL ? tasks_number(started) : PROBLEM_CANT_START;
}

int64_t program_call_start(uint64_t address) {
    struct StartRequest request;

    if (!user_memory_check(address, sizeof(request), false)) {
        return PROBLEM_BAD_ADDRESS;
    }
    memcpy(&request, (const void*) address, sizeof(request));

    char* text = memory_alloc(TEXT_SIZE);
    if (text == NULL) {
        return PROBLEM_NO_MEMORY;
    }
    int64_t result = start(&request, text);
    memory_free(text);
    return result;
}

static struct Task* find_child(uint64_t number) {
    struct Task* task = number >= 1 && number < MAX_TASKS ? tasks_get(number) : NULL;

    return task != NULL && task->state != TASK_FREE && task->parent == tasks_current() ? task : NULL;
}

int64_t program_call_is_running(uint64_t number) {
    const struct Task* child = find_child(number);

    return child == NULL ? PROBLEM_NO_PROGRAM : child->state != TASK_ENDED;
}

int64_t program_call_wait(uint64_t number) {
    struct Task* child = find_child(number);

    if (child == NULL) {
        return PROBLEM_NO_PROGRAM;
    }
    while (child->state != TASK_ENDED) {
        if (tasks_current()->is_stop_wanted) {
            return 0;
        }
        timer_rest();
    }

    // the same as in programs/lib/start.h
    int code = child->exit_code & 0xFF;
    int64_t result = child->ending == STOPPED ? 1000 : child->ending == CRASHED ? 1001
        : code == 0 && child->exit_code != 0 ? 1 : code;
    tasks_free(child);
    return result;
}

int64_t program_call_stop(uint64_t number) {
    struct Task* child = find_child(number);

    if (child == NULL) {
        return PROBLEM_NO_PROGRAM;
    }
    if (child->state != TASK_ENDED) {
        tasks_interrupt(child, SIGNAL_TERMINATE);
    }
    return 0;
}
