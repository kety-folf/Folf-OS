#include "btrfs_parts.h"
#include "file_date.h"
#include "memory.h"
#include "string.h"
#include "unpack.h"

#include <stddef.h>

// Reads Btrfs (the others change it, see btrfs_parts.h), a newer file system of Linux. Everything is in trees, sorted by a key of three
// numbers: which file, what kind of thing, and for example the position in the file. Places are
// in an address space of their own, and "chunks" say where that is on the drive.
//
// A drive can have several "subvolumes", each with its own tree and numbers for files. They are
// shown as folders. So a FatPlace has both: the tree in the upper 24 bits, then the file.

#define HEADER_START 72 // the numbers of the drive are in there
#define USES_KNOWN 0x10FFF
#define CHECK_CRC32C 0
#define MOST_PACKED (128 * 1024)

struct Key btrfs_read_key(const uint8_t* data) {
    return (struct Key) { get64(data), data[8], get64(data + 9) };
}

void btrfs_write_key(uint8_t* data, struct Key key) {
    set64(data, key.object);
    data[8] = key.kind;
    set64(data + 9, key.offset);
}

int btrfs_compare(struct Key a, struct Key b) {
    if (a.object != b.object) {
        return a.object < b.object ? -1 : 1;
    }
    if (a.kind != b.kind) {
        return a.kind < b.kind ? -1 : 1;
    }
    return a.offset == b.offset ? 0 : a.offset < b.offset ? -1 : 1;
}

// ---- Chunks ----

// A chunk in the header or the tree. Used says how long it is.
enum FatResult btrfs_add_chunk(struct Btrfs* drive, uint64_t start, const uint8_t* data, uint32_t size, uint32_t* used) {
    if (size < 80) {
        return FAT_DAMAGED;
    }
    uint64_t length = get64(data);
    uint64_t kind = get64(data + 24) & CHUNK_KINDS;
    uint32_t count = get16(data + 44);

    *used = 48 + count * 32;
    if (count == 0 || *used > size || length == 0 || start + length < start) {
        return FAT_DAMAGED;
    }
    if (count > 1 && (kind != CHUNK_TWICE || count > 2)) {
        return FAT_CANT_READ;
    }

    uint32_t place = 0;
    while (place < drive->num_chunks && drive->chunks[place].start < start) {
        place++;
    }
    if (place < drive->num_chunks && drive->chunks[place].start == start) {
        return FAT_OK; // those in the header are also in the tree
    }
    if (drive->num_chunks == drive->room) {
        uint32_t room = drive->room == 0 ? 64 : drive->room * 2;
        struct Chunk* chunks = memory_alloc(room * sizeof(*chunks));

        if (chunks == NULL) {
            return FAT_DEVICE_ERROR;
        }
        if (drive->num_chunks > 0) {
            memcpy(chunks, drive->chunks, drive->num_chunks * sizeof(*chunks));
        }
        memory_free(drive->chunks);
        drive->chunks = chunks;
        drive->room = room;
    }
    memmove(drive->chunks + place + 1, drive->chunks + place, (drive->num_chunks - place) * sizeof(*drive->chunks));
    drive->chunks[place] = (struct Chunk) { start, length, { get64(data + 56), count > 1 ? get64(data + 88) : 0 }, get64(data + 24) };
    drive->num_chunks++;
    return FAT_OK;
}

// Find where an address is on the drive, and how much comes after it there.
bool btrfs_find_place(const struct Btrfs* drive, uint64_t address, int copy, uint64_t* place, uint64_t* length) {
    uint32_t first = 0;
    uint32_t end = drive->num_chunks;

    while (first < end) {
        uint32_t middle = first + (end - first) / 2;
        const struct Chunk* chunk = &drive->chunks[middle];

        if (address < chunk->start) {
            end = middle;
        } else if (address - chunk->start >= chunk->length) {
            first = middle + 1;
        } else {
            *place = chunk->places[copy] + (address - chunk->start);
            *length = chunk->length - (address - chunk->start);
            return chunk->places[copy] != 0;
        }
    }
    return false;
}

