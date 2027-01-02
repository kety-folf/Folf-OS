#include "btrfs_format.h"
#include "btrfs_parts.h"
#include "file_date.h"
#include "memory.h"
#include "string.h"

// Makes an empty Btrfs drive. It has three chunks: one for the tree of chunks, one for all other
// trees, and one for files. Trees are there twice. More chunks are made when they are needed.
//
// Each tree is a single node now. The headers are written last, so a drive that is only half done
// can't be used.

#define MEGABYTE ((uint64_t) 1024 * 1024)
#define NODE_SIZE 16384
#define STRIPE 65536
#define CHANGE 1 // the number of the first one
#define THIRD_HEADER ((uint64_t) 256 << 30)
#define NUM_CHUNKS 3
#define CHUNK_SIZE 48 // without its places
#define PLACE_SIZE 32
#define DEVICE_SIZE 98

#define TREE_MOVING ((uint64_t) -9) // Linux needs it to move files between chunks
#define ROOT_FOLDER 6 // in the tree of trees: the name of the tree to open first
#define MODE_FOLDER 040000
#define ROOT_IS_NEW 0x80000000 // "the details of this tree are filled in"
#define NODE_IS_WRITTEN 1
#define NODE_IS_MIXED ((uint64_t) 1 << 56) // since 2009

// All that we know how to write, except for short names of subvolumes
#define USES (1 | 0x20 | USES_FAR_PARENTS | USES_SHORT_KEYS | USES_NO_HOLES)

// The trees in the chunk for them, in this order
static const uint64_t trees[] = { TREE_ROOTS, TREE_SPACE, TREE_DEVICE, TREE_MAIN, TREE_SUMS, TREE_FREE, TREE_MOVING };
#define NUM_TREES (sizeof(trees) / sizeof(trees[0]))

struct NewDrive {
    struct BlockDevice* device;
    uint64_t start; // in sectors
    uint64_t size; // in bytes
    const uint8_t* id;
    const uint8_t* device_id;
    const uint8_t* chunk_id;
    const uint8_t* tree_id;
    uint64_t seconds;
    struct Chunk chunks[NUM_CHUNKS]; // in order of their start

    // the node that is being made
    uint8_t* node;
    uint32_t count;
    uint32_t data_start;
};

// ---- Writing ----

static bool write_bytes(const struct NewDrive* drive, uint64_t place, const uint8_t* data, uint32_t size) {
    struct BlockDevice* device = drive->device;
    uint64_t sector = drive->start + place / SECTOR_SIZE;

    for (uint32_t i = 0; i < size / SECTOR_SIZE; i++) {
        if (!device->write(device, sector + i, data + i * SECTOR_SIZE)) {
            return false;
        }
    }
    return true;
}

static void start_node(struct NewDrive* drive) {
    memset(drive->node, 0, NODE_SIZE);
    drive->count = 0;
    drive->data_start = NODE_SIZE - NODE_HEADER;
}

// Add an item, in the order of the keys. Returns where its data goes, which is zeros until then.
static uint8_t* add_item(struct NewDrive* drive, uint64_t object, uint8_t kind, uint64_t offset, uint32_t size) {
    uint8_t* item = drive->node + NODE_HEADER + drive->count++ * ITEM_SIZE;

    drive->data_start -= size;
    btrfs_write_key(item, (struct Key) { object, kind, offset });
    set32(item + KEY_SIZE, drive->data_start);
    set32(item + KEY_SIZE + 4, size);
    return drive->node + NODE_HEADER + drive->data_start;
}

static bool write_node(struct NewDrive* drive, const struct Chunk* chunk, uint64_t address, uint64_t tree) {
    uint8_t* node = drive->node;

    memcpy(node + 32, drive->id, 16);
    set64(node + 48, address);
    set64(node + 56, NODE_IS_WRITTEN | NODE_IS_MIXED);
    memcpy(node + 64, drive->chunk_id, 16);
    set64(node + 80, CHANGE);
    set64(node + 88, tree);
    set32(node + 96, drive->count);
    set32(node, ~crc32c(UINT32_MAX, node + 32, NODE_SIZE - 32));
    return write_bytes(drive, chunk->places[0] + address - chunk->start, node, NODE_SIZE)
        && write_bytes(drive, chunk->places[1] + address - chunk->start, node, NODE_SIZE);
}

