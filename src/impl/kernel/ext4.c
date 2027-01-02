#include "ext4_parts.h"
#include "file_date.h"
#include "memory.h"
#include "string.h"

// Mounts and reads ext2, ext3 and ext4, the usual file systems of Linux (see ext4_parts.h).

#define EXTRA_MAGIC 0xEA020000

// ---- Groups ----

static bool is_power_of(uint32_t number, uint32_t base) {
    while (number > 1 && number % base == 0) {
        number /= base;
    }
    return number == 1;
}

// Some groups start with a copy of the header.
bool ext4_has_copy(const struct Ext4* drive, uint32_t group) {
    if (drive->new & NEW_TWO_COPIES) {
        return group == 0 || group == drive->copies[0] || group == drive->copies[1];
    }
    return group <= 1 || !(drive->old & OLD_FEW_COPIES) || is_power_of(group, 3) || is_power_of(group, 5) || is_power_of(group, 7);
}

uint64_t ext4_find_group(const struct Ext4* drive, uint32_t group) {
    uint32_t per_block = drive->block_size / drive->group_size;
    uint32_t number = group / per_block;
    uint64_t block = (drive->block_size == 1024 ? 2 : 1) + (uint64_t) number;

    if ((drive->uses & USES_GROUPS_APART) && number >= drive->first_apart) {
        uint32_t first = number * per_block;

        block = drive->first_block + (uint64_t) first * drive->blocks_per_group + ext4_has_copy(drive, first);
        if (drive->block_size == 1024 && first == 0 && drive->first_block == 0) {
            block++;
        }
    }
    return block * drive->block_size + group % per_block * drive->group_size;
}

static uint32_t get_date(const struct Ext4* drive, const struct Inode* inode) {
    int64_t seconds = (int32_t) get32(inode->data + 16);

    // newer ones have more bits after the old part
    if (drive->inode_size >= OLD_INODE_SIZE + 12 && get16(inode->data + OLD_INODE_SIZE) >= 12) {
        seconds += (int64_t) (get32(inode->data + 136) & 3) << 32;
    }
    return file_date_from_seconds(seconds > 0 ? seconds : 0);
}

// ---- Where the blocks of a file are ----

// A tree of parts. Each has a header, and then parts or where the next level is.
static enum FatResult find_in_parts(struct FatVolume* volume, const struct Inode* inode, uint64_t wanted, struct Mapping* mapping) {
    struct Ext4* drive = volume->other_data;
    const uint8_t* level = inode->data + BLOCK_LIST;
    uint32_t size = BLOCK_LIST_SIZE;
    uint64_t next = 1ull << 32; // where the next part starts

    for (int i = 0; i <= MOST_LEVELS; i++) {
        uint32_t num_parts = get16(level + 2);
        const uint8_t* part = NULL;

        if (get16(level) != PARTS_MAGIC || num_parts > size / PART_SIZE - 1) {
            return FAT_DAMAGED;
        }
        for (uint32_t j = 1; j <= num_parts; j++) {
            uint32_t start = get32(level + j * PART_SIZE);

            if (start > wanted) {
                next = start < next ? start : next;
                break;
            }
            part = level + j * PART_SIZE;
        }
        mapping->block = 0;
        mapping->count = next - wanted;
        if (part == NULL) {
            return FAT_OK; // nothing is there
        }

        if (get16(level + 6) == 0) {
            uint32_t length = get16(part + 4);
            bool is_empty = length > MOST_PART_LENGTH;
            uint64_t inside = wanted - get32(part);

            length -= is_empty ? MOST_PART_LENGTH : 0;
            if (inside < length) {
                mapping->count = length - inside;
                mapping->block = (get32(part + 8) | (uint64_t) get16(part + 6) << 32) + inside;
                mapping->is_empty = is_empty;
                if (mapping->block == inside || mapping->block >= drive->num_blocks || mapping->count > drive->num_blocks - mapping->block) {
                    return FAT_DAMAGED;
                }
            }
            return FAT_OK;
        }

        struct Block* below;
        enum FatResult result = ext4_load(volume, get32(part + 4) | (uint64_t) get16(part + 8) << 32, &below);
        if (result == FAT_OK && !ext4_is_good(drive, below, BLOCK_PARTS, ext4_inode_seed(drive, inode))) {
            result = FAT_DAMAGED;
        }
        if (result != FAT_OK) {
            return result;
        }
        level = below->data;
        size = drive->block_size;
    }
    return FAT_DAMAGED;
}

