#pragma once

#include "block.h"

#include <stdbool.h>
#include <stdint.h>

#define FAT_NAME_SIZE 256

enum FatResult {
    FAT_OK,
    FAT_NOT_FOUND,
    FAT_EXISTS,
    FAT_NOT_A_FOLDER,
    FAT_IS_A_FOLDER,
    FAT_NOT_EMPTY,
    FAT_READ_ONLY,
    FAT_BAD_NAME,
    FAT_FULL,
    FAT_DAMAGED,
    FAT_DEVICE_ERROR,
    FAT_NOT_ALLOWED, // only from permissions.c
    FAT_TOO_BIG, // for what someone wants to do with it
    FAT_CANT_READ, // encrypted, or packed in a way that we don't know
    FAT_NO_LABELS, // the file system has no links, owners and permissions
    FAT_OTHER_PART, // of the drive, such as another subvolume of Btrfs
};

// Where a file or folder is. The lower half is its first cluster, or 0 if it has none. On
// exFAT, the upper half can say how many clusters are next to each other from there.
// Otherwise it is 0, and the table on the drive says which one is next. Other file systems have
// their own numbers here (see other_files.h).
typedef uint64_t FatPlace;

struct OtherKind;

struct FatVolume {
    struct BlockDevice* device;
    const struct OtherKind* other; // not NULL for ext4, NTFS and Btrfs
    void* other_data;
    bool can_write; // only for those
    bool is_fat32;
    bool is_exfat;
    uint32_t sectors_per_cluster;
    uint32_t num_clusters;
    uint32_t num_fats;
    uint32_t sectors_per_fat;
    uint64_t fat_start;
    uint64_t root_start; // FAT16 only
    uint32_t root_entries; // FAT16 only
    uint32_t root_cluster; // not FAT16
    uint64_t data_start;
    uint64_t info_sector; // FAT32 only, 0 if there is none
    uint32_t next_free; // where to start looking for a free cluster

    // The last FAT sector and folder sector used, to avoid reading them again.
    uint64_t fat_sector;
    uint64_t folder_sector;
    uint8_t fat_cache[SECTOR_SIZE];
    uint8_t folder_cache[SECTOR_SIZE];

    uint64_t start;
    uint64_t num_sectors; // only for the other ones

    bool is_dirty; // the drive says that it is being changed
    bool stays_dirty; // it may have faults, so only a program that checks it may say otherwise
    bool is_quiet; // nothing changed since somebody set this
    uint32_t num_unfinished; // files being written that have no name yet

    // exFAT only: which clusters are used, and the last sector of that
    uint64_t bitmap_start;
    uint64_t bitmap_sector;
    uint8_t bitmap_cache[SECTOR_SIZE];
};

// A file or folder. A folder's place is 0 if it is the root folder.
struct FatEntry {
    char name[FAT_NAME_SIZE];
    char short_name[13]; // empty on exFAT
    bool is_folder;
    bool is_read_only;
    uint64_t size;
    uint64_t written; // exFAT only: what comes after this counts as zeros. For a folder, its size.
    FatPlace cluster;
    uint32_t changed; // the date, see file_date.h
    uint64_t number; // the one that it has on ext4, NTFS and Btrfs, and 0 on others

    // only on ext4 and Btrfs
    bool is_link; // it contains the path of something else, which isn't followed here (see location.h)
    bool has_access; // the next three are known
    uint16_t mode; // who can do what, as on Linux: 0644
    uint32_t user;
    uint32_t group;
    uint32_t names; // a file can have more than one. 0 if we don't know.

    // where the entry itself is stored
    FatPlace folder;
    uint32_t first_index;
    uint32_t last_index;
};

// A file being read or written.
struct FatFile {
    struct FatVolume* volume;
    FatPlace first_cluster;
    FatPlace cluster;
    uint64_t position;
    uint64_t size;
    uint64_t written;
    bool is_program; // only for new ones on ext4 and Btrfs
};

// Are these the same file, and is something in this folder? The places can differ when a
// folder has grown.
bool fat_is_same(const struct FatEntry* a, const struct FatEntry* b);
bool fat_is_same_name(const struct FatEntry* a, const struct FatEntry* b); // not only another name of the same file
bool fat_is_in(const struct FatEntry* folder, const struct FatEntry* entry);

const char* fat_error(enum FatResult result);

// Where the dates of files come from. Before this is called, they are 1 January 1980.
void fat_use_clock(uint32_t (*get_date)());
uint32_t fat_date_now();

