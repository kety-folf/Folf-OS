#pragma once

#include "fat_parts.h"
#include "other_files.h"

#include <stddef.h>

// What the parts of Btrfs share: btrfs.c reads, btrfs_tree.c changes trees, btrfs_space.c knows
// what is used, and btrfs_write.c changes files.
//
// Nothing that the drive already has is ever overwritten. Changed nodes get a new place and stay
// in memory. btrfs_commit writes all of them, and then the header that points to them. So after a
// power cut, everything is as it was at the last commit.

#define HEADER_PLACE 65536
#define HEADER_SIZE 4096
#define SECOND_HEADER ((uint64_t) 64 << 20) // written after the first one, if the drive is big enough
#define HEADER_LIST 811 // the first chunks, to find the others
#define HEADER_LIST_SIZE 2048

#define TREE_ROOTS 1
#define TREE_SPACE 2
#define TREE_CHUNKS 3
#define TREE_DEVICE 4
#define TREE_MAIN 5
#define TREE_SUMS 7
#define TREE_QUOTA 8
#define TREE_FREE 10
#define TREE_GROUPS 11
#define FIRST_TREE 256
#define FIRST_FILE 256 // the top folder of each tree
#define NO_FILE 2 // never used, so a folder with this number is empty
#define CHUNKS 256
#define LAST_FILE ((uint64_t) -256)
#define NO_NAME ((uint64_t) -5) // files that are removed as soon as nobody uses them
#define SUMS ((uint64_t) -10)

#define KIND_FILE 1
#define KIND_PARENT 12
#define KIND_FAR_PARENT 13
#define KIND_NO_NAME 48
#define KIND_HASH 84
#define KIND_NAME 96
#define KIND_DATA 108
#define KIND_SUMS 128
#define KIND_TREE 132
#define KIND_TREE_IN 156 // where a subvolume is shown
#define KIND_SPACE 168
#define KIND_SPACE_NODE 169
#define KIND_USED_BY_TREE 176
#define KIND_USED_BY_FILE 178
#define KIND_USED_IN_NODE 182
#define KIND_USED_IN_LEAF 184
#define KIND_GROUP 192
#define KIND_FREE_START 198
#define KIND_FREE 199
#define KIND_FREE_MAP 200
#define KIND_PART 204
#define KIND_DEVICE 216
#define KIND_CHUNK 228

#define KEY_SIZE 17
#define NODE_HEADER 101
#define ITEM_SIZE 25
#define LINK_SIZE 33
#define MOST_LEVELS 8
#define MOST_NODE_SIZE 65536
#define BLOCK_SIZE 4096 // of files. Drives with others are only read.

#define SPACE_FILES 1
#define SPACE_CHUNKS 2
#define SPACE_NODES 4
#define CHUNK_TWICE 32 // the same drive has two copies
#define CHUNK_KINDS 0x7F8

// What a drive can use
#define USES_FAR_PARENTS 0x40
#define USES_SHORT_KEYS 0x100
#define USES_NO_HOLES 0x200

// In the header: does it have a list of free space, and can that be trusted?
#define CHANGES_PLACE 180
#define HAS_FREE_TREE 1
#define FREE_TREE_IS_RIGHT 2
#define HAS_GROUP_TREE 8

#define FILE_SIZE 160
#define ROOT_SIZE 439
#define OLD_ROOT_SIZE 239
#define TYPE_FILE 1
#define TYPE_FOLDER 2
#define TYPE_LINK 7

#define FLAG_NO_SUMS 1
#define FLAGS_FIXED (4 | 64 | 128) // nobody may change it

#define DATA_INSIDE 0
#define DATA_NORMAL 1
#define DATA_HEADER 21
#define DATA_SIZE 53

#define NUM_BUCKETS 256
#define MOST_CLEAN 64 // nodes to keep in memory
#define NUM_BUFFERS 3
#define BUFFER_SIZE (1024 * 1024)

struct Key {
    uint64_t object;
    uint8_t kind;
    uint64_t offset;
};

struct Chunk {
    uint64_t start;
    uint64_t length;
    uint64_t places[2]; // the second is 0 if there is only one
    uint64_t kind;
};

