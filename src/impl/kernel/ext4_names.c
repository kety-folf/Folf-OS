#include "ext4_parts.h"
#include "file_date.h"
#include "memory.h"
#include "string.h"

// Changes names in folders of ext4. A folder is a list of names. Linux gives big ones an index:
// a tree that is sorted by a hash of the name, and says which block it is in. The blocks of the
// index look like empty ones to whoever doesn't know about it.

#define ENTRY_HEADER 8
#define TAIL_SIZE 12 // at the end of a block, with its checksum
#define TAIL_KIND 0xDE
#define TOP_START 32 // where the index starts in the first block
#define NODE_START 8 // and in others
#define INDEX_ITEM 8
#define MOST_INDEX_LEVELS 3
#define HASH_END 0xFFFFFFFE
#define NO_NAME_THERE UINT32_MAX

// ---- Blocks of names ----

static uint32_t room_for(uint32_t name_length) {
    return (ENTRY_HEADER + name_length + 3) / 4 * 4;
}

static uint32_t names_end(const struct Ext4* drive) {
    return drive->block_size - (drive->old & OLD_SUMS ? TAIL_SIZE : 0);
}

static uint32_t name_length(const struct Ext4* drive, const uint8_t* entry) {
    return drive->uses & USES_KINDS ? entry[6] : get16(entry + 6);
}

uint32_t ext4_entry_length(const struct Ext4* drive, const uint8_t* entry) {
    uint32_t length = get16(entry + 4);

    // 64 KB doesn't fit in 16 bits
    if (drive->block_size == 65536) {
        return length == 0 || length == 65535 ? 65536 : (length & 65532) | (length & 3) << 16;
    }
    return length;
}

static void set_entry_length(uint8_t* entry, uint32_t length) {
    set16(entry + 4, length == 65536 ? 65535 : length);
}

static bool is_good_entry(const struct Ext4* drive, const uint8_t* data, uint32_t offset, uint32_t end) {
    const uint8_t* entry = data + offset;

    if (end - offset < ENTRY_HEADER) {
        return false;
    }
    uint32_t length = ext4_entry_length(drive, entry);
    return length >= ENTRY_HEADER && length % 4 == 0 && length <= end - offset && (get32(entry) == 0 || room_for(name_length(drive, entry)) <= length);
}

static void write_entry(const struct Ext4* drive, uint8_t* entry, const uint8_t* name, uint32_t length, uint64_t number, uint32_t kind) {
    set32(entry, number);
    set16(entry + 6, length);
    if (drive->uses & USES_KINDS) {
        entry[7] = kind == KIND_FOLDER ? 2 : kind == KIND_LINK ? 7 : 1;
    }
    memcpy(entry + ENTRY_HEADER, name, length);
}

static void start_names(const struct Ext4* drive, uint8_t* data) {
    memset(data, 0, drive->block_size);
    set_entry_length(data, names_end(drive));
    if (drive->old & OLD_SUMS) {
        set_entry_length(data + names_end(drive), TAIL_SIZE);
        data[names_end(drive) + 7] = TAIL_KIND;
    }
}

static void change_names(struct FatVolume* volume, const struct Inode* folder, struct Block* block, bool is_index) {
    struct Ext4* drive = volume->other_data;

    block->kind = is_index ? BLOCK_INDEX : BLOCK_NAMES;
    block->seed = ext4_inode_seed(drive, folder);
    ext4_change(drive, block);
}

static enum FatResult load_first(struct FatVolume* volume, const struct Inode* folder, struct Block** block) {
    enum FatResult result = ext4_load_names(volume, folder, 0, block);

    return result == FAT_OK && *block == NULL ? FAT_DAMAGED : result;
}

static enum FatResult add_folder_block(struct FatVolume* volume, struct Inode* folder, bool is_index, struct Block** block, uint32_t* number) {
    struct Ext4* drive = volume->other_data;
    uint64_t at = ext4_size(drive, folder) / drive->block_size;
    uint64_t near = ext4_group_start(drive, (folder->number - 1) / drive->inodes_per_group);
    struct Mapping mapping = { 0 };
    uint64_t start;
    uint32_t count;
    enum FatResult result = at > 0 ? ext4_find_block(volume, folder, at - 1, &mapping) : FAT_OK;