static enum FatResult read_address(struct FatVolume* volume, uint64_t address, uint32_t size, int copy, uint8_t* to) {
    uint64_t place, length;

    if (!btrfs_find_place(volume->other_data, address, copy, &place, &length) || length < size) {
        return FAT_DAMAGED;
    }
    return other_read_bytes(volume, place, size, to);
}

// ---- Trees ----

static bool is_good_node(const struct Btrfs* drive, const uint8_t* data, uint64_t address, uint64_t changed, uint32_t level) {
    uint32_t count = get32(data + 96);

    return get64(data + 48) == address && get64(data + 80) == changed && data[100] == level
        && count <= (drive->node_size - NODE_HEADER) / (level == 0 ? ITEM_SIZE : LINK_SIZE)
        && (!drive->is_checked || ~crc32c(UINT32_MAX, data + 32, drive->node_size - 32) == get32(data));
}

static void leave_list(struct NodeList* list, struct Node* node) {
    *(node->before != NULL ? &node->before->after : &list->first) = node->after;
    *(node->after != NULL ? &node->after->before : &list->last) = node->before;
    node->before = NULL;
    node->after = NULL;
    list->count--;
}

static void join_list(struct NodeList* list, struct Node* node) {
    node->after = list->first;
    *(list->first != NULL ? &list->first->before : &list->last) = node;
    list->first = node;
    list->count++;
}

static struct Node** find_bucket(struct Btrfs* drive, uint64_t address) {
    return &drive->buckets[address / BLOCK_SIZE % NUM_BUCKETS];
}

static struct Node* find_node(struct Btrfs* drive, uint64_t address) {
    struct Node* node = *find_bucket(drive, address);

    while (node != NULL && node->address != address) {
        node = node->next;
    }
    return node;
}

void btrfs_forget_node(struct Btrfs* drive, struct Node* node) {
    struct Node** place = find_bucket(drive, node->address);

    while (*place != node) {
        place = &(*place)->next;
    }
    *place = node->next;
    leave_list(node->is_new ? &drive->changed : &drive->clean, node);
    memory_free(node->data);
    memory_free(node);
}

// Only so many stay in memory: the ones that were used last.
static void forget_old_nodes(struct Btrfs* drive) {
    struct Node* node = drive->clean.last;

    while (node != NULL && drive->clean.count > MOST_CLEAN) {
        struct Node* next = node->before;

        if (node->users == 0) {
            btrfs_forget_node(drive, node);
        }
        node = next;
    }
}

struct Node* btrfs_new_node(struct Btrfs* drive, uint64_t address, uint64_t changed, bool is_new) {
    struct Node* node = find_node(drive, address);

    if (node != NULL && (node->is_new || node->users > 0)) {
        return NULL; // the drive said that this place is free, but it isn't
    }
    if (node != NULL) {
        btrfs_forget_node(drive, node); // what was there before
    }
    forget_old_nodes(drive);
    node = memory_alloc(sizeof(*node));
    uint8_t* data = memory_alloc(drive->node_size);
    if (node == NULL || data == NULL) {
        memory_free(node);
        memory_free(data);
        return NULL;
    }
    node->address = address;
    node->changed = changed;
    node->is_new = is_new;
    node->data = data;
    node->next = *find_bucket(drive, address);
    *find_bucket(drive, address) = node;
    join_list(is_new ? &drive->changed : &drive->clean, node);
    return node;
}

void btrfs_node_is_saved(struct Btrfs* drive, struct Node* node) {
    leave_list(&drive->changed, node);
    node->is_new = false;
    join_list(&drive->clean, node);
    forget_old_nodes(drive);
}

enum FatResult btrfs_load_node(struct FatVolume* volume, uint64_t address, uint64_t changed, uint32_t level, struct Node** found) {
    struct Btrfs* drive = volume->other_data;
    struct Node* node = find_node(drive, address);
    enum FatResult result = FAT_DAMAGED;

