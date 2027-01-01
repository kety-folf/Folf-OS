#pragma once

#include "fat.h"

// Write a new file from pieces of any size. It doesn't exist until
// new_file_finish succeeds. If anything fails, call new_file_cancel.
struct NewFile {
    struct FatFile file;
    uint8_t data[SECTOR_SIZE]; // not written yet
    uint32_t used;
    uint32_t size; // in total
};

void new_file_start(struct NewFile* file, struct FatVolume* volume);
enum FatResult new_file_add(struct NewFile* file, const uint8_t* data, uint32_t length);
enum FatResult new_file_finish(struct NewFile* file, const char* path);
void new_file_cancel(struct NewFile* file);
