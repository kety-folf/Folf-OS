#include "start.h"

// These numbers are explained in src/impl/kernel/system_calls.c.

struct StartRequest {
    char** words;
    int32_t count;
    int32_t input;
    int32_t output;
};

int64_t read_input(void* data, size_t size) {
    return system_call(30, (uint64_t) data, size, 0);
}

bool input_is_keyboard() {
    return system_call(36, 0, 0, 0) & 1;
}

bool output_is_screen() {
    return system_call(36, 0, 0, 0) & 2;
}

void print_on_screen(const char* text) {
    system_call(35, (uint64_t) text, strlen(text), 0);
}

int program_start(char** words, int count) {
    return program_start_with(words, count, SAME_AS_MINE, SAME_AS_MINE);
}

int program_start_with(char** words, int count, int input, int output) {
    struct StartRequest request = { words, count, input, output };

    return system_call(32, (uint64_t) &request, 0, 0);
}

int program_wait(int number) {
    return system_call(33, number, 0, 0);
}

bool program_is_running(int number) {
    return system_call(37, number, 0, 0) == 1;
}

int program_stop(int number) {
    return system_call(34, number, 0, 0);
}

int pipe_make(int* reader, int* writer) {
    int32_t ends[2];
    int result = system_call(31, (uint64_t) ends, 0, 0);

    if (result == 0) {
        *reader = ends[0];
        *writer = ends[1];
    }
    return result;
}
