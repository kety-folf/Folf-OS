#include "ext4_parts.h"
#include "string.h"

// Changes where the blocks of a file are. ext4 has a tree of parts: each says where many blocks
// are that are next to each other. ext2 and ext3 have lists with the number of each block.

// ---- The tree of parts ----

// A part, or where the next level is
struct Level {
    struct Block* block; // NULL for the one in the inode
    uint8_t* data;
    uint32_t count;
    uint32_t most;
    uint32_t index; // from 1. 0 if all start later
};

struct Path {
    struct Level levels[MOST_LEVELS + 1];
    uint32_t depth; // of the last one
};

static uint8_t* get_part(const struct Level* level, uint32_t index) {
    return level->data + index * PART_SIZE;
}

static uint64_t get_below(const uint8_t* part) {
    return get32(part + 4) | (uint64_t) get16(part + 8) << 32;
}

static void set_below(uint8_t* part, uint32_t start, uint64_t block) {
    set32(part, start);
    set32(part + 4, block);
    set32(part + 8, block >> 32);
}

static uint64_t get_block(const uint8_t* part) {
    return get32(part + 8) | (uint64_t) get16(part + 6) << 32;
}

static uint32_t get_length(const uint8_t* part, bool* is_empty) {
    uint32_t length = get16(part + 4);

    *is_empty = length > MOST_PART_LENGTH;
    return *is_empty ? length - MOST_PART_LENGTH : length;
}

static void set_part(uint8_t* part, uint32_t start, uint64_t block, uint32_t length, bool is_empty) {
    set32(part, start);
    set16(part + 4, length + (is_empty ? MOST_PART_LENGTH : 0));
    set16(part + 6, block >> 32);
    set32(part + 8, block);
}

static void set_header(uint8_t* data, uint32_t count, uint32_t most, uint32_t depth) {
    set16(data, PARTS_MAGIC);
    set16(data + 2, count);
    set16(data + 4, most);
    set16(data + 6, depth);
    set32(data + 8, 0);
}

static void set_entries(struct Level* level, uint32_t count) {
    level->count = count;
    set16(level->data + 2, count);
}

// Go down to where a block is, or would be.
static enum FatResult find_path(struct FatVolume* volume, struct Inode* inode, uint32_t wanted, struct Path* path) {
    const struct Ext4* drive = volume->other_data;
    uint8_t* data = inode->data + BLOCK_LIST;
    struct Block* block = NULL;
    uint32_t size = BLOCK_LIST_SIZE;

    path->depth = get16(data + 6);
    if (path->depth > MOST_LEVELS) {
        return FAT_DAMAGED;
    }
    for (uint32_t i = 0;; i++) {
        struct Level* level = &path->levels[i];

        *level = (struct Level) { block, data, get16(data + 2), get16(data + 4), 0 };
        if (get16(data) != PARTS_MAGIC || get16(data + 6) != path->depth - i || level->most > size / PART_SIZE - 1 || level->most < 2
            || level->count > level->most || (level->count == 0 && i > 0)) {
            return FAT_DAMAGED;
        }
        for (uint32_t j = 1; j <= level->count && get32(get_part(level, j)) <= wanted; j++) {
            level->index = j;
        }
        if (i == path->depth) {
            return FAT_OK;
        }
        if (level->count == 0) {
            return FAT_DAMAGED;
        }
        level->index = level->index == 0 ? 1 : level->index;
        enum FatResult result = ext4_load(volume, get_below(get_part(level, level->index)), &block);
        if (result == FAT_OK && !ext4_is_good(drive, block, BLOCK_PARTS, ext4_inode_seed(drive, inode))) {
            result = FAT_DAMAGED;
        }
        if (result != FAT_OK) {
            return result;
        }
        data = block->data;
        size = drive->block_size;
    }
}

