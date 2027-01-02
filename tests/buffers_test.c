// Tests for what is kept in memory before it gets to a drive. Runs on the build machine: make test
// Here the drive is only an array, and there can be too little memory for a big buffer.

#include "file_buffers.h"
#include "memory.h"
#include "other_files.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) if (!(condition)) { printf("%s:%d: failed: %s\n", __FILE__, __LINE__, #condition); exit(1); }
#define BLOCK 4096
#define SIZE (4 * 1024 * 1024)

static uint8_t drive[3][SIZE]; // for 3 files
static uint8_t expected[3][SIZE];
static uint8_t data[BUFFER_STEP];
static size_t most_memory;
static int num_writes;

void* memory_alloc(size_t size) {
    return size <= most_memory ? calloc(1, size) : NULL;
}

void memory_free(void* memory) {
    free(memory);
}

enum FatResult other_read(struct FatVolume* volume, FatPlace file, uint64_t sector, uint32_t count, uint8_t* to) {
    (void) volume;
    memcpy(to, drive[file - 1] + sector * SECTOR_SIZE, (size_t) count * SECTOR_SIZE);
    return FAT_OK;
}

static enum FatResult write_buffer(struct FatVolume* volume, struct Buffer* buffer) {
    (void) volume;
    CHECK(buffer->start % BLOCK == 0 && buffer->size % BLOCK == 0 && buffer->size <= buffer->room && buffer->end <= buffer->start + buffer->size);
    memcpy(drive[buffer->file - 1] + buffer->start, buffer->data, buffer->size);
    buffer->file = 0;
    num_writes++;
    return FAT_OK;
}

static void test(size_t memory) {
    static struct FatVolume volume = { .can_write = true };
    struct Buffers buffers = { 0 };
    uint64_t position[3] = { 0 };

    most_memory = memory;
    memset(drive, 7, sizeof(drive));
    memset(expected, 7, sizeof(expected));
    for (int i = 0; i < 3000; i++) {
        int file = rand() % 3;
        uint32_t most = rand() % 4 == 0 ? BUFFER_STEP - BLOCK : 9000;
        uint32_t size = 1 + rand() % most;
        static uint8_t seen[SIZE];

        if (rand() % 3 == 0 || position[file] + size > SIZE) {
            position[file] = rand() % (SIZE - size);
        }
        for (uint32_t j = 0; j < size; j++) {
            data[j] = rand();
        }
        CHECK(buffers_add(&volume, &buffers, BLOCK, write_buffer, file + 1, position[file], size, data) == FAT_OK);
        memcpy(expected[file] + position[file], data, size);
        position[file] += size;
        if (i % 50 == 0) {
            memcpy(seen, drive[file], SIZE);
            buffers_show(&buffers, file + 1, 0, SIZE / SECTOR_SIZE, seen);
            CHECK(memcmp(seen, expected[file], SIZE) == 0);
        }
    }
    CHECK(buffers_write(&volume, &buffers, write_buffer) == FAT_OK && buffers_count(&buffers) == 0);
    CHECK(memcmp(drive, expected, sizeof(drive)) == 0);
    buffers_forget(&buffers);
}

// Data that comes in order is written in big pieces.
static int count_writes(size_t memory) {
    static struct FatVolume volume = { .can_write = true };
    struct Buffers buffers = { 0 };

    most_memory = memory;
    num_writes = 0;
    for (uint64_t position = 0; position < SIZE; position += BUFFER_STEP) {
        CHECK(buffers_add(&volume, &buffers, BLOCK, write_buffer, 1, position, BUFFER_STEP, data) == FAT_OK);
    }
    CHECK(buffers_write(&volume, &buffers, write_buffer) == FAT_OK);
    buffers_forget(&buffers);
    return num_writes;
}

int main() {
    struct FatVolume volume = { .can_write = true };
    struct Buffers buffers = { 0 };

    test(SIZE);
    test(300 * 1024);
    test(SMALLEST_BUFFER);
    CHECK(count_writes(SIZE) == SIZE / BUFFER_SIZE);
    CHECK(count_writes(300 * 1024) == SIZE / (256 * 1024));
    most_memory = SMALLEST_BUFFER - 1;
    CHECK(buffers_add(&volume, &buffers, BLOCK, write_buffer, 1, 0, 10, data) == FAT_DEVICE_ERROR);
    printf("buffers: all tests passed\n");
    return 0;
}