// The older way: 12 blocks, then a block with the numbers of more, and two and three levels of
// those.
static enum FatResult find_in_list(struct FatVolume* volume, const struct Inode* inode, uint64_t wanted, struct Mapping* mapping) {
    struct Ext4* drive = volume->other_data;
    const uint8_t* list = inode->data + BLOCK_LIST;
    uint64_t per_block = drive->block_size / 4;
    uint64_t left = wanted;
    uint64_t index = left;
    uint64_t end = 12;
    uint64_t below = 1; // blocks for each number

    if (left >= 12) {
        uint32_t levels = 1;

        left -= 12;
        below = per_block;
        while (left >= below && levels <= 3) {
            left -= below;
            below *= per_block;
            levels++;
        }
        if (levels > 3) {
            mapping->block = 0;
            mapping->count = 1;
            return FAT_OK;
        }
        index = 11 + levels;
        end = index + 1;
    }

    while (true) {
        uint64_t number = get32(list + index * 4);

        if (number >= drive->num_blocks) {
            return FAT_DAMAGED;
        }
        if (number == 0 || below == 1) {
            mapping->block = number;
            mapping->count = below == 1 ? 1 : below - left;
            while (below == 1 && number != 0 && index + mapping->count < end && get32(list + (index + mapping->count) * 4) == number + mapping->count) {
                mapping->count++;
            }
            return number != 0 && number + mapping->count > drive->num_blocks ? FAT_DAMAGED : FAT_OK;
        }

        struct Block* next;
        enum FatResult result = ext4_load(volume, number, &next);
        if (result != FAT_OK) {
            return result;
        }
        list = next->data;
        end = per_block;
        below /= per_block;
        index = left / below;
        left %= below;
    }
}

enum FatResult ext4_find_block(struct FatVolume* volume, const struct Inode* inode, uint64_t wanted, struct Mapping* mapping) {
    *mapping = (struct Mapping) { 0 };
    if (wanted >= 1ull << 32) {
        return FAT_FULL;
    }
    return (ext4_flags(inode) & FLAG_PARTS ? find_in_parts : find_in_list)(volume, inode, wanted, mapping);
}

// Small files can be in the inode: 60 bytes instead of the list of blocks, and the rest after
// the details, with the name "data".
static enum FatResult find_inside(const struct Ext4* drive, const struct Inode* inode, uint64_t position, struct OtherPiece* piece) {
    const uint8_t* end = inode->data + drive->inode_size;

    if (position < BLOCK_LIST_SIZE) {
        piece->data = inode->data + BLOCK_LIST + position;
        piece->length = BLOCK_LIST_SIZE - position;
        return FAT_OK;
    }
    if (drive->inode_size < OLD_INODE_SIZE + 8) {
        return FAT_DAMAGED;
    }

    const uint8_t* extra = inode->data + OLD_INODE_SIZE + get16(inode->data + OLD_INODE_SIZE);
    if (end - extra < 4 || get32(extra) != EXTRA_MAGIC) {
        return FAT_DAMAGED;
    }
    extra += 4;
    for (const uint8_t* entry = extra; end - entry >= 20 && get32(entry) != 0; entry += (16 + entry[0] + 3) / 4 * 4) {
        if (entry[0] == 4 && entry[1] == 7 && memcmp(entry + 16, "data", 4) == 0) {
            uint64_t start = get16(entry + 2);
            uint64_t size = get32(entry + 8);

            if (start + size > (uint64_t) (end - extra) || position - BLOCK_LIST_SIZE >= size) {
                return FAT_DAMAGED;
            }
            piece->data = extra + start + position - BLOCK_LIST_SIZE;
            piece->length = size - (position - BLOCK_LIST_SIZE);
            return FAT_OK;
        }
    }
    return FAT_DAMAGED;
}

enum FatResult ext4_find_in_inode(struct FatVolume* volume, const struct Inode* inode, uint64_t position, struct OtherPiece* piece) {
    struct Ext4* drive = volume->other_data;
    uint64_t size = ext4_size(drive, inode);
    uint32_t flags = ext4_flags(inode);
    enum FatResult result;

    piece->length = UINT64_MAX;
    if (position >= size) {
        return FAT_OK;
    }
    if (flags & FLAG_ENCRYPTED) {
        return FAT_CANT_READ;
    }

