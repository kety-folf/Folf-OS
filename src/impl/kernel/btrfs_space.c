#include "btrfs_parts.h"
#include "memory.h"
#include "string.h"

#include <stddef.h>

// Knows which space of a Btrfs drive is used, and by how many. The drive only has a list of what
// is used, so for each group of it that we need, we make a map of what is free.
//
// Something that isn't used any more stays as it is until the next commit, because after a power
// cut it is needed again.

#define USES_WRITABLE 0xFFF // all but quotas
#define USES_OLD 1 // since 2009, and all drives have it
#define CHANGES_KNOWN 0xF // free space tree, whether that is right, verity and group tree

#define SPACE_ITEM 24
#define SPACE_OLD_NODE 42
#define BY_NODE 0x100
#define MAP_WORD 64

#define MOST_SUMS 1000 // in one item

#define MEGABYTE (1024 * 1024)
#define DEVICE_PLACE 201 // in the header
#define DEVICE_SIZE 98
#define CHUNK_PIECE 65536

#define MAP_ITEM 256 // bytes, for so many blocks
#define MAP_ITEM_SIZE ((uint64_t) MAP_ITEM * 8 * BLOCK_SIZE)

static bool is_missing(struct FatVolume* volume, uint64_t object, uint8_t kind, uint64_t offset) {
    struct Btrfs* drive = volume->other_data;
    struct Item item;
    enum FatResult result = btrfs_find(volume, &drive->trees, (struct Key) { object, kind, offset }, true, &item);

    return result == FAT_NOT_FOUND || (result == FAT_OK && (item.key.object != object || item.key.kind != kind));
}

bool btrfs_can_write(struct FatVolume* volume) {
    struct Btrfs* drive = volume->other_data;
    const uint8_t* header = drive->header;

    if (!drive->is_checked || drive->sector_size != BLOCK_SIZE || (drive->uses & ~(uint64_t) USES_WRITABLE) != 0
        || (drive->uses & (USES_OLD | USES_SHORT_KEYS)) != (USES_OLD | USES_SHORT_KEYS)
        || (get64(header + CHANGES_PLACE) & ~(uint64_t) CHANGES_KNOWN) != 0
        || get64(header + 96) != 0 // Linux has to finish something first
        || (get64(header + 56) >> 32) != 0) { // a part of another drive, or being changed by a tool
        return false;
    }
    for (uint32_t i = 0; i < drive->num_chunks; i++) {
        if ((drive->chunks[i].kind & CHUNK_KINDS & ~(uint64_t) CHUNK_TWICE) != 0) {
            return false;
        }
    }

    // quotas, and when Linux was moving things
    return is_missing(volume, TREE_QUOTA, KIND_TREE, 0) && is_missing(volume, (uint64_t) -4, 248, 0) && is_missing(volume, (uint64_t) -8, KIND_TREE, 0);
}

// ---- Groups ----

static enum FatResult find_group_tree(struct FatVolume* volume, struct Root** root) {
    struct Btrfs* drive = volume->other_data;

    return btrfs_find_root(volume, get64(drive->header + CHANGES_PLACE) & HAS_GROUP_TREE ? TREE_GROUPS : TREE_SPACE, root);
}

static struct Group* find_group(const struct Btrfs* drive, uint64_t address) {
    uint32_t first = 0;
    uint32_t end = drive->num_chunks;

    while (first < end) {
        uint32_t middle = first + (end - first) / 2;
        struct Group* group = &drive->groups[middle];

        if (address < group->start) {
            end = middle;
        } else if (address - group->start >= group->length) {
            first = middle + 1;
        } else {
            return group;
        }
    }
    return NULL;
}

// The places on the drive with copies of the header are never used. Call a function with each
// part of a group that is there.
static void find_headers(const struct Chunk* chunk, struct Group* group, void (*function)(struct Group* group, uint64_t start, uint64_t size)) {
    static const uint64_t headers[] = { HEADER_PLACE, SECOND_HEADER, (uint64_t) 256 * 1024 * MEGABYTE };

    for (int copy = 0; copy < 2; copy++) {
        uint64_t start = chunk->places[copy];

        for (int i = 0; i < 3 && (copy == 0 || start != 0); i++) {
            if (headers[i] + CHUNK_PIECE > start && headers[i] < start + chunk->length) {
                uint64_t from = headers[i] > start ? headers[i] - start : 0;
                uint64_t to = headers[i] + CHUNK_PIECE - start;

                function(group, group->start + from, (to < chunk->length ? to : chunk->length) - from);
            }
        }
    }
}

static void count_header(struct Group* group, uint64_t start, uint64_t size) {
    (void) start;
    group->taken += size;
}

static void mark(struct Group* group, uint64_t address, uint64_t size, bool is_taken) {
    uint64_t block = (address - group->start) / BLOCK_SIZE;

    for (uint64_t i = 0; i < size / BLOCK_SIZE; i++, block++) {
        if (is_taken) {
            group->map[block / 8] |= 1 << block % 8;
        } else {
            group->map[block / 8] &= ~(1 << block % 8);
        }
    }
}

static void mark_header(struct Group* group, uint64_t start, uint64_t size) {
    mark(group, start, size, true);
}

static void set_group(struct Group* group, const struct Chunk* chunk, uint64_t used) {
    *group = (struct Group) { .start = chunk->start, .length = chunk->length, .kind = chunk->kind, .used = used, .taken = used, .longest = chunk->length / BLOCK_SIZE };
    find_headers(chunk, group, count_header);
}