    if (result == FAT_OK && at >= 0x0FFFFFFF) {
        return FAT_FULL;
    }
    if (result == FAT_OK) {
        result = ext4_take_blocks(volume, mapping.block != 0 ? mapping.block + 1 : near, 1, &start, &count);
    }
    if (result == FAT_OK) {
        result = ext4_new_block(volume, start, is_index ? BLOCK_INDEX : BLOCK_NAMES, ext4_inode_seed(drive, folder), block);
    }
    if (result == FAT_OK) {
        result = ext4_add_part(volume, folder, at, start, 1);
    }
    if (result == FAT_OK) {
        ext4_set_size(drive, folder, (at + 1) * drive->block_size);
        start_names(drive, (*block)->data);
        *number = at;
    }
    return result;
}

// Put a name into a block, if there is enough space.
static enum FatResult put_name(struct FatVolume* volume, const struct Inode* folder, struct Block* block, uint32_t from, const char* name, uint64_t number, uint32_t kind) {
    const struct Ext4* drive = volume->other_data;
    uint32_t length = strlen(name);
    uint32_t end = names_end(drive);

    if ((drive->old & OLD_SUMS) && block->data[end + 7] != TAIL_KIND) {
        return FAT_DAMAGED;
    }
    for (uint32_t offset = from; offset < end;) {
        uint8_t* entry = block->data + offset;

        if (!is_good_entry(drive, block->data, offset, end)) {
            return FAT_DAMAGED;
        }
        uint32_t entry_length = ext4_entry_length(drive, entry);
        uint32_t used = get32(entry) != 0 ? room_for(name_length(drive, entry)) : 0;
        if (entry_length - used >= room_for(length)) {
            if (used > 0) {
                set_entry_length(entry, used);
                entry += used;
                set_entry_length(entry, entry_length - used);
            }
            write_entry(drive, entry, (const uint8_t*) name, length, number, kind);
            change_names(volume, folder, block, false);
            return FAT_OK;
        }
        offset += entry_length;
    }
    return FAT_FULL;
}

// ---- The index ----

static uint32_t rotate(uint32_t value, int by) {
    return value << by | value >> (32 - by);
}

static void mix_md4(uint32_t hash[4], const uint32_t in[8]) {
    static const uint8_t order[3][8] = { { 0, 1, 2, 3, 4, 5, 6, 7 }, { 1, 3, 5, 7, 0, 2, 4, 6 }, { 3, 7, 2, 6, 1, 5, 0, 4 } };
    static const uint8_t turns[3][4] = { { 3, 7, 11, 19 }, { 3, 5, 9, 13 }, { 3, 9, 11, 15 } };
    static const uint32_t added[3] = { 0, 0x5A827999, 0x6ED9EBA1 };
    uint32_t a = hash[0], b = hash[1], c = hash[2], d = hash[3];

    for (int round = 0; round < 3; round++) {
        for (int i = 0; i < 8; i++) {
            uint32_t mixed = round == 0 ? d ^ (b & (c ^ d)) : round == 1 ? (b & c) + ((b ^ c) & d) : b ^ c ^ d;
            uint32_t value = rotate(a + mixed + in[order[round][i]] + added[round], turns[round][i % 4]);

            a = d;
            d = c;
            c = b;
            b = value;
        }
    }
    hash[0] += a;
    hash[1] += b;
    hash[2] += c;
    hash[3] += d;
}

static void mix_tea(uint32_t hash[4], const uint32_t in[4]) {
    uint32_t a = hash[0], b = hash[1], sum = 0;

    for (int i = 0; i < 16; i++) {
        sum += 0x9E3779B9;
        a += ((b << 4) + in[0]) ^ (b + sum) ^ ((b >> 5) + in[1]);
        b += ((a << 4) + in[2]) ^ (a + sum) ^ ((a >> 5) + in[3]);
    }
    hash[0] += a;
    hash[1] += b;
}

static uint32_t get_letter(const uint8_t* name, uint32_t i, bool is_signed) {
    return is_signed ? (uint32_t) (int8_t) name[i] : name[i];
}

