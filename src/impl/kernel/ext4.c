#include "fat_parts.h"
#include "file_date.h"
#include "memory.h"
#include "other_files.h"
#include "string.h"

#include <stddef.h>

// Reads ext2, ext3 and ext4, the usual file systems of Linux. The drive is made of blocks.
// Each file has an "inode" with its details and where its blocks are. Folders are files with
// names and the numbers of inodes.

#define HEADER_PLACE 1024
#define HEADER_SIZE 1024
#define ROOT_FOLDER 2
#define NO_BLOCK UINT64_MAX

// What the drive uses. If it is something that isn't in KNOWN, we can't read it.
#define USES_RECOVERY 0x4
#define USES_KINDS 0x2 // folders also say what kind of file it is
#define USES_GROUPS_APART 0x10
#define USES_64_BITS 0x80
#define USES_BIG_FOLDERS 0x4000
#define USES_KNOWN (USES_KINDS | USES_RECOVERY | USES_GROUPS_APART | 0x40 | USES_64_BITS | 0x100 | 0x200 | 0x400 | 0x2000 \
    | USES_BIG_FOLDERS | 0x8000 | 0x10000 | 0x20000)
#define OLD_FEW_COPIES 0x1
#define NEW_TWO_COPIES 0x200

#define KIND_MASK 0xF000
#define KIND_FOLDER 0x4000
#define KIND_FILE 0x8000
#define KIND_LINK 0xA000

#define FLAG_ENCRYPTED 0x800
#define FLAG_PARTS 0x80000 // "extents": the parts that are next to each other
#define FLAG_INSIDE 0x10000000 // the file is in the inode itself

#define OLD_INODE_SIZE 128
#define BLOCK_LIST 40 // in the inode
#define BLOCK_LIST_SIZE 60
#define PART_SIZE 12
#define PARTS_MAGIC 0xF30A
#define MOST_LEVELS 5
#define MOST_PART_LENGTH 32768 // above this, it is space that nobody wrote to yet
#define EXTRA_MAGIC 0xEA020000

struct Inode {
    uint64_t number; // 0 if none is loaded
    uint8_t* data;
};

struct Ext4 {
    uint32_t block_size;
    uint64_t num_blocks;
    uint64_t num_free;
    uint32_t num_inodes;
    uint32_t inodes_per_group;
    uint32_t blocks_per_group;
    uint32_t first_block;
    uint32_t inode_size;
    uint32_t group_size; // of what describes one
    uint32_t first_apart; // with USES_GROUPS_APART
    uint32_t old, uses, new; // the lists of what it uses
    uint32_t copies[2];

    // what was used last
    struct Inode file;
    struct Inode folder;
    struct Inode item; // only for the details of something in a folder
    uint64_t list_block;
    uint8_t* list;
    uint64_t names_block;
    uint8_t* names;
};

static enum FatResult load_block(struct FatVolume* volume, uint64_t block, uint64_t* loaded, uint8_t* data) {
    struct Ext4* drive = volume->other_data;

    if (*loaded == block) {
        return FAT_OK;
    }
    if (block == 0 || block >= drive->num_blocks) {
        return FAT_DAMAGED;
    }
    *loaded = NO_BLOCK;
    enum FatResult result = other_read_bytes(volume, block * drive->block_size, drive->block_size, data);
    if (result == FAT_OK) {
        *loaded = block;
    }
    return result;
}

// ---- Groups and inodes ----

static bool is_power_of(uint32_t number, uint32_t base) {
    while (number > 1 && number % base == 0) {
        number /= base;
    }
    return number == 1;
}

// Some groups start with a copy of the header.
static bool has_copy(const struct Ext4* drive, uint32_t group) {
    if (drive->new & NEW_TWO_COPIES) {
        return group == 0 || group == drive->copies[0] || group == drive->copies[1];
    }
    return group <= 1 || !(drive->old & OLD_FEW_COPIES) || is_power_of(group, 3) || is_power_of(group, 5) || is_power_of(group, 7);
}