// Make the map from what the drive had at the last commit. Everything that was taken since then
// is in groups that have one already, and what was freed since then must still stay.
static enum FatResult load_map(struct FatVolume* volume, struct Group* group) {
    struct Btrfs* drive = volume->other_data;
    struct Key key = { group->start, 0, 0 };
    struct Item item;
    enum FatResult result;

    if (group->map != NULL) {
        return FAT_OK;
    }
    group->map = memory_alloc((group->length / BLOCK_SIZE + MAP_WORD - 1) / MAP_WORD * (MAP_WORD / 8));
    if (group->map == NULL) {
        return FAT_DEVICE_ERROR;
    }
    while ((result = btrfs_find(volume, &drive->old_space, key, true, &item)) == FAT_OK && item.key.object < group->start + group->length) {
        if (item.key.kind == KIND_SPACE || item.key.kind == KIND_SPACE_NODE) {
            uint64_t size = item.key.kind == KIND_SPACE ? item.key.offset : drive->node_size;

            if (size > group->start + group->length - item.key.object || size % BLOCK_SIZE != 0 || item.key.object % BLOCK_SIZE != 0) {
                result = FAT_DAMAGED;
                break;
            }
            mark(group, item.key.object, size, true);
        }
        key = item.key; // the next one
        key.offset++;
        key.kind += key.offset == 0;
    }
    if (result != FAT_OK && result != FAT_NOT_FOUND) {
        memory_free(group->map);
        group->map = NULL;
        return result;
    }
    find_headers(&drive->chunks[group - drive->groups], group, mark_header);
    return FAT_OK;
}

enum FatResult btrfs_start_space(struct FatVolume* volume) {
    struct Btrfs* drive = volume->other_data;
    struct Root* space;
    struct Root* tree;
    struct Node* node;
    enum FatResult result = btrfs_find_root(volume, TREE_SPACE, &space);

    if (result == FAT_OK) {
        result = find_group_tree(volume, &tree);
    }
    if (result == FAT_OK) {
        result = btrfs_load_node(volume, drive->chunk_tree.address, drive->chunk_tree.changed, drive->chunk_tree.level, &node);
    }
    if (result != FAT_OK) {
        return result;
    }
    memcpy(drive->chunk_number, node->data + 64, 16);
    drive->old_space = *space;
    drive->groups = memory_alloc(drive->num_chunks * sizeof(*drive->groups));
    drive->space_item = memory_alloc(drive->node_size);
    drive->sums_item = memory_alloc(drive->node_size);
    drive->file_item = memory_alloc(drive->node_size);
    if (drive->groups == NULL || drive->space_item == NULL || drive->sums_item == NULL || drive->file_item == NULL) {
        return FAT_DEVICE_ERROR;
    }
    for (uint32_t i = 0; i < drive->num_chunks; i++) {
        const struct Chunk* chunk = &drive->chunks[i];
        struct Item item;

        result = btrfs_find_exact(volume, tree, (struct Key) { chunk->start, KIND_GROUP, chunk->length }, &item);
        if (result != FAT_OK || item.size < 24 || get64(item.data) > chunk->length || chunk->length % BLOCK_SIZE != 0) {
            return result == FAT_OK || result == FAT_NOT_FOUND ? FAT_DAMAGED : result;
        }
        set_group(&drive->groups[i], chunk, get64(item.data));
    }
    return FAT_OK;
}

void btrfs_end_space(struct Btrfs* drive) {
    for (uint32_t i = 0; drive->groups != NULL && i < drive->num_chunks; i++) {
        memory_free(drive->groups[i].map);
    }
    memory_free(drive->groups);
    memory_free(drive->uses_list);
    memory_free(drive->freed);
    memory_free(drive->space_item);
    memory_free(drive->sums_item);
    memory_free(drive->file_item);
    drive->groups = NULL;
    drive->uses_list = NULL;
    drive->freed = NULL;
    drive->space_item = NULL;
    drive->sums_item = NULL;
    drive->file_item = NULL;
    drive->num_uses = 0;
    drive->uses_room = 0;
    drive->num_freed = 0;
    drive->freed_room = 0;
}

uint64_t btrfs_room(const struct Btrfs* drive, uint64_t kind) {
    uint64_t room = 0;

    for (uint32_t i = 0; i < drive->num_chunks; i++) {
        const struct Group* group = &drive->groups[i];

        if (group->kind & kind) {
            room += group->taken < group->length ? group->length - group->taken : 0;
        }
    }
    return room;
}

static uint64_t find_kind(const struct Btrfs* drive, uint64_t kind) {
    for (uint32_t i = drive->num_chunks; i > 0; i--) { // the newest one
        if (drive->groups[i - 1].kind & kind) {
            return drive->groups[i - 1].kind;
        }
    }
    return kind;
}

uint64_t btrfs_all_room(const struct Btrfs* drive, uint64_t kind) {
    const uint8_t* device = drive->header + DEVICE_PLACE;
    uint64_t size = get64(device + 8);
    uint64_t used = get64(device + 16) + 2 * MEGABYTE;

    return btrfs_room(drive, kind) + (size > used ? size - used : 0) / (find_kind(drive, kind) & CHUNK_TWICE ? 2 : 1);
}

// ---- Taking space ----

static bool is_taken(const struct Group* group, uint64_t block) {
    return group->map[block / 8] >> block % 8 & 1;
}

