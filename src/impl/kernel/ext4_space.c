#include "ext4_parts.h"
#include "memory.h"
#include "string.h"

// Which blocks and inodes of ext4 are free. The drive is made of groups, and each has two maps
// with a bit for each of its blocks and inodes.

#define GROUP_NO_INODES 1 // its map was never written, and all are free
#define GROUP_NO_BLOCKS 2 // the same, but what the drive needs itself is used
#define SUM_PLACE 30

static uint32_t map_size(const struct Ext4* drive, uint32_t group) { // blocks in a group
    uint64_t left = drive->num_blocks - ext4_group_start(drive, group);

    return left < drive->blocks_per_group ? left : drive->blocks_per_group;
}

uint64_t ext4_group_start(const struct Ext4* drive, uint32_t group) {
    return drive->first_block + (uint64_t) group * drive->blocks_per_group;
}

// ---- What describes a group ----

static enum FatResult load_group(struct FatVolume* volume, uint32_t number, struct Block** block, uint8_t** group) {
    const struct Ext4* drive = volume->other_data;
    uint64_t place = ext4_find_group(drive, number);
    enum FatResult result = ext4_load(volume, place / drive->block_size, block);

    *group = result == FAT_OK ? (*block)->data + place % drive->block_size : NULL;
    return result;
}

static uint64_t get_place(const struct Ext4* drive, const uint8_t* group, uint32_t which) { // 0, 4, or 8
    return get32(group + which) | (drive->group_size >= 64 ? (uint64_t) get32(group + 32 + which) << 32 : 0);
}

static uint32_t get_count(const struct Ext4* drive, const uint8_t* group, uint32_t place) {
    return get16(group + place) | (drive->group_size >= 64 ? (uint32_t) get16(group + place + 32) << 16 : 0);
}

static void set_count(const struct Ext4* drive, uint8_t* group, uint32_t place, uint32_t count) {
    set16(group + place, count);
    if (drive->group_size >= 64) {
        set16(group + place + 32, count >> 16);
    }
}

static uint16_t crc16(uint16_t crc, const uint8_t* data, size_t size) {
    for (size_t i = 0; i < size; i++) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; bit++) {
            crc = crc >> 1 ^ (crc & 1 ? 0xA001 : 0);
        }
    }
    return crc;
}

static void set_group_sum(const struct Ext4* drive, uint32_t number, uint8_t* group) {
    uint8_t name[4];

    set32(name, number);
    if (drive->old & OLD_SUMS) {
        set16(group + SUM_PLACE, 0);
        set16(group + SUM_PLACE, crc32c(crc32c(drive->seed, name, 4), group, drive->group_size));
    } else if (drive->old & OLD_GROUP_SUMS) {
        uint16_t sum = crc16(crc16(crc16(0xFFFF, drive->header + 104, 16), name, 4), group, SUM_PLACE);

        if (drive->group_size > 32) {
            sum = crc16(sum, group + 32, drive->group_size - 32);
        }
        set16(group + SUM_PLACE, sum);
    }
}

static void save_group(struct Ext4* drive, uint32_t number, struct Block* block, uint8_t* group) {
    set_group_sum(drive, number, group);
    ext4_change(drive, block);
}

static bool has_flags(const struct Ext4* drive) {
    return drive->old & (OLD_SUMS | OLD_GROUP_SUMS);
}

static uint32_t map_sum(const struct Ext4* drive, const struct Block* map) {
    return crc32c(drive->seed, map->data, (map->kind == BLOCK_FILE_MAP ? drive->blocks_per_group : drive->inodes_per_group) / 8);
}

static bool is_good_map(const struct Ext4* drive, struct Block* map, const uint8_t* group) {
    if (!map->is_changed && !map->is_checked && (drive->old & OLD_SUMS)) {
        uint32_t sum = map_sum(drive, map);

        map->is_checked = get_count(drive, group, map->kind == BLOCK_FILE_MAP ? 24 : 26) == (drive->group_size >= 64 ? sum : sum & 0xFFFF);
        return map->is_checked;
    }
    return true;
}