static void change_level(struct Ext4* drive, const struct Inode* inode, const struct Level* level) {
    if (level->block != NULL) {
        level->block->kind = BLOCK_PARTS;
        level->block->seed = ext4_inode_seed(drive, inode);
        ext4_change(drive, level->block);
    }
}

// The levels above say where the first part of each one starts.
static void fix_starts(struct Ext4* drive, const struct Inode* inode, struct Path* path) {
    for (uint32_t i = path->depth; i > 0; i--) {
        struct Level* above = &path->levels[i - 1];
        uint32_t start = get32(get_part(&path->levels[i], 1));
        uint8_t* part = get_part(above, above->index);

        if (get32(part) == start) {
            return;
        }
        set32(part, start);
        change_level(drive, inode, above);
    }
}

static uint64_t find_near(const struct Ext4* drive, const struct Inode* inode) {
    return ext4_group_start(drive, (inode->number - 1) / drive->inodes_per_group);
}

// A block for the tree or the lists
static enum FatResult add_block(struct FatVolume* volume, struct Inode* inode, uint64_t near, enum BlockKind kind, struct Block** block) {
    struct Ext4* drive = volume->other_data;
    uint64_t start;
    uint32_t count;
    enum FatResult result = ext4_take_blocks(volume, near, 1, &start, &count);

    if (result == FAT_OK) {
        result = ext4_new_block(volume, start, kind, ext4_inode_seed(drive, inode), block);
    }
    if (result == FAT_OK) {
        ext4_count_blocks(drive, inode, 1);
    }
    return result;
}

static void insert(struct Level* level, uint32_t index, const uint8_t* part) {
    memmove(get_part(level, index + 1), get_part(level, index), (level->count + 1 - index) * PART_SIZE);
    memcpy(get_part(level, index), part, PART_SIZE);
    set_entries(level, level->count + 1);
}

// Make a place for one more part. After this, the path is old.
static enum FatResult make_place(struct FatVolume* volume, struct Inode* inode, struct Path* path) {
    struct Ext4* drive = volume->other_data;
    uint32_t most = drive->block_size / PART_SIZE - 1;
    uint32_t i = path->depth;
    struct Block* block;

    while (i > 0 && path->levels[i - 1].count >= path->levels[i - 1].most) {
        i--;
    }
    for (uint32_t j = i == 0 ? 0 : i - 1; j <= i; j++) {
        change_level(drive, inode, &path->levels[j]); // so that they stay in memory
    }
    enum FatResult result = add_block(volume, inode, find_near(drive, inode), BLOCK_PARTS, &block);
    if (result != FAT_OK) {
        return result;
    }

    struct Level* full = &path->levels[i];
    if (i == 0) { // all are full, so one more level
        if (path->depth == MOST_LEVELS) {
            return FAT_FULL;
        }
        uint32_t start = get32(get_part(full, 1));

        memcpy(block->data, full->data, (full->count + 1) * PART_SIZE);
        set16(block->data + 4, most);
        set_header(full->data, 1, BLOCK_LIST_SIZE / PART_SIZE - 1, path->depth + 1);
        set_below(get_part(full, 1), start, block->number);
        return FAT_OK;
    }

    // most files grow at the end
    uint32_t kept = full->index == full->count ? full->count - 1 : full->count / 2;
    uint8_t part[PART_SIZE];
    set_header(block->data, full->count - kept, most, path->depth - i);
    memcpy(block->data + PART_SIZE, get_part(full, kept + 1), (full->count - kept) * PART_SIZE);
    set_entries(full, kept);
    set_below(part, get32(block->data + PART_SIZE), block->number);
    insert(&path->levels[i - 1], path->levels[i - 1].index + 1, part);
    return FAT_OK;
}

static enum FatResult insert_part(struct FatVolume* volume, struct Inode* inode, uint32_t start, uint64_t block, uint32_t count, bool is_empty) {
    struct Ext4* drive = volume->other_data;
    uint32_t most = MOST_PART_LENGTH - is_empty;
    struct Path path;

