#pragma once

#include "fat.h"

// What fat.c and exfat.c share. Nobody else needs this.

#define NO_SECTOR UINT64_MAX
#define ENTRY_SIZE 32
#define ENTRIES_PER_SECTOR (SECTOR_SIZE / ENTRY_SIZE)
#define END_OF_CHAIN 0x0FFFFFFF
#define MOST_CLUSTERS 0x0FFFFFF5

#define ENTRY_END 0x00

#define ATTRIBUTE_READ_ONLY 0x01
#define ATTRIBUTE_LABEL 0x08
#define ATTRIBUTE_FOLDER 0x10
#define ATTRIBUTE_ARCHIVE 0x20

// What to change about a name that is there already. Someone's FatEntry can be older than
// the drive, so nothing else may change.
#define CHANGE_READ_ONLY 1
#define CHANGE_DATE 2
#define CHANGE_PLACE 4 // and the size
#define CHANGE_ALL 7

static inline uint16_t get16(const uint8_t* data) {
    return data[0] | data[1] << 8;
}

static inline uint32_t get32(const uint8_t* data) {
    return get16(data) | (uint32_t) get16(data + 2) << 16;
}

static inline uint64_t get64(const uint8_t* data) {
    return get32(data) | (uint64_t) get32(data + 4) << 32;
}

static inline void set16(uint8_t* data, uint16_t value) {
    data[0] = value & 0xFF;
    data[1] = value >> 8;
}

static inline void set32(uint8_t* data, uint32_t value) {
    set16(data, value & 0xFFFF);
    set16(data + 2, value >> 16);
}

static inline void set64(uint8_t* data, uint64_t value) {
    set32(data, value & 0xFFFFFFFF);
    set32(data + 4, value >> 32);
}

static inline uint32_t first_of(FatPlace place) {
    return place & 0xFFFFFFFF;
}

// How many clusters are next to each other, or 0 if the table says what comes next
static inline uint32_t run_of(FatPlace place) {
    return place >> 32;
}

static inline FatPlace make_run(uint32_t first, uint32_t count) {
    return (uint64_t) count << 32 | first;
}

bool fat_is_cluster(const struct FatVolume* volume, FatPlace place);
uint64_t fat_cluster_sector(const struct FatVolume* volume, FatPlace place);

// The cluster after this one: 0 means free, END_OF_CHAIN means the end.
bool fat_get_next(struct FatVolume* volume, FatPlace place, FatPlace* next);

// Fill sectors with zeros.
bool fat_clear(struct BlockDevice* device, uint64_t sector, uint64_t count);

// Load the sector with an entry of a folder and point to it, and save it again.
// FAT_NOT_FOUND means that the folder isn't that big.
enum FatResult fat_load_entry(struct FatVolume* volume, FatPlace folder, uint32_t index, uint8_t** data);
enum FatResult fat_save_entry(struct FatVolume* volume);