enum FatResult ext4_set_map_sum(struct FatVolume* volume, const struct Block* block) {
    struct Ext4* drive = volume->other_data;
    struct Block* described;
    uint8_t* group;

    if (!(drive->old & OLD_SUMS)) {
        return FAT_OK;
    }
    enum FatResult result = load_group(volume, block->seed, &described, &group);
    if (result == FAT_OK) {
        set_count(drive, group, block->kind == BLOCK_FILE_MAP ? 24 : 26, map_sum(drive, block));
        save_group(drive, block->seed, described, group);
    }
    return result;
}

bool ext4_count_all(struct FatVolume* volume) {
    struct Ext4* drive = volume->other_data;
    uint64_t table_size = ((uint64_t) drive->inodes_per_group * drive->inode_size + drive->block_size - 1) / drive->block_size;

    drive->num_free = 0;
    drive->num_free_inodes = 0;
    for (uint32_t i = 0; i < drive->num_groups; i++) {
        struct Block* block;
        uint8_t* group;

        if (load_group(volume, i, &block, &group) != FAT_OK) {
            return false;
        }
        uint32_t num_free = get_count(drive, group, 12);
        uint32_t num_free_inodes = get_count(drive, group, 14);
        if (num_free > map_size(drive, i) || num_free_inodes > drive->inodes_per_group
            || get_place(drive, group, 0) >= drive->num_blocks || get_place(drive, group, 4) >= drive->num_blocks
            || get_place(drive, group, 8) >= drive->num_blocks || table_size > drive->num_blocks - get_place(drive, group, 8)
            || get_place(drive, group, 0) <= drive->first_block || get_place(drive, group, 4) <= drive->first_block
            || get_place(drive, group, 8) <= drive->first_block) {
            return false;
        }
        uint16_t sum = get16(group + SUM_PLACE);
        set_group_sum(drive, i, group);
        if (get16(group + SUM_PLACE) != sum) {
            return false;
        }
        drive->num_free += num_free;
        drive->num_free_inodes += num_free_inodes;
    }
    return true;
}

// ---- Maps ----

static bool get_bit(const uint8_t* map, uint32_t number) {
    return map[number / 8] >> number % 8 & 1;
}

static void set_bits(uint8_t* map, uint32_t start, uint32_t count, bool is_used) {
    for (uint32_t i = start; i < start + count;) {
        if (i % 8 == 0 && start + count - i >= 8) {
            map[i / 8] = is_used ? 0xFF : 0;
            i += 8;
        } else {
            map[i / 8] = is_used ? map[i / 8] | 1 << i % 8 : map[i / 8] & ~(1 << i % 8);
            i++;
        }
    }
}

// The copies of the header and of what describes the groups, at the start of a group
static uint32_t count_copies(const struct Ext4* drive, uint32_t number) {
    uint32_t per_block = drive->block_size / drive->group_size;
    uint32_t blocks = (drive->num_groups + per_block - 1) / per_block;
    bool has_copy = ext4_has_copy(drive, number);

    if ((drive->uses & USES_GROUPS_APART) && number / per_block >= drive->first_apart) {
        uint32_t inside = number % per_block;
        return has_copy + (inside <= 1 || inside == per_block - 1);
    }
    if (drive->uses & USES_GROUPS_APART) {
        blocks = blocks < drive->first_apart ? blocks : drive->first_apart;
    }
    return has_copy ? 1 + blocks + get16(drive->header + 206) : 0;
}

static void use_if_inside(const struct Ext4* drive, uint32_t number, uint8_t* map, uint64_t start, uint64_t count) {
    uint64_t first = ext4_group_start(drive, number);

    for (uint64_t block = start; block < start + count; block++) {
        if (block >= first && block < first + map_size(drive, number)) {
            set_bits(map, block - first, 1, true);
        }
    }
}

// Get a map to change it. If it was never written, make it.
static enum FatResult load_map(struct FatVolume* volume, uint32_t number, enum BlockKind kind, struct Block** map) {
    struct Ext4* drive = volume->other_data;
    bool is_files = kind == BLOCK_FILE_MAP;
    uint16_t flag = is_files ? GROUP_NO_BLOCKS : GROUP_NO_INODES;
    struct Block* block;
    uint8_t* group;
    enum FatResult result = load_group(volume, number, &block, &group);