    for (int tries = 0; tries < 2 * MOST_LEVELS + 4; tries++) {
        enum FatResult result = find_path(volume, inode, start, &path);
        if (result != FAT_OK) {
            return result;
        }
        struct Level* leaf = &path.levels[path.depth];
        uint8_t* before = leaf->index > 0 ? get_part(leaf, leaf->index) : NULL;
        uint8_t* after = leaf->index < leaf->count ? get_part(leaf, leaf->index + 1) : NULL;
        bool is_before_empty = false, is_after_empty = false;
        uint32_t length = before != NULL ? get_length(before, &is_before_empty) : 0;
        uint32_t next_length = after != NULL ? get_length(after, &is_after_empty) : 0;

        if ((before != NULL && start - get32(before) < length) || (after != NULL && get32(after) - start < count)) {
            return FAT_DAMAGED;
        }
        if (before != NULL && is_before_empty == is_empty && get32(before) + length == start && get_block(before) + length == block && length + count <= most) {
            set_part(before, get32(before), get_block(before), length + count, is_empty);
            change_level(drive, inode, leaf);
            return FAT_OK;
        }
        if (after != NULL && is_after_empty == is_empty && start + count == get32(after) && block + count == get_block(after) && next_length + count <= most) {
            set_part(after, start, block, next_length + count, is_empty);
        } else if (leaf->count < leaf->most) {
            uint8_t part[PART_SIZE];

            set_part(part, start, block, count, is_empty);
            insert(leaf, leaf->index + 1, part);
        } else {
            result = make_place(volume, inode, &path);
            if (result != FAT_OK) {
                return result;
            }
            continue;
        }
        change_level(drive, inode, leaf);
        fix_starts(drive, inode, &path);
        return FAT_OK;
    }
    return FAT_DAMAGED;
}

// Take out the part that the path leads to, and all levels that are empty then.
static enum FatResult remove_part(struct FatVolume* volume, struct Inode* inode, struct Path* path) {
    struct Ext4* drive = volume->other_data;

    for (uint32_t i = path->depth;; i--) {
        struct Level* level = &path->levels[i];

        change_level(drive, inode, level);
        memmove(get_part(level, level->index), get_part(level, level->index + 1), (level->count - level->index) * PART_SIZE);
        set_entries(level, level->count - 1);
        if (level->count > 0) {
            path->depth = i;
            fix_starts(drive, inode, path);
            return FAT_OK;
        }
        if (i == 0) {
            set_header(level->data, 0, BLOCK_LIST_SIZE / PART_SIZE - 1, 0);
            return FAT_OK;
        }
        enum FatResult result = ext4_free_blocks(volume, level->block->number, 1);
        if (result != FAT_OK) {
            return result;
        }
        ext4_count_blocks(drive, inode, -1);
    }
}

static enum FatResult use_in_tree(struct FatVolume* volume, struct Inode* inode, uint32_t start, uint32_t count) {
    struct Ext4* drive = volume->other_data;
    struct Path path;
    bool is_empty = false;
    enum FatResult result = find_path(volume, inode, start, &path);

    if (result != FAT_OK) {
        return result;
    }
    struct Level* leaf = &path.levels[path.depth];
    uint8_t* part = get_part(leaf, leaf->index);
    uint32_t length = leaf->index > 0 ? get_length(part, &is_empty) : 0;
    uint32_t first = leaf->index > 0 ? get32(part) : 0;
    uint64_t block = leaf->index > 0 ? get_block(part) : 0;
    uint32_t inside = start - first;
    if (!is_empty || inside >= length || count > length - inside) {
        return FAT_DAMAGED;
    }

    if (inside > 0) {
        set_part(part, first, block, inside, true);
        change_level(drive, inode, leaf);
    } else {
        result = remove_part(volume, inode, &path);
    }
    if (result == FAT_OK && inside + count < length) {
        result = insert_part(volume, inode, start + count, block + inside + count, length - inside - count, true);
    }
    return result == FAT_OK ? insert_part(volume, inode, start, block + inside, count, false) : result;
}

