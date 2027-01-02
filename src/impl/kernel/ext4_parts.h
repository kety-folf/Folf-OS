#pragma once

#include "fat_parts.h"
#include "file_buffers.h"
#include "other_files.h"

#include <stddef.h>

// The parts of ext2, ext3 and ext4:
//
//   ext4.c          mounting and reading
//   ext4_blocks.c   blocks in memory, and groups and inodes in them
//   ext4_journal.c  saves all changes at once, and finishes what Linux couldn't
//   ext4_space.c    which blocks and inodes are free
//   ext4_map.c      where the blocks of a file are
//   ext4_names.c    names in folders
//   ext4_write.c    what fat.c calls to change files
//
// The drive is made of blocks. Each file has an "inode" with its details and where its blocks
// are. Folders are files with names and the numbers of inodes. Blocks that change stay in memory
// until all of them are saved together.

#define HEADER_PLACE 1024
#define HEADER_SIZE 1024
#define ROOT_FOLDER 2
#define NO_BLOCK UINT64_MAX

// What the drive uses. If it is something that isn't in KNOWN, we can't read it.
#define USES_KINDS 0x2 // folders also say what kind of file it is
#define USES_RECOVERY 0x4 // the journal has changes that must be finished
#define USES_GROUPS_APART 0x10
#define USES_PARTS 0x40
#define USES_64_BITS 0x80
#define USES_SEED 0x2000
#define USES_BIG_FOLDERS 0x4000
#define USES_KNOWN (USES_KINDS | USES_RECOVERY | USES_GROUPS_APART | USES_PARTS | USES_64_BITS | 0x100 | 0x200 | 0x400 | USES_SEED \
    | USES_BIG_FOLDERS | 0x8000 | 0x10000 | 0x20000)
#define USES_WRITABLE (USES_KINDS | USES_RECOVERY | USES_GROUPS_APART | USES_PARTS | USES_64_BITS | 0x200 | USES_SEED | USES_BIG_FOLDERS)
#define OLD_FEW_COPIES 0x1
#define OLD_BIG_FILES 0x2
#define OLD_HUGE_FILES 0x8
#define OLD_GROUP_SUMS 0x10
#define OLD_MANY_FOLDERS 0x20
#define OLD_SUMS 0x400
#define OLD_NAMELESS 0x10000 // there can be some in a file
#define OLD_WRITABLE (OLD_FEW_COPIES | OLD_BIG_FILES | OLD_HUGE_FILES | OLD_GROUP_SUMS | OLD_MANY_FOLDERS | 0x40 | OLD_SUMS | 0x8000)
#define STATE_CLEAN 1
#define STATE_ERRORS 2
#define NEW_JOURNAL 0x4
#define NEW_TWO_COPIES 0x200
#define NEW_WRITABLE (0x1 | 0x2 | NEW_JOURNAL | 0x8 | 0x10 | 0x20 | NEW_TWO_COPIES | 0x400 | 0x800 | 0x1000)

#define KIND_MASK 0xF000
#define KIND_FOLDER 0x4000
#define KIND_FILE 0x8000
#define KIND_LINK 0xA000

#define FLAG_FIXED 0x10
#define FLAG_ONLY_ADD 0x20
#define FLAG_ENCRYPTED 0x800
#define FLAG_INDEX 0x1000 // a big folder with a tree to find names
#define FLAG_HUGE 0x40000
#define FLAG_PARTS 0x80000 // "extents": the parts that are next to each other
#define FLAG_SEALED 0x100000
#define FLAG_INSIDE 0x10000000 // the file is in the inode itself
#define FLAG_ANY_CASE 0x40000000
#define FLAGS_FIXED (FLAG_FIXED | FLAG_ONLY_ADD | FLAG_ENCRYPTED | FLAG_SEALED | 0x200000 | FLAG_INSIDE | FLAG_ANY_CASE) // we don't change those

#define OLD_INODE_SIZE 128
#define BLOCK_LIST 40 // in the inode
#define BLOCK_LIST_SIZE 60
#define PART_SIZE 12
#define PARTS_MAGIC 0xF30A
#define MOST_LEVELS 5
#define MOST_PART_LENGTH 32768 // above this, it is space that nobody wrote to yet

#define NUM_BUCKETS 256
#define MOST_CLEAN 256 // blocks to keep in memory

struct Inode {
    uint64_t number; // 0 if none is loaded
    uint8_t* data;
};

// What a checksum is needed for, before the block is saved
enum BlockKind {
    BLOCK_PLAIN,
    BLOCK_FILE_MAP, // which blocks of a group are used
    BLOCK_INODE_MAP,
    BLOCK_PARTS,
    BLOCK_NAMES,
    BLOCK_INDEX,
    BLOCK_LABELS,
};