static bool is_word(const struct Group* group, uint64_t block, uint64_t value) {
    return block % MAP_WORD == 0 && get64(group->map + block / 8) == value;
}

// Find so many free blocks next to each other, or else the most that there are.
static void find_run(const struct Group* group, uint64_t from, uint32_t wanted, uint32_t align, uint64_t* best, uint64_t* best_count) {
    uint64_t end = group->length / BLOCK_SIZE;

    *best_count = 0;
    for (uint64_t block = from; block < end && *best_count < wanted;) {
        if (is_word(group, block, UINT64_MAX)) {
            block += MAP_WORD;
            continue;
        }
        if (is_taken(group, block) || (group->start / BLOCK_SIZE + block) % align != 0) {
            block++;
            continue;
        }
        uint64_t last = block;
        while (last < end && last - block < wanted && !is_taken(group, last)) {
            last += is_word(group, last, 0) ? MAP_WORD : 1;
        }
        last = last < end ? last : end;
        last = last - block < wanted ? last : block + wanted;
        if (last - block > *best_count) {
            *best = block;
            *best_count = last - block;
        }
        block = last + 1;
    }
}

static void take(struct Group* group, uint64_t block, uint64_t count) {
    mark(group, group->start + block * BLOCK_SIZE, count * BLOCK_SIZE, true);
    group->taken += count * BLOCK_SIZE;
    group->next = block + count;
}

static enum FatResult find_space(struct FatVolume* volume, uint64_t kind, uint32_t wanted, uint32_t align, uint64_t* address) {
    struct Btrfs* drive = volume->other_data;
    uint32_t* last = &drive->last_group[kind == SPACE_FILES ? 0 : kind == SPACE_CHUNKS ? 1 : 2];

    for (uint32_t i = 0; i < drive->num_chunks; i++) {
        uint32_t number = (*last + i) % drive->num_chunks;
        struct Group* group = &drive->groups[number];
        uint64_t block = 0;
        uint64_t count;

        if (!(group->kind & kind) || group->length - group->taken < (uint64_t) wanted * BLOCK_SIZE || group->longest < wanted) {
            continue;
        }
        enum FatResult result = load_map(volume, group);
        if (result != FAT_OK) {
            return result;
        }
        find_run(group, group->next, wanted, align, &block, &count);
        if (count < wanted) {
            find_run(group, 0, wanted, align, &block, &count);
        }
        if (count >= wanted) {
            take(group, block, wanted);
            *address = group->start + block * BLOCK_SIZE;
            *last = number;
            return FAT_OK;
        }
        if (align == 1) {
            group->longest = count;
        }
    }
    return FAT_FULL;
}

enum FatResult btrfs_take_node(struct FatVolume* volume, uint64_t kind, uint64_t* address) {
    const struct Btrfs* drive = volume->other_data;
    uint32_t blocks = drive->node_size / BLOCK_SIZE;

    return find_space(volume, kind, blocks, blocks, address);
}

enum FatResult btrfs_take_blocks(struct FatVolume* volume, uint32_t wanted, uint64_t* address, uint32_t* count) {
    enum FatResult result;

    // it is better in one piece, but not if that isn't there
    for (*count = wanted; (result = find_space(volume, SPACE_FILES, *count, 1, address)) == FAT_FULL && *count > 1; *count = (*count + 1) / 2) {
    }
    return result;
}

static enum FatResult add_freed(struct Btrfs* drive, uint64_t address, uint64_t size) {
    if (drive->num_freed == drive->freed_room) {
        uint32_t room = drive->freed_room == 0 ? 256 : drive->freed_room * 2;
        struct Space* freed = memory_alloc(room * sizeof(*freed));

        if (freed == NULL) {
            return FAT_DEVICE_ERROR;
        }
        if (drive->num_freed > 0) {
            memcpy(freed, drive->freed, drive->num_freed * sizeof(*freed));
        }
        memory_free(drive->freed);
        drive->freed = freed;
        drive->freed_room = room;
    }
    drive->freed[drive->num_freed++] = (struct Space) { address, size };
    return FAT_OK;
}

void btrfs_free_freed(struct Btrfs* drive) {
    for (uint32_t i = 0; i < drive->num_freed; i++) {
        const struct Space* space = &drive->freed[i];
        struct Group* group = find_group(drive, space->address);

        if (group->map != NULL) {
            mark(group, space->address, space->size, false);
        }
        group->taken -= space->size;
        group->longest = group->length / BLOCK_SIZE;
    }
    drive->num_freed = 0;
}

// ---- New groups ----

// Find a part of the drive that no chunk uses.
static enum FatResult find_hole(struct FatVolume* volume, uint64_t size, uint64_t after, uint64_t* place) {
    struct Btrfs* drive = volume->other_data;
    const uint8_t* device = drive->header + DEVICE_PLACE;
    struct Key key = { get64(device), KIND_PART, 0 };
    struct Root* root;
    struct Item item;
    enum FatResult result = btrfs_find_root(volume, TREE_DEVICE, &root);