    if (result != FAT_OK) {
        return result;
    }
    uint64_t place = get_place(drive, group, is_files ? 0 : 4);
    if (place <= drive->first_block) {
        return FAT_DAMAGED;
    }
    if (!has_flags(drive) || !(get16(group + 18) & flag)) {
        result = ext4_load(volume, place, map);
        if (result == FAT_OK) {
            (*map)->kind = kind;
            (*map)->seed = number;
        }
        return result == FAT_OK && !is_good_map(drive, *map, group) ? FAT_DAMAGED : result;
    }

    set16(group + 18, get16(group + 18) & ~flag);
    save_group(drive, number, block, group);
    result = ext4_new_block(volume, place, kind, number, map);
    if (result != FAT_OK) {
        return result;
    }
    uint32_t used = is_files ? map_size(drive, number) : drive->inodes_per_group;
    if (is_files) {
        uint32_t copies = count_copies(drive, number);

        set_bits((*map)->data, 0, copies < used ? copies : used, true);
        use_if_inside(drive, number, (*map)->data, place, 1);
        use_if_inside(drive, number, (*map)->data, get_place(drive, group, 4), 1);
        use_if_inside(drive, number, (*map)->data, get_place(drive, group, 8),
            ((uint64_t) drive->inodes_per_group * drive->inode_size + drive->block_size - 1) / drive->block_size);
    }
    set_bits((*map)->data, used, drive->block_size * 8 - used, true); // what doesn't exist
    return FAT_OK;
}

// ---- Blocks ----

static enum FatResult change_free(struct FatVolume* volume, uint32_t number, struct Block* map, uint32_t start, uint32_t count, bool is_used) {
    struct Ext4* drive = volume->other_data;
    struct Block* block;
    uint8_t* group;

    ext4_change(drive, map);
    enum FatResult result = load_group(volume, number, &block, &group);
    if (result != FAT_OK) {
        return result;
    }
    uint32_t num_free = get_count(drive, group, 12);
    if (is_used ? num_free < count : num_free + count > drive->blocks_per_group) {
        return FAT_DAMAGED;
    }
    set_bits(map->data, start, count, is_used);
    set_count(drive, group, 12, is_used ? num_free - count : num_free + count);
    save_group(drive, number, block, group);
    drive->num_free += is_used ? -(uint64_t) count : count;
    return FAT_OK;
}

// Find free blocks in a map that are next to each other: the first ones that are enough, or
// the most.
static uint32_t find_run(const uint8_t* map, uint32_t from, uint32_t end, uint32_t wanted, uint32_t* start) {
    uint32_t most = 0;

    for (uint32_t i = from; i < end;) {
        if (i % 8 == 0 && map[i / 8] == 0xFF) {
            i += 8;
            continue;
        }
        uint32_t first = i;
        while (i < end && i - first < wanted && !get_bit(map, i)) {
            i++;
        }
        if (i - first > most) {
            most = i - first;
            *start = first;
            if (most >= wanted) {
                break;
            }
        }
        i += i == first;
    }
    return most;
}

static enum FatResult take_in(struct FatVolume* volume, uint32_t number, uint32_t from, uint32_t wanted, uint32_t least, uint64_t* start, uint32_t* count) {
    struct Ext4* drive = volume->other_data;
    uint32_t size = map_size(drive, number);
    uint32_t first = 0;
    struct Block* block;
    struct Block* map;
    uint8_t* group;
    enum FatResult result = load_group(volume, number, &block, &group);

