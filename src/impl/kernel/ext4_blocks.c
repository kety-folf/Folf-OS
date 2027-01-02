#include "ext4_parts.h"
#include "memory.h"
#include "string.h"

// Blocks of ext4 that are in memory: some that were read, and all that changed.

#define EXTRA_SUM 130 // where the second half of the checksum is
#define NO_SUM UINT32_MAX

// ---- Blocks ----

static void leave_list(struct BlockList* list, struct Block* block) {
    *(block->before != NULL ? &block->before->after : &list->first) = block->after;
    *(block->after != NULL ? &block->after->before : &list->last) = block->before;
    block->before = NULL;
    block->after = NULL;
    list->count--;
}

static void join_list(struct BlockList* list, struct Block* block) {
    block->after = list->first;
    *(list->first != NULL ? &list->first->before : &list->last) = block;
    list->first = block;
    list->count++;
}

static struct Block** find_bucket(struct Ext4* drive, uint64_t number) {
    return &drive->buckets[number % NUM_BUCKETS];
}

static struct Block* find(struct Ext4* drive, uint64_t number) {
    struct Block* block = *find_bucket(drive, number);

    while (block != NULL && block->number != number) {
        block = block->next;
    }
    return block;
}

static void forget(struct Ext4* drive, struct Block* block) {
    struct Block** place = find_bucket(drive, block->number);

    while (*place != block) {
        place = &(*place)->next;
    }
    *place = block->next;
    leave_list(block->is_changed ? &drive->changed : &drive->clean, block);
    memory_free(block->data);
    memory_free(block);
}

bool ext4_forget(struct Ext4* drive, uint64_t number) {
    struct Block* block = find(drive, number);

    if (block != NULL && block->users > 0) {
        return false;
    }
    if (block != NULL) {
        forget(drive, block);
    }
    return true;
}

void ext4_forget_list(struct Ext4* drive, struct BlockList* list) {
    while (list->first != NULL) {
        forget(drive, list->first);
    }
}

static struct Block* add(struct Ext4* drive, uint64_t number) {
    for (struct Block* old = drive->clean.last; old != NULL && drive->clean.count > MOST_CLEAN;) {
        struct Block* next = old->before;

        if (old->users == 0) {
            forget(drive, old);
        }
        old = next;
    }

    struct Block* block = memory_alloc(sizeof(*block));
    uint8_t* data = memory_alloc(drive->block_size);
    if (block == NULL || data == NULL) {
        memory_free(block);
        memory_free(data);
        return NULL;
    }
    block->number = number;
    block->data = data;
    block->next = *find_bucket(drive, number);
    *find_bucket(drive, number) = block;
    join_list(&drive->clean, block);
    return block;
}

enum FatResult ext4_load(struct FatVolume* volume, uint64_t number, struct Block** found) {
    struct Ext4* drive = volume->other_data;
    struct Block* block = find(drive, number);

    if (number >= drive->num_blocks || (number == 0 && drive->header_block != NULL)) {
        return FAT_DAMAGED;
    }
    if (block != NULL) {
        if (!block->is_changed && drive->clean.first != block) {
            leave_list(&drive->clean, block);
            join_list(&drive->clean, block);
        }
        *found = block;
        return FAT_OK;
    }

    const struct Moved* moved = ext4_find_moved(drive, number);
    uint64_t place = number * drive->block_size;
    enum FatResult result = FAT_OK;
    moved = moved != NULL && moved->block == number ? moved : NULL;
    if (moved != NULL) {
        result = ext4_journal_place(volume, moved->place, &place);
    }
    block = result == FAT_OK ? add(drive, number) : NULL;
    if (block == NULL) {
        return result == FAT_OK ? FAT_DEVICE_ERROR : result;
    }
    result = other_read_bytes(volume, place, drive->block_size, block->data);
    if (result != FAT_OK) {
        forget(drive, block);
        return result;
    }
    if (moved != NULL && moved->is_escaped) {
        set32(block->data, 0x98393BC0); // what had to be taken out
    }
    *found = block;
    return FAT_OK;
}

void ext4_change(struct Ext4* drive, struct Block* block) {
    if (!block->is_changed) {
        leave_list(&drive->clean, block);
        block->is_changed = true;
        join_list(&drive->changed, block);
    }
}

void ext4_is_saved(struct Ext4* drive, struct Block* block) {
    leave_list(&drive->changed, block);
    block->is_changed = false;
    join_list(&drive->clean, block);
}