    *place = after;
    while (result == FAT_OK && (result = btrfs_find(volume, root, key, true, &item)) == FAT_OK) {
        if (item.key.object != key.object || item.key.kind != KIND_PART) {
            break;
        }
        if (item.size < 48) {
            return FAT_DAMAGED;
        }
        if (item.key.offset >= *place && item.key.offset - *place >= size) {
            return FAT_OK;
        }
        uint64_t end = (item.key.offset + get64(item.data + 24) + MEGABYTE - 1) / MEGABYTE * MEGABYTE;
        *place = end > *place ? end : *place;
        key.offset = item.key.offset + 1;
    }
    if (result != FAT_OK && result != FAT_NOT_FOUND) {
        return result;
    }
    return *place <= get64(device + 8) && get64(device + 8) - *place >= size ? FAT_OK : FAT_FULL;
}

static enum FatResult write_chunk(struct FatVolume* volume, struct Chunk chunk, int copies) {
    struct Btrfs* drive = volume->other_data;
    uint8_t* device = drive->header + DEVICE_PLACE;
    uint64_t number = get64(device);
    uint8_t item[48 + 2 * 32] = { 0 };
    uint8_t part[48] = { 0 };
    uint8_t group[24];
    struct Root* parts;
    struct Root* groups;
    enum FatResult result = btrfs_find_root(volume, TREE_DEVICE, &parts);

    if (result == FAT_OK) {
        result = find_group_tree(volume, &groups);
    }

    set64(item, chunk.length);
    set64(item + 8, TREE_SPACE);
    set64(item + 16, CHUNK_PIECE);
    set64(item + 24, chunk.kind);
    set32(item + 32, CHUNK_PIECE);
    set32(item + 36, CHUNK_PIECE);
    set32(item + 40, BLOCK_SIZE);
    set16(item + 44, copies);
    set16(item + 46, 1);
    set64(part, TREE_CHUNKS);
    set64(part + 8, CHUNKS);
    set64(part + 16, chunk.start);
    set64(part + 24, chunk.length);
    memcpy(part + 32, drive->chunk_number, 16);
    for (int i = 0; i < copies && result == FAT_OK; i++) {
        set64(item + 48 + i * 32, number);
        set64(item + 56 + i * 32, chunk.places[i]);
        memcpy(item + 64 + i * 32, device + 66, 16);
        result = btrfs_put(volume, parts, (struct Key) { number, KIND_PART, chunk.places[i] }, part, sizeof(part));
    }
    if (result == FAT_OK) {
        result = btrfs_put(volume, &drive->chunk_tree, (struct Key) { CHUNKS, KIND_CHUNK, chunk.start }, item, 48 + copies * 32);
    }
    if (result == FAT_OK) {
        set64(device + 16, get64(device + 16) + chunk.length * copies);
        result = btrfs_put(volume, &drive->chunk_tree, (struct Key) { 1, KIND_DEVICE, number }, device, DEVICE_SIZE);
    }
    if (result == FAT_OK) {
        set64(group, 0);
        set64(group + 8, CHUNKS);
        set64(group + 16, chunk.kind);
        result = btrfs_put(volume, groups, (struct Key) { chunk.start, KIND_GROUP, chunk.length }, group, sizeof(group));
    }

    // from now on, it can be used
    uint32_t count = drive->num_chunks;
    uint32_t used;
    struct Group* list = result == FAT_OK ? memory_alloc((count + 1) * sizeof(*list)) : NULL;
    if (result != FAT_OK || list == NULL) {
        return result != FAT_OK ? result : FAT_DEVICE_ERROR;
    }
    result = btrfs_add_chunk(drive, chunk.start, item, 48 + copies * 32, &used);
    if (result != FAT_OK) {
        memory_free(list);
        return result;
    }
    memcpy(list, drive->groups, count * sizeof(*list));
    memory_free(drive->groups);
    drive->groups = list;
    set_group(&list[count], &drive->chunks[count], 0); // it has the highest address
    list[count].is_changed = true; // so that it gets into the list of free space
    return FAT_OK;
}

enum FatResult btrfs_add_group(struct FatVolume* volume, uint64_t kind) {
    struct Btrfs* drive = volume->other_data;
    const struct Chunk* last = &drive->chunks[drive->num_chunks - 1];
    struct Chunk chunk = { .start = last->start + last->length, .kind = find_kind(drive, kind) };
    int copies = chunk.kind & CHUNK_TWICE ? 2 : 1;
    uint64_t size = kind == SPACE_NODES && drive->size < (uint64_t) 50 * 1024 * MEGABYTE ? 256 * MEGABYTE : 1024 * MEGABYTE;

    chunk.start = (chunk.start + MEGABYTE - 1) / MEGABYTE * MEGABYTE;
    size = size < drive->size / 10 ? size : drive->size / 10;
    for (size = size / MEGABYTE * MEGABYTE; size >= MEGABYTE; size = size / 2 / MEGABYTE * MEGABYTE) {
        enum FatResult result = find_hole(volume, size, MEGABYTE, &chunk.places[0]);

        if (result == FAT_OK && copies == 2) {
            result = find_hole(volume, size, chunk.places[0] + size, &chunk.places[1]);
        }
        if (result == FAT_OK) {
            chunk.length = size;
            return write_chunk(volume, chunk, copies);
        }
        if (result != FAT_FULL) {
            return result;
        }
    }
    return FAT_FULL;
}

// ---- Who uses something ----
// Each part of the drive has an item that says how often it is used. The first few users are
// listed in there, and others have items of their own.