struct Node {
    struct Node* next; // in the bucket
    struct Node* before; // in the list of clean or changed ones
    struct Node* after;
    uint64_t address;
    uint64_t changed;
    uint32_t users; // it must stay in memory
    bool is_new; // not on the drive yet
    uint8_t* data;
};

struct NodeList {
    struct Node* first;
    struct Node* last;
    uint32_t count;
};

struct Root {
    struct Root* next;
    uint64_t tree;
    uint64_t address;
    uint64_t changed; // which change of the drive made this, to notice an old one
    uint32_t level;

    // from its item. Trees in the header have none.
    uint8_t item[ROOT_SIZE];
    uint32_t item_size;
    uint64_t item_offset;
    bool is_fixed; // a subvolume that may only be read

    bool is_changed;
    bool is_ready; // what was left without a name is gone
    uint64_t next_file;
};

// What was found in a tree. The data stays until the tree changes, or many others are read.
struct Item {
    struct Key key;
    const uint8_t* data;
    uint32_t size;
};

// A chunk, and what is free there
struct Group {
    uint64_t start;
    uint64_t length;
    uint64_t kind;
    uint64_t used; // what its item says
    uint64_t taken; // the same, and what is free after the next commit
    bool is_changed;
    uint8_t* map; // a bit for each block that is taken. NULL until it is needed.
    uint64_t next; // where to look first
    uint64_t longest; // no more blocks than this are free together
};

// Space that is used once more or less
struct Use {
    uint64_t address;
    uint64_t size;
    bool is_more;
    bool is_node;
    uint32_t level;
    uint64_t parent; // the node that uses it, if it isn't counted for a tree
    uint64_t tree;
    uint64_t file;
    uint64_t offset;
};

struct Space {
    uint64_t address;
    uint64_t size;
};

// Data of a file that isn't on the drive yet, in whole blocks
struct Buffer {
    FatPlace file; // 0 if empty
    uint64_t start;
    uint32_t size;
    uint64_t end; // of what was written, which can be in the middle of a block
    uint64_t last_used;
    uint8_t* data;
};

struct Btrfs {
    uint32_t node_size;
    uint32_t sector_size;
    bool is_checked; // do we know how to check nodes?
    uint64_t uses;
    uint64_t size;
    uint64_t used;
    struct Root trees; // the tree with all others
    struct Root chunk_tree;
    struct Root* roots; // those that were used

    struct Chunk* chunks; // in order
    uint32_t num_chunks;
    uint32_t room;

    struct Node* buckets[NUM_BUCKETS];
    struct NodeList clean;
    struct NodeList changed;

    // the last file that was read
    FatPlace file;
    uint64_t file_size;

    // the last packed part. For a small one in the tree, the address is 0 and it belongs to
    // the file.
    bool is_unpacked;
    FatPlace unpacked_file;
    uint64_t unpacked_address;
    uint8_t* unpacked;
    uint8_t* packed;

    // ---- Only for changes ----
    bool is_started;
    bool is_committing;
    uint64_t change; // the number of the one that we are making
    uint8_t header[HEADER_SIZE]; // as it is on the drive
    uint8_t chunk_number[16]; // the one of the chunk tree, which all nodes have
    struct Root old_space; // the tree at the last commit

    struct Group* groups; // in the same order as the chunks
    uint32_t last_group[3];

    struct Use* uses_list;
    uint32_t num_uses;
    uint32_t uses_room;
    bool is_counting;

    struct Space* freed; // free after the next commit
    uint32_t num_freed;
    uint32_t freed_room;

    struct Buffer buffers[NUM_BUFFERS];
    uint64_t clock;

    // room to put items together, each for one file
    uint8_t* space_item;
    uint8_t* sums_item;
    uint8_t* file_item;
};

// ---- btrfs.c ----

struct Key btrfs_read_key(const uint8_t* data);
void btrfs_write_key(uint8_t* data, struct Key key);
int btrfs_compare(struct Key a, struct Key b);
uint32_t btrfs_crc(uint32_t crc, const void* data, size_t size); // CRC32C, without turning it around

static inline uint64_t tree_of(FatPlace place) {
    return place == 0 ? TREE_MAIN : place >> 40;
}