enum FatResult ext4_new_block(struct FatVolume* volume, uint64_t number, enum BlockKind kind, uint32_t seed, struct Block** made) {
    struct Ext4* drive = volume->other_data;
    struct Block* old = find(drive, number);

    if ((old != NULL && old->is_changed) || !ext4_forget(drive, number)) {
        return FAT_DAMAGED; // the drive said that it is free, but it isn't
    }
    struct Block* block = add(drive, number);
    if (block == NULL) {
        return FAT_DEVICE_ERROR;
    }
    block->kind = kind;
    block->seed = seed;
    ext4_change(drive, block);
    *made = block;
    return FAT_OK;
}

// ---- Checksums ----

// What the checksum of a block should be, and where it is.
static bool get_sum(const struct Ext4* drive, struct Block* block, uint32_t* sum, uint32_t* place) {
    static const uint8_t zeros[4];
    uint8_t* data = block->data;
    uint32_t size = drive->block_size;

    if (block->kind == BLOCK_PARTS) {
        *place = PART_SIZE + PART_SIZE * get16(data + 4);
        if (*place > size - 4) {
            return false;
        }
        *sum = crc32c(block->seed, data, *place);
    } else if (block->kind == BLOCK_NAMES) {
        *place = size - 4;
        *sum = crc32c(block->seed, data, size - 12);
        return get32(data + size - 12) == 0 && get16(data + size - 8) == 12 && data[size - 5] == 0xDE;
    } else if (block->kind == BLOCK_INDEX) {
        uint32_t start = get16(data + 4) == 12 ? 32 : 8; // the top one has the folder itself first
        uint32_t end = start + get16(data + start) * 8;
        uint32_t used = start + get16(data + start + 2) * 8;

        *place = end + 4;
        if (end > size - 8 || used > end) {
            return false;
        }
        *sum = crc32c(crc32c(crc32c(block->seed, data, used), data + end, 4), zeros, 4);
    } else if (block->kind == BLOCK_LABELS) {
        uint8_t number[8];

        *place = 16;
        set64(number, block->number);
        *sum = crc32c(crc32c(crc32c(crc32c(drive->seed, number, 8), data, 16), zeros, 4), data + 20, size - 20);
    } else {
        *place = NO_SUM;
    }
    return true;
}

bool ext4_set_sum(const struct Ext4* drive, struct Block* block) {
    uint32_t sum, place;

    if (!get_sum(drive, block, &sum, &place)) {
        return false;
    }
    if (place != NO_SUM) {
        set32(block->data + place, sum);
    }
    return true;
}

bool ext4_is_good(const struct Ext4* drive, struct Block* block, enum BlockKind kind, uint32_t seed) {
    uint32_t sum, place;

    if (block->is_changed || block->is_checked || !(drive->old & OLD_SUMS)) {
        return true;
    }
    block->kind = kind;
    block->seed = seed;
    block->is_checked = get_sum(drive, block, &sum, &place) && (place == NO_SUM || get32(block->data + place) == sum);
    return block->is_checked;
}

// ---- Inodes ----

static enum FatResult find_inode(struct FatVolume* volume, uint64_t number, struct Block** block, uint32_t* offset) {
    const struct Ext4* drive = volume->other_data;

    if (number == 0 || number > drive->num_inodes) {
        return FAT_DAMAGED;
    }
    uint64_t place = ext4_find_group(drive, (number - 1) / drive->inodes_per_group);
    enum FatResult result = ext4_load(volume, place / drive->block_size, block);
    if (result != FAT_OK) {
        return result;
    }

    const uint8_t* group = (*block)->data + place % drive->block_size;
    uint64_t table = get32(group + 8) | (drive->group_size >= 64 ? (uint64_t) get32(group + 40) << 32 : 0);
    place = (number - 1) % drive->inodes_per_group * (uint64_t) drive->inode_size;
    *offset = place % drive->block_size;
    return table == 0 ? FAT_DAMAGED : ext4_load(volume, table + place / drive->block_size, block);
}

bool ext4_has_extra(const struct Ext4* drive, const struct Inode* inode, uint32_t end) {
    return drive->inode_size >= end && OLD_INODE_SIZE + (uint32_t) get16(inode->data + OLD_INODE_SIZE) >= end;
}

uint32_t ext4_inode_seed(const struct Ext4* drive, const struct Inode* inode) {
    uint8_t number[4];

    set32(number, inode->number);
    return crc32c(crc32c(drive->seed, number, 4), inode->data + 100, 4);
}