    if (node != NULL && node->changed == changed && node->data[100] == level) {
        if (!node->is_new && drive->clean.first != node) {
            leave_list(&drive->clean, node);
            join_list(&drive->clean, node);
        }
        *found = node;
        return FAT_OK;
    }
    if (node != NULL && (node->is_new || node->users > 0)) {
        return FAT_DAMAGED;
    }

    node = btrfs_new_node(drive, address, changed, false);
    if (node == NULL) {
        return FAT_DEVICE_ERROR;
    }
    for (int copy = 0; copy < 2; copy++) {
        enum FatResult problem = read_address(volume, address, drive->node_size, copy, node->data);

        if (problem == FAT_OK && is_good_node(drive, node->data, address, changed, level)) {
            *found = node;
            return FAT_OK;
        }
        if (problem == FAT_DEVICE_ERROR) {
            result = problem;
        }
    }
    btrfs_forget_node(drive, node);
    return result;
}

// How many keys in a node are not after this one
uint32_t btrfs_count_until(const uint8_t* node, uint32_t size, struct Key key) {
    uint32_t first = 0;
    uint32_t end = get32(node + 96);

    while (first < end) {
        uint32_t middle = first + (end - first) / 2;

        if (btrfs_compare(btrfs_read_key(node + NODE_HEADER + middle * size), key) <= 0) {
            first = middle + 1;
        } else {
            end = middle;
        }
    }
    return first;
}

// Find the last item that isn't after the key, or the first one that isn't before it.
enum FatResult btrfs_find(struct FatVolume* volume, const struct Root* root, struct Key key, bool is_after, struct Item* item) {
    struct Btrfs* drive = volume->other_data;
    uint64_t address = root->address;
    uint64_t changed = root->changed;
    uint32_t level = root->level;
    uint64_t next_address = 0; // the branch after the one we are in
    uint64_t next_changed = 0;
    uint32_t next_level = 0;

    while (true) {
        struct Node* loaded;
        enum FatResult result = btrfs_load_node(volume, address, changed, level, &loaded);

        if (result != FAT_OK) {
            return result;
        }
        const uint8_t* node = loaded->data;
        uint32_t count = get32(node + 96);
        uint32_t place = btrfs_count_until(node, level == 0 ? ITEM_SIZE : LINK_SIZE, key);

        if (level > 0) {
            if (place < count) {
                const uint8_t* next = node + NODE_HEADER + place * LINK_SIZE;

                next_address = get64(next + KEY_SIZE);
                next_changed = get64(next + KEY_SIZE + 8);
                next_level = level - 1;
            }
            if (place == 0 && !is_after) {
                return FAT_NOT_FOUND;
            }
            const uint8_t* link = node + NODE_HEADER + (place > 0 ? place - 1 : 0) * LINK_SIZE;
            if (count == 0) {
                return FAT_DAMAGED;
            }
            address = get64(link + KEY_SIZE);
            changed = get64(link + KEY_SIZE + 8);
            level--;
            continue;
        }

        // here, place is after the last one that is fine for !is_after
        bool is_exact = place > 0 && btrfs_compare(btrfs_read_key(node + NODE_HEADER + (place - 1) * ITEM_SIZE), key) == 0;
        if (!is_after || is_exact) {
            if (place == 0) {
                return FAT_NOT_FOUND;
            }
            place--;
        } else if (place == count) {
            if (next_address == 0) {
                return FAT_NOT_FOUND;
            }
            address = next_address;
            changed = next_changed;
            level = next_level;
            next_address = 0;
            continue;
        }

        const uint8_t* found = node + NODE_HEADER + place * ITEM_SIZE;
        uint32_t offset = get32(found + KEY_SIZE);
        item->key = btrfs_read_key(found);
        item->size = get32(found + KEY_SIZE + 4);
        if (offset > drive->node_size - NODE_HEADER || item->size > drive->node_size - NODE_HEADER - offset) {
            return FAT_DAMAGED;
        }
        item->data = node + NODE_HEADER + offset;
        return FAT_OK;
    }
}