static void fill_words(const uint8_t* name, uint32_t length, bool is_signed, uint32_t* words, uint32_t count) {
    uint32_t padding = length | length << 8;

    padding |= padding << 16;
    length = length < count * 4 ? length : count * 4;
    for (uint32_t i = 0; i < count; i++) {
        words[i] = padding;
        for (uint32_t j = i * 4; j < i * 4 + 4 && j < length; j++) {
            words[i] = get_letter(name, j, is_signed) + (words[i] << 8);
        }
    }
}

static uint32_t hash_name(const struct Ext4* drive, uint32_t version, const uint8_t* name, uint32_t length) {
    bool is_signed = !(get32(drive->header + 0x160) & 2);
    uint32_t hash[4] = { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476 };
    const uint8_t* seed = drive->header + 236;
    uint32_t result;

    if (get64(seed) != 0 || get64(seed + 8) != 0) {
        for (int i = 0; i < 4; i++) {
            hash[i] = get32(seed + i * 4);
        }
    }
    if (version == 0) {
        uint32_t last = 0x12A3FE2D, before = 0x37ABE8F9;

        for (uint32_t i = 0; i < length; i++) {
            uint32_t next = before + (last ^ get_letter(name, i, is_signed) * 7152373);

            next -= next & 0x80000000 ? 0x7FFFFFFF : 0;
            before = last;
            last = next;
        }
        result = last << 1;
    } else {
        uint32_t step = version == 1 ? 32 : 16;
        uint32_t words[8];

        for (uint32_t i = 0; i < length; i += step) {
            fill_words(name + i, length - i, is_signed, words, step / 4);
            if (version == 1) {
                mix_md4(hash, words);
            } else {
                mix_tea(hash, words);
            }
        }
        result = version == 1 ? hash[1] : hash[0];
    }
    result &= ~1u;
    return result == HASH_END ? HASH_END - 2 : result;
}

// One block of the index. Its first item has no hash, but how many there are.
struct Level {
    struct Block* block;
    uint8_t* items;
    uint32_t count;
    uint32_t most;
    uint32_t at;
};

static uint32_t most_items(const struct Ext4* drive, uint32_t start) {
    return (drive->block_size - start - (drive->old & OLD_SUMS ? INDEX_ITEM : 0)) / INDEX_ITEM;
}

static void set_count(struct Level* level, uint32_t count) {
    level->count = count;
    set16(level->items + 2, count);
}

static void insert_item(struct Level* level, uint32_t hash, uint32_t block) {
    uint8_t* place = level->items + (level->at + 1) * INDEX_ITEM;

    memmove(place + INDEX_ITEM, place, (level->count - level->at - 1) * INDEX_ITEM);
    set32(place, hash);
    set32(place + 4, block);
    set_count(level, level->count + 1);
}

// Go down to the block that has the names with this hash.
static enum FatResult find_leaf(struct FatVolume* volume, const struct Inode* folder, const char* name, struct Level levels[MOST_INDEX_LEVELS],
    uint32_t* num_levels, uint32_t* version, uint32_t* hash, struct Block** leaf) {
    const struct Ext4* drive = volume->other_data;
    struct Block* block;
    enum FatResult result = load_first(volume, folder, &block);

    if (result != FAT_OK) {
        return result;
    }
    const uint8_t* info = block->data + 24;
    *version = info[4];
    *num_levels = info[6] + 1;
    if (*version > 2 || info[5] != 8 || *num_levels > MOST_INDEX_LEVELS || get16(block->data + 4) != 12) {
        return FAT_READ_ONLY; // something newer
    }
    *hash = hash_name(drive, *version, (const uint8_t*) name, strlen(name));
    for (uint32_t i = 0; i < *num_levels; i++) {
        uint32_t start = i == 0 ? TOP_START : NODE_START;
        struct Level* level = &levels[i];

        *level = (struct Level) { block, block->data + start, get16(block->data + start + 2), get16(block->data + start), 0 };
        if (level->most != most_items(drive, start) || level->count == 0 || level->count > level->most) {
            return FAT_DAMAGED;
        }
        while (level->at + 1 < level->count && get32(level->items + (level->at + 1) * INDEX_ITEM) <= *hash) {
            level->at++;
        }
        uint32_t next = get32(level->items + level->at * INDEX_ITEM + 4) & 0x0FFFFFFF;
        result = next == 0 || next >= ext4_size(drive, folder) / drive->block_size ? FAT_DAMAGED : ext4_load_names(volume, folder, next, &block);
        if (result != FAT_OK || block == NULL) {
            return result == FAT_OK ? FAT_DAMAGED : result;
        }
    }
    *leaf = block;
    return FAT_OK;
}