    if ((flags & FLAG_INSIDE) || (ext4_inode_kind(inode) == KIND_LINK && size < BLOCK_LIST_SIZE)) {
        result = find_inside(drive, inode, position, piece);
    } else {
        struct Mapping mapping;
        uint32_t offset = position % drive->block_size;
        const struct Moved* moved;
        struct Block* block;

        result = ext4_find_block(volume, inode, position / drive->block_size, &mapping);
        bool is_there = result == FAT_OK && mapping.block != 0 && !mapping.is_empty;
        moved = is_there ? ext4_find_moved(drive, mapping.block) : NULL;
        if (moved != NULL && moved->block == mapping.block) { // the newest is in the journal
            result = ext4_load(volume, mapping.block, &block);
            piece->data = result == FAT_OK ? block->data + offset : NULL;
            mapping.count = 1;
        } else if (moved != NULL && moved->block - mapping.block < mapping.count) {
            mapping.count = moved->block - mapping.block;
        }
        piece->length = mapping.count * drive->block_size - offset;
        piece->place = is_there ? mapping.block * drive->block_size + offset : 0;
    }
    if (piece->length > size - position) {
        piece->length = size - position;
    }
    return result;
}

static enum FatResult ext4_find_piece(struct FatVolume* volume, FatPlace file, uint64_t position, struct OtherPiece* piece) {
    struct Ext4* drive = volume->other_data;
    enum FatResult result = ext4_load_inode(volume, file, &drive->file);

    return result == FAT_OK ? ext4_find_in_inode(volume, &drive->file, position, piece) : result;
}

// ---- Folders ----

enum FatResult ext4_load_names(struct FatVolume* volume, const struct Inode* folder, uint64_t number, struct Block** block) {
    const struct Ext4* drive = volume->other_data;
    struct Mapping mapping;
    enum FatResult result = ext4_find_block(volume, folder, number, &mapping);

    *block = NULL;
    if (result == FAT_OK && mapping.block != 0 && !mapping.is_empty) {
        result = ext4_load(volume, mapping.block, block);
    }
    if (result != FAT_OK || *block == NULL) {
        return result;
    }
    const uint8_t* data = (*block)->data;
    bool is_index = (ext4_flags(folder) & FLAG_INDEX) && (number == 0 || (get32(data) == 0 && ext4_entry_length(drive, data) == drive->block_size));
    return ext4_is_good(drive, *block, is_index ? BLOCK_INDEX : BLOCK_NAMES, ext4_inode_seed(drive, folder)) ? FAT_OK : FAT_DAMAGED;
}

// Get the names around a position: a block, or one of the two places in the inode. NULL if it
// is empty.
static enum FatResult load_names(struct FatVolume* volume, uint64_t position, const uint8_t** names, uint64_t* start, uint32_t* length) {
    struct Ext4* drive = volume->other_data;
    struct OtherPiece piece = { 0 };
    struct Block* block;
    enum FatResult result;

    if (ext4_flags(&drive->folder) & FLAG_INSIDE) {
        *start = position < BLOCK_LIST_SIZE ? 4 : BLOCK_LIST_SIZE;
        result = ext4_find_in_inode(volume, &drive->folder, *start, &piece);
        *names = piece.data;
        *length = piece.length;
        return result;
    }
    *start = position - position % drive->block_size;
    *names = NULL;
    *length = drive->block_size;
    result = ext4_flags(&drive->folder) & FLAG_ENCRYPTED ? FAT_CANT_READ : ext4_load_names(volume, &drive->folder, *start / drive->block_size, &block);
    *names = result == FAT_OK && block != NULL ? block->data : NULL;
    return result;
}

bool ext4_is_dots(const uint8_t* name, uint32_t length) {
    return name[0] == '.' && (length == 1 || (length == 2 && name[1] == '.'));
}

// Fill in an entry. Things like devices are not shown.
static enum FatResult describe(struct FatVolume* volume, uint32_t number, FatPlace folder, struct FatEntry* entry, bool* is_shown) {
    struct Ext4* drive = volume->other_data;
    enum FatResult result = ext4_load_inode(volume, number, &drive->item);

    entry->is_read_only = true;
    entry->cluster = number == ROOT_FOLDER ? 0 : number;
    entry->number = number;
    entry->folder = folder;
    if (result == FAT_DAMAGED) {
        *is_shown = true; // the others in the folder can be fine
        return FAT_OK;
    }
    if (result != FAT_OK) {
        return result;
    }
    uint32_t kind = ext4_inode_kind(&drive->item);