struct Block {
    struct Block* next; // in the bucket
    struct Block* before; // in the list of clean or changed ones
    struct Block* after;
    uint64_t number;
    uint32_t users; // it must stay in memory
    bool is_changed;
    bool is_checked; // its checksum is right
    enum BlockKind kind;
    uint32_t seed; // for the checksum, or the number of the group
    uint8_t* data;
};

struct BlockList {
    struct Block* first;
    struct Block* last;
    uint32_t count;
};

// A block that is newer in the journal
struct Moved {
    uint64_t block;
    uint32_t place; // in the journal
    uint32_t change;
    bool is_escaped; // it starts with the number that journal blocks have
    bool is_revoked;
};

struct Space {
    uint64_t start;
    uint64_t count;
};

struct Ext4 {
    uint32_t block_size;
    uint64_t num_blocks;
    uint64_t num_free;
    uint64_t num_reserved; // free, but only for the system
    uint32_t num_inodes;
    uint32_t num_free_inodes;
    uint32_t inodes_per_group;
    uint32_t blocks_per_group;
    uint32_t num_groups;
    uint32_t first_block;
    uint32_t inode_size;
    uint32_t group_size; // of what describes one
    uint32_t first_apart; // with USES_GROUPS_APART
    uint32_t old, uses, new; // the lists of what it uses
    uint32_t copies[2];
    uint32_t seed; // for checksums

    struct Block* buckets[NUM_BUCKETS];
    struct BlockList clean;
    struct BlockList changed;
    struct Block* header_block; // always in memory
    uint8_t* header; // in there

    // what was used last, to read
    struct Inode file;
    struct Inode folder;
    struct Inode item; // only for the details of something in a folder

    struct Inode journal;
    uint8_t* journal_header; // NULL if there is no journal
    uint32_t journal_length;
    uint32_t next_change;
    struct Moved* moved; // in the order of the blocks
    uint32_t num_moved;
    uint32_t moved_room;

    // ---- Only for changes ----
    bool is_started;
    uint8_t old_header[HEADER_SIZE]; // as it is on the drive
    struct Inode one; // the file that is being changed
    struct Inode above; // and its folder
    struct Inode other; // for the list of files without a name
    struct Space* freed; // free after the next save
    uint32_t num_freed;
    uint32_t freed_room;
    uint64_t num_waiting; // blocks in there
    uint32_t* longest; // for each group, no more free blocks are next to each other
    struct Buffers buffers;
    uint8_t* spare; // room for a block
};

// ---- ext4.c ----

struct Mapping {
    uint64_t block; // 0 if nothing is there
    uint64_t count; // how many are next to each other, at least 1
    bool is_empty; // taken, but nobody wrote there yet
};

bool ext4_has_copy(const struct Ext4* drive, uint32_t group);
uint64_t ext4_find_group(const struct Ext4* drive, uint32_t group); // in bytes
void ext4_read_again(struct FatVolume* volume); // after something went wrong
enum FatResult ext4_find_block(struct FatVolume* volume, const struct Inode* inode, uint64_t wanted, struct Mapping* mapping);
enum FatResult ext4_load_names(struct FatVolume* volume, const struct Inode* folder, uint64_t number, struct Block** block); // NULL for a hole
enum FatResult ext4_find_in_inode(struct FatVolume* volume, const struct Inode* inode, uint64_t position, struct OtherPiece* piece);
bool ext4_is_dots(const uint8_t* name, uint32_t length);

// ---- ext4_blocks.c ----

enum FatResult ext4_load(struct FatVolume* volume, uint64_t number, struct Block** found);
enum FatResult ext4_new_block(struct FatVolume* volume, uint64_t number, enum BlockKind kind, uint32_t seed, struct Block** made); // zeros, and changed
void ext4_change(struct Ext4* drive, struct Block* block);
bool ext4_forget(struct Ext4* drive, uint64_t number); // false if it can't be
void ext4_forget_list(struct Ext4* drive, struct BlockList* list);
bool ext4_set_sum(const struct Ext4* drive, struct Block* block); // false if something in it is wrong
bool ext4_is_good(const struct Ext4* drive, struct Block* block, enum BlockKind kind, uint32_t seed); // look at the checksum
void ext4_is_saved(struct Ext4* drive, struct Block* block);

// Place 0 is the root folder. Saving changes its block, and others that are loaded are forgotten.
enum FatResult ext4_load_inode(struct FatVolume* volume, FatPlace place, struct Inode* inode);
enum FatResult ext4_save_inode(struct FatVolume* volume, struct Inode* inode);
void ext4_forget_inodes(struct Ext4* drive);

