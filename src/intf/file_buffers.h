#pragma once

#include "fat.h"

// Keeps what is written to files in memory until there is more, so that it ends up in one piece
// on the drive. For file systems that write in blocks (Btrfs and ext4).

#define NUM_BUFFERS 3
#define BUFFER_SIZE (1024 * 1024)
#define SMALLEST_BUFFER (32 * 1024) // when there isn't enough memory in a row for more
#define BUFFER_STEP (BUFFER_SIZE / 2) // never add more than this at once

// Data of a file that isn't on the drive yet, in whole blocks
struct Buffer {
    FatPlace file; // 0 if empty
    uint64_t start;
    uint32_t size;
    uint64_t end; // of what was written, which can be in the middle of a block
    uint64_t last_used;
    uint8_t* data;
    uint32_t room; // in data
};

struct Buffers {
    struct Buffer list[NUM_BUFFERS];
    uint64_t clock;
};

// Writes a buffer to the drive and empties it.
typedef enum FatResult (*WriteBuffer)(struct FatVolume* volume, struct Buffer* buffer);

struct Buffer* buffers_find(struct Buffers* buffers, FatPlace file); // or NULL
uint64_t buffers_count(const struct Buffers* buffers); // bytes that will need space

// Blocks of which only a part is written get the rest from the drive, with other_read.
enum FatResult buffers_add(struct FatVolume* volume, struct Buffers* buffers, uint32_t block_size, WriteBuffer write,
    FatPlace file, uint64_t position, uint32_t size, const uint8_t* data);

// Put what is in memory over what was read from the drive.
void buffers_show(struct Buffers* buffers, FatPlace file, uint64_t sector, uint32_t count, uint8_t* data);

// Write all of them, even if one doesn't fit. Stops if the volume can't be written any more.
enum FatResult buffers_write(struct FatVolume* volume, struct Buffers* buffers, WriteBuffer write);
void buffers_forget(struct Buffers* buffers);