// ---- What is in the trees ----

static const struct Chunk* tree_chunk(const struct NewDrive* drive) {
    return &drive->chunks[2];
}

static uint64_t tree_address(const struct NewDrive* drive, uint32_t number) {
    return tree_chunk(drive)->start + number * NODE_SIZE;
}

static int num_places(const struct Chunk* chunk) {
    return chunk->kind & CHUNK_TWICE ? 2 : 1;
}

static uint64_t used_in(const struct Chunk* chunk) {
    return chunk->kind & SPACE_CHUNKS ? NODE_SIZE : chunk->kind & SPACE_NODES ? NUM_TREES * NODE_SIZE : 0;
}

static void fill_chunk(const struct NewDrive* drive, const struct Chunk* chunk, uint8_t* data) {
    set64(data, chunk->length);
    set64(data + 8, TREE_SPACE);
    set64(data + 16, STRIPE);
    set64(data + 24, chunk->kind);
    set32(data + 32, STRIPE);
    set32(data + 36, STRIPE);
    set32(data + 40, BLOCK_SIZE);
    set16(data + 44, num_places(chunk));
    set16(data + 46, 1);
    for (int i = 0; i < num_places(chunk); i++) {
        uint8_t* place = data + CHUNK_SIZE + i * PLACE_SIZE;

        set64(place, 1);
        set64(place + 8, chunk->places[i]);
        memcpy(place + 16, drive->device_id, 16);
    }
}

static uint32_t chunk_size(const struct Chunk* chunk) {
    return CHUNK_SIZE + num_places(chunk) * PLACE_SIZE;
}

static void fill_device(const struct NewDrive* drive, uint8_t* data) {
    uint64_t used = 0;

    for (int i = 0; i < NUM_CHUNKS; i++) {
        used += drive->chunks[i].length * num_places(&drive->chunks[i]);
    }
    set64(data, 1);
    set64(data + 8, drive->size);
    set64(data + 16, used);
    set32(data + 24, BLOCK_SIZE);
    set32(data + 28, BLOCK_SIZE);
    set32(data + 32, BLOCK_SIZE);
    memcpy(data + 66, drive->device_id, 16);
    memcpy(data + 82, drive->id, 16);
}

static void set_time(const struct NewDrive* drive, uint8_t* place) {
    set64(place, drive->seconds);
}

// The top folder of a tree, which is its own parent
static void add_folder(struct NewDrive* drive, uint64_t number) {
    uint8_t* data = add_item(drive, number, KIND_FILE, 0, FILE_SIZE);

    set64(data, CHANGE);
    set64(data + 8, CHANGE);
    set64(data + 24, number == ROOT_FOLDER ? NODE_SIZE : 0);
    set32(data + 40, 1);
    set32(data + 52, MODE_FOLDER | 0755);
    for (int place = 112; place < FILE_SIZE; place += 12) {
        set_time(drive, data + place);
    }

    data = add_item(drive, number, KIND_PARENT, number, 12);
    set16(data + 8, 2);
    memcpy(data + 10, "..", 2);
}

static void add_root(struct NewDrive* drive, uint32_t number) {
    uint64_t tree = trees[number];
    bool has_files = tree == TREE_MAIN || tree == TREE_MOVING;
    uint8_t* data = add_item(drive, tree, KIND_TREE, 0, ROOT_SIZE);

    set64(data, CHANGE);
    set64(data + 16, 3);
    set64(data + 24, NODE_SIZE);
    set32(data + 40, 1);
    set32(data + 52, MODE_FOLDER | 0755);
    set64(data + 64, tree == TREE_MAIN ? ROOT_IS_NEW : 0);
    set64(data + 160, CHANGE);
    set64(data + 168, has_files ? FIRST_FILE : 0);
    set64(data + 176, tree_address(drive, number));
    set64(data + 192, NODE_SIZE);
    set32(data + 216, 1);
    set64(data + 239, CHANGE);
    if (tree == TREE_MAIN) {
        memcpy(data + 247, drive->tree_id, 16);
        set_time(drive, data + 327);
        set_time(drive, data + 339);
    }
}