// Somebody can ask to be told what happens to files, for programs that watch them. NULL to
// stop. The values are the same as on Linux.
enum FatChange {
    FAT_WAS_READ = 0x1,
    FAT_WAS_WRITTEN = 0x2,
    FAT_WAS_LABELLED = 0x4, // another date, or if it can be changed
    FAT_WRITER_CLOSED = 0x8,
    FAT_READER_CLOSED = 0x10,
    FAT_WAS_OPENED = 0x20,
    FAT_WAS_MOVED = 0x40,
    FAT_WAS_ADDED = 0x100,
    FAT_WAS_REMOVED = 0x200,
};

struct FatNews {
    enum FatChange change;
    const struct FatEntry* entry;
    const struct FatEntry* moved_to;
    const struct FatEntry* replaced; // what had that name before, or NULL
};

void fat_use_listener(void (*function)(const struct FatVolume* volume, const struct FatNews* news));
bool fat_has_listener();

// The same, but only for what remembers files by their place: what it knew about this one may be
// wrong now, as it was removed, renamed or replaced, or because it is new.
void fat_use_place_listener(void (*function)(const struct FatVolume* volume, const struct FatEntry* entry));

// fat.c tells about names and labels. Whoever opens, reads or writes files tells about that.
void fat_tell(const struct FatVolume* volume, const struct FatEntry* entry, enum FatChange change);

// Use the FAT16, FAT32 or exFAT file system that starts at a sector. False if there isn't one.
bool fat_mount(struct FatVolume* volume, struct BlockDevice* device, uint64_t start, uint64_t num_sectors);

// Write an empty file system over part of a device: FAT16 up to 512 MB, FAT32
// above that. Everything there is lost.
#define FAT_MIN_SECTORS 8192 // 4 MB
#define FAT16_MOST_SECTORS (1024 * 1024)
bool fat_format(struct BlockDevice* device, uint64_t start, uint32_t num_sectors);

// Find a file or folder from a path such as "/games/readme.txt". Capital letters
// don't matter.
enum FatResult fat_find(struct FatVolume* volume, const char* path, struct FatEntry* entry);

// The same in steps: start at the root folder, and then go from a folder to something in it.
void fat_start(struct FatVolume* volume, struct FatEntry* entry);
enum FatResult fat_enter(struct FatVolume* volume, const char* name, struct FatEntry* entry);

// Count free clusters, which takes long on a big drive. So do it in parts: start is the
// first cluster (2 to begin), and becomes the next one. It is 0 at the end.
enum FatResult fat_count_free(struct FatVolume* volume, uint32_t* start, uint32_t count, uint32_t* num_free);

// Read a folder one entry at a time. Start with *index = 0 and stop at
// FAT_NOT_FOUND.
enum FatResult fat_next_entry(struct FatVolume* volume, FatPlace folder, uint32_t* index, struct FatEntry* entry);

// Read a file up to one sector at a time. *length is 0 at the end.
void fat_open(struct FatVolume* volume, const struct FatEntry* entry, struct FatFile* file);
enum FatResult fat_read(struct FatFile* file, uint8_t data[SECTOR_SIZE], uint32_t* length);

// Write a new file: fat_create, then fat_write for each full sector (only the
// last may be shorter), then fat_finish. If anything fails, call fat_cancel.
// The file does not exist until fat_finish succeeds.
void fat_create(struct FatVolume* volume, struct FatFile* file);
enum FatResult fat_write(struct FatFile* file, const uint8_t data[SECTOR_SIZE], uint32_t length);
enum FatResult fat_write_many(struct FatFile* file, const uint8_t* data, uint32_t length); // several sectors, which is much faster
enum FatResult fat_finish(struct FatFile* file, const char* path);
void fat_cancel(struct FatFile* file);

// Write a whole file at once.
enum FatResult fat_write_whole(struct FatVolume* volume, const char* path, const uint8_t* data, uint32_t size);

enum FatResult fat_make_folder(struct FatVolume* volume, const char* path);

// ext4 and Btrfs only, others give FAT_NO_LABELS. Make a link that contains a path, or give a
// file one more name.
enum FatResult fat_make_link(struct FatVolume* volume, const char* path, const char* target);
enum FatResult fat_add_name(struct FatVolume* volume, const struct FatEntry* entry, const char* path);
enum FatResult fat_read_link(struct FatVolume* volume, const struct FatEntry* entry, char target[FAT_NAME_SIZE]);