struct Name {
    uint32_t hash;
    uint32_t offset;
    uint32_t size;
};

// Write some of the names again, one after the other. The last one gets what is left.
static void write_names(const struct Ext4* drive, uint8_t* to, const uint8_t* from, const struct Name* names, uint32_t count) {
    uint32_t place = 0;

    start_names(drive, to);
    for (uint32_t i = 0; i < count; i++) {
        memcpy(to + place, from + names[i].offset, names[i].size);
        set_entry_length(to + place, i + 1 < count ? names[i].size : names_end(drive) - place);
        place += names[i].size;
    }
}

// Move the half with the higher hashes to a new block.
static enum FatResult split_names(struct FatVolume* volume, struct Inode* folder, struct Level* above, struct Block* leaf, uint32_t version) {
    struct Ext4* drive = volume->other_data;
    uint32_t end = names_end(drive);
    struct Name* names = memory_alloc(drive->block_size / 12 * sizeof(*names));
    struct Block* block;
    uint32_t count = 0;
    uint32_t number;

    if (names == NULL) {
        return FAT_DEVICE_ERROR;
    }
    change_names(volume, folder, leaf, false);
    change_names(volume, folder, above->block, true);
    enum FatResult result = add_folder_block(volume, folder, false, &block, &number);
    for (uint32_t offset = 0; offset < end && result == FAT_OK;) {
        const uint8_t* entry = leaf->data + offset;

        if (!is_good_entry(drive, leaf->data, offset, end)) {
            result = FAT_DAMAGED;
            break;
        }
        uint32_t length = name_length(drive, entry);
        if (get32(entry) != 0 && length > 0) {
            struct Name name = { hash_name(drive, version, entry + ENTRY_HEADER, length), offset, room_for(length) };
            uint32_t at = count++;

            for (; at > 0 && names[at - 1].hash > name.hash; at--) {
                names[at] = names[at - 1];
            }
            names[at] = name;
        }
        offset += ext4_entry_length(drive, entry);
    }
    if (result == FAT_OK && count < 2) {
        result = FAT_DAMAGED;
    }
    if (result == FAT_OK) {
        uint32_t kept = count;
        uint32_t size = 0;

        while (kept > 1 && (kept == count || size + names[kept - 1].size / 2 <= drive->block_size / 2)) {
            size += names[--kept].size;
        }
        // the last bit says that some with the same hash are still in the block before
        uint32_t hash = names[kept].hash + (names[kept].hash == names[kept - 1].hash);

        memcpy(drive->spare, leaf->data, drive->block_size);
        write_names(drive, block->data, drive->spare, names + kept, count - kept);
        write_names(drive, leaf->data, drive->spare, names, kept);
        insert_item(above, hash, number);
    }
    memory_free(names);
    return result;
}

// A new block for the index, which looks empty
static enum FatResult add_node(struct FatVolume* volume, struct Inode* folder, const uint8_t* items, uint32_t count, uint32_t* number) {
    const struct Ext4* drive = volume->other_data;
    struct Block* block;
    enum FatResult result = add_folder_block(volume, folder, true, &block, number);

    if (result == FAT_OK) {
        memset(block->data, 0, drive->block_size);
        set_entry_length(block->data, drive->block_size);
        memcpy(block->data + NODE_START, items, count * INDEX_ITEM);
        set16(block->data + NODE_START, most_items(drive, NODE_START));
        set16(block->data + NODE_START + 2, count);
    }
    return result;
}

static enum FatResult split_index(struct FatVolume* volume, struct Inode* folder, struct Level* levels, uint32_t num_levels) {
    const struct Ext4* drive = volume->other_data;
    uint32_t i = num_levels - 1;
    uint32_t number;

    while (i > 0 && levels[i - 1].count >= levels[i - 1].most) {
        i--;
    }
    struct Level* full = &levels[i];
    change_names(volume, folder, full->block, true);
    if (i == 0) { // all are full, so one more level
        if (num_levels >= (drive->uses & USES_BIG_FOLDERS ? 3 : 2)) {
            return FAT_FULL;
        }
        enum FatResult result = add_node(volume, folder, full->items, full->count, &number);
        if (result == FAT_OK) {
            set_count(full, 1);
            set32(full->items + 4, number);
            full->block->data[30]++;
        }
        return result;
    }