enum FatResult btrfs_find_exact(struct FatVolume* volume, const struct Root* root, struct Key key, struct Item* item) {
    enum FatResult result = btrfs_find(volume, root, key, true, item);

    return result == FAT_OK && btrfs_compare(item->key, key) != 0 ? FAT_NOT_FOUND : result;
}

// Find a tree that isn't in the header.
enum FatResult btrfs_find_root(struct FatVolume* volume, uint64_t tree, struct Root** found) {
    struct Btrfs* drive = volume->other_data;
    struct Item item;

    for (struct Root* root = drive->roots; root != NULL; root = root->next) {
        if (root->tree == tree) {
            *found = root;
            return FAT_OK;
        }
    }
    enum FatResult result = btrfs_find(volume, &drive->trees, (struct Key) { tree, KIND_TREE, 0 }, true, &item);
    if (result != FAT_OK) {
        return result == FAT_NOT_FOUND ? FAT_DAMAGED : result;
    }
    if (item.key.object != tree || item.key.kind != KIND_TREE || item.size < OLD_ROOT_SIZE || item.data[238] >= MOST_LEVELS) {
        return FAT_DAMAGED;
    }
    struct Root* root = memory_alloc(sizeof(*root));
    if (root == NULL) {
        return FAT_DEVICE_ERROR;
    }
    *root = (struct Root) {
        .next = drive->roots,
        .tree = tree,
        .address = get64(item.data + 176),
        .changed = get64(item.data + 160),
        .level = item.data[238],
        .item_size = item.size < ROOT_SIZE ? item.size : ROOT_SIZE,
        .item_offset = item.key.offset,
        .is_fixed = (item.data[208] & 1) != 0 || get32(item.data + 216) == 0,
    };
    memcpy(root->item, item.data, root->item_size);
    drive->roots = root;
    *found = root;
    return FAT_OK;
}

// ---- Files ----

enum FatResult btrfs_find_file(struct FatVolume* volume, FatPlace place, struct Root** root, struct Item* item) {
    enum FatResult result = btrfs_find_root(volume, tree_of(place), root);

    if (result == FAT_OK) {
        result = btrfs_find_exact(volume, *root, (struct Key) { file_of(place), KIND_FILE, 0 }, item);
    }
    if (result == FAT_NOT_FOUND || (result == FAT_OK && item->size < FILE_SIZE)) {
        return FAT_DAMAGED;
    }
    return result;
}

// LZO has no sizes of its own, so Btrfs adds them: for everything, and for each 4 KB. These
// never cross the end of a sector.
static bool unpack_lzo_parts(const struct Btrfs* drive, const uint8_t* data, uint32_t size, uint8_t* to, uint32_t to_size, size_t* done) {
    uint32_t position = 4;
    uint32_t end = size >= 4 ? get32(data) : 0;

    *done = 0;
    if (end < 4 || end > size) {
        return false;
    }
    while (position < end && *done < to_size) {
        uint32_t left = drive->sector_size - position % drive->sector_size;
        size_t unpacked;

        if (left < 4) {
            position += left;
        }
        if (position > end || end - position < 4) {
            return false;
        }
        uint32_t length = get32(data + position);
        position += 4;
        if (length > end - position) {
            return false;
        }
        uint32_t most = to_size - *done < drive->sector_size ? to_size - *done : drive->sector_size;
        if (!unpack_lzo(data + position, length, to + *done, most, &unpacked)) {
            return false;
        }
        position += length;
        *done += unpacked;
        if (unpacked < most) {
            break;
        }
    }
    return true;
}

static enum FatResult unpack_part(struct Btrfs* drive, int way, const uint8_t* data, uint32_t size) {
    size_t done = 0;
    bool worked;