static uint64_t find_group(const struct Ext4* drive, uint32_t group) {
    uint32_t per_block = drive->block_size / drive->group_size;
    uint32_t number = group / per_block;
    uint64_t block = (drive->block_size == 1024 ? 2 : 1) + (uint64_t) number;

    if ((drive->uses & USES_GROUPS_APART) && number >= drive->first_apart) {
        uint32_t first = number * per_block;

        block = drive->first_block + (uint64_t) first * drive->blocks_per_group + has_copy(drive, first);
        if (drive->block_size == 1024 && first == 0 && drive->first_block == 0) {
            block++;
        }
    }
    return block * drive->block_size + group % per_block * drive->group_size;
}

static enum FatResult load_inode(struct FatVolume* volume, FatPlace place, struct Inode* inode) {
    struct Ext4* drive = volume->other_data;
    uint64_t number = place == 0 ? ROOT_FOLDER : place;
    uint8_t group[64] = { 0 };

    if (inode->number == number) {
        return FAT_OK;
    }
    if (number > drive->num_inodes) {
        return FAT_DAMAGED;
    }

    uint32_t size = drive->group_size < sizeof(group) ? drive->group_size : sizeof(group);
    enum FatResult result = other_read_bytes(volume, find_group(drive, (number - 1) / drive->inodes_per_group), size, group);
    if (result != FAT_OK) {
        return result;
    }
    uint64_t table = get32(group + 8) | (uint64_t) get32(group + 40) << 32;
    if (table == 0 || table >= drive->num_blocks) {
        return FAT_DAMAGED;
    }

    inode->number = 0;
    result = other_read_bytes(volume, table * drive->block_size + (number - 1) % drive->inodes_per_group * (uint64_t) drive->inode_size,
        drive->inode_size, inode->data);
    if (result == FAT_OK) {
        inode->number = number;
    }
    return result;
}

static uint32_t get_kind(const struct Inode* inode) {
    return get16(inode->data) & KIND_MASK;
}

static uint32_t get_flags(const struct Inode* inode) {
    return get32(inode->data + 32);
}

static uint64_t get_size(const struct Ext4* drive, const struct Inode* inode) {
    bool is_big = get_kind(inode) == KIND_FILE || (drive->uses & USES_BIG_FOLDERS);

    return get32(inode->data + 4) | (is_big ? (uint64_t) get32(inode->data + 108) << 32 : 0);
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
static enum FatResult find_in_parts(struct FatVolume* volume, const struct Inode* inode, uint64_t wanted, uint64_t* block, uint64_t* count) {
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
        *block = 0;
        *count = next - wanted;
        if (part == NULL) {
            return FAT_OK; // nothing is there
        }

        if (get16(level + 6) == 0) {
            uint32_t length = get16(part + 4);
            bool is_empty = length > MOST_PART_LENGTH;
            uint64_t inside = wanted - get32(part);

            length -= is_empty ? MOST_PART_LENGTH : 0;
            if (inside < length) {
                *count = length - inside;
                *block = is_empty ? 0 : (get32(part + 8) | (uint64_t) get16(part + 6) << 32) + inside;
                if (!is_empty && (*block == inside || *block >= drive->num_blocks)) {
                    return FAT_DAMAGED;
                }
            }
            return FAT_OK;
        }

        enum FatResult result = load_block(volume, get32(part + 4) | (uint64_t) get16(part + 8) << 32, &drive->list_block, drive->list);
        if (result != FAT_OK) {
            return result;
        }
        level = drive->list;
        size = drive->block_size;
    }
    return FAT_DAMAGED;
}

// The older way: 12 blocks, then a block with the numbers of more, and two and three levels of
// those.
static enum FatResult find_in_list(struct FatVolume* volume, const struct Inode* inode, uint64_t wanted, uint64_t* block, uint64_t* count) {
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
            *block = 0;
            *count = 1;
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
            *block = number;
            *count = below == 1 ? 1 : below - left;
            while (below == 1 && number != 0 && index + *count < end && get32(list + (index + *count) * 4) == number + *count) {
                (*count)++;
            }
            return number != 0 && number + *count > drive->num_blocks ? FAT_DAMAGED : FAT_OK;
        }

        enum FatResult result = load_block(volume, number, &drive->list_block, drive->list);
        if (result != FAT_OK) {
            return result;
        }
        list = drive->list;
        end = per_block;
        below /= per_block;
        index = left / below;
        left %= below;
    }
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