enum FatResult btrfs_use(struct Btrfs* drive, struct Use use) {
    if (drive->num_uses == drive->uses_room) {
        uint32_t room = drive->uses_room == 0 ? 256 : drive->uses_room * 2;
        struct Use* list = memory_alloc(room * sizeof(*list));

        if (list == NULL) {
            return FAT_DEVICE_ERROR;
        }
        if (drive->num_uses > 0) {
            memcpy(list, drive->uses_list, drive->num_uses * sizeof(*list));
        }
        memory_free(drive->uses_list);
        drive->uses_list = list;
        drive->uses_room = room;
    }
    drive->uses_list[drive->num_uses++] = use;
    return FAT_OK;
}

static uint8_t kind_of(const struct Use* use) {
    if (use->is_node) {
        return use->parent != 0 ? KIND_USED_IN_NODE : KIND_USED_BY_TREE;
    }
    return use->parent != 0 ? KIND_USED_IN_LEAF : KIND_USED_BY_FILE;
}

// The size of a user in the list, with one byte for the kind. 0 if it isn't known.
static uint32_t user_size(uint8_t kind) {
    switch (kind) {
        case KIND_USED_BY_TREE: case KIND_USED_IN_NODE: return 9;
        case KIND_USED_BY_FILE: return 29;
        case KIND_USED_IN_LEAF: return 13;
        default: return 0;
    }
}

static uint64_t hash_file(const uint8_t* user) {
    uint64_t high = btrfs_crc(UINT32_MAX, user, 8);

    return high << 31 ^ btrfs_crc(UINT32_MAX, user + 8, 16);
}

// What users of the same kind are sorted by
static uint64_t order_of(uint8_t kind, const uint8_t* user) {
    return kind == KIND_USED_BY_FILE ? hash_file(user) : get64(user);
}

// Write a user without its kind.
static void write_user(const struct Use* use, uint8_t* user) {
    if (kind_of(use) == KIND_USED_BY_FILE) {
        set64(user, use->tree);
        set64(user + 8, use->file);
        set64(user + 16, use->offset);
        set32(user + 24, 1);
    } else {
        set64(user, use->parent != 0 ? use->parent : use->tree);
        set32(user + 8, 1); // only for leaves
    }
}

// Find a user in the list, or where it should be.
static enum FatResult find_user(const uint8_t* item, uint32_t size, uint32_t start, uint8_t kind, const uint8_t* user, uint32_t* place, bool* is_found) {
    uint32_t same = kind == KIND_USED_BY_FILE ? 24 : 8;
    uint64_t order = order_of(kind, user);

    *is_found = false;
    for (*place = start; *place < size; *place += user_size(item[*place])) {
        const uint8_t* here = item + *place;
        uint32_t length = user_size(here[0]);

        if (length == 0 || length > size - *place) {
            return FAT_DAMAGED;
        }
        if (here[0] == kind && memcmp(here + 1, user, same) == 0) {
            *is_found = true;
            return FAT_OK;
        }
        if (here[0] > kind || (here[0] == kind && order_of(kind, here + 1) < order)) {
            return FAT_OK;
        }
    }
    return FAT_OK;
}

// The same for users that have an item of their own.
static enum FatResult change_far_user(struct FatVolume* volume, struct Root* root, uint64_t address, uint8_t kind, const uint8_t* user, bool is_more, bool* is_found) {
    struct Key key = { address, kind, order_of(kind, user) };
    struct Item item;
    enum FatResult result;
    uint8_t data[28];

    while ((result = btrfs_find_exact(volume, root, key, &item)) == FAT_OK && kind == KIND_USED_BY_FILE
        && item.size == 28 && memcmp(item.data, user, 24) != 0) {
        key.offset++; // another one has the same hash
    }
    *is_found = result == FAT_OK;
    if (result != FAT_OK) {
        return result == FAT_NOT_FOUND ? FAT_OK : result;
    }

    uint32_t size = kind == KIND_USED_BY_FILE ? 28 : kind == KIND_USED_IN_LEAF ? 4 : 0;
    if (item.size != size || (size == 0 && is_more)) {
        return FAT_DAMAGED;
    }
    memcpy(data, item.data, size);
    uint32_t count = size > 0 ? get32(data + size - 4) : 1;
    count += is_more ? 1 : -1;
    if (count == 0) {
        return btrfs_remove(volume, root, key);
    }
    set32(data + size - 4, count);
    return btrfs_put(volume, root, key, data, size);
}

static enum FatResult add_far_user(struct FatVolume* volume, struct Root* root, uint64_t address, uint8_t kind, const uint8_t* user) {
    struct Key key = { address, kind, order_of(kind, user) };
    struct Item item;
    enum FatResult result;

    while ((result = btrfs_find_exact(volume, root, key, &item)) == FAT_OK) {
        key.offset++;
    }
    if (result != FAT_NOT_FOUND) {
        return result;
    }
    if (kind == KIND_USED_BY_FILE) {
        return btrfs_put(volume, root, key, user, 28);
    }
    return btrfs_put(volume, root, key, user + 8, kind == KIND_USED_IN_LEAF ? 4 : 0);
}

static enum FatResult find_space_item(struct FatVolume* volume, const struct Root* root, uint64_t address, bool is_node, uint64_t detail, struct Item* item) {
    const struct Btrfs* drive = volume->other_data;
    enum FatResult result = btrfs_find_exact(volume, root, (struct Key) { address, is_node ? KIND_SPACE_NODE : KIND_SPACE, detail }, item);

