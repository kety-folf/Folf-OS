// Tests for reading program files. Runs on the build machine: make test
#include "elf.h"
#include "string.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

#define LOW 0x8000000000
#define HIGH 0x8004000000
#define SIZE 400

static void put(uint8_t* data, uint64_t value, int size) {
    for (int i = 0; i < size; i++) data[i] = value >> (8 * i);
}

// A small program: code at LOW, then data with zeros after it.
static void make(uint8_t file[SIZE]) {
    memset(file, 0, SIZE);
    memcpy(file, "\x7F" "ELF\2\1\1", 7);
    put(file + 16, 2, 2); put(file + 18, 62, 2); put(file + 24, LOW + 16, 8);
    put(file + 32, 64, 8); put(file + 54, 56, 2); put(file + 56, 3, 2);
    uint8_t* part = file + 64;
    put(part, 1, 4); put(part + 4, 5, 4); put(part + 8, 300, 8); put(part + 16, LOW, 8);
    put(part + 32, 50, 8); put(part + 40, 50, 8);
    part += 56; // not something to load, so its numbers don't matter
    put(part, 0x6474E551, 4); put(part + 8, UINT64_MAX, 8);
    part += 56;
    put(part, 1, 4); put(part + 4, 6, 4); put(part + 8, 350, 8); put(part + 16, LOW + 4096, 8);
    put(part + 32, 50, 8); put(part + 40, 9000, 8);
}

// Use a copy that is exactly the right size, to notice reading past the end.
static bool check(const uint8_t* data, uint64_t size, uint64_t* start) {
    uint8_t* file = malloc(size + (size == 0));
    memcpy(file, data, size);
    bool result = elf_check(file, size, false, LOW, HIGH, start);
    if (result) {
        struct ElfPart part;
        uint32_t index = 0;
        volatile uint8_t total = 0;
        while (elf_next_part(file, &index, &part)) {
            CHECK(part.address >= LOW && part.address + part.size <= HIGH && part.address + part.size > part.address);
            CHECK(part.data_size <= part.size);
            for (uint64_t i = 0; i < part.data_size; i++) total += part.data[i];
        }
    }
    free(file);
    return result;
}

// Programs that can be anywhere count their addresses from 0.
static void test_movable() {
    uint8_t file[SIZE];
    uint64_t start;
    uint32_t count;
    make(file);
    CHECK(elf_find_part_list(file, &count) == 0 && count == 3);
    put(file + 16, 3, 2); put(file + 24, 16, 8);
    put(file + 64 + 16, 0, 8); put(file + 64 + 112 + 16, 4096, 8);
    CHECK(elf_check(file, SIZE, true, 0, HIGH - LOW, &start) && start == 16);
    CHECK(!elf_check(file, SIZE, false, 0, HIGH - LOW, &start) && !elf_check(file, SIZE, true, 0, 4096, &start));
    const char* path;
    CHECK(!elf_needs_loader(file, SIZE, &path));
    put(file + 64 + 56, 3, 4); // the loader's path, as a part of the file
    put(file + 64 + 56 + 8, SIZE - 6, 8); put(file + 64 + 56 + 32, 6, 8);
    sprintf((char*) file + SIZE - 6, "/ld.a");
    CHECK(elf_needs_loader(file, SIZE, &path) && path == (char*) file + SIZE - 6);
    file[SIZE - 1] = 'x';
    CHECK(elf_needs_loader(file, SIZE, &path) && path == NULL);
    file[SIZE - 1] = 0;
    uint64_t bad[][2] = { { SIZE - 6, 7 }, { SIZE - 6, 0 }, { SIZE, 1 }, { UINT64_MAX, 1 }, { 1, UINT64_MAX }, { UINT64_MAX, UINT64_MAX } };
    for (int i = 0; i < 6; i++) {
        put(file + 64 + 56 + 8, bad[i][0], 8); put(file + 64 + 56 + 32, bad[i][1], 8);
        CHECK(elf_needs_loader(file, SIZE, &path) && path == NULL);
    }

    // the list must be completely inside a part
    put(file + 64 + 8, 0, 8); put(file + 64 + 16, 0x1000, 8); put(file + 64 + 32, 64 + 3 * 56, 8);
    CHECK(elf_find_part_list(file, &count) == 0x1040);
    put(file + 64 + 32, 64 + 3 * 56 - 1, 8);
    CHECK(elf_find_part_list(file, &count) == 0);
    put(file + 64 + 32, 10, 8);
    CHECK(elf_find_part_list(file, &count) == 0);
}

static void check_change(int offset, uint64_t value, int size, bool expected) {
    uint8_t file[SIZE];
    uint64_t start;
    make(file);
    put(file + offset, value, size);
    if (check(file, SIZE, &start) != expected) {
        printf("FAILED: changing %d to %llx\n", offset, (unsigned long long) value);
        exit(1);
    }
}

int main() {
    test_movable();
    uint8_t file[SIZE];
    uint64_t start;
    struct ElfPart part;
    uint32_t index = 0;

    make(file);
    CHECK(check(file, SIZE, &start) && start == LOW + 16);
    CHECK(elf_next_part(file, &index, &part) && part.address == LOW && part.size == 50 && part.can_run && !part.can_write);
    CHECK(elf_next_part(file, &index, &part) && part.address == LOW + 4096 && part.size == 9000);
    CHECK(part.data_size == 50 && part.data == file + 350 && !part.can_run && part.can_write);
    CHECK(!elf_next_part(file, &index, &part));

    for (uint64_t size = 0; size < SIZE; size++) CHECK(!check(file, size, &start)); // cut short
    check_change(1, 'X', 1, false);
    check_change(4, 1, 1, false); // 32-bit
    check_change(16, 3, 2, false);
    check_change(18, 3, 2, false); // another kind of CPU
    check_change(24, LOW + 50, 8, false); // starts outside the code
    check_change(24, LOW + 4096, 8, false); // starts in data
    check_change(32, UINT64_MAX - 10, 8, false);
    check_change(54, 55, 2, false);
    check_change(56, 0, 2, false);
    check_change(56, 65535, 2, false);
    check_change(64 + 8, UINT64_MAX, 8, false);
    check_change(64 + 16, 0x100000, 8, false); // over the kernel
    check_change(64 + 16, HIGH - 10, 8, false);
    check_change(64 + 32, UINT64_MAX, 8, false);
    check_change(64 + 32, 51, 8, false); // more data than space
    check_change(64 + 40, UINT64_MAX, 8, false); // wraps around
    check_change(64 + 40, HIGH - LOW, 8, true);
    check_change(64 + 40, HIGH - LOW + 1, 8, false);

    int worked = 0;
    for (int round = 0; round < 500000; round++) {
        make(file);
        srand(round);
        for (int i = rand() % 5; i >= 0; i--) file[rand() % 232] = rand() % 3 ? rand() : 255;
        worked += check(file, rand() % 10 ? SIZE : rand() % SIZE, &start);
    }
    CHECK(worked > 1000);
    printf("programs: all tests passed\n");
    return 0;
}