    switch (way) {
        case 1: worked = unpack_zlib(data, size, drive->unpacked, MOST_PACKED, &done); break;
        case 2: worked = unpack_lzo_parts(drive, data, size, drive->unpacked, MOST_PACKED, &done); break;
        case 3: worked = unpack_zstd(data, size, drive->unpacked, MOST_PACKED, &done); break;
        default: return FAT_CANT_READ;
    }
    memset(drive->unpacked + done, 0, MOST_PACKED - done);
    return worked ? FAT_OK : FAT_DAMAGED;
}

// A part of a file: inside is the position in it.
static enum FatResult find_in_part(struct FatVolume* volume, FatPlace file, const struct Item* item, uint64_t inside, struct OtherPiece* piece) {
    struct Btrfs* drive = volume->other_data;
    const uint8_t* data = item->data;
    bool is_inside = data[20] == DATA_INSIDE;
    uint64_t real_size = get64(data + 8);
    int way = data[16];

    if (data[17] != 0 || get16(data + 18) != 0) {
        return FAT_CANT_READ;
    }
    if (is_inside) {
        uint32_t size = item->size - DATA_HEADER;

        piece->length = real_size - inside;
        if (way == 0) {
            piece->data = data + DATA_HEADER + inside;
            return real_size <= size ? FAT_OK : FAT_DAMAGED;
        }
        if (real_size > MOST_PACKED) {
            return FAT_DAMAGED;
        }
        if (!drive->is_unpacked || drive->unpacked_address != 0 || drive->unpacked_file != file) {
            drive->is_unpacked = false;
            enum FatResult result = unpack_part(drive, way, data + DATA_HEADER, size);
            if (result != FAT_OK) {
                return result;
            }
            drive->is_unpacked = true;
            drive->unpacked_address = 0;
            drive->unpacked_file = file;
        }
        piece->data = drive->unpacked + inside;
        return FAT_OK;
    }

    uint64_t address = get64(data + 21);
    uint64_t packed_size = get64(data + 29);
    uint64_t start = get64(data + 37) + inside; // files can share parts of something bigger

    piece->length = get64(data + 45) - inside;
    if (address == 0 || data[20] != DATA_NORMAL) {
        return FAT_OK; // space that has nothing in it
    }
    if (way == 0) {
        uint64_t length;

        if (!btrfs_find_place(drive, address + start, 0, &piece->place, &length)) {
            return FAT_DAMAGED;
        }
        piece->length = piece->length < length ? piece->length : length;
        return FAT_OK;
    }

    if (real_size > MOST_PACKED || packed_size > MOST_PACKED || start >= real_size || piece->length > real_size - start) {
        return FAT_DAMAGED;
    }
    if (!drive->is_unpacked || drive->unpacked_address != address) {
        drive->is_unpacked = false;
        enum FatResult result = read_address(volume, address, packed_size, 0, drive->packed);
        if (result == FAT_OK) {
            result = unpack_part(drive, way, drive->packed, packed_size);
        }
        if (result != FAT_OK) {
            return result;
        }
        drive->is_unpacked = true;
        drive->unpacked_address = address;
    }
    piece->data = drive->unpacked + start;
    return FAT_OK;
}

static enum FatResult btrfs_find_piece(struct FatVolume* volume, FatPlace file, uint64_t position, struct OtherPiece* piece) {
    struct Btrfs* drive = volume->other_data;
    struct Root* root;
    struct Item item;
    enum FatResult result = btrfs_find_root(volume, tree_of(file), &root);

    if (result == FAT_OK && drive->file != file) {
        result = btrfs_find_file(volume, file, &root, &item);
        if (result == FAT_OK) {
            drive->file = file;
            drive->file_size = get64(item.data + 16);
        }
    }
    if (result != FAT_OK) {
        return result;
    }
    piece->length = UINT64_MAX;
    if (position >= drive->file_size) {
        return FAT_OK;
    }