    uint32_t kept = full->count / 2;
    uint32_t hash = get32(full->items + kept * INDEX_ITEM);
    change_names(volume, folder, levels[i - 1].block, true);
    enum FatResult result = add_node(volume, folder, full->items + kept * INDEX_ITEM, full->count - kept, &number);
    if (result == FAT_OK) {
        set_count(full, kept);
        insert_item(&levels[i - 1], hash, number);
    }
    return result;
}

static enum FatResult add_with_index(struct FatVolume* volume, struct Inode* folder, const char* name, uint64_t number, uint32_t kind) {
    for (int tries = 0; tries < 20; tries++) {
        struct Level levels[MOST_INDEX_LEVELS];
        uint32_t num_levels, version, hash;
        struct Block* leaf;
        enum FatResult result = find_leaf(volume, folder, name, levels, &num_levels, &version, &hash, &leaf);

        if (result == FAT_OK) {
            result = put_name(volume, folder, leaf, 0, name, number, kind);
        }
        if (result != FAT_FULL) {
            return result;
        }
        struct Level* above = &levels[num_levels - 1];
        result = above->count < above->most ? split_names(volume, folder, above, leaf, version) : split_index(volume, folder, levels, num_levels);
        if (result != FAT_OK) {
            return result;
        }
    }
    return FAT_DAMAGED;
}

// ---- Folders ----

enum FatResult ext4_can_add(struct FatVolume* volume, const struct Inode* folder) {
    struct Level levels[MOST_INDEX_LEVELS];
    uint32_t num_levels, version, hash;
    struct Block* leaf;

    return ext4_flags(folder) & FLAG_INDEX ? find_leaf(volume, folder, "", levels, &num_levels, &version, &hash, &leaf) : FAT_OK;
}

enum FatResult ext4_add_name(struct FatVolume* volume, struct Inode* folder, const char* name, uint64_t number, uint32_t kind) {
    const struct Ext4* drive = volume->other_data;
    uint64_t num_blocks = ext4_size(drive, folder) / drive->block_size;
    struct Block* block;
    uint32_t added;
    enum FatResult result;

    if (ext4_flags(folder) & FLAG_INDEX) {
        return add_with_index(volume, folder, name, number, kind);
    }
    for (uint64_t i = 0; i < num_blocks; i++) {
        result = ext4_load_names(volume, folder, i, &block);
        if (result == FAT_OK && block != NULL) {
            result = put_name(volume, folder, block, 0, name, number, kind);
            if (result != FAT_FULL) {
                return result;
            }
        } else if (result != FAT_OK) {
            return result;
        }
    }
    result = add_folder_block(volume, folder, false, &block, &added);
    return result == FAT_OK ? put_name(volume, folder, block, 0, name, number, kind) : result;
}

static bool is_name(const struct Ext4* drive, const uint8_t* entry, const char* name, uint64_t number) {
    uint32_t length = name_length(drive, entry);
    char shown[FAT_NAME_SIZE];

    if (get32(entry) == 0 || length == 0 || (number != 0 && get32(entry) != number)) {
        return false;
    }
    if (number == 0) {
        return strlen(name) == length && memcmp(entry + ENTRY_HEADER, name, length) == 0;
    }
    other_copy_name(shown, entry + ENTRY_HEADER, length);
    return strcmp(shown, name) == 0;
}

enum FatResult ext4_find_name(struct FatVolume* volume, const struct Inode* folder, const char* name, uint64_t number, uint64_t place, struct Block** block, uint32_t* offset) {
    const struct Ext4* drive = volume->other_data;
    uint64_t num_blocks = ext4_size(drive, folder) / drive->block_size;
    bool is_found = false;

