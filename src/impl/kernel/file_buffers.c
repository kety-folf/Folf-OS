#include "file_buffers.h"
#include "memory.h"
#include "other_files.h"
#include "string.h"

#include <stddef.h>

struct Buffer* buffers_find(struct Buffers* buffers, FatPlace file) {
    for (int i = 0; i < NUM_BUFFERS; i++) {
        if (file != 0 && buffers->list[i].file == file) {
            return &buffers->list[i];
        }
    }
    return NULL;
}

uint64_t buffers_count(const struct Buffers* buffers) {
    uint64_t bytes = 0;

    for (int i = 0; i < NUM_BUFFERS; i++) {
        bytes += buffers->list[i].file != 0 ? buffers->list[i].size : 0;
    }
    return bytes;
}

// Get an empty one for a file, even if another has to be written for that.
static enum FatResult start_buffer(struct FatVolume* volume, struct Buffers* buffers, WriteBuffer write, FatPlace file, uint64_t start, struct Buffer** found) {
    struct Buffer* buffer = &buffers->list[0];
    enum FatResult result = FAT_OK;

    for (int i = 1; i < NUM_BUFFERS && buffer->file != 0; i++) {
        struct Buffer* other = &buffers->list[i];
        buffer = other->file == 0 || other->last_used < buffer->last_used ? other : buffer;
    }
    if (buffer->file != 0) {
        result = write(volume, buffer);
    }
    if (result == FAT_OK && buffer->data == NULL) {
        buffer->data = memory_alloc(BUFFER_SIZE);
        result = buffer->data == NULL ? FAT_DEVICE_ERROR : FAT_OK;
    }
    if (result == FAT_OK) {
        buffer->file = file;
        buffer->start = start;
        buffer->size = 0;
        buffer->end = 0;
    }
    *found = buffer;
    return result;
}

static enum FatResult load_block(struct FatVolume* volume, struct Buffer* buffer, uint32_t block_size, uint64_t position) {
    return other_read(volume, buffer->file, position / SECTOR_SIZE, block_size / SECTOR_SIZE, buffer->data + (position - buffer->start));
}

enum FatResult buffers_add(struct FatVolume* volume, struct Buffers* buffers, uint32_t block_size, WriteBuffer write,
    FatPlace file, uint64_t position, uint32_t size, const uint8_t* data) {
    struct Buffer* buffer = buffers_find(buffers, file);
    enum FatResult result = FAT_OK;

    if (buffer != NULL && (position < buffer->start || position > buffer->start + buffer->size || position + size > buffer->start + BUFFER_SIZE)) {
        result = write(volume, buffer);
        buffer = NULL;
    }
    if (buffer == NULL && result == FAT_OK) {
        result = start_buffer(volume, buffers, write, file, position / block_size * block_size, &buffer);
    }
    if (result != FAT_OK) {
        return result;
    }

    uint64_t old_end = buffer->start + buffer->size;
    uint64_t new_end = (position + size + block_size - 1) / block_size * block_size;
    if (new_end > old_end) {
        if (position % block_size != 0 && position >= old_end) {
            result = load_block(volume, buffer, block_size, old_end);
        }
        if (result == FAT_OK && (position + size) % block_size != 0) {
            result = load_block(volume, buffer, block_size, new_end - block_size);
        }
        if (result != FAT_OK) {
            buffer->file = buffer->size == 0 ? 0 : buffer->file;
            return result;
        }
        buffer->size = new_end - buffer->start;
    }
    memcpy(buffer->data + (position - buffer->start), data, size);
    buffer->end = position + size > buffer->end ? position + size : buffer->end;
    buffer->last_used = ++buffers->clock;
    return FAT_OK;
}

void buffers_show(struct Buffers* buffers, FatPlace file, uint64_t sector, uint32_t count, uint8_t* data) {
    const struct Buffer* buffer = buffers_find(buffers, file);

    if (buffer != NULL) {
        uint64_t start = sector * SECTOR_SIZE;
        uint64_t last = start + (uint64_t) count * SECTOR_SIZE;
        uint64_t from = start > buffer->start ? start : buffer->start;
        uint64_t to = last < buffer->start + buffer->size ? last : buffer->start + buffer->size;

        if (from < to) {
            memcpy(data + (from - start), buffer->data + (from - buffer->start), to - from);
        }
    }
}

enum FatResult buffers_write(struct FatVolume* volume, struct Buffers* buffers, WriteBuffer write) {
    enum FatResult result = FAT_OK;

    for (int i = 0; i < NUM_BUFFERS && volume->can_write; i++) {
        if (buffers->list[i].file != 0) {
            enum FatResult problem = write(volume, &buffers->list[i]);
            result = result == FAT_OK ? problem : result;
        }
    }
    return result;
}

void buffers_forget(struct Buffers* buffers) {
    for (int i = 0; i < NUM_BUFFERS; i++) {
        memory_free(buffers->list[i].data);
        buffers->list[i] = (struct Buffer) { 0 };
    }
}