    *is_shown = kind == KIND_FOLDER || kind == KIND_FILE || kind == KIND_LINK;
    entry->is_folder = kind == KIND_FOLDER;
    entry->is_link = kind == KIND_LINK;
    entry->has_access = true;
    entry->mode = get16(drive->item.data) & ~KIND_MASK;
    entry->user = get16(drive->item.data + 2) | (uint32_t) get16(drive->item.data + 120) << 16;
    entry->group = get16(drive->item.data + 24) | (uint32_t) get16(drive->item.data + 122) << 16;
    entry->names = get16(drive->item.data + 26);
    entry->size = entry->is_folder ? 0 : ext4_size(drive, &drive->item);
    entry->written = entry->size;
    entry->changed = get_date(drive, &drive->item);
    bool is_protected = kind == KIND_FILE && !(entry->mode & 0222);
    entry->is_read_only = !volume->can_write || is_protected || (ext4_flags(&drive->item) & FLAGS_FIXED) != 0;
    return FAT_OK;
}

static void describe_root(struct FatVolume* volume, struct FatEntry* entry) {
    bool is_shown;

    describe(volume, ROOT_FOLDER, 0, entry, &is_shown);
    entry->is_folder = true;
    entry->number = 0; // as on all other drives
}

// The index is the position in the folder, in steps of 4 bytes.
static enum FatResult ext4_next_entry(struct FatVolume* volume, FatPlace folder, uint32_t* index, const char* name, struct FatEntry* entry) {
    struct Ext4* drive = volume->other_data;
    enum FatResult result = ext4_load_inode(volume, folder, &drive->folder);

    if (result != FAT_OK) {
        return result;
    }
    if (ext4_inode_kind(&drive->folder) != KIND_FOLDER) {
        return FAT_DAMAGED;
    }
    uint64_t size = ext4_size(drive, &drive->folder);
    uint64_t position = (uint64_t) *index * 4;

    while (position < size) {
        const uint8_t* names;
        uint64_t start;
        uint32_t length;

        result = load_names(volume, position, &names, &start, &length);
        if (result != FAT_OK) {
            return result;
        }

        for (uint32_t offset = 0; names != NULL && offset + 8 <= length;) {
            const uint8_t* item = names + offset;
            uint32_t item_length = ext4_entry_length(drive, item);
            uint32_t name_length = drive->uses & USES_KINDS ? item[6] : get16(item + 6);
            uint32_t number = get32(item);

            if (item_length < 8 || item_length % 4 != 0 || item_length > length - offset || name_length > item_length - 8) {
                return FAT_DAMAGED;
            }
            offset += item_length;
            if (start + offset <= position || number == 0 || name_length == 0 || ext4_is_dots(item + 8, name_length)) {
                continue;
            }

            bool is_shown = false;
            memset(entry, 0, sizeof(*entry));
            other_copy_name(entry->name, item + 8, name_length);
            if (name != NULL && !same_name(entry->name, name)) {
                continue;
            }
            result = describe(volume, number, folder, entry, &is_shown);
            if (result != FAT_OK) {
                return result;
            }
            if (is_shown) {
                uint64_t next = (start + offset) / 4;

                entry->first_index = (start + offset - item_length) / 4;
                entry->last_index = entry->first_index;
                *index = next < UINT32_MAX ? next : UINT32_MAX;
                return FAT_OK;
            }
        }
        position = start + length;
    }
    return FAT_NOT_FOUND;
}

// ---- The whole drive ----

static enum FatResult ext4_count_free(struct FatVolume* volume, uint32_t* start, uint32_t count, uint32_t* num_free) {
    struct Ext4* drive = volume->other_data;
    uint64_t free = drive->num_free + drive->num_waiting;

    (void) count;
    free = free > drive->num_reserved ? free - drive->num_reserved : 0;
    return other_give_free(volume, free * drive->block_size, start, num_free);
}

static void ext4_unmount(struct FatVolume* volume) {
    struct Ext4* drive = volume->other_data;

    if (drive != NULL) {
        struct Inode* inodes[] = { &drive->file, &drive->folder, &drive->item, &drive->journal, &drive->one, &drive->above, &drive->other };

        ext4_end_changes(drive);
        ext4_forget_list(drive, &drive->changed);
        ext4_forget_list(drive, &drive->clean);
        for (size_t i = 0; i < sizeof(inodes) / sizeof(inodes[0]); i++) {
            memory_free(inodes[i]->data);
        }
        memory_free(drive->journal_header);
        memory_free(drive->moved);
        memory_free(drive->longest);
        memory_free(drive->spare);
        memory_free(drive);
    }
    volume->other_data = NULL;
}