    struct Key key = { file_of(file), KIND_DATA, position };
    result = btrfs_find(volume, root, key, false, &item);
    if (result == FAT_OK && item.key.object == key.object && item.key.kind == KIND_DATA) {
        uint64_t inside = position - item.key.offset;

        if (item.size < DATA_HEADER || (item.data[20] != DATA_INSIDE && item.size < DATA_SIZE)) {
            return FAT_DAMAGED;
        }
        if (inside < get64(item.data + (item.data[20] == DATA_INSIDE ? 8 : 45))) {
            result = find_in_part(volume, file, &item, inside, piece);
            if (piece->length > drive->file_size - position) {
                piece->length = drive->file_size - position;
            }
            return result;
        }
    }
    if (result != FAT_OK && result != FAT_NOT_FOUND) {
        return result;
    }

    // nothing until the next part
    piece->length = drive->file_size - position;
    result = btrfs_find(volume, root, key, true, &item);
    if (result == FAT_OK && item.key.object == key.object && item.key.kind == KIND_DATA && item.key.offset - position < piece->length) {
        piece->length = item.key.offset - position;
    }
    return result == FAT_NOT_FOUND ? FAT_OK : result;
}

// ---- Folders ----

// A subvolume can be named in a copy of the folder that it is in, but is only really there in
// the original. In the copy it is an empty folder, like on Linux.
static enum FatResult is_really_here(struct FatVolume* volume, FatPlace folder, uint64_t tree, bool* is_here) {
    struct Btrfs* drive = volume->other_data;
    struct Item item;
    enum FatResult result = btrfs_find_exact(volume, &drive->trees, (struct Key) { tree_of(folder), KIND_TREE_IN, tree }, &item);

    *is_here = result == FAT_OK && item.size >= 8 && get64(item.data) == file_of(folder);
    return result == FAT_NOT_FOUND ? FAT_OK : result;
}

static void describe(const struct FatVolume* volume, const struct Root* root, const uint8_t* details, struct FatEntry* entry) {
    int64_t seconds = get64(details + 136);

    entry->has_access = true;
    entry->mode = get32(details + 52) & 07777;
    entry->user = get32(details + 44);
    entry->group = get32(details + 48);
    entry->names = get32(details + 40);
    entry->size = entry->is_folder ? 0 : get64(details + 16);
    entry->written = entry->size;
    entry->changed = file_date_from_seconds(seconds > 0 ? seconds : 0);
    bool is_protected = !entry->is_folder && !entry->is_link && !(entry->mode & 0222);
    entry->is_read_only = !volume->can_write || root->is_fixed || is_protected || (get64(details + 64) & FLAGS_FIXED) != 0;
}

static void describe_root(struct FatVolume* volume, struct FatEntry* entry) {
    struct Root* root;
    struct Item item;

    if (btrfs_find_file(volume, 0, &root, &item) == FAT_OK) {
        describe(volume, root, item.data, entry);
    }
}

// Names have numbers in the order in which they were made, and the index is the next one.
static enum FatResult btrfs_next_entry(struct FatVolume* volume, FatPlace folder, uint32_t* index, const char* name, struct FatEntry* entry) {
    struct Key key = { file_of(folder), KIND_NAME, *index };
    struct Root* root;
    struct Item item;
    enum FatResult result = btrfs_find_root(volume, tree_of(folder), &root);

