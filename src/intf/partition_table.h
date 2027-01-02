#pragma once

#include "block.h"

// Reads how a disk is divided, and changes it. Both kinds of table work: MBR, and the GPT of
// newer computers.
//
// A GPT is on the disk twice. While one is written, the other is always complete. Changes to
// an MBR are one sector, which disks write completely or not at all.

#define PARTITION_MOST 128
#define PARTITION_ALIGN 2048 // where new ones can start: 1 MB is good for every kind of disk

enum TableKind {
    TABLE_NONE, // or something that we don't know
    TABLE_MBR,
    TABLE_GPT,
};

struct Partition {
    uint64_t start;
    uint64_t num_sectors;
    const char* type; // what the table says about it
};

struct PartitionTable {
    enum TableKind kind;
    bool is_damaged; // then nothing can be changed, and there may be parts missing here
    uint64_t start; // what can be used for partitions
    uint64_t end;
    uint32_t room; // how many more partitions can be added
    uint32_t count;
    struct Partition parts[PARTITION_MOST]; // in the order of their place
};

enum PartitionFiles {
    PARTITION_FAT16,
    PARTITION_FAT32,
    PARTITION_EXFAT,
    PARTITION_LINUX, // Btrfs
};

// False if the disk can't be read, or there isn't enough memory. The others also return false
// if the table isn't as they expect; then nothing was written.
bool partition_table_read(struct BlockDevice* disk, struct PartitionTable* table);

// Can a new one go there?
bool partition_table_is_free(const struct PartitionTable* table, uint64_t start, uint64_t num_sectors);

// Add one in a place that is free, or remove one. The sectors in it stay as they are.
bool partition_table_add(struct BlockDevice* disk, uint64_t start, uint64_t num_sectors, enum PartitionFiles files);
bool partition_table_remove(struct BlockDevice* disk, uint64_t start, uint64_t num_sectors);

// Say what is in a partition now.
bool partition_table_set_files(struct BlockDevice* disk, uint64_t start, uint64_t num_sectors, enum PartitionFiles files);

// Make a new and empty table. Everything on the disk is lost.
bool partition_table_create(struct BlockDevice* disk, enum TableKind kind);
