#include "floats.h"
#include "string.h"

#define CAN_SAVE_ALL (1u << 26) // the instruction "xsave"
#define CAN_AVX (1u << 28)
#define ALLOW_SSE (1ull << 9 | 1ull << 10)
#define ALLOW_SAVE_ALL (1ull << 18)

// Which registers, for the processor. Nothing else is switched on.
#define ALL_PARTS 7
#define WITHOUT_AVX 3

#define AVX_START 576 // in the saved registers
#define AVX_SIZE 256
#define PARTS_START 512 // 8 bytes that say which parts are in use, and 56 that are 0
#define SETTINGS_START 24
#define NORMAL_SETTINGS 0x1F80
#define ALLOWED_SETTINGS 0xFFBF

bool floats_use_avx = false; // also for task_switch.asm

static void cpuid(uint32_t a, uint32_t c, uint32_t answer[4]) {
    __asm__ volatile ("cpuid" : "=a"(answer[0]), "=b"(answer[1]), "=c"(answer[2]), "=d"(answer[3]) : "a"(a), "c"(c));
}

static bool find_avx() {
    uint32_t answer[4];

    cpuid(0, 0, answer);
    if (answer[0] < 13) {
        return false;
    }
    cpuid(1, 0, answer);
    if (!(answer[2] & CAN_SAVE_ALL) || !(answer[2] & CAN_AVX)) {
        return false;
    }
    cpuid(13, 0, answer);
    if ((answer[0] & ALL_PARTS) != ALL_PARTS) {
        return false;
    }
    cpuid(13, 2, answer);
    return answer[0] == AVX_SIZE && answer[1] == AVX_START;
}

void floats_init_processor() {
    static bool is_known = false;
    uint64_t cr0, cr4;

    if (!is_known) {
        floats_use_avx = find_avx();
        is_known = true;
    }
    __asm__ volatile ("mov %%cr0, %0" : "=r"(cr0));
    __asm__ volatile ("mov %0, %%cr0" : : "r"((cr0 & ~(1ull << 2)) | 1 << 1) : "memory");
    __asm__ volatile ("mov %%cr4, %0" : "=r"(cr4));
    __asm__ volatile ("mov %0, %%cr4" : : "r"(cr4 | ALLOW_SSE | (floats_use_avx ? ALLOW_SAVE_ALL : 0)) : "memory");
    if (floats_use_avx) {
        __asm__ volatile ("xsetbv" : : "c"(0), "a"(ALL_PARTS), "d"(0) : "memory");
    }
}

bool floats_have_avx() {
    return floats_use_avx;
}

void floats_clear(uint8_t floats[FLOATS_SIZE]) {
    memset(floats, 0, FLOATS_SIZE);
    *(uint16_t*) floats = 0x037F;
    *(uint32_t*) (floats + SETTINGS_START) = NORMAL_SETTINGS;
}

void floats_save(uint8_t floats[FLOATS_SIZE]) {
    if (floats_use_avx) {
        __asm__ volatile ("xsave (%0)" : : "r"(floats), "a"(ALL_PARTS), "d"(0) : "memory");
    } else {
        __asm__ volatile ("fxsave (%0)" : : "r"(floats) : "memory");
    }
}

void floats_load_unsafe(uint8_t floats[FLOATS_SIZE], bool has_avx) {
    *(uint32_t*) (floats + SETTINGS_START) &= ALLOWED_SETTINGS;
    if (floats_use_avx) {
        uint64_t parts = has_avx ? *(uint64_t*) (floats + PARTS_START) & ALL_PARTS : WITHOUT_AVX;

        memset(floats + PARTS_START, 0, AVX_START - PARTS_START);
        *(uint64_t*) (floats + PARTS_START) = parts;
        __asm__ volatile ("xrstor (%0)" : : "r"(floats), "a"(ALL_PARTS), "d"(0) : "memory");
    } else {
        __asm__ volatile ("fxrstor (%0)" : : "r"(floats) : "memory");
    }
}