    while (result == FAT_OK) {
        result = btrfs_find(volume, root, key, true, &item);
        if (result != FAT_OK) {
            return result;
        }
        if (item.key.object != key.object || item.key.kind != KIND_NAME || item.key.offset >= UINT32_MAX) {
            return FAT_NOT_FOUND;
        }
        key.offset = item.key.offset + 1;
        if (item.size < 30 || get16(item.data + 27) > item.size - 30) {
            return FAT_DAMAGED;
        }

        struct Key target = btrfs_read_key(item.data);
        uint8_t type = item.data[29];
        memset(entry, 0, sizeof(*entry));
        other_copy_name(entry->name, item.data + 30, get16(item.data + 27));
        if ((type != TYPE_FILE && type != TYPE_FOLDER && type != TYPE_LINK) || (name != NULL && !same_name(entry->name, name))) {
            continue;
        }

        uint64_t tree = target.kind == KIND_TREE ? target.object : tree_of(folder);
        uint64_t file = target.kind == KIND_TREE ? FIRST_FILE : target.object;
        bool is_here = true;
        if (target.kind == KIND_TREE) {
            result = is_really_here(volume, folder, tree, &is_here);
            if (result != FAT_OK) {
                return result;
            }
            tree = is_here ? tree : tree_of(folder);
            file = is_here ? file : NO_FILE;
        } else if (target.kind != KIND_FILE) {
            return FAT_DAMAGED;
        }
        if (tree >> 24 != 0 || file >> 40 != 0) {
            return FAT_TOO_BIG; // after making a trillion files
        }

        entry->is_folder = type == TYPE_FOLDER;
        entry->is_link = type == TYPE_LINK;
        entry->is_read_only = true;
        entry->cluster = make_place(tree, file);
        entry->number = entry->cluster;
        entry->folder = folder;
        entry->first_index = item.key.offset;
        entry->last_index = item.key.offset;
        entry->changed = file_date_from_seconds(0);
        *index = key.offset;
        if (!is_here) {
            return FAT_OK;
        }

        result = btrfs_find_file(volume, entry->cluster, &root, &item);
        if (result == FAT_OK) {
            describe(volume, root, item.data, entry);
        }
        return result == FAT_DAMAGED ? FAT_OK : result; // the others in the folder can be fine
    }
    return result;
}

// ---- The whole drive ----

static enum FatResult btrfs_count_free(struct FatVolume* volume, uint32_t* start, uint32_t count, uint32_t* num_free) {
    struct Btrfs* drive = volume->other_data;

    (void) count;
    return other_give_free(volume, drive->used < drive->size ? drive->size - drive->used : 0, start, num_free);
}

static void forget_all(struct Btrfs* drive) {
    while (drive->clean.first != NULL) {
        btrfs_forget_node(drive, drive->clean.first);
    }
    while (drive->changed.first != NULL) {
        btrfs_forget_node(drive, drive->changed.first);
    }
    while (drive->roots != NULL) {
        struct Root* next = drive->roots->next;

        memory_free(drive->roots);
        drive->roots = next;
    }
    memory_free(drive->chunks);
    drive->chunks = NULL;
    drive->num_chunks = 0;
    drive->room = 0;
    drive->file = 0;
    drive->is_unpacked = false;
}

static void btrfs_unmount(struct FatVolume* volume) {
    struct Btrfs* drive = volume->other_data;

    if (drive != NULL) {
        btrfs_end_changes(drive);
        forget_all(drive);
        memory_free(drive->unpacked);
        memory_free(drive->packed);
        memory_free(drive);
    }
    volume->other_data = NULL;
}

// The header has enough chunks to find the tree with all of them.
static bool read_chunks(struct FatVolume* volume, const uint8_t* list, uint32_t size) {
    struct Btrfs* drive = volume->other_data;
    struct Key key = { CHUNKS, KIND_CHUNK, 0 };
    struct Item item;
    enum FatResult result;
    uint32_t used;

    for (uint32_t position = 0; position < size; position += KEY_SIZE + used) {
        if (size - position < KEY_SIZE
            || btrfs_add_chunk(drive, get64(list + position + 9), list + position + KEY_SIZE, size - position - KEY_SIZE, &used) != FAT_OK) {
            return false;
        }
    }
    while ((result = btrfs_find(volume, &drive->chunk_tree, key, true, &item)) == FAT_OK && item.key.object == CHUNKS && item.key.kind == KIND_CHUNK) {
        if (btrfs_add_chunk(drive, item.key.offset, item.data, item.size, &used) != FAT_OK || item.key.offset == UINT64_MAX) {
            return false;
        }
        key.offset = item.key.offset + 1;
    }
    return result == FAT_OK || result == FAT_NOT_FOUND;
}