static void fill_roots(struct NewDrive* drive) {
    static const char name[] = "default";

    for (uint32_t i = 1; i < NUM_TREES; i++) {
        if (trees[i] == TREE_SUMS) { // the keys have to be in order
            add_folder(drive, ROOT_FOLDER);

            uint32_t length = sizeof(name) - 1;
            uint8_t* data = add_item(drive, ROOT_FOLDER, KIND_HASH, crc32c((uint32_t) ~1, name, length), 30 + length);
            btrfs_write_key(data, (struct Key) { TREE_MAIN, KIND_TREE, UINT64_MAX });
            set16(data + 27, length);
            data[29] = TYPE_FOLDER;
            memcpy(data + 30, name, length);
        }
        add_root(drive, i);
    }
}

static void add_node_use(struct NewDrive* drive, uint64_t address, uint64_t tree) {
    uint8_t* data = add_item(drive, address, KIND_SPACE_NODE, 0, 33);

    set64(data, 1);
    set64(data + 8, CHANGE);
    set64(data + 16, 2); // a node, and not a part of a file
    data[24] = KIND_USED_BY_TREE;
    set64(data + 25, tree);
}

static void fill_space(struct NewDrive* drive) {
    for (int i = 0; i < NUM_CHUNKS; i++) {
        const struct Chunk* chunk = &drive->chunks[i];

        if (used_in(chunk) > 0) {
            add_node_use(drive, chunk->start, chunk->kind & SPACE_CHUNKS ? TREE_CHUNKS : trees[0]);
        }
        uint8_t* data = add_item(drive, chunk->start, KIND_GROUP, chunk->length, 24);
        set64(data, used_in(chunk));
        set64(data + 8, CHUNKS);
        set64(data + 16, chunk->kind);
    }
    for (uint32_t i = 1; i < NUM_TREES; i++) { // this chunk is the last one
        add_node_use(drive, tree_address(drive, i), trees[i]);
    }
}

static void add_device_part(struct NewDrive* drive, const struct Chunk* chunk, int copy) {
    uint8_t* data = add_item(drive, 1, KIND_PART, chunk->places[copy], 48);

    set64(data, TREE_CHUNKS);
    set64(data + 8, CHUNKS);
    set64(data + 16, chunk->start);
    set64(data + 24, chunk->length);
    memcpy(data + 32, drive->chunk_id, 16);
}

static void fill_free(struct NewDrive* drive) {
    for (int i = 0; i < NUM_CHUNKS; i++) {
        const struct Chunk* chunk = &drive->chunks[i];
        uint64_t used = used_in(chunk);

        set32(add_item(drive, chunk->start, KIND_FREE_START, chunk->length, 8), 1);
        add_item(drive, chunk->start + used, KIND_FREE, chunk->length - used, 0);
    }
}

static void fill_tree(struct NewDrive* drive, uint64_t tree) {
    switch (tree) {
        case TREE_ROOTS: fill_roots(drive); break;
        case TREE_SPACE: fill_space(drive); break;
        case TREE_FREE: fill_free(drive); break;
        case TREE_MAIN: case TREE_MOVING: add_folder(drive, FIRST_FILE); break;
        case TREE_DEVICE: // the chunks are also in this order on the drive
            for (int i = 0; i < NUM_CHUNKS; i++) {
                for (int copy = 0; copy < num_places(&drive->chunks[i]); copy++) {
                    add_device_part(drive, &drive->chunks[i], copy);
                }
            }
            break;
        default: break; // nothing has a checksum yet
    }
}

// ---- All of it ----

static void make_header(struct NewDrive* drive, uint8_t header[HEADER_SIZE]) {
    const struct Chunk* first = &drive->chunks[0];

    memset(header, 0, HEADER_SIZE);
    memcpy(header + 32, drive->id, 16);
    set64(header + 56, NODE_IS_WRITTEN);
    memcpy(header + 64, "_BHRfS_M", 8);
    set64(header + 72, CHANGE);
    set64(header + 80, tree_address(drive, 0));
    set64(header + 88, first->start);
    set64(header + 112, drive->size);
    set64(header + 120, (NUM_TREES + 1) * NODE_SIZE);
    set64(header + 128, ROOT_FOLDER);
    set64(header + 136, 1);
    set32(header + 144, BLOCK_SIZE);
    set32(header + 148, NODE_SIZE);
    set32(header + 152, NODE_SIZE);
    set32(header + 156, BLOCK_SIZE);
    set32(header + 160, KEY_SIZE + chunk_size(first));
    set64(header + 164, CHANGE);
    set64(header + CHANGES_PLACE, HAS_FREE_TREE | FREE_TREE_IS_RIGHT);
    set64(header + 188, USES);
    fill_device(drive, header + 201);
    btrfs_write_key(header + HEADER_LIST, (struct Key) { CHUNKS, KIND_CHUNK, first->start });
    fill_chunk(drive, first, header + HEADER_LIST + KEY_SIZE);
}