    *count = 0;
    if (result != FAT_OK || get_count(drive, group, 12) < least) {
        return result;
    }
    result = load_map(volume, number, BLOCK_FILE_MAP, &map);
    if (result != FAT_OK) {
        return result;
    }
    uint32_t found = 0;
    if (from < size && !get_bit(map->data, from)) { // right after the last ones, even if it is less
        found = find_run(map->data, from, size, wanted, &first);
        found = first == from && found >= 1 ? found : 0;
    }
    if (found == 0) {
        found = find_run(map->data, from, size, wanted, &first);
    }
    if (found < wanted && from > 0) {
        uint32_t other = 0;
        uint32_t more = find_run(map->data, 0, size, wanted, &other);

        if (more > found && !(found > 0 && first == from)) {
            found = more;
            first = other;
        }
        if (first != from) {
            drive->longest[number] = found;
        }
    } else if (found < wanted) {
        drive->longest[number] = found;
    }
    if (found == 0 || (found < least && first != from)) {
        return FAT_OK;
    }
    *count = found;
    *start = ext4_group_start(drive, number) + first;
    return change_free(volume, number, map, first, found, true);
}

enum FatResult ext4_take_blocks(struct FatVolume* volume, uint64_t near, uint32_t wanted, uint64_t* start, uint32_t* count) {
    struct Ext4* drive = volume->other_data;

    near = near < drive->first_block || near >= drive->num_blocks ? drive->first_block : near;
    uint32_t first = (near - drive->first_block) / drive->blocks_per_group;
    wanted = wanted < drive->blocks_per_group ? wanted : drive->blocks_per_group;
    for (uint32_t least = wanted;; least = least > 64 ? least / 8 : 1) {
        for (uint32_t i = 0; i < drive->num_groups; i++) {
            uint32_t number = (first + i) % drive->num_groups;
            uint32_t from = i == 0 ? (near - drive->first_block) % drive->blocks_per_group : 0;

            if (drive->longest[number] < least && i > 0) {
                continue;
            }
            enum FatResult result = take_in(volume, number, from, wanted, least, start, count);
            if (result != FAT_OK || *count > 0) {
                return result;
            }
        }
        if (least == 1) {
            return FAT_FULL;
        }
    }
}

// They stay used until everything is saved, because what is on the drive still needs them.
enum FatResult ext4_free_blocks(struct FatVolume* volume, uint64_t start, uint64_t count) {
    struct Ext4* drive = volume->other_data;
    struct Space* last = drive->num_freed > 0 ? &drive->freed[drive->num_freed - 1] : NULL;

    if (start <= drive->first_block || start >= drive->num_blocks || count > drive->num_blocks - start) {
        return FAT_DAMAGED;
    }
    if (count == 1) {
        ext4_forget(drive, start); // maybe it had names or parts
    }
    drive->num_waiting += count;
    if (last != NULL && (last->start + last->count == start || start + count == last->start)) {
        last->start = last->start < start ? last->start : start;
        last->count += count;
        return FAT_OK;
    }
    if (drive->num_freed == drive->freed_room) {
        uint32_t room = drive->freed_room == 0 ? 128 : drive->freed_room * 2;
        struct Space* bigger = memory_alloc(room * sizeof(*bigger));

        if (bigger == NULL) {
            return FAT_DEVICE_ERROR;
        }
        if (drive->num_freed > 0) {
            memcpy(bigger, drive->freed, drive->num_freed * sizeof(*bigger));
        }
        memory_free(drive->freed);
        drive->freed = bigger;
        drive->freed_room = room;
    }
    drive->freed[drive->num_freed++] = (struct Space) { start, count };
    return FAT_OK;
}

// How many blocks can change when those are freed, at most
uint32_t ext4_count_maps(const struct Ext4* drive) {
    uint64_t count = drive->num_waiting / drive->blocks_per_group + 2 * (uint64_t) drive->num_freed;

    count = count < drive->num_groups ? count : drive->num_groups;
    return 2 * count;
}

enum FatResult ext4_free_freed(struct FatVolume* volume) {
    struct Ext4* drive = volume->other_data;