static bool is_whole(const uint8_t* header) {
    return get16(header + 196) != CHECK_CRC32C || ~crc32c(UINT32_MAX, header + 32, HEADER_SIZE - 32) == get32(header);
}

// If the power went off while the header was written, the second one still has the state before
// that. But it must be from the same file system, and not from something that was here earlier.
static bool load_header(struct FatVolume* volume, uint8_t* header) {
    uint8_t first[HEADER_START];

    if (other_read_bytes(volume, HEADER_PLACE, HEADER_SIZE, header) != FAT_OK) {
        return false;
    }
    if (is_whole(header)) {
        return true;
    }
    memcpy(first, header, HEADER_START);
    return other_read_bytes(volume, SECOND_HEADER, HEADER_SIZE, header) == FAT_OK && is_whole(header)
        && memcmp(header + 32, first + 32, 16) == 0 && memcmp(header + 64, first + 64, 8) == 0;
}

bool btrfs_read_header(struct FatVolume* volume) {
    struct Btrfs* drive = volume->other_data;
    uint8_t* header = drive->header;

    forget_all(drive);
    if (!load_header(volume, header)) {
        return false;
    }
    drive->is_checked = get16(header + 196) == CHECK_CRC32C;
    drive->uses = get64(header + 188);
    drive->size = get64(header + 112);
    drive->used = get64(header + 120);
    drive->sector_size = get32(header + 144);
    drive->node_size = get32(header + 148);
    drive->change = get64(header + 72) + 1;
    drive->trees = (struct Root) { .tree = TREE_ROOTS, .address = get64(header + 80), .changed = get64(header + 72), .level = header[198] };
    drive->chunk_tree = (struct Root) { .tree = TREE_CHUNKS, .address = get64(header + 88), .changed = get64(header + 164), .level = header[199] };
    if ((drive->uses & ~(uint64_t) USES_KNOWN) != 0 || get64(header + 136) != 1 || get32(header + 160) > HEADER_LIST_SIZE
        || header[198] >= MOST_LEVELS || header[199] >= MOST_LEVELS
        || drive->sector_size < 4096 || drive->sector_size > MOST_NODE_SIZE || (drive->sector_size & (drive->sector_size - 1)) != 0
        || drive->node_size < 4096 || drive->node_size > MOST_NODE_SIZE || (drive->node_size & (drive->node_size - 1)) != 0
        || drive->size > volume->num_sectors * SECTOR_SIZE) {
        return false;
    }
    return read_chunks(volume, header + HEADER_LIST, get32(header + 160));
}

static bool btrfs_mount(struct FatVolume* volume) {
    uint8_t magic[8];

    if (other_read_bytes(volume, HEADER_PLACE + 64, sizeof(magic), magic) != FAT_OK || memcmp(magic, "_BHRfS_M", 8) != 0) {
        return false;
    }
    struct Btrfs* drive = memory_alloc(sizeof(*drive));
    if (drive == NULL) {
        return false;
    }
    volume->other_data = drive;
    drive->unpacked = memory_alloc(MOST_PACKED);
    drive->packed = memory_alloc(MOST_PACKED);
    if (drive->unpacked == NULL || drive->packed == NULL || !btrfs_read_header(volume)) {
        return false;
    }
    other_set_size(volume, drive->size, 4096);

    struct Root* root;
    struct Item item;
    if (btrfs_find_file(volume, 0, &root, &item) != FAT_OK) {
        return false;
    }
    volume->can_write = btrfs_can_write(volume);
    return true;
}

const struct OtherKind btrfs_kind = {
    .name = "Btrfs",
    .mount = btrfs_mount,
    .unmount = btrfs_unmount,
    .next_entry = btrfs_next_entry,
    .describe_root = describe_root,
    .find_piece = btrfs_find_piece,
    .read = btrfs_read,
    .count_free = btrfs_count_free,
    .changes = &btrfs_changes,
};