// What goes into all checksums of an inode's blocks
uint32_t ext4_inode_seed(const struct Ext4* drive, const struct Inode* inode);
bool ext4_has_extra(const struct Ext4* drive, const struct Inode* inode, uint32_t end); // is there something up to here?

static inline uint32_t ext4_inode_kind(const struct Inode* inode) {
    return get16(inode->data) & KIND_MASK;
}

static inline uint32_t ext4_flags(const struct Inode* inode) {
    return get32(inode->data + 32);
}

uint64_t ext4_size(const struct Ext4* drive, const struct Inode* inode);
void ext4_set_size(struct Ext4* drive, struct Inode* inode, uint64_t size);
void ext4_count_blocks(struct Ext4* drive, struct Inode* inode, int64_t by);

// ---- ext4_journal.c ----

bool ext4_open_journal(struct FatVolume* volume); // false if we can't change the drive
const struct Moved* ext4_find_moved(const struct Ext4* drive, uint64_t block); // the first one from here, or NULL
enum FatResult ext4_journal_place(struct FatVolume* volume, uint32_t number, uint64_t* place); // in bytes
enum FatResult ext4_finish_journal(struct FatVolume* volume); // before the first change
enum FatResult ext4_save_changes(struct FatVolume* volume); // all at once
uint32_t ext4_most_changes(const struct Ext4* drive); // blocks that fit
void ext4_set_header_sum(const struct Ext4* drive, uint8_t* header);
bool ext4_is_good_header(const struct Ext4* drive, const uint8_t* header);

// ---- ext4_space.c ----

// Take up to so many blocks that are next to each other, close to another one if possible.
enum FatResult ext4_take_blocks(struct FatVolume* volume, uint64_t near, uint32_t wanted, uint64_t* start, uint32_t* count);
enum FatResult ext4_free_blocks(struct FatVolume* volume, uint64_t start, uint64_t count);
enum FatResult ext4_free_freed(struct FatVolume* volume); // right before all changes are saved
enum FatResult ext4_take_inode(struct FatVolume* volume, uint64_t near, bool is_folder, uint64_t* number);
enum FatResult ext4_free_inode(struct FatVolume* volume, uint64_t number, bool is_folder);
enum FatResult ext4_set_map_sum(struct FatVolume* volume, const struct Block* block);
bool ext4_count_all(struct FatVolume* volume); // false if something is wrong
uint32_t ext4_count_maps(const struct Ext4* drive); // most blocks that ext4_free_freed can change
uint64_t ext4_group_start(const struct Ext4* drive, uint32_t group);

// ---- ext4_map.c ----
// All of these change the inode, but don't save it.

enum FatResult ext4_add_part(struct FatVolume* volume, struct Inode* inode, uint32_t start, uint64_t block, uint32_t count); // where nothing was
enum FatResult ext4_use_part(struct FatVolume* volume, struct Inode* inode, uint32_t start, uint32_t count); // it isn't empty any more
enum FatResult ext4_cut(struct FatVolume* volume, struct Inode* inode, uint64_t num_blocks, int most, uint64_t* end); // free the end, maybe not all at once. Then it still goes up to there.
void ext4_start_map(const struct Ext4* drive, struct Inode* inode);

// ---- ext4_names.c ----

// Find a name, and with a number only if it belongs to that. The place is where to look first.
enum FatResult ext4_find_name(struct FatVolume* volume, const struct Inode* folder, const char* name, uint64_t number, uint64_t place, struct Block** block, uint32_t* offset);
enum FatResult ext4_add_name(struct FatVolume* volume, struct Inode* folder, const char* name, uint64_t number, uint32_t kind); // it must be new
enum FatResult ext4_remove_name(struct FatVolume* volume, const struct Inode* folder, struct Block* block, uint32_t offset);
enum FatResult ext4_start_folder(struct FatVolume* volume, struct Inode* folder, uint64_t above);
enum FatResult ext4_find_above(struct FatVolume* volume, const struct Inode* folder, uint64_t* number);
enum FatResult ext4_set_above(struct FatVolume* volume, const struct Inode* folder, uint64_t number);
enum FatResult ext4_is_empty(struct FatVolume* volume, const struct Inode* folder); // FAT_NOT_EMPTY if not
enum FatResult ext4_can_add(struct FatVolume* volume, const struct Inode* folder); // FAT_READ_ONLY if we don't know its index
uint32_t ext4_entry_length(const struct Ext4* drive, const uint8_t* entry);

// ---- ext4_write.c ----

extern const struct OtherChanges ext4_changes;
enum FatResult ext4_read(struct FatVolume* volume, FatPlace file, uint64_t sector, uint32_t count, uint8_t* data);
void ext4_end_changes(struct Ext4* drive);