    if (result == FAT_NOT_FOUND && is_node) {
        result = btrfs_find_exact(volume, root, (struct Key) { address, KIND_SPACE, drive->node_size }, item);
    }
    if (result == FAT_OK && (item->size < (is_node && item->key.kind == KIND_SPACE ? SPACE_OLD_NODE : SPACE_ITEM) || item->size > drive->node_size / 2)) {
        return FAT_DAMAGED;
    }
    return result;
}

static enum FatResult remove_sums(struct FatVolume* volume, uint64_t address, uint64_t size);

static enum FatResult count_use(struct FatVolume* volume, const struct Use* use) {
    struct Btrfs* drive = volume->other_data;
    struct Group* group = find_group(drive, use->address);
    uint8_t* data = drive->space_item;
    uint8_t user[28];
    uint8_t kind = kind_of(use);
    struct Root* root;
    struct Item item;
    enum FatResult result = btrfs_find_root(volume, TREE_SPACE, &root);

    if (group == NULL || use->address - group->start + use->size > group->length) {
        return FAT_DAMAGED;
    }
    write_user(use, user);
    if (result == FAT_OK) {
        result = find_space_item(volume, root, use->address, use->is_node, use->is_node ? use->level : use->size, &item);
    }
    if (result == FAT_NOT_FOUND && use->is_more) {
        struct Key key = { use->address, use->is_node ? KIND_SPACE_NODE : KIND_SPACE, use->is_node ? use->level : use->size };

        set64(data, 1);
        set64(data + 8, drive->change);
        set64(data + 16, use->is_node ? 2 : 1);
        data[SPACE_ITEM] = kind;
        memcpy(data + SPACE_ITEM + 1, user, user_size(kind) - 1);
        group->used += use->size;
        group->is_changed = true;
        drive->used += use->size;
        return btrfs_put(volume, root, key, data, SPACE_ITEM + user_size(kind));
    }
    if (result != FAT_OK) {
        return result == FAT_NOT_FOUND ? FAT_DAMAGED : result;
    }

    struct Key key = item.key;
    uint32_t size = item.size;
    uint32_t place;
    bool is_found;
    memcpy(data, item.data, size);
    result = find_user(data, size, use->is_node && key.kind == KIND_SPACE ? SPACE_OLD_NODE : SPACE_ITEM, kind, user, &place, &is_found);
    if (result != FAT_OK) {
        return result;
    }
    if (is_found) {
        uint8_t* count = data + place + user_size(kind) - 4;
        uint32_t left = use->is_node ? 1 : get32(count);

        if (use->is_node && use->is_more) {
            return FAT_DAMAGED; // nothing can use a node twice
        }
        left += use->is_more ? 1 : -1;
        if (left > 0) {
            set32(count, left);
        } else {
            memmove(data + place, data + place + user_size(kind), size - place - user_size(kind));
            size -= user_size(kind);
        }
    } else {
        result = change_far_user(volume, root, use->address, kind, user, use->is_more, &is_found);
        if (result != FAT_OK || (!is_found && !use->is_more)) {
            return result != FAT_OK ? result : FAT_DAMAGED;
        }
        if (!is_found && size + user_size(kind) < (drive->node_size - NODE_HEADER) / 16 - ITEM_SIZE) {
            memmove(data + place + user_size(kind), data + place, size - place);
            data[place] = kind;
            memcpy(data + place + 1, user, user_size(kind) - 1);
            size += user_size(kind);
        } else if (!is_found) {
            result = add_far_user(volume, root, use->address, kind, user);
            if (result != FAT_OK) {
                return result;
            }
        }
    }

    set64(data, get64(data) + (use->is_more ? 1 : -1));
    if (get64(data) > 0) {
        return btrfs_put(volume, root, key, data, size);
    }

    // nobody uses it any more
    if (group->used < use->size) {
        return FAT_DAMAGED;
    }
    group->used -= use->size;
    group->is_changed = true;
    drive->used -= use->size;
    result = btrfs_remove(volume, root, key);
    if (result == FAT_OK && !use->is_node) {
        result = remove_sums(volume, use->address, use->size);
    }
    return result == FAT_OK ? add_freed(drive, use->address, use->size) : result;
}

// Counting changes trees, which uses other nodes. But each node moves only once.
enum FatResult btrfs_count_uses(struct FatVolume* volume) {
    struct Btrfs* drive = volume->other_data;

    for (uint32_t i = 0; i < drive->num_uses; i++) {
        struct Use use = drive->uses_list[i];
        enum FatResult result = count_use(volume, &use);

        if (result != FAT_OK) {
            return result;
        }
    }
    drive->num_uses = 0;
    return FAT_OK;
}

enum FatResult btrfs_find_uses(struct FatVolume* volume, uint64_t address, uint32_t level, uint64_t* count, bool* is_by_node) {
    struct Root* root;
    struct Item item;
    enum FatResult result = btrfs_find_root(volume, TREE_SPACE, &root);

    if (result == FAT_OK) {
        result = find_space_item(volume, root, address, true, level, &item);
    }
    if (result == FAT_OK) {
        *count = get64(item.data);
        *is_by_node = get64(item.data + 16) & BY_NODE;
    }
    return result == FAT_NOT_FOUND ? FAT_DAMAGED : result;
}

enum FatResult btrfs_set_by_node(struct FatVolume* volume, uint64_t address, uint32_t level) {
    struct Btrfs* drive = volume->other_data;
    struct Root* root;
    struct Item item;
    enum FatResult result = btrfs_find_root(volume, TREE_SPACE, &root);

