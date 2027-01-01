#include "new_file.h"
#include "string.h"

void new_file_start(struct NewFile* file, struct FatVolume* volume) {
    memset(file, 0, sizeof(*file));
    fat_create(volume, &file->file);
}

static enum FatResult write_data(struct NewFile* file) {
    enum FatResult result = fat_write(&file->file, file->data, file->used);

    file->used = 0;
    return result;
}

enum FatResult new_file_add(struct NewFile* file, const uint8_t* data, uint32_t length) {
    if (length > UINT32_MAX - file->size) {
        return FAT_FULL; // FAT can't have bigger files
    }
    file->size += length;

    while (length > 0) {
        uint32_t size = SECTOR_SIZE - file->used;
        if (size > length) {
            size = length;
        }

        memcpy(file->data + file->used, data, size);
        file->used += size;
        data += size;
        length -= size;

        if (file->used == SECTOR_SIZE) {
            enum FatResult result = write_data(file);
            if (result != FAT_OK) {
                return result;
            }
        }
    }

    return FAT_OK;
}

enum FatResult new_file_finish(struct NewFile* file, const char* path) {
    if (file->used > 0) {
        enum FatResult result = write_data(file);
        if (result != FAT_OK) {
            return result;
        }
    }

    return fat_finish(&file->file, path);
}

void new_file_cancel(struct NewFile* file) {
    fat_cancel(&file->file);
}