    for (uint64_t i = 0; i < num_blocks; i++) {
        uint64_t at = (place / drive->block_size + i) % num_blocks; // most often it is where it was
        enum FatResult result = ext4_load_names(volume, folder, at, block);

        if (result != FAT_OK) {
            return result;
        }
        for (uint32_t next = 0; *block != NULL && next < drive->block_size;) {
            const uint8_t* entry = (*block)->data + next;

            if (!is_good_entry(drive, (*block)->data, next, drive->block_size)) {
                return FAT_DAMAGED;
            }
            if (is_name(drive, entry, name, number) && (!is_found || at * drive->block_size + next == place)) {
                *offset = next;
                is_found = true;
            }
            next += ext4_entry_length(drive, entry);
        }
        if (is_found) {
            return FAT_OK;
        }
    }
    return FAT_NOT_FOUND;
}

enum FatResult ext4_remove_name(struct FatVolume* volume, const struct Inode* folder, struct Block* block, uint32_t offset) {
    const struct Ext4* drive = volume->other_data;
    uint32_t before = 0;

    for (uint32_t next = 0; next < offset; next += ext4_entry_length(drive, block->data + next)) {
        if (!is_good_entry(drive, block->data, next, drive->block_size)) {
            return FAT_DAMAGED;
        }
        before = next;
    }
    uint8_t* entry = block->data + offset;
    if (!is_good_entry(drive, block->data, offset, names_end(drive))) {
        return FAT_DAMAGED;
    }
    if (offset > 0) { // the one before gets the space
        set_entry_length(block->data + before, ext4_entry_length(drive, block->data + before) + ext4_entry_length(drive, entry));
    }
    set32(entry, 0);
    change_names(volume, folder, block, false);
    return FAT_OK;
}

enum FatResult ext4_start_folder(struct FatVolume* volume, struct Inode* folder, uint64_t above) {
    const struct Ext4* drive = volume->other_data;
    struct Block* block;
    uint32_t number;
    enum FatResult result = add_folder_block(volume, folder, false, &block, &number);

    if (result == FAT_OK) {
        write_entry(drive, block->data, (const uint8_t*) ".", 1, folder->number, KIND_FOLDER);
        set_entry_length(block->data, 12);
        write_entry(drive, block->data + 12, (const uint8_t*) "..", 2, above, KIND_FOLDER);
        set_entry_length(block->data + 12, names_end(drive) - 12);
    }
    return result;
}

// The second name in a folder is "..".
static enum FatResult find_above(struct FatVolume* volume, const struct Inode* folder, struct Block** block) {
    const struct Ext4* drive = volume->other_data;
    enum FatResult result = load_first(volume, folder, block);

    if (result != FAT_OK) {
        return result;
    }
    const uint8_t* data = (*block)->data;
    bool is_good = get16(data + 4) == 12 && name_length(drive, data + 12) == 2 && data[20] == '.' && data[21] == '.' && get32(data + 12) != 0;
    return is_good ? FAT_OK : FAT_DAMAGED;
}

enum FatResult ext4_find_above(struct FatVolume* volume, const struct Inode* folder, uint64_t* number) {
    struct Block* block;
    enum FatResult result = find_above(volume, folder, &block);

    *number = result == FAT_OK ? get32(block->data + 12) : 0;
    return result;
}

enum FatResult ext4_set_above(struct FatVolume* volume, const struct Inode* folder, uint64_t number) {
    struct Block* block;
    enum FatResult result = find_above(volume, folder, &block);

    if (result == FAT_OK) {
        set32(block->data + 12, number);
        change_names(volume, folder, block, ext4_flags(folder) & FLAG_INDEX);
    }
    return result;
}

enum FatResult ext4_is_empty(struct FatVolume* volume, const struct Inode* folder) {
    const struct Ext4* drive = volume->other_data;
    uint64_t num_blocks = ext4_size(drive, folder) / drive->block_size;

    for (uint64_t i = 0; i < num_blocks; i++) {
        struct Block* block;
        enum FatResult result = ext4_load_names(volume, folder, i, &block);

        if (result != FAT_OK) {
            return result;
        }
        for (uint32_t next = 0; block != NULL && next < drive->block_size;) {
            const uint8_t* entry = block->data + next;

            if (!is_good_entry(drive, block->data, next, drive->block_size)) {
                return FAT_DAMAGED;
            }
            if (get32(entry) != 0 && !ext4_is_dots(entry + ENTRY_HEADER, name_length(drive, entry))) {
                return FAT_NOT_EMPTY;
            }
            next += ext4_entry_length(drive, entry);
        }
    }
    return FAT_OK;
}