static enum FatResult cut_tree(struct FatVolume* volume, struct Inode* inode, uint64_t num_blocks, int most, uint64_t* end) {
    struct Ext4* drive = volume->other_data;

    for (int i = 0;; i++) {
        struct Path path;
        bool is_empty;
        enum FatResult result = find_path(volume, inode, UINT32_MAX, &path);

        if (result != FAT_OK) {
            return result;
        }
        struct Level* leaf = &path.levels[path.depth];
        if (leaf->count == 0) {
            *end = 0;
            return FAT_OK;
        }
        uint8_t* part = get_part(leaf, leaf->count);
        uint32_t length = get_length(part, &is_empty);
        uint64_t start = get32(part);
        uint32_t kept = num_blocks > start ? num_blocks - start : 0;

        *end = start + length;
        if (*end <= num_blocks || i == most) {
            return length == 0 ? FAT_DAMAGED : FAT_OK;
        }
        result = ext4_free_blocks(volume, get_block(part) + kept, length - kept);
        if (result == FAT_OK && kept > 0) {
            set_part(part, start, get_block(part), kept, is_empty);
            change_level(drive, inode, leaf);
        } else if (result == FAT_OK) {
            result = remove_part(volume, inode, &path);
        }
        if (result != FAT_OK) {
            return result;
        }
        ext4_count_blocks(drive, inode, -(int64_t) (length - kept));
    }
}

// ---- Lists ----

// Where the number of a block is, and the lists on the way if they aren't there yet.
static enum FatResult add_to_list(struct FatVolume* volume, struct Inode* inode, uint64_t wanted, uint32_t number) {
    struct Ext4* drive = volume->other_data;
    uint64_t per_block = drive->block_size / 4;
    uint8_t* place = inode->data + BLOCK_LIST + wanted * 4;
    struct Block* holder = NULL;
    uint64_t left = wanted;
    uint64_t below = 1;

    if (wanted >= 12) {
        uint32_t levels = 1;

        left -= 12;
        below = per_block;
        while (left >= below) {
            left -= below;
            below *= per_block;
            if (++levels > 3) {
                return FAT_FULL;
            }
        }
        place = inode->data + BLOCK_LIST + (11 + levels) * 4;
    }
    while (below > 1) {
        struct Block* list;
        enum FatResult result;

        if (get32(place) == 0) {
            if (holder != NULL) {
                ext4_change(drive, holder); // so that it stays in memory
            }
            result = add_block(volume, inode, number, BLOCK_PLAIN, &list);
            if (result == FAT_OK) {
                set32(place, list->number);
            }
        } else {
            result = ext4_load(volume, get32(place), &list);
        }
        if (result != FAT_OK) {
            return result;
        }
        below /= per_block;
        holder = list;
        place = list->data + left / below * 4;
        left %= below;
    }
    if (get32(place) != 0) {
        return FAT_DAMAGED;
    }
    set32(place, number);
    if (holder != NULL) {
        ext4_change(drive, holder);
    }
    return FAT_OK;
}

struct Cut {
    uint64_t from;
    int left; // lists that can still be looked at
    uint64_t end; // everything from here is gone
};

// Free everything in a list that is at or after a place, and the list itself if that is all.
static enum FatResult cut_list(struct FatVolume* volume, struct Inode* inode, uint8_t* place, uint64_t start, uint64_t below, struct Cut* cut) {
    struct Ext4* drive = volume->other_data;
    uint64_t per_block = drive->block_size / 4;
    uint32_t number = get32(place);
    enum FatResult result = FAT_OK;
    struct Block* list;