static bool is_power_of_two(uint32_t number) {
    return number != 0 && (number & (number - 1)) == 0;
}

static bool use_header(const struct FatVolume* volume, const uint8_t* header) {
    struct Ext4* drive = volume->other_data;
    bool is_new = get32(header + 76) >= 1;

    if (get16(header + 56) != 0xEF53 || get32(header + 24) > 6) {
        return false;
    }
    drive->new = is_new ? get32(header + 92) : 0;
    drive->uses = is_new ? get32(header + 96) : 0;
    drive->old = is_new ? get32(header + 100) : 0;
    if (drive->uses & ~USES_KNOWN) {
        return false;
    }
    drive->block_size = 1024 << get32(header + 24);
    drive->num_inodes = get32(header);
    drive->num_blocks = get32(header + 4);
    drive->num_reserved = get32(header + 8);
    drive->num_free = get32(header + 12);
    drive->num_free_inodes = get32(header + 16);
    drive->first_block = get32(header + 20);
    drive->blocks_per_group = get32(header + 32);
    drive->inodes_per_group = get32(header + 40);
    drive->inode_size = is_new ? get16(header + 88) : OLD_INODE_SIZE;
    drive->group_size = 32;
    drive->first_apart = get32(header + 0x104);
    drive->copies[0] = get32(header + 0x24C);
    drive->copies[1] = get32(header + 0x250);
    drive->seed = drive->uses & USES_SEED ? get32(header + 0x270) : crc32c(UINT32_MAX, header + 104, 16);
    if (drive->uses & USES_64_BITS) {
        drive->num_blocks |= (uint64_t) get32(header + 0x150) << 32;
        drive->num_reserved |= (uint64_t) get32(header + 0x154) << 32;
        drive->num_free |= (uint64_t) get32(header + 0x158) << 32;
        drive->group_size = get16(header + 0xFE);
    }

    if (drive->num_blocks > volume->num_sectors * SECTOR_SIZE / drive->block_size || drive->num_blocks <= drive->first_block
        || drive->blocks_per_group == 0 || drive->inodes_per_group == 0 || drive->num_inodes < ROOT_FOLDER
        || !is_power_of_two(drive->inode_size) || drive->inode_size < OLD_INODE_SIZE || drive->inode_size > drive->block_size
        || !is_power_of_two(drive->group_size) || drive->group_size < 32 || drive->group_size > drive->block_size) {
        return false;
    }
    uint64_t num_groups = (drive->num_blocks - drive->first_block + drive->blocks_per_group - 1) / drive->blocks_per_group;
    drive->num_groups = num_groups < UINT32_MAX ? num_groups : UINT32_MAX;
    return true;
}

// Get the header as a block, and what is in the journal.
static bool load_header(struct FatVolume* volume) {
    struct Ext4* drive = volume->other_data;
    uint64_t number = HEADER_PLACE / drive->block_size;
    struct Block* block;

    if (ext4_load(volume, number, &block) != FAT_OK) {
        return false;
    }
    drive->header_block = block;
    drive->header = block->data + HEADER_PLACE % drive->block_size;
    block->users = 1;
    return use_header(volume, drive->header);
}

static void forget_all(struct Ext4* drive) {
    if (drive->header_block != NULL) {
        drive->header_block->users = 0;
    }
    drive->header_block = NULL;
    drive->header = NULL;
    ext4_forget_list(drive, &drive->changed);
    ext4_forget_list(drive, &drive->clean);
    ext4_forget_inodes(drive);
}

static bool open_all(struct FatVolume* volume, bool* can_write) {
    struct Ext4* drive = volume->other_data;

    forget_all(drive);
    drive->num_moved = 0;
    if (!load_header(volume)) {
        return false;
    }
    *can_write = ext4_open_journal(volume);
    if (drive->num_moved > 0) { // everything can be different now
        forget_all(drive);
        return load_header(volume);
    }
    return true;
}