static inline uint64_t file_of(FatPlace place) {
    return place == 0 ? FIRST_FILE : place & 0xFFFFFFFFFF;
}

static inline FatPlace make_place(uint64_t tree, uint64_t file) {
    return tree == TREE_MAIN && file == FIRST_FILE ? 0 : tree << 40 | file;
}

enum FatResult btrfs_add_chunk(struct Btrfs* drive, uint64_t start, const uint8_t* data, uint32_t size, uint32_t* used);
bool btrfs_find_place(const struct Btrfs* drive, uint64_t address, int copy, uint64_t* place, uint64_t* length);

// Nodes in memory
enum FatResult btrfs_load_node(struct FatVolume* volume, uint64_t address, uint64_t changed, uint32_t level, struct Node** node);
struct Node* btrfs_new_node(struct Btrfs* drive, uint64_t address, uint64_t changed, bool is_new); // NULL without memory, or if it is in use
void btrfs_forget_node(struct Btrfs* drive, struct Node* node);
void btrfs_node_is_saved(struct Btrfs* drive, struct Node* node);
uint32_t btrfs_count_until(const uint8_t* node, uint32_t size, struct Key key); // how many keys aren't after this one

// Find the last item that isn't after the key, or the first one that isn't before it.
enum FatResult btrfs_find(struct FatVolume* volume, const struct Root* root, struct Key key, bool is_after, struct Item* item);
enum FatResult btrfs_find_exact(struct FatVolume* volume, const struct Root* root, struct Key key, struct Item* item);
enum FatResult btrfs_find_root(struct FatVolume* volume, uint64_t tree, struct Root** root);
enum FatResult btrfs_find_file(struct FatVolume* volume, FatPlace place, struct Root** root, struct Item* item);
bool btrfs_read_header(struct FatVolume* volume); // again, after something went wrong

// ---- btrfs_tree.c ----

// Add an item, or replace it. The data must not be in a tree.
enum FatResult btrfs_put(struct FatVolume* volume, struct Root* root, struct Key key, const void* data, uint32_t size);
enum FatResult btrfs_remove(struct FatVolume* volume, struct Root* root, struct Key key);

// ---- btrfs_space.c ----

bool btrfs_can_write(struct FatVolume* volume); // do we know everything that this drive uses?
enum FatResult btrfs_start_space(struct FatVolume* volume);
void btrfs_end_space(struct Btrfs* drive);

// How many bytes are free for files or nodes, without making chunks
uint64_t btrfs_room(const struct Btrfs* drive, uint64_t kind);
uint64_t btrfs_all_room(const struct Btrfs* drive, uint64_t kind);
enum FatResult btrfs_add_group(struct FatVolume* volume, uint64_t kind); // FAT_FULL if there is no space

enum FatResult btrfs_take_node(struct FatVolume* volume, uint64_t kind, uint64_t* address);
enum FatResult btrfs_take_blocks(struct FatVolume* volume, uint32_t wanted, uint64_t* address, uint32_t* count);

// Say that something is used once more or less. It is counted later.
enum FatResult btrfs_use(struct Btrfs* drive, struct Use use);
enum FatResult btrfs_count_uses(struct FatVolume* volume);

// How often is a node used? This needs everything to be counted.
enum FatResult btrfs_find_uses(struct FatVolume* volume, uint64_t address, uint32_t level, uint64_t* count, bool* is_by_node);
enum FatResult btrfs_set_by_node(struct FatVolume* volume, uint64_t address, uint32_t level);

bool btrfs_has_free_tree(const struct Btrfs* drive); // and it is right, so it must stay so
enum FatResult btrfs_save_groups(struct FatVolume* volume, bool* is_done);
void btrfs_free_freed(struct Btrfs* drive); // after a commit

enum FatResult btrfs_add_sums(struct FatVolume* volume, uint64_t address, const uint8_t* data, uint32_t count);

// ---- btrfs_write.c ----

extern const struct OtherChanges btrfs_changes;
enum FatResult btrfs_read(struct FatVolume* volume, FatPlace file, uint64_t sector, uint32_t count, uint8_t* data);
void btrfs_end_changes(struct Btrfs* drive);