// The first one last. If the drive was Btrfs before, clear them in that order too.
static bool write_headers(const struct NewDrive* drive, uint8_t header[HEADER_SIZE], bool is_empty) {
    static const uint64_t places[] = { THIRD_HEADER, SECOND_HEADER, HEADER_PLACE };

    for (int i = 0; i < 3; i++) {
        if (places[i] + HEADER_SIZE > drive->size) {
            continue;
        }
        if (!is_empty) {
            set64(header + 48, places[i]);
            set32(header, ~crc32c(UINT32_MAX, header + 32, HEADER_SIZE - 32));
        }
        if (!write_bytes(drive, places[i], header, HEADER_SIZE)) {
            return false;
        }
    }
    return drive->device->flush(drive->device);
}

static void plan_chunks(struct NewDrive* drive) {
    uint64_t room = drive->size / 20 / MEGABYTE;

    // None of them has a header in it. Linux also wants the first megabyte to be free.
    room = (room < 32 ? 32 : room > 256 ? 256 : room) * MEGABYTE;
    drive->chunks[0] = (struct Chunk) { .start = MEGABYTE, .length = 8 * MEGABYTE, .places = { MEGABYTE, 9 * MEGABYTE }, .kind = SPACE_CHUNKS | CHUNK_TWICE };
    drive->chunks[1] = (struct Chunk) { .start = 9 * MEGABYTE, .length = 32 * MEGABYTE, .places = { 17 * MEGABYTE }, .kind = SPACE_FILES };
    drive->chunks[2] = (struct Chunk) { .start = 41 * MEGABYTE, .length = room, .places = { 65 * MEGABYTE, 65 * MEGABYTE + room }, .kind = SPACE_NODES | CHUNK_TWICE };
}

static bool make_drive(struct NewDrive* drive) {
    uint8_t* header = drive->node;

    memset(header, 0, HEADER_SIZE);
    if (!write_headers(drive, header, true)) {
        return false;
    }

    start_node(drive);
    fill_device(drive, add_item(drive, 1, KIND_DEVICE, 1, DEVICE_SIZE));
    for (int i = 0; i < NUM_CHUNKS; i++) {
        const struct Chunk* chunk = &drive->chunks[i];

        fill_chunk(drive, chunk, add_item(drive, CHUNKS, KIND_CHUNK, chunk->start, chunk_size(chunk)));
    }
    if (!write_node(drive, &drive->chunks[0], drive->chunks[0].start, TREE_CHUNKS)) {
        return false;
    }
    for (uint32_t i = 0; i < NUM_TREES; i++) {
        start_node(drive);
        fill_tree(drive, trees[i]);
        if (!write_node(drive, tree_chunk(drive), tree_address(drive, i), trees[i])) {
            return false;
        }
    }

    make_header(drive, header);
    return drive->device->flush(drive->device) && write_headers(drive, header, false);
}

bool btrfs_format(struct BlockDevice* device, uint64_t start, uint64_t num_sectors, const uint8_t ids[BTRFS_IDS_SIZE], uint32_t date) {
    struct NewDrive drive = {
        .device = device,
        .start = start,
        .size = num_sectors * SECTOR_SIZE / BLOCK_SIZE * BLOCK_SIZE,
        .id = ids,
        .device_id = ids + 16,
        .chunk_id = ids + 32,
        .tree_id = ids + 48,
        .seconds = file_date_to_seconds(date),
    };

    if (num_sectors < BTRFS_MIN_SECTORS || num_sectors > UINT64_MAX / SECTOR_SIZE || start > device->num_sectors || num_sectors > device->num_sectors - start) {
        return false;
    }
    drive.node = memory_alloc(NODE_SIZE);
    if (drive.node == NULL) {
        return false;
    }
    plan_chunks(&drive);
    bool is_done = make_drive(&drive);
    memory_free(drive.node);
    return is_done;
}