static void set_inode_sum(const struct Ext4* drive, struct Inode* inode) {
    bool has_extra = ext4_has_extra(drive, inode, EXTRA_SUM + 2);

    set16(inode->data + 124, 0);
    if (has_extra) {
        set16(inode->data + EXTRA_SUM, 0);
    }
    uint32_t sum = crc32c(ext4_inode_seed(drive, inode), inode->data, drive->inode_size);
    set16(inode->data + 124, sum);
    if (has_extra) {
        set16(inode->data + EXTRA_SUM, sum >> 16);
    }
}

static bool is_good_inode(const struct Ext4* drive, struct Inode* inode) {
    uint16_t low = get16(inode->data + 124);
    uint16_t high = drive->inode_size > OLD_INODE_SIZE ? get16(inode->data + EXTRA_SUM) : 0;

    set_inode_sum(drive, inode);
    return get16(inode->data + 124) == low && (drive->inode_size == OLD_INODE_SIZE || get16(inode->data + EXTRA_SUM) == high);
}

enum FatResult ext4_load_inode(struct FatVolume* volume, FatPlace place, struct Inode* inode) {
    const struct Ext4* drive = volume->other_data;
    uint64_t number = place == 0 ? ROOT_FOLDER : place;
    struct Block* block;
    uint32_t offset;

    if (inode->number == number) {
        return FAT_OK;
    }
    enum FatResult result = find_inode(volume, number, &block, &offset);
    if (result == FAT_OK) {
        memcpy(inode->data, block->data + offset, drive->inode_size);
        inode->number = number;
        if ((drive->old & OLD_SUMS) && !is_good_inode(drive, inode)) {
            inode->number = 0;
            return FAT_DAMAGED;
        }
    }
    return result;
}

enum FatResult ext4_save_inode(struct FatVolume* volume, struct Inode* inode) {
    struct Ext4* drive = volume->other_data;
    struct Inode* others[] = { &drive->file, &drive->folder, &drive->item, &drive->one, &drive->above, &drive->other };
    struct Block* block;
    uint32_t offset;
    enum FatResult result = find_inode(volume, inode->number, &block, &offset);

    if (result != FAT_OK) {
        return result;
    }
    if (drive->old & OLD_SUMS) {
        set_inode_sum(drive, inode);
    }
    memcpy(block->data + offset, inode->data, drive->inode_size);
    ext4_change(drive, block);
    for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); i++) {
        if (others[i] != inode && others[i]->number == inode->number) {
            others[i]->number = 0;
        }
    }
    return FAT_OK;
}

void ext4_forget_inodes(struct Ext4* drive) {
    struct Inode* all[] = { &drive->file, &drive->folder, &drive->item, &drive->one, &drive->above, &drive->other };

    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
        all[i]->number = 0;
    }
}

uint64_t ext4_size(const struct Ext4* drive, const struct Inode* inode) {
    bool is_big = ext4_inode_kind(inode) == KIND_FILE || (drive->uses & USES_BIG_FOLDERS);

    return get32(inode->data + 4) | (is_big ? (uint64_t) get32(inode->data + 108) << 32 : 0);
}

void ext4_set_size(struct Ext4* drive, struct Inode* inode, uint64_t size) {
    set32(inode->data + 4, size);
    if (ext4_inode_kind(inode) == KIND_FILE || (drive->uses & USES_BIG_FOLDERS)) {
        set32(inode->data + 108, size >> 32);
    }
    if (size > INT32_MAX && !(drive->old & OLD_BIG_FILES)) {
        drive->old |= OLD_BIG_FILES;
        set32(drive->header + 100, drive->old);
        ext4_change(drive, drive->header_block);
    }
}

void ext4_count_blocks(struct Ext4* drive, struct Inode* inode, int64_t by) {
    bool is_huge = (drive->old & OLD_HUGE_FILES) && (ext4_flags(inode) & FLAG_HUGE);
    uint64_t count = get32(inode->data + 28) | (drive->old & OLD_HUGE_FILES ? (uint64_t) get16(inode->data + 116) << 32 : 0);

    count += by * (is_huge ? 1 : (int64_t) drive->block_size / SECTOR_SIZE);
    set32(inode->data + 28, count);
    if (drive->old & OLD_HUGE_FILES) {
        set16(inode->data + 116, count >> 32);
    }
}