static enum FatResult find_in_inode(struct FatVolume* volume, const struct Inode* inode, uint64_t position, struct OtherPiece* piece) {
    struct Ext4* drive = volume->other_data;
    uint64_t size = get_size(drive, inode);
    uint32_t flags = get_flags(inode);
    enum FatResult result;

    piece->length = UINT64_MAX;
    if (position >= size) {
        return FAT_OK;
    }
    if (flags & FLAG_ENCRYPTED) {
        return FAT_CANT_READ;
    }

    if ((flags & FLAG_INSIDE) || (get_kind(inode) == KIND_LINK && size < BLOCK_LIST_SIZE)) {
        result = find_inside(drive, inode, position, piece);
    } else {
        uint64_t block = 0;
        uint64_t count = 0;
        uint32_t offset = position % drive->block_size;

        result = ((flags & FLAG_PARTS) ? find_in_parts : find_in_list)(volume, inode, position / drive->block_size, &block, &count);
        piece->length = count * drive->block_size - offset;
        piece->place = block == 0 ? 0 : block * drive->block_size + offset;
    }
    if (piece->length > size - position) {
        piece->length = size - position;
    }
    return result;
}

static enum FatResult ext4_find_piece(struct FatVolume* volume, FatPlace file, uint64_t position, struct OtherPiece* piece) {
    struct Ext4* drive = volume->other_data;
    enum FatResult result = load_inode(volume, file, &drive->file);

    return result == FAT_OK ? find_in_inode(volume, &drive->file, position, piece) : result;
}

// ---- Folders ----

// Get the names around a position: a block, or one of the two places in the inode. NULL if it
// is empty.
static enum FatResult load_names(struct FatVolume* volume, uint64_t position, const uint8_t** names, uint64_t* start, uint32_t* length) {
    struct Ext4* drive = volume->other_data;
    struct OtherPiece piece = { 0 };
    bool is_inside = get_flags(&drive->folder) & FLAG_INSIDE;

    *start = is_inside ? (position < BLOCK_LIST_SIZE ? 4 : BLOCK_LIST_SIZE) : position - position % drive->block_size;
    enum FatResult result = find_in_inode(volume, &drive->folder, *start, &piece);
    if (result != FAT_OK) {
        return result;
    }
    *names = piece.data;
    *length = is_inside ? piece.length : drive->block_size;
    if (!is_inside && piece.place != 0) {
        *names = drive->names;
        result = load_block(volume, piece.place / drive->block_size, &drive->names_block, drive->names);
    }
    return result;
}

static uint32_t get_entry_length(const struct Ext4* drive, const uint8_t* entry) {
    uint32_t length = get16(entry + 4);

    // 64 KB doesn't fit in 16 bits
    if (drive->block_size == 65536) {
        return length == 0 || length == 65535 ? 65536 : (length & 65532) | (length & 3) << 16;
    }
    return length;
}

static bool is_dots(const uint8_t* name, uint32_t length) {
    return name[0] == '.' && (length == 1 || (length == 2 && name[1] == '.'));
}

// Fill in an entry. Things like devices are not shown.
static enum FatResult describe(struct FatVolume* volume, uint32_t number, FatPlace folder, struct FatEntry* entry, bool* is_shown) {
    struct Ext4* drive = volume->other_data;
    enum FatResult result = load_inode(volume, number, &drive->item);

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
    uint32_t kind = get_kind(&drive->item);

    *is_shown = kind == KIND_FOLDER || kind == KIND_FILE || kind == KIND_LINK;
    entry->is_folder = kind == KIND_FOLDER;
    entry->size = entry->is_folder ? 0 : get_size(drive, &drive->item);
    entry->written = entry->size;
    entry->changed = get_date(drive, &drive->item);
    return FAT_OK;
}

// The index is the position in the folder, in steps of 4 bytes.
static enum FatResult ext4_next_entry(struct FatVolume* volume, FatPlace folder, uint32_t* index, const char* name, struct FatEntry* entry) {
    struct Ext4* drive = volume->other_data;
    enum FatResult result = load_inode(volume, folder, &drive->folder);

    if (result != FAT_OK) {
        return result;
    }
    if (get_kind(&drive->folder) != KIND_FOLDER) {
        return FAT_DAMAGED;
    }
    uint64_t size = get_size(drive, &drive->folder);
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
            uint32_t item_length = get_entry_length(drive, item);
            uint32_t name_length = drive->uses & USES_KINDS ? item[6] : get16(item + 6);
            uint32_t number = get32(item);