    if (result == FAT_OK) {
        result = find_space_item(volume, root, address, true, level, &item);
    }
    if (result != FAT_OK) {
        return result == FAT_NOT_FOUND ? FAT_DAMAGED : result;
    }
    memcpy(drive->space_item, item.data, item.size);
    set64(drive->space_item + 16, get64(drive->space_item + 16) | BY_NODE);
    return btrfs_put(volume, root, item.key, drive->space_item, item.size);
}

// ---- The list of free space ----
// Folf-OS doesn't need it, but Linux does. For each group it has all parts that are free, or a
// map if there are too many.

static void free_header(struct Group* group, uint64_t start, uint64_t size) {
    mark(group, start, size, false); // Linux has these in its list
}

// Find the next part that is free, in blocks.
static bool find_free(const struct Group* group, uint64_t* block, uint64_t* count) {
    uint64_t end = group->length / BLOCK_SIZE;

    while (*block < end && is_taken(group, *block)) {
        *block += is_word(group, *block, UINT64_MAX) ? MAP_WORD : 1;
    }
    uint64_t last = *block;
    while (last < end && !is_taken(group, last)) {
        last += is_word(group, last, 0) ? MAP_WORD : 1;
    }
    *count = (last < end ? last : end) - *block;
    return *block < end;
}

// Replace the parts in the list that are different.
static enum FatResult save_free_parts(struct FatVolume* volume, struct Root* root, const struct Group* group, bool has_parts) {
    struct Key key = { group->start, KIND_FREE, 0 };
    uint64_t block = 0;
    uint64_t count;
    struct Item item;

    while (true) {
        bool is_wanted = has_parts && find_free(group, &block, &count);
        struct Key wanted = { group->start + block * BLOCK_SIZE, KIND_FREE, is_wanted ? count * BLOCK_SIZE : 0 };
        enum FatResult result = btrfs_find(volume, root, key, true, &item);
        bool is_there = result == FAT_OK && item.key.object < group->start + group->length;

        if (result != FAT_OK && result != FAT_NOT_FOUND) {
            return result;
        }
        if (!is_there && !is_wanted) {
            return FAT_OK;
        }
        if (is_there && item.key.kind != KIND_FREE) {
            return FAT_DAMAGED;
        }
        int order = !is_there ? 1 : !is_wanted ? -1 : btrfs_compare(item.key, wanted);
        if (order <= 0) {
            key = item.key;
            result = order < 0 ? btrfs_remove(volume, root, key) : FAT_OK;
            key.offset++;
        } else {
            result = btrfs_put(volume, root, wanted, "", 0);
            key = wanted;
            key.offset++;
        }
        if (result != FAT_OK) {
            return result;
        }
        block += order >= 0 ? count : 0;
    }
}

static enum FatResult save_free_map(struct FatVolume* volume, struct Root* root, const struct Group* group) {
    enum FatResult result = FAT_OK;

    for (uint64_t start = 0; start < group->length && result == FAT_OK; start += MAP_ITEM_SIZE) {
        uint64_t length = group->length - start < MAP_ITEM_SIZE ? group->length - start : MAP_ITEM_SIZE;
        struct Key key = { group->start + start, KIND_FREE_MAP, length };
        uint32_t size = (length / BLOCK_SIZE + 7) / 8;
        uint8_t data[MAP_ITEM] = { 0 };
        struct Item item;

        for (uint64_t i = 0; i < length / BLOCK_SIZE; i++) {
            data[i / 8] |= !is_taken(group, start / BLOCK_SIZE + i) << i % 8;
        }
        result = btrfs_find_exact(volume, root, key, &item);
        if (result == FAT_NOT_FOUND || (result == FAT_OK && (item.size != size || memcmp(item.data, data, size) != 0))) {
            result = btrfs_put(volume, root, key, data, size);
        }
    }
    return result;
}

static enum FatResult save_free(struct FatVolume* volume, struct Group* group) {
    struct Btrfs* drive = volume->other_data;
    struct Key key = { group->start, KIND_FREE_START, group->length };
    struct Group after = *group; // the commit
    uint32_t map_size = (group->length / BLOCK_SIZE + MAP_WORD - 1) / MAP_WORD * (MAP_WORD / 8);
    uint64_t most = (group->length + MAP_ITEM_SIZE - 1) / MAP_ITEM_SIZE * (ITEM_SIZE + MAP_ITEM) / ITEM_SIZE;
    uint32_t num_parts = 0;
    bool has_map = false;
    uint8_t data[8];
    struct Root* root;
    struct Item item;
    enum FatResult result = btrfs_find_root(volume, TREE_FREE, &root);

    if (result == FAT_OK) {
        result = load_map(volume, group);
    }
    if (result == FAT_OK) {
        result = btrfs_find_exact(volume, root, key, &item);
        has_map = result == FAT_OK && item.size == sizeof(data) && (get32(item.data + 4) & 1);
        result = result == FAT_NOT_FOUND ? FAT_OK : result;
    }
    if (result != FAT_OK) {
        return result;
    }
    after.map = memory_alloc(map_size);
    if (after.map == NULL) {
        return FAT_DEVICE_ERROR;
    }
    memcpy(after.map, group->map, map_size);
    for (uint32_t i = 0; i < drive->num_freed; i++) {
        const struct Space* space = &drive->freed[i];

        if (space->address >= group->start && space->address - group->start < group->length) {
            mark(&after, space->address, space->size, false);
        }
    }
    const struct Chunk* chunk = &drive->chunks[group - drive->groups];
    find_headers(chunk, &after, free_header);

