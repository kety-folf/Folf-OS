#pragma once

#include "fat.h"

// What is different on exFAT drives. Only fat.c uses this, and all others use fat.h.

bool exfat_mount(struct FatVolume* volume, struct BlockDevice* device, uint64_t start, uint64_t num_sectors);

// Make an empty drive of at least FAT_MIN_SECTORS. Everything on it is lost. The serial number
// is how other systems tell drives apart.
bool exfat_format(struct BlockDevice* device, uint64_t start, uint64_t num_sectors, uint32_t serial);

// Say on the drive that it is being changed, before the first change to a table or folder.
bool exfat_set_dirty(struct FatVolume* volume);
bool exfat_set_clean(struct FatVolume* volume);

// Clusters. A bitmap says which are used.
enum FatResult exfat_find_free(struct FatVolume* volume, uint32_t* cluster);
bool exfat_is_used(struct FatVolume* volume, uint32_t cluster, bool* is_used);
bool exfat_mark(struct FatVolume* volume, uint32_t first, uint32_t count, bool is_used);

// Names. Each has an entry for its details, one for its place, and some for the letters.
bool exfat_is_free_entry(uint8_t type);
uint32_t exfat_count_entries(const char* name);
enum FatResult exfat_next_entry(struct FatVolume* volume, FatPlace folder, uint32_t* index, struct FatEntry* entry);

// Write a new name, where entry says.
enum FatResult exfat_add_entry(struct FatVolume* volume, const struct FatEntry* entry);

// Change some things to what is in entry. changes is from fat_parts.h.
enum FatResult exfat_update_entry(struct FatVolume* volume, const struct FatEntry* entry, int changes);
enum FatResult exfat_remove_entry(struct FatVolume* volume, const struct FatEntry* entry);
