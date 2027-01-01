#pragma once

#include "fat.h"

// The file systems of Linux and Windows: ext4, NTFS and Btrfs. They can only be read, and
// nothing here ever writes to the drive. fat.c uses them, and all others use fat.h.
//
// A FatPlace is the number that a file has there. 0 is the root folder.

// Where some bytes of a file are
struct OtherPiece {
    uint64_t length; // how many there are from here, at least 1
    const uint8_t* data; // in memory, if it isn't NULL
    uint64_t place; // or in bytes from the start of the drive. 0 if all of them are zeros.
};

struct OtherKind {
    const char* name; // what the shell shows
    bool (*mount)(struct FatVolume* volume);
    void (*unmount)(struct FatVolume* volume);

    // Like fat_next_entry. If name isn't NULL, others can be skipped.
    enum FatResult (*next_entry)(struct FatVolume* volume, FatPlace folder, uint32_t* index, const char* name, struct FatEntry* entry);
    enum FatResult (*find_piece)(struct FatVolume* volume, FatPlace file, uint64_t position, struct OtherPiece* piece);
    enum FatResult (*read)(struct FatVolume* volume, FatPlace file, uint64_t sector, uint32_t count, uint8_t* data); // other_read
    enum FatResult (*count_free)(struct FatVolume* volume, uint32_t* start, uint32_t count, uint32_t* num_free);
};

extern const struct OtherKind ext4_kind;
extern const struct OtherKind ntfs_kind;
extern const struct OtherKind btrfs_kind;

// Like fat_mount and for the same kind of volume. Unmount also takes ones from fat_mount.
bool other_mount(struct FatVolume* volume, struct BlockDevice* device, uint64_t start, uint64_t num_sectors);
void other_unmount(struct FatVolume* volume);

// ---- For the file systems themselves ----

// Read any bytes of the drive.
enum FatResult other_read_bytes(struct FatVolume* volume, uint64_t position, uint64_t size, void* to);

// Read whole sectors of a file, with find_piece. After its end, they are zeros.
enum FatResult other_read(struct FatVolume* volume, FatPlace file, uint64_t sector, uint32_t count, uint8_t* data);

// Say how big the drive is, and how much of it goes together.
void other_set_size(struct FatVolume* volume, uint64_t bytes, uint32_t cluster_size);

// For those that know at once how much is free
enum FatResult other_give_free(struct FatVolume* volume, uint64_t bytes, uint32_t* start, uint32_t* num_free);

// Add a letter to a name that is being made, if we can show it. Others become one '?'.
void other_add_letter(char name[FAT_NAME_SIZE], uint32_t letter);
void other_copy_name(char name[FAT_NAME_SIZE], const uint8_t* text, uint32_t length); // UTF-8