    uint64_t count;
    for (uint64_t block = 0; find_free(&after, &block, &count); block += count) {
        num_parts++;
    }
    if (!has_map) {
        has_map = num_parts > most;
        result = save_free_parts(volume, root, &after, !has_map);
    }
    if (has_map && result == FAT_OK) {
        result = save_free_map(volume, root, &after);
    }
    set32(data, num_parts);
    set32(data + 4, has_map);
    if (result == FAT_OK) {
        result = btrfs_find_exact(volume, root, key, &item);
    }
    if (result == FAT_NOT_FOUND || (result == FAT_OK && (item.size != sizeof(data) || memcmp(item.data, data, sizeof(data)) != 0))) {
        result = btrfs_put(volume, root, key, data, sizeof(data));
    }
    memory_free(after.map);
    return result;
}

bool btrfs_has_free_tree(const struct Btrfs* drive) {
    uint64_t both = HAS_FREE_TREE | FREE_TREE_IS_RIGHT;

    return (get64(drive->header + CHANGES_PLACE) & both) == both;
}

enum FatResult btrfs_save_groups(struct FatVolume* volume, bool* is_done) {
    struct Btrfs* drive = volume->other_data;
    struct Root* root;
    enum FatResult result = find_group_tree(volume, &root);

    *is_done = true;
    for (uint32_t i = 0; i < drive->num_chunks && result == FAT_OK; i++) {
        struct Group* group = &drive->groups[i];
        uint8_t data[24];

        if (group->is_changed) {
            group->is_changed = false;
            *is_done = false;
            set64(data, group->used);
            set64(data + 8, CHUNKS);
            set64(data + 16, group->kind);
            result = btrfs_put(volume, root, (struct Key) { group->start, KIND_GROUP, group->length }, data, sizeof(data));
            if (result == FAT_OK && btrfs_has_free_tree(drive)) {
                result = save_free(volume, group);
            }
        }
    }
    return result;
}

// ---- Checksums of files ----
// An item has those for many blocks next to each other.

enum FatResult btrfs_add_sums(struct FatVolume* volume, uint64_t address, const uint8_t* data, uint32_t count) {
    struct Btrfs* drive = volume->other_data;
    struct Root* root;
    struct Item item;
    enum FatResult result = btrfs_find_root(volume, TREE_SUMS, &root);

    while (count > 0 && result == FAT_OK) {
        struct Key key = { SUMS, KIND_SUMS, address };
        uint32_t before = 0;

        // go on with the one before
        result = btrfs_find(volume, root, key, false, &item);
        if (result == FAT_OK && item.key.object == SUMS && item.key.kind == KIND_SUMS && item.size / 4 < MOST_SUMS
            && item.key.offset + (uint64_t) item.size / 4 * BLOCK_SIZE == address) {
            key = item.key;
            before = item.size / 4;
            memcpy(drive->sums_item, item.data, item.size);
        } else if (result != FAT_OK && result != FAT_NOT_FOUND) {
            return result;
        }

        uint32_t most = (drive->node_size - NODE_HEADER) / 2 / 4;
        uint32_t now = (most < MOST_SUMS ? most : MOST_SUMS);
        if (before >= now) {
            key.offset = address;
            before = 0;
        }
        now = now - before < count ? now - before : count;
        for (uint32_t i = 0; i < now; i++) {
            set32(drive->sums_item + (before + i) * 4, ~btrfs_crc(UINT32_MAX, data + i * BLOCK_SIZE, BLOCK_SIZE));
        }
        result = btrfs_put(volume, root, key, drive->sums_item, (before + now) * 4);
        address += (uint64_t) now * BLOCK_SIZE;
        data += now * BLOCK_SIZE;
        count -= now;
    }
    return result;
}

static enum FatResult remove_sums(struct FatVolume* volume, uint64_t address, uint64_t size) {
    struct Btrfs* drive = volume->other_data;
    struct Root* root;
    struct Item item;
    enum FatResult result = btrfs_find_root(volume, TREE_SUMS, &root);

    while (result == FAT_OK) {
        result = btrfs_find(volume, root, (struct Key) { SUMS, KIND_SUMS, address + size - 1 }, false, &item);
        if (result != FAT_OK || item.key.object != SUMS || item.key.kind != KIND_SUMS) {
            return result == FAT_NOT_FOUND ? FAT_OK : result;
        }
        uint64_t start = item.key.offset;
        uint32_t bytes = item.size;
        uint64_t end = start + (uint64_t) bytes / 4 * BLOCK_SIZE;
        if (end <= address) {
            return FAT_OK;
        }
        if (bytes > drive->node_size) {
            return FAT_DAMAGED;
        }

        // keep what is for blocks before and after
        memcpy(drive->sums_item, item.data, bytes);
        uint32_t before = start < address ? (address - start) / BLOCK_SIZE * 4 : 0;
        uint32_t after = end > address + size ? (end - address - size) / BLOCK_SIZE * 4 : 0;
        result = before > 0 ? btrfs_put(volume, root, item.key, drive->sums_item, before) : btrfs_remove(volume, root, item.key);
        if (result == FAT_OK && after > 0) {
            result = btrfs_put(volume, root, (struct Key) { SUMS, KIND_SUMS, address + size }, drive->sums_item + bytes - after, after);
        }
    }
    return result;
}