            if (item_length < 8 || item_length % 4 != 0 || item_length > length - offset || name_length > item_length - 8) {
                return FAT_DAMAGED;
            }
            offset += item_length;
            if (start + offset <= position || number == 0 || name_length == 0 || is_dots(item + 8, name_length)) {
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

    (void) count;
    return other_give_free(volume, drive->num_free * drive->block_size, start, num_free);
}

static void ext4_unmount(struct FatVolume* volume) {
    struct Ext4* drive = volume->other_data;

    if (drive != NULL) {
        memory_free(drive->file.data);
        memory_free(drive->folder.data);
        memory_free(drive->item.data);
        memory_free(drive->list);
        memory_free(drive->names);
        memory_free(drive);
    }
    volume->other_data = NULL;
}

static bool is_power_of_two(uint32_t number) {
    return number != 0 && (number & (number - 1)) == 0;
}

static bool ext4_mount(struct FatVolume* volume) {
    uint8_t header[HEADER_SIZE];

    if (other_read_bytes(volume, HEADER_PLACE, HEADER_SIZE, header) != FAT_OK || get16(header + 56) != 0xEF53 || get32(header + 24) > 6) {
        return false;
    }
    struct Ext4* drive = memory_alloc(sizeof(*drive));
    if (drive == NULL) {
        return false;
    }
    volume->other_data = drive;

    bool is_new = get32(header + 76) >= 1;
    drive->new = is_new ? get32(header + 92) : 0;
    drive->uses = is_new ? get32(header + 96) : 0;
    drive->old = is_new ? get32(header + 100) : 0;
    if (drive->uses & ~USES_KNOWN) {
        return false;
    }
    drive->block_size = 1024 << get32(header + 24);
    drive->num_inodes = get32(header);
    drive->num_blocks = get32(header + 4);
    drive->num_free = get32(header + 12);
    drive->first_block = get32(header + 20);
    drive->blocks_per_group = get32(header + 32);
    drive->inodes_per_group = get32(header + 40);
    drive->inode_size = is_new ? get16(header + 88) : OLD_INODE_SIZE;
    drive->group_size = 32;
    drive->first_apart = get32(header + 0x104);
    drive->copies[0] = get32(header + 0x24C);
    drive->copies[1] = get32(header + 0x250);
    if (drive->uses & USES_64_BITS) {
        drive->num_blocks |= (uint64_t) get32(header + 0x150) << 32;
        drive->num_free |= (uint64_t) get32(header + 0x158) << 32;
        drive->group_size = get16(header + 0xFE);
    }

    if (drive->num_blocks > volume->num_sectors * SECTOR_SIZE / drive->block_size || drive->num_blocks <= drive->first_block
        || drive->blocks_per_group == 0 || drive->inodes_per_group == 0 || drive->num_inodes < ROOT_FOLDER
        || !is_power_of_two(drive->inode_size) || drive->inode_size < OLD_INODE_SIZE || drive->inode_size > drive->block_size
        || !is_power_of_two(drive->group_size) || drive->group_size < 32 || drive->group_size > drive->block_size) {
        return false;
    }

    drive->list_block = NO_BLOCK;
    drive->names_block = NO_BLOCK;
    drive->file.data = memory_alloc(drive->inode_size);
    drive->folder.data = memory_alloc(drive->inode_size);
    drive->item.data = memory_alloc(drive->inode_size);
    drive->list = memory_alloc(drive->block_size);
    drive->names = memory_alloc(drive->block_size);
    if (drive->file.data == NULL || drive->folder.data == NULL || drive->item.data == NULL || drive->list == NULL || drive->names == NULL) {
        return false;
    }
    other_set_size(volume, drive->num_blocks * drive->block_size, drive->block_size);
    return load_inode(volume, 0, &drive->folder) == FAT_OK && get_kind(&drive->folder) == KIND_FOLDER;
}

const struct OtherKind ext4_kind = {
    .name = "ext4",
    .mount = ext4_mount,
    .unmount = ext4_unmount,
    .next_entry = ext4_next_entry,
    .find_piece = ext4_find_piece,
    .read = other_read,
    .count_free = ext4_count_free,
};