    if (number == 0 || start + below <= cut->from) {
        cut->end = start + below <= cut->from || cut->end < start ? cut->end : start > cut->from ? start : cut->from;
        return FAT_OK;
    }
    if (below > 1) {
        if (cut->left-- <= 0) {
            return FAT_OK;
        }
        result = ext4_load(volume, number, &list);
        if (result != FAT_OK) {
            return result;
        }
        if (list->users > 0) {
            return FAT_DAMAGED; // it is in itself
        }
        list->users++;
        for (uint64_t i = per_block; i > 0 && result == FAT_OK && cut->left >= 0; i--) {
            uint64_t first = start + (i - 1) * (below / per_block);

            if (first + below / per_block <= cut->from) {
                break;
            }
            if (get32(list->data + (i - 1) * 4) != 0) {
                ext4_change(drive, list);
                result = cut_list(volume, inode, list->data + (i - 1) * 4, first, below / per_block, cut);
            }
        }
        list->users--;
        if (result != FAT_OK || cut->left < 0) {
            return result;
        }
    }
    if (start >= cut->from) {
        result = ext4_free_blocks(volume, number, 1);
        set32(place, 0);
        ext4_count_blocks(drive, inode, -1);
    }
    cut->end = start > cut->from ? start : cut->from;
    return result;
}

static enum FatResult cut_lists(struct FatVolume* volume, struct Inode* inode, uint64_t num_blocks, int most, uint64_t* end) {
    const struct Ext4* drive = volume->other_data;
    uint64_t per_block = drive->block_size / 4;
    uint64_t below = per_block * per_block * per_block;
    uint64_t start = 12 + per_block + per_block * per_block;
    struct Cut cut = { num_blocks, most, start + below };
    enum FatResult result = FAT_OK;

    for (int i = 14; i >= 0 && result == FAT_OK && cut.left >= 0; i--) {
        result = cut_list(volume, inode, inode->data + BLOCK_LIST + i * 4, start, below, &cut);
        below = i > 12 ? below / per_block : 1;
        start -= below;
    }
    *end = cut.left >= 0 ? num_blocks : cut.end;
    return result;
}

// ---- Both ----

void ext4_start_map(const struct Ext4* drive, struct Inode* inode) {
    memset(inode->data + BLOCK_LIST, 0, BLOCK_LIST_SIZE);
    if (drive->uses & USES_PARTS) {
        set32(inode->data + 32, ext4_flags(inode) | FLAG_PARTS);
        set_header(inode->data + BLOCK_LIST, 0, BLOCK_LIST_SIZE / PART_SIZE - 1, 0);
    }
}

enum FatResult ext4_add_part(struct FatVolume* volume, struct Inode* inode, uint32_t start, uint64_t block, uint32_t count) {
    enum FatResult result = FAT_OK;

    if (ext4_flags(inode) & FLAG_PARTS) {
        result = insert_part(volume, inode, start, block, count, false);
    } else if (block + count > UINT32_MAX) {
        return FAT_FULL;
    }
    for (uint32_t i = 0; i < count && result == FAT_OK && !(ext4_flags(inode) & FLAG_PARTS); i++) {
        result = add_to_list(volume, inode, (uint64_t) start + i, block + i);
    }
    ext4_count_blocks(volume->other_data, inode, count);
    return result;
}

enum FatResult ext4_use_part(struct FatVolume* volume, struct Inode* inode, uint32_t start, uint32_t count) {
    return ext4_flags(inode) & FLAG_PARTS ? use_in_tree(volume, inode, start, count) : FAT_DAMAGED;
}

enum FatResult ext4_cut(struct FatVolume* volume, struct Inode* inode, uint64_t num_blocks, int most, uint64_t* end) {
    if (ext4_inode_kind(inode) == KIND_LINK && ext4_size(volume->other_data, inode) < BLOCK_LIST_SIZE) {
        *end = 0; // where it leads to is in there
        return FAT_OK;
    }
    return (ext4_flags(inode) & FLAG_PARTS ? cut_tree : cut_lists)(volume, inode, num_blocks, most, end);
}