void ext4_read_again(struct FatVolume* volume) {
    bool can_write;

    if (!open_all(volume, &can_write)) {
        // then nothing can be found any more, but the one in memory must still be fine
        struct Ext4* drive = volume->other_data;
        drive->num_inodes = 0;
    }
}

// Linux can keep the numbers of files without a name in a file. We only use the older list, so
// that file must be empty.
static bool has_other_nameless(struct FatVolume* volume) {
    struct Ext4* drive = volume->other_data;
    struct Inode* inode = &drive->other;

    if (!(drive->old & OLD_NAMELESS)) {
        return false;
    }
    if (ext4_load_inode(volume, get32(drive->header + 0x280), inode) != FAT_OK || ext4_inode_kind(inode) != KIND_FILE) {
        return true;
    }
    for (uint64_t i = 0; i < ext4_size(drive, inode) / drive->block_size; i++) {
        struct Mapping mapping;
        struct Block* block;

        if (ext4_find_block(volume, inode, i, &mapping) != FAT_OK || mapping.block == 0 || ext4_load(volume, mapping.block, &block) != FAT_OK) {
            return true;
        }
        for (uint32_t place = 0; place < drive->block_size - 8; place += 4) {
            if (get32(block->data + place) != 0) {
                return true;
            }
        }
    }
    drive->old &= ~OLD_NAMELESS;
    set32(drive->header + 100, drive->old);
    return false;
}

static bool can_change(struct FatVolume* volume) {
    struct Ext4* drive = volume->other_data;
    const uint8_t* header = drive->header;

    if ((drive->uses & ~USES_WRITABLE) || (drive->old & ~(OLD_WRITABLE | OLD_NAMELESS)) || (drive->new & ~NEW_WRITABLE)
        || (get16(header + 58) & STATE_ERRORS) || !ext4_is_good_header(drive, header) || ((drive->old & OLD_SUMS) && header[0x175] != 1)
        || drive->first_block != (drive->block_size == 1024) || drive->blocks_per_group > drive->block_size * 8 || drive->blocks_per_group % 8 != 0
        || drive->inodes_per_group > drive->block_size * 8 || drive->inodes_per_group % 8 != 0 || get32(header + 24) != get32(header + 28)
        || drive->num_inodes != (uint64_t) drive->num_groups * drive->inodes_per_group || has_other_nameless(volume) || !ext4_count_all(volume)) {
        return false;
    }
    drive->spare = memory_alloc(drive->block_size);
    drive->longest = memory_alloc(drive->num_groups * sizeof(*drive->longest));
    if (drive->spare == NULL || drive->longest == NULL) {
        return false;
    }
    memset(drive->longest, 0xFF, drive->num_groups * sizeof(*drive->longest));
    return true;
}

static bool ext4_mount(struct FatVolume* volume) {
    uint8_t header[HEADER_SIZE];
    bool can_write;

    if (other_read_bytes(volume, HEADER_PLACE, HEADER_SIZE, header) != FAT_OK || get16(header + 56) != 0xEF53) {
        return false;
    }
    struct Ext4* drive = memory_alloc(sizeof(*drive));
    volume->other_data = drive;
    if (drive == NULL || !use_header(volume, header)) {
        return false;
    }

    struct Inode* inodes[] = { &drive->file, &drive->folder, &drive->item, &drive->journal, &drive->one, &drive->above, &drive->other };
    for (size_t i = 0; i < sizeof(inodes) / sizeof(inodes[0]); i++) {
        inodes[i]->data = memory_alloc(drive->inode_size);
        if (inodes[i]->data == NULL) {
            return false;
        }
    }
    uint32_t block_size = drive->block_size;
    uint32_t inode_size = drive->inode_size;
    if (!open_all(volume, &can_write) || drive->block_size != block_size || drive->inode_size != inode_size) {
        return false;
    }
    other_set_size(volume, drive->num_blocks * drive->block_size, drive->block_size);
    if (ext4_load_inode(volume, 0, &drive->folder) != FAT_OK || ext4_inode_kind(&drive->folder) != KIND_FOLDER) {
        return false;
    }
    volume->can_write = can_write && can_change(volume);
    return true;
}

const struct OtherKind ext4_kind = {
    .name = "ext4",
    .mount = ext4_mount,
    .unmount = ext4_unmount,
    .next_entry = ext4_next_entry,
    .describe_root = describe_root,
    .find_piece = ext4_find_piece,
    .read = ext4_read,
    .count_free = ext4_count_free,
    .changes = &ext4_changes,
};