    for (uint32_t i = 0; i < drive->num_freed; i++) {
        uint64_t start = drive->freed[i].start;
        uint64_t left = drive->freed[i].count;

        while (left > 0) {
            uint32_t number = (start - drive->first_block) / drive->blocks_per_group;
            uint32_t first = (start - drive->first_block) % drive->blocks_per_group;
            uint32_t count = left < drive->blocks_per_group - first ? left : drive->blocks_per_group - first;
            struct Block* map;
            enum FatResult result = load_map(volume, number, BLOCK_FILE_MAP, &map);

            for (uint32_t j = first; j < first + count && result == FAT_OK; j++) {
                result = get_bit(map->data, j) ? FAT_OK : FAT_DAMAGED;
            }
            if (result == FAT_OK) {
                result = change_free(volume, number, map, first, count, false);
            }
            if (result != FAT_OK) {
                return result;
            }
            drive->longest[number] = UINT32_MAX;
            start += count;
            left -= count;
        }
    }
    drive->num_freed = 0;
    drive->num_waiting = 0;
    return FAT_OK;
}

// ---- Inodes ----

static enum FatResult change_inode(struct FatVolume* volume, uint32_t number, struct Block* map, uint32_t bit, bool is_used, bool is_folder) {
    struct Ext4* drive = volume->other_data;
    struct Block* block;
    uint8_t* group;

    ext4_change(drive, map);
    enum FatResult result = load_group(volume, number, &block, &group);
    if (result != FAT_OK) {
        return result;
    }
    uint32_t num_free = get_count(drive, group, 14);
    uint32_t num_folders = get_count(drive, group, 16);
    if ((is_used ? num_free == 0 : num_free >= drive->inodes_per_group) || (!is_used && is_folder && num_folders == 0)) {
        return FAT_DAMAGED;
    }
    set_bits(map->data, bit, 1, is_used);
    set_count(drive, group, 14, is_used ? num_free - 1 : num_free + 1);
    set_count(drive, group, 16, num_folders + (is_folder ? (is_used ? 1 : -1) : 0));
    // those at the end that were never used
    if (has_flags(drive) && is_used && drive->inodes_per_group - get_count(drive, group, 28) < bit + 1) {
        set_count(drive, group, 28, drive->inodes_per_group - bit - 1);
    }
    save_group(drive, number, block, group);
    drive->num_free_inodes += is_used ? -1 : 1;
    return FAT_OK;
}

enum FatResult ext4_take_inode(struct FatVolume* volume, uint64_t near, bool is_folder, uint64_t* number) {
    struct Ext4* drive = volume->other_data;
    uint32_t first = (near - 1) / drive->inodes_per_group;

    for (uint32_t i = 0; i < drive->num_groups && drive->num_free_inodes > 0; i++) {
        uint32_t at = (first + i) % drive->num_groups;
        uint32_t bit;
        struct Block* block;
        struct Block* map;
        uint8_t* group;
        enum FatResult result = load_group(volume, at, &block, &group);

        if (result == FAT_OK && get_count(drive, group, 14) == 0) {
            continue;
        }
        if (result == FAT_OK) {
            result = load_map(volume, at, BLOCK_INODE_MAP, &map);
        }
        if (result != FAT_OK) {
            return result;
        }
        if (find_run(map->data, 0, drive->inodes_per_group, 1, &bit) == 0) {
            return FAT_DAMAGED;
        }
        *number = (uint64_t) at * drive->inodes_per_group + bit + 1;
        uint32_t first_normal = get32(drive->header + 76) >= 1 ? get32(drive->header + 84) : 11;
        return *number < first_normal ? FAT_DAMAGED : change_inode(volume, at, map, bit, true, is_folder);
    }
    return FAT_FULL;
}

enum FatResult ext4_free_inode(struct FatVolume* volume, uint64_t number, bool is_folder) {
    const struct Ext4* drive = volume->other_data;
    uint32_t group = (number - 1) / drive->inodes_per_group;
    uint32_t bit = (number - 1) % drive->inodes_per_group;
    struct Block* map;
    enum FatResult result = load_map(volume, group, BLOCK_INODE_MAP, &map);

    if (result == FAT_OK && !get_bit(map->data, bit)) {
        return FAT_DAMAGED;
    }
    return result == FAT_OK ? change_inode(volume, group, map, bit, false, is_folder) : result;
}
