#include "cpu_info.h"
#include "string.h"

#include <stdbool.h>

#define FIRST_NAME_PART 0x80000002
#define LAST_NAME_PART 0x80000004
#define MACHINE_NAME 0x40000000
#define IS_VIRTUAL (1u << 31)

static void ask(uint32_t number, uint32_t answer[4]) {
    __asm__ volatile ("cpuid" : "=a"(answer[0]), "=b"(answer[1]), "=c"(answer[2]), "=d"(answer[3]) : "a"(number), "c"(0));
}

void cpu_get_name(char name[CPU_NAME_SIZE]) {
    uint32_t answer[4];
    char text[CPU_NAME_SIZE] = "";
    int length = 0;

    ask(0x80000000, answer);
    if (answer[0] >= LAST_NAME_PART) {
        for (uint32_t i = FIRST_NAME_PART; i <= LAST_NAME_PART; i++) {
            ask(i, answer);
            memcpy(text + (i - FIRST_NAME_PART) * sizeof(answer), answer, sizeof(answer));
        }
    }

    // some have spaces at the start, at the end, or many in the middle
    for (int i = 0; text[i] != '\0' && i < CPU_NAME_SIZE - 1; i++) {
        if (text[i] != ' ' || (length > 0 && name[length - 1] != ' ')) {
            name[length++] = text[i];
        }
    }
    length -= length > 0 && name[length - 1] == ' ';
    name[length] = '\0';
}

void cpu_get_machine(char name[CPU_MACHINE_SIZE]) {
    uint32_t answer[4];

    memset(name, 0, CPU_MACHINE_SIZE);
    ask(1, answer);
    if (answer[2] & IS_VIRTUAL) {
        ask(MACHINE_NAME, answer);
        memcpy(name, answer + 1, CPU_MACHINE_SIZE - 1);
    }
}

uint64_t cpu_cycles() {
    uint32_t low, high;

    __asm__ volatile ("rdtsc" : "=a"(low), "=d"(high));
    return (uint64_t) high << 32 | low;
}