enum FatResult fat_set_mode(struct FatVolume* volume, const struct FatEntry* entry, uint16_t mode);
enum FatResult fat_set_owner(struct FatVolume* volume, const struct FatEntry* entry, uint32_t user, uint32_t group);

// Who new files belong to. If the function returns false, or there is none, that is whoever
// the folder belongs to.
void fat_use_owner(bool (*function)(uint32_t* user, uint32_t* group));

// Delete a file or an empty folder.
enum FatResult fat_remove(struct FatVolume* volume, const struct FatEntry* entry);

// Protect a file from being deleted, or stop that.
enum FatResult fat_set_read_only(struct FatVolume* volume, const struct FatEntry* entry, bool is_read_only);

// Change the date of a file or folder.
enum FatResult fat_set_date(struct FatVolume* volume, const struct FatEntry* entry, uint32_t date);

// A drive that is being changed says so, and then others check it if the power went
// off. Call this when everything is complete, to say that it is fine. Does nothing if it was
// dirty from the start, or if something couldn't be written. False if the disk has an error.
// Btrfs and ext4 keep the last changes in memory until then.
bool fat_set_clean(struct FatVolume* volume);

// Replace everything in a file of exactly one sector, in one step.
enum FatResult fat_rewrite_sector(struct FatVolume* volume, const struct FatEntry* entry, const uint8_t data[SECTOR_SIZE]);

// How big a file can get on this drive: 4 GB with FAT, and everything that fits with exFAT.
uint64_t fat_most_size(const struct FatVolume* volume);

// ---- Files that change in place (see shared_files.c) ----

// The clusters of a file, and the one that was used last.
struct FatChain {
    struct FatVolume* volume;
    FatPlace first_cluster; // 0 if there are none
    FatPlace cluster; // 0 if none was used yet
    uint32_t number; // which one that is, from 0
    uint64_t written; // as in FatEntry
};

struct FatChain fat_chain_start(struct FatVolume* volume, const struct FatEntry* entry);

// Read or write one sector, counted from the start of the file. Before writing,
// fat_chain_reserve must have made space for it and all sectors before it.
enum FatResult fat_chain_read(struct FatChain* chain, uint64_t sector, uint8_t data[SECTOR_SIZE]);
enum FatResult fat_chain_read_many(struct FatChain* chain, uint64_t sector, uint32_t count, uint8_t* data);
enum FatResult fat_chain_write(struct FatChain* chain, uint64_t sector, const uint8_t data[SECTOR_SIZE]);
enum FatResult fat_chain_write_many(struct FatChain* chain, uint64_t sector, uint32_t count, const uint8_t* data);
enum FatResult fat_chain_reserve(struct FatChain* chain, uint64_t sector);

// Where the disk has this sector, and how many after it are next to each other, up to count. The
// start is 0 for a part that isn't on the disk.
enum FatResult fat_chain_find(struct FatChain* chain, uint64_t sector, uint32_t count, uint64_t* start, uint32_t* length);

// One file can be kept as it is: then it can't be changed, renamed or removed. That is for the
// swap file, whose sectors are used directly. NULL to stop.
void fat_keep_file(const struct FatVolume* volume, const struct FatEntry* entry);

// Btrfs has a checksum for every block. Leave them out for an empty file that will be changed
// without the file system. Others have none anyway.
enum FatResult fat_leave_out_sums(struct FatVolume* volume, const struct FatEntry* entry);

// Free a file that has no name any more.
enum FatResult fat_chain_free(struct FatChain* chain);

// Free what comes after this many sectors.
enum FatResult fat_chain_cut(struct FatChain* chain, uint64_t num_sectors);

// Change the size and place that belong to a name. The date and how much is written
// become the ones in entry.
enum FatResult fat_save_file(struct FatVolume* volume, struct FatEntry* entry, FatPlace cluster, uint64_t size);

// Remove only the name. The clusters stay in use until fat_chain_free.
enum FatResult fat_remove_name(struct FatVolume* volume, const struct FatEntry* entry);

// Give a file another name, or a folder in the same folder. Only other capital
// letters is fine too. If replaced isn't
// NULL, it is the file that has the name now; its clusters stay in use. The entry
// changes to the new one.
enum FatResult fat_rename(struct FatVolume* volume, struct FatEntry* entry, const char* path, const struct FatEntry* replaced);

// Check that a new file or folder could be made here.
enum FatResult fat_can_create(struct FatVolume* volume, const char* path);
