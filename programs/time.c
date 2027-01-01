#include "start.h"

// Run another program, and say how long it took:
//   time primes 100000
int main(int argc, char** argv) {
    if (argc < 2) {
        print("Usage: time <program> [words for it]\n");
        return 1;
    }

    uint64_t start = time_ms();
    int program = program_start(argv + 1, argc - 1);
    if (program < 0) {
        print_problem(argv[1], program);
        return 1;
    }
    int result = program_wait(program);
    uint64_t time = time_ms() - start;

    // on the screen, so that "time ls > list.txt" still shows it
    char text[32];
    int position = sizeof(text);
    text[--position] = '\0';
    do {
        text[--position] = '0' + time % 10;
        time /= 10;
    } while (time > 0);
    print_on_screen("It took ");
    print_on_screen(text + position);
    print_on_screen(result == PROGRAM_STOPPED ? " ms and was stopped\n" : result == PROGRAM_CRASHED ? " ms and crashed\n" : " ms\n");
    return result > 255 ? 1 : result;
}
