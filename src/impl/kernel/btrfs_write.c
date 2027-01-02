#include "btrfs_parts.h"
#include "file_date.h"
#include "memory.h"
#include "string.h"

#include <stddef.h>

// Changes files on Btrfs, and writes everything that changed (see btrfs_parts.h).
//
// If something goes wrong halfway, all changes since the last commit are forgotten, and the
// drive can only be read from then on. What it has is still fine.

#define MOST_CHANGED 1024 // nodes, before they are written
#define KEPT_NODES 128 // space for the next commit
#define AT_ONCE 64 // parts of a file
#define MOST_INSIDE 2048 // bytes of a file that go into the tree
#define MOST_SIZE ((uint64_t) 1 << 62)

#define BACKUPS 2859 // in the header
#define BACKUP_SIZE 168

#define MODE_KIND 0170000
#define MODE_FILE 0100000
#define MODE_FOLDER 0040000
#define MODE_LINK 0120000
#define MODE_GROUP 02000 // what is made in there has the same group
#define MODE_OTHER_USER 06000 // programs run as whom they belong to
#define MOST_NAMES 65535 // of one file
#define INHERITED_FLAGS (8 | 2048) // whether to pack it
#define NOT_COPIED_FLAGS (1 | 2) // change it in place, which also means no checksums. Only for empty files.

static enum FatResult commit(struct FatVolume* volume);

// ---- When something goes wrong ----

void btrfs_end_changes(struct Btrfs* drive) {
    btrfs_end_space(drive);
    buffers_forget(&drive->buffers);
    drive->is_started = false;
}

// Say how a change went.
static enum FatResult end(struct FatVolume* volume, enum FatResult result) {
    if (result != FAT_OK && volume->can_write) {
        btrfs_end_changes(volume->other_data);
        btrfs_read_header(volume);
        volume->can_write = false;
        volume->is_dirty = false;
    }
    return result;
}

// ---- Files in a tree ----

static uint32_t now() {
    return fat_date_now();
}

static struct Key file_key(uint64_t file) {
    return (struct Key) { file, KIND_FILE, 0 };
}

static enum FatResult get_file(struct FatVolume* volume, const struct Root* root, uint64_t file, uint8_t data[FILE_SIZE]) {
    struct Item item;
    enum FatResult result = btrfs_find_exact(volume, root, file_key(file), &item);

    if (result != FAT_OK || item.size != FILE_SIZE) {
        return result == FAT_OK || result == FAT_NOT_FOUND ? FAT_DAMAGED : result;
    }
    memcpy(data, item.data, FILE_SIZE);
    return FAT_OK;
}

static enum FatResult put_file(struct FatVolume* volume, struct Root* root, uint64_t file, uint8_t data[FILE_SIZE]) {
    struct Btrfs* drive = volume->other_data;

    set64(data + 8, drive->change);
    set64(data + 72, get64(data + 72) + 1);
    drive->file = 0; // the one in memory can be old now
    drive->is_unpacked = false;
    return btrfs_put(volume, root, file_key(file), data, FILE_SIZE);
}

static void set_time(uint8_t* place, uint32_t date) {
    set64(place, file_date_to_seconds(date));
    set32(place + 8, 0);
}

static void set_times(uint8_t data[FILE_SIZE], uint32_t date) {
    set_time(data + 124, now());
    set_time(data + 136, date);
}

static uint64_t round_up(uint64_t size) {
    return (size + BLOCK_SIZE - 1) / BLOCK_SIZE * BLOCK_SIZE;
}

// ---- Parts of files ----

static enum FatResult use_part(struct Btrfs* drive, const struct Root* root, uint64_t file, uint64_t position, const uint8_t* part, bool is_more) {
    return btrfs_use(drive, (struct Use) {
        .address = get64(part + 21), .size = get64(part + 29), .is_more = is_more, .tree = root->tree, .file = file, .offset = position - get64(part + 37),
    });
}

// Take out what is between two places, from the last part to the first, but not more parts than
// this. Then end is how far it came.
static enum FatResult drop_parts(struct FatVolume* volume, struct Root* root, uint64_t file, uint64_t start, uint64_t* end, int most, uint64_t* bytes) {
    struct Btrfs* drive = volume->other_data;

    while (*end > start && most-- > 0) {
        struct Item item;
        uint8_t part[DATA_SIZE];
        enum FatResult result = btrfs_find(volume, root, (struct Key) { file, KIND_DATA, *end - 1 }, false, &item);

        if (result == FAT_NOT_FOUND || (result == FAT_OK && (item.key.object != file || item.key.kind != KIND_DATA))) {
            break;
        }
        if (result != FAT_OK || item.size < DATA_HEADER || (item.data[20] != DATA_INSIDE && item.size != DATA_SIZE)) {
            return result != FAT_OK ? result : FAT_DAMAGED;
        }
        struct Key key = item.key;
        if (item.data[20] == DATA_INSIDE) {
            if (start > 0) {
                break; // whoever needs it somewhere else moves it first
            }
            *bytes -= get64(item.data + 8);
            result = btrfs_remove(volume, root, key);
            if (result != FAT_OK) {
                return result;
            }
            break;
        }

        memcpy(part, item.data, DATA_SIZE);
        uint64_t offset = get64(part + 37);
        uint64_t last = key.offset + get64(part + 45);
        bool has_data = get64(part + 21) != 0;
        int pieces = 0;
        if (last <= start) {
            break;
        }
        if (last > *end) {
            set64(part + 37, offset + (has_data ? *end - key.offset : 0));
            set64(part + 45, last - *end);
            result = btrfs_put(volume, root, (struct Key) { file, KIND_DATA, *end }, part, DATA_SIZE);
            pieces++;
        }
        if (result == FAT_OK && key.offset < start) {
            set64(part + 37, offset);
            set64(part + 45, start - key.offset);
            result = btrfs_put(volume, root, key, part, DATA_SIZE);
            pieces++;
        } else if (result == FAT_OK) {
            result = btrfs_remove(volume, root, key);
        }
        set64(part + 37, offset);
        if (result == FAT_OK && has_data && pieces != 1) {
            result = use_part(drive, root, file, key.offset, part, pieces == 2);
        }
        if (result != FAT_OK) {
            return result;
        }
        if (has_data) {
            *bytes -= (last < *end ? last : *end) - (key.offset > start ? key.offset : start);
        }
        *end = key.offset > start ? key.offset : start;
        if (*end > start) {
            continue;
        }
        return FAT_OK;
    }
    if (most >= 0) {
        *end = start;
    }
    return FAT_OK;
}

static enum FatResult write_address(struct FatVolume* volume, uint64_t address, const uint8_t* data, uint64_t size) {
    struct Btrfs* drive = volume->other_data;
    uint64_t place, length;

    for (int copy = 0; copy < 2; copy++) {
        if (!btrfs_find_place(drive, address, copy, &place, &length)) {
            return copy == 0 ? FAT_DAMAGED : FAT_OK;
        }
        enum FatResult result = length < size ? FAT_DAMAGED : other_write_bytes(volume, place, size, data);
        if (result != FAT_OK) {
            return result;
        }
    }
    return FAT_OK;
}

static enum FatResult put_part(struct FatVolume* volume, struct Root* root, uint64_t file, uint64_t position, uint64_t address, uint64_t size) {
    struct Btrfs* drive = volume->other_data;
    uint8_t part[DATA_SIZE] = { 0 };

    set64(part, drive->change);
    set64(part + 8, size);
    part[20] = DATA_NORMAL;
    set64(part + 21, address);
    set64(part + 29, address != 0 ? size : 0);
    set64(part + 45, size);
    enum FatResult result = btrfs_put(volume, root, (struct Key) { file, KIND_DATA, position }, part, DATA_SIZE);
    return result == FAT_OK && address != 0 ? use_part(drive, root, file, position, part, true) : result;
}

// Older drives need an item for each part of a file, also if it has nothing.
static enum FatResult fill_gap(struct FatVolume* volume, struct Root* root, uint64_t file, uint64_t from, uint64_t to) {
    const struct Btrfs* drive = volume->other_data;

    return from < to && !(drive->uses & USES_NO_HOLES) ? put_part(volume, root, file, from, 0, to - from) : FAT_OK;
}

// Write whole blocks to new places. The drive can be full before the end, and then the rest is
// as before.
static enum FatResult write_blocks(struct FatVolume* volume, struct Root* root, uint64_t file, uint8_t details[FILE_SIZE], uint64_t position, const uint8_t* data, uint32_t count, uint64_t most_size) {
    bool has_sums = !(get64(details + 64) & FLAG_NO_SUMS);

    while (count > 0) {
        uint64_t address;
        uint32_t taken;
        enum FatResult result = btrfs_take_blocks(volume, count, &address, &taken);

        if (result == FAT_FULL) {
            return result;
        }
        uint64_t size = (uint64_t) taken * BLOCK_SIZE;
        uint64_t last = position + size;
        uint64_t bytes = get64(details + 24) + size;
        if (result == FAT_OK) {
            result = write_address(volume, address, data, size);
        }
        if (result == FAT_OK) {
            result = drop_parts(volume, root, file, position, &last, INT32_MAX, &bytes);
        }
        if (result == FAT_OK) {
            result = put_part(volume, root, file, position, address, size);
        }
        if (result == FAT_OK && has_sums) {
            result = btrfs_add_sums(volume, address, data, taken);
        }
        if (result != FAT_OK) {
            return end(volume, result);
        }
        set64(details + 24, bytes);
        position += size;
        data += size;
        count -= taken;

        uint64_t reached = position < most_size ? position : most_size;
        if (reached > get64(details + 16)) {
            set64(details + 16, reached);
        }
    }
    return FAT_OK;
}

// A small file is in the tree. Before it grows, it has to get a block.
static enum FatResult move_out(struct FatVolume* volume, struct Root* root, FatPlace place, uint8_t details[FILE_SIZE]) {
    struct Item item;
    enum FatResult result = btrfs_find_exact(volume, root, (struct Key) { file_of(place), KIND_DATA, 0 }, &item);

    if (result != FAT_OK || item.size < DATA_HEADER || item.data[20] != DATA_INSIDE) {
        return result == FAT_NOT_FOUND ? FAT_OK : result;
    }
    uint8_t* block = memory_alloc(BLOCK_SIZE);
    if (block == NULL) {
        return FAT_DEVICE_ERROR;
    }
    result = other_read(volume, place, 0, BLOCK_SIZE / SECTOR_SIZE, block);
    if (result == FAT_OK) {
        result = write_blocks(volume, root, file_of(place), details, 0, block, 1, 0);
    }
    memory_free(block);
    return result;
}

// ---- Data that isn't on the drive yet ----

static struct Buffer* find_buffer(struct FatVolume* volume, FatPlace file) {
    struct Btrfs* drive = volume->other_data;

    return buffers_find(&drive->buffers, file);
}

static enum FatResult write_buffer(struct FatVolume* volume, struct Buffer* buffer) {
    struct Buffer full = *buffer;
    uint64_t file = file_of(full.file);
    uint8_t details[FILE_SIZE];
    struct Root* root;
    enum FatResult result = btrfs_find_root(volume, tree_of(full.file), &root);

    buffer->file = 0;
    if (result == FAT_OK) {
        result = get_file(volume, root, file, details);
    }
    if (result == FAT_OK && full.start > 0) {
        result = move_out(volume, root, full.file, details);
    }
    if (result == FAT_OK) {
        result = fill_gap(volume, root, file, round_up(get64(details + 16)), full.start);
    }
    if (result != FAT_OK) {
        return end(volume, result);
    }
    result = write_blocks(volume, root, file, details, full.start, full.data, full.size / BLOCK_SIZE, full.end);
    if (!volume->can_write) {
        return result;
    }
    enum FatResult problem = put_file(volume, root, file, details);
    return problem != FAT_OK ? end(volume, problem) : result;
}

enum FatResult btrfs_read(struct FatVolume* volume, FatPlace file, uint64_t sector, uint32_t count, uint8_t* data) {
    struct Btrfs* drive = volume->other_data;
    enum FatResult result = other_read(volume, file, sector, count, data);

    if (result == FAT_OK) {
        buffers_show(&drive->buffers, file, sector, count, data);
    }
    return result;
}

// ---- Commit ----

static enum FatResult save_root(struct FatVolume* volume, struct Root* root) {
    struct Btrfs* drive = volume->other_data;
    uint8_t* item = root->item;

    root->is_changed = false;
    set64(item + 160, root->changed);
    set64(item + 176, root->address);
    item[238] = root->level;
    if (root->item_size == ROOT_SIZE) {
        set64(item + 239, root->changed);
        if (root->tree == TREE_MAIN || root->tree >= FIRST_TREE) {
            set64(item + 295, drive->change);
            set_time(item + 327, now());
        }
    }
    return btrfs_put(volume, &drive->trees, (struct Key) { root->tree, KIND_TREE, root->item_offset }, item, root->item_size);
}

// Linux can use these if the newest trees can't be read.
static enum FatResult write_backup(struct FatVolume* volume, uint8_t* header) {
    struct Btrfs* drive = volume->other_data;
    uint8_t* backup = header + BACKUPS + drive->change % 4 * BACKUP_SIZE;
    static const uint64_t trees[] = { TREE_SPACE, TREE_MAIN, TREE_DEVICE, TREE_SUMS };
    const struct Root* roots[6] = { &drive->trees, &drive->chunk_tree };

    memset(backup, 0, BACKUP_SIZE);
    for (int i = 0; i < 4; i++) {
        struct Root* root;
        enum FatResult result = btrfs_find_root(volume, trees[i], &root);

        if (result != FAT_OK) {
            return result;
        }
        roots[i + 2] = root;
    }
    for (int i = 0; i < 6; i++) {
        set64(backup + i * 16, roots[i]->address);
        set64(backup + i * 16 + 8, roots[i]->changed);
        backup[152 + i] = roots[i]->level;
    }
    set64(backup + 96, drive->size);
    set64(backup + 104, drive->used);
    set64(backup + 112, 1);
    return FAT_OK;
}

static enum FatResult write_header(struct FatVolume* volume) {
    struct Btrfs* drive = volume->other_data;
    uint8_t* header = drive->header;
    static const uint64_t places[] = { HEADER_PLACE, SECOND_HEADER, (uint64_t) 256 << 30 };
    enum FatResult result = write_backup(volume, header);

    set64(header + 72, drive->change);
    set64(header + 80, drive->trees.address);
    set64(header + 88, drive->chunk_tree.address);
    set64(header + 120, drive->used);
    set64(header + 164, drive->chunk_tree.changed);
    header[198] = drive->trees.level;
    header[199] = drive->chunk_tree.level;
    for (int i = 0; i < 3 && result == FAT_OK && places[i] + HEADER_SIZE <= drive->size; i++) {
        set64(header + 48, places[i]);
        set32(header, ~crc32c(UINT32_MAX, header + 32, HEADER_SIZE - 32));
        result = other_write_bytes(volume, places[i], HEADER_SIZE, header);
        if (result == FAT_OK && i == 0 && !volume->device->flush(volume->device)) {
            result = FAT_DEVICE_ERROR;
        }
    }
    set64(header + 48, HEADER_PLACE);
    return result == FAT_OK && !volume->device->flush(volume->device) ? FAT_DEVICE_ERROR : result;
}

// Saving where trees are changes trees. But each node moves only once, so this ends.
static enum FatResult save_roots(struct FatVolume* volume) {
    struct Btrfs* drive = volume->other_data;
    bool is_done = false;

    while (!is_done) {
        enum FatResult result = btrfs_count_uses(volume);

        if (result == FAT_OK) {
            result = btrfs_save_groups(volume, &is_done);
        }
        for (struct Root* root = drive->roots; root != NULL && result == FAT_OK; root = root->next) {
            if (root->is_changed) {
                is_done = false;
                result = save_root(volume, root);
            }
        }
        if (result != FAT_OK) {
            return result;
        }
        is_done = is_done && drive->num_uses == 0;
    }
    return FAT_OK;
}

static enum FatResult commit(struct FatVolume* volume) {
    struct Btrfs* drive = volume->other_data;
    struct Root* space;

    if (!drive->is_started || !volume->is_dirty) {
        return FAT_OK;
    }
    enum FatResult problem = buffers_write(volume, &drive->buffers, write_buffer); // if only this didn't fit, the rest is fine
    if (!volume->can_write) {
        return problem;
    }
    enum FatResult result = save_roots(volume);
    if (result == FAT_OK && drive->changed.count == 0) {
        volume->is_dirty = false; // and a header without a new tree would be wrong
        return problem;
    }
    for (struct Node* node = drive->changed.first; node != NULL && result == FAT_OK; node = node->after) {
        set64(node->data + 56, get64(node->data + 56) | 1); // it is written
        set32(node->data, ~crc32c(UINT32_MAX, node->data + 32, drive->node_size - 32));
        result = write_address(volume, node->address, node->data, drive->node_size);
    }
    if (result == FAT_OK && !volume->device->flush(volume->device)) {
        result = FAT_DEVICE_ERROR;
    }
    if (result == FAT_OK) {
        result = write_header(volume);
    }
    if (result == FAT_OK) {
        result = btrfs_find_root(volume, TREE_SPACE, &space);
    }
    if (result != FAT_OK) {
        return end(volume, result);
    }

    drive->old_space = *space;
    drive->change++;
    while (drive->changed.first != NULL) {
        btrfs_node_is_saved(drive, drive->changed.first);
    }
    btrfs_free_freed(drive);
    buffers_forget(&drive->buffers);
    volume->is_dirty = false;
    return problem;
}

// ---- Before a change ----

// Make sure that there is enough space for nodes, also for the next commit.
static enum FatResult keep_room(struct FatVolume* volume, bool is_freeing) {
    struct Btrfs* drive = volume->other_data;
    uint64_t kept = KEPT_NODES;
    uint64_t room = btrfs_room(drive, SPACE_NODES);
    uint64_t most = room / drive->node_size / 4;
    enum FatResult result = FAT_OK;

    for (uint32_t i = 0; i < drive->num_chunks; i++) {
        kept += drive->groups[i].is_changed ? 3 : 0;
    }
    kept *= drive->node_size;
    most = most < MOST_CHANGED ? most : MOST_CHANGED;
    if (drive->num_uses > AT_ONCE) {
        result = btrfs_count_uses(volume);
    }
    if (result == FAT_OK && room < 3 * kept && room > kept / 8) {
        result = btrfs_add_group(volume, SPACE_NODES);
        result = result == FAT_FULL ? FAT_OK : result;
    }
    if (result != FAT_OK) {
        return end(volume, result);
    }
    if (drive->changed.count > most || (btrfs_room(drive, SPACE_NODES) < kept && drive->num_freed > 0)) {
        result = commit(volume);
        if (result != FAT_OK) {
            return result;
        }
    }
    return btrfs_room(drive, SPACE_NODES) < (is_freeing ? kept / 4 : kept) ? FAT_FULL : FAT_OK;
}

static enum FatResult free_file(struct FatVolume* volume, FatPlace place);

// Files without a name were open when the power went off.
static enum FatResult remove_nameless(struct FatVolume* volume, struct Root* root) {
    struct Key key = { NO_NAME, KIND_NO_NAME, 0 };
    struct Item item;
    enum FatResult result;

    while ((result = btrfs_find(volume, root, key, true, &item)) == FAT_OK && item.key.object == NO_NAME && item.key.kind == KIND_NO_NAME) {
        key.offset = item.key.offset + 1;
        if (item.key.offset >> 40 == 0) {
            result = free_file(volume, make_place(root->tree, item.key.offset));
        }
        if (result != FAT_OK) {
            return result;
        }
    }
    return result == FAT_NOT_FOUND ? FAT_OK : result;
}

// Call this before each change, when nothing is halfway.
static enum FatResult begin(struct FatVolume* volume, uint64_t tree, bool is_freeing, struct Root** root) {
    struct Btrfs* drive = volume->other_data;
    enum FatResult result = FAT_OK;

    if (!volume->can_write) {
        return FAT_READ_ONLY;
    }
    if (!drive->is_started) {
        result = btrfs_start_space(volume);
        if (result != FAT_OK) {
            return end(volume, result);
        }
        drive->is_started = true;
    }
    result = btrfs_find_root(volume, tree, root);
    if (result != FAT_OK || (*root)->is_fixed) {
        return result != FAT_OK ? result : FAT_READ_ONLY;
    }
    volume->is_dirty = true;
    volume->is_quiet = false;
    result = keep_room(volume, is_freeing);
    volume->is_dirty = volume->can_write;
    if (result == FAT_OK && !(*root)->is_ready) {
        (*root)->is_ready = true;
        result = remove_nameless(volume, *root);
    }
    return result;
}

// The same for the data of files.
static enum FatResult keep_blocks(struct FatVolume* volume, uint64_t bytes) {
    struct Btrfs* drive = volume->other_data;

    bytes += buffers_count(&drive->buffers);
    while (btrfs_room(drive, SPACE_FILES) < bytes) {
        enum FatResult result = btrfs_add_group(volume, SPACE_FILES);

        if (result != FAT_OK && result != FAT_FULL) {
            return end(volume, result);
        }
        if (result == FAT_FULL) {
            uint32_t num_freed = drive->num_freed;

            result = commit(volume);
            volume->is_dirty = true;
            if (result != FAT_OK || (num_freed == 0 && btrfs_room(drive, SPACE_FILES) < bytes)) {
                return result != FAT_OK ? result : FAT_FULL;
            }
        }
    }
    return FAT_OK;
}

// ---- Files without a name ----

static enum FatResult set_nameless(struct FatVolume* volume, struct Root* root, uint64_t file, bool is_nameless) {
    struct Key key = { NO_NAME, KIND_NO_NAME, file };
    struct Item item;
    enum FatResult result = btrfs_find_exact(volume, root, key, &item);

    if (is_nameless) {
        return result == FAT_NOT_FOUND ? btrfs_put(volume, root, key, "", 0) : result;
    }
    return result == FAT_NOT_FOUND ? FAT_OK : result == FAT_OK ? btrfs_remove(volume, root, key) : result;
}

static enum FatResult new_number(struct FatVolume* volume, struct Root* root, uint64_t* number) {
    struct Item item;

    if (root->next_file == 0) {
        enum FatResult result = btrfs_find(volume, root, (struct Key) { LAST_FILE, 0, 0 }, false, &item);

        if (result != FAT_OK) {
            return result;
        }
        root->next_file = item.key.object < FIRST_FILE ? FIRST_FILE + 1 : item.key.object + 1;
    }
    if (root->next_file >> 40 != 0) {
        return FAT_FULL;
    }
    *number = root->next_file++;
    return FAT_OK;
}

static enum FatResult make_nameless(struct FatVolume* volume, struct Root* root, uint8_t details[FILE_SIZE], uint64_t* file) {
    const struct Btrfs* drive = volume->other_data;
    enum FatResult result = new_number(volume, root, file);

    set64(details, drive->change);
    set32(details + 40, 0); // names
    if (result == FAT_OK) {
        result = put_file(volume, root, *file, details);
    }
    return result == FAT_OK ? set_nameless(volume, root, *file, true) : result;
}

static void fill_details(uint8_t details[FILE_SIZE], uint32_t mode) {
    memset(details, 0, FILE_SIZE);
    set32(details + 52, mode);
    set_time(details + 112, now());
    set_times(details, now());
    set_time(details + 148, now());
}

static enum FatResult free_file(struct FatVolume* volume, FatPlace place) {
    struct Btrfs* drive = volume->other_data;
    uint64_t file = file_of(place);
    struct Buffer* buffer = find_buffer(volume, place);
    uint64_t last = MOST_SIZE;
    uint8_t details[FILE_SIZE];
    struct Root* root;
    struct Item item;
    enum FatResult result = begin(volume, tree_of(place), true, &root);

    if (result == FAT_OK) {
        result = get_file(volume, root, file, details);
    }
    if (result != FAT_OK) {
        return result;
    }
    if (get32(details + 40) > 0) {
        return end(volume, set_nameless(volume, root, file, false));
    }
    if (buffer != NULL) {
        buffer->file = 0;
    }
    while (last > 0) {
        uint64_t bytes = get64(details + 24);

        result = drop_parts(volume, root, file, 0, &last, AT_ONCE, &bytes);
        if (result == FAT_OK) {
            set64(details + 24, bytes);
            set64(details + 16, get64(details + 16) < last ? get64(details + 16) : last);
            result = put_file(volume, root, file, details);
        }
        if (result != FAT_OK) {
            return end(volume, result);
        }
        result = begin(volume, tree_of(place), true, &root);
        if (result != FAT_OK) {
            return result;
        }
    }
    while ((result = btrfs_find(volume, root, (struct Key) { file, 0, 0 }, true, &item)) == FAT_OK && item.key.object == file) {
        result = btrfs_remove(volume, root, item.key);
        if (result != FAT_OK) {
            break;
        }
    }
    if (result == FAT_OK || result == FAT_NOT_FOUND) {
        result = set_nameless(volume, root, file, false);
    }
    drive->file = 0;
    return end(volume, result);
}

// Make a copy of a file in another tree. Both have the same data.
static enum FatResult copy_to_tree(struct FatVolume* volume, FatPlace place, uint64_t tree, uint64_t* copy) {
    struct Btrfs* drive = volume->other_data;
    uint64_t file = file_of(place);
    struct Key key = { file, 0, 0 };
    uint8_t details[FILE_SIZE];
    struct Root* from;
    struct Root* to;
    struct Item item;
    enum FatResult result = begin(volume, tree, false, &to);

    if (result == FAT_OK) {
        result = btrfs_find_root(volume, tree_of(place), &from);
    }
    if (result == FAT_OK) {
        result = get_file(volume, from, file, details);
    }
    if (result != FAT_OK) {
        return result;
    }
    result = make_nameless(volume, to, details, copy);
    for (int i = 1; result == FAT_OK; i++) {
        result = btrfs_find(volume, from, key, true, &item);
        if (result != FAT_OK || item.key.object != file) {
            break;
        }
        key = item.key;
        if ((key.kind == KIND_DATA || key.kind == 24) && item.size <= drive->node_size) { // 24 is for labels
            memcpy(drive->file_item, item.data, item.size);
            result = btrfs_put(volume, to, (struct Key) { *copy, key.kind, key.offset }, drive->file_item, item.size);
            if (result == FAT_OK && key.kind == KIND_DATA && drive->file_item[20] != DATA_INSIDE && get64(drive->file_item + 21) != 0) {
                result = use_part(drive, to, *copy, key.offset, drive->file_item, true);
            }
        }
        if (++key.offset == 0) {
            key.kind++;
        }
        if (result == FAT_OK && i % AT_ONCE == 0) {
            result = begin(volume, tree, false, &to);
            if (result != FAT_OK) {
                return result;
            }
        }
    }
    return end(volume, result == FAT_NOT_FOUND ? FAT_OK : result);
}

// ---- Names ----
// A file is in its folder twice: sorted by the hash of the name, and by when it was added. And
// the file knows its names too.

struct Name {
    uint8_t text[255];
    uint32_t length;
    uint8_t type;
    struct Key target;
};

static uint64_t hash_name(const struct Name* name) {
    return crc32c(~(uint32_t) 1, name->text, name->length);
}

static enum FatResult read_name(const uint8_t* data, uint32_t size, struct Name* name) {
    if (size < 30 || get16(data + 27) > size - 30 || get16(data + 27) > sizeof(name->text)) {
        return FAT_DAMAGED;
    }
    name->target = btrfs_read_key(data);
    name->length = get16(data + 27);
    name->type = data[29];
    memcpy(name->text, data + 30, name->length);
    return FAT_OK;
}

static uint32_t write_name(const struct Btrfs* drive, uint8_t* data, const struct Name* name) {
    btrfs_write_key(data, name->target);
    set64(data + 17, drive->change);
    set16(data + 25, 0);
    set16(data + 27, name->length);
    data[29] = name->type;
    memcpy(data + 30, name->text, name->length);
    return 30 + name->length;
}

// Find one of several names in an item. Header is what comes before each, and its length is at
// length_place. Returns the size of the item if it isn't there.
static uint32_t find_among(const uint8_t* data, uint32_t size, uint32_t header, uint32_t length_place, const struct Name* name) {
    uint32_t place = 0;

    while (place + header <= size) {
        uint32_t length = get16(data + place + length_place);
        uint32_t extra = header == 30 ? get16(data + place + 25) : 0;

        if (length == name->length && length <= size - place - header && memcmp(data + place + header, name->text, length) == 0) {
            return place;
        }
        place += header + length + extra;
    }
    return size;
}

// Add something to an item that can have several, or make it.
static enum FatResult add_part(struct FatVolume* volume, struct Root* root, struct Key key, const uint8_t* part, uint32_t size) {
    struct Btrfs* drive = volume->other_data;
    struct Item item;
    uint32_t before = 0;
    enum FatResult result = btrfs_find_exact(volume, root, key, &item);

    if (result == FAT_OK) {
        before = item.size;
        if (before + size > drive->node_size - NODE_HEADER - ITEM_SIZE) {
            return FAT_FULL;
        }
        memcpy(drive->file_item, item.data, before);
    } else if (result != FAT_NOT_FOUND) {
        return result;
    }
    memcpy(drive->file_item + before, part, size);
    return btrfs_put(volume, root, key, drive->file_item, before + size);
}

static enum FatResult remove_part(struct FatVolume* volume, struct Root* root, struct Key key, uint32_t header, uint32_t length_place, const struct Name* name) {
    struct Btrfs* drive = volume->other_data;
    struct Item item;
    uint32_t size = header + name->length;
    enum FatResult result = btrfs_find_exact(volume, root, key, &item);

    if (result != FAT_OK) {
        return result;
    }
    uint32_t place = find_among(item.data, item.size, header, length_place, name);
    if (place == item.size || item.size > drive->node_size) {
        return FAT_NOT_FOUND;
    }
    if (item.size == size) {
        return btrfs_remove(volume, root, key);
    }
    uint32_t left = item.size - size;
    memcpy(drive->file_item, item.data, place);
    memcpy(drive->file_item + place, item.data + place + size, left - place);
    return btrfs_put(volume, root, key, drive->file_item, left);
}

static enum FatResult change_folder(struct FatVolume* volume, struct Root* root, uint64_t folder, const struct Name* name, bool is_added) {
    uint8_t details[FILE_SIZE];
    enum FatResult result = get_file(volume, root, folder, details);

    if (result != FAT_OK) {
        return result;
    }
    set64(details + 16, get64(details + 16) + (is_added ? 2 : -2) * (int64_t) name->length);
    set_times(details, now());
    return put_file(volume, root, folder, details);
}

static enum FatResult add_name(struct FatVolume* volume, struct Root* root, uint64_t folder, const struct Name* name) {
    struct Btrfs* drive = volume->other_data;
    uint64_t file = name->target.object;
    uint64_t index = 2;
    uint8_t part[300];
    struct Item item;
    enum FatResult result = btrfs_find(volume, root, (struct Key) { folder, KIND_NAME, UINT64_MAX }, false, &item);

    if (result == FAT_OK && item.key.object == folder && item.key.kind == KIND_NAME) {
        index = item.key.offset + 1;
    }
    if (result == FAT_OK && index >= UINT32_MAX) {
        result = FAT_FULL;
    }
    uint32_t size = write_name(drive, part, name);
    if (result == FAT_OK) {
        result = btrfs_put(volume, root, (struct Key) { folder, KIND_NAME, index }, part, size);
    }
    if (result == FAT_OK) {
        result = add_part(volume, root, (struct Key) { folder, KIND_HASH, hash_name(name) }, part, size);
    }
    if (result == FAT_OK) {
        set64(part, index);
        set16(part + 8, name->length);
        memcpy(part + 10, name->text, name->length);
        result = add_part(volume, root, (struct Key) { file, KIND_PARENT, folder }, part, 10 + name->length);
    }
    if (result == FAT_FULL && (drive->uses & USES_FAR_PARENTS)) {
        set64(part, folder);
        set64(part + 8, index);
        set16(part + 16, name->length);
        memcpy(part + 18, name->text, name->length);
        result = add_part(volume, root, (struct Key) { file, KIND_FAR_PARENT, crc32c(folder, name->text, name->length) }, part, 18 + name->length);
    }
    return result == FAT_OK ? change_folder(volume, root, folder, name, true) : result;
}

static enum FatResult remove_from_folder(struct FatVolume* volume, struct Root* root, uint64_t folder, uint32_t index, const struct Name* name) {
    uint64_t file = name->target.object;
    enum FatResult result = btrfs_remove(volume, root, (struct Key) { folder, KIND_NAME, index });

    if (result == FAT_OK) {
        result = remove_part(volume, root, (struct Key) { folder, KIND_HASH, hash_name(name) }, 30, 27, name);
    }
    if (result == FAT_OK) {
        result = remove_part(volume, root, (struct Key) { file, KIND_PARENT, folder }, 10, 8, name);
        if (result == FAT_NOT_FOUND) {
            result = remove_part(volume, root, (struct Key) { file, KIND_FAR_PARENT, crc32c(folder, name->text, name->length) }, 18, 16, name);
        }
    }
    if (result == FAT_OK) {
        result = change_folder(volume, root, folder, name, false);
    }
    return result == FAT_NOT_FOUND ? FAT_DAMAGED : result;
}

// Get the real name that belongs to an entry, which can be older than the drive.
static enum FatResult find_name(struct FatVolume* volume, const struct Root* root, const struct FatEntry* entry, struct Name* name) {
    struct Item item;
    enum FatResult result = btrfs_find_exact(volume, root, (struct Key) { file_of(entry->folder), KIND_NAME, entry->first_index }, &item);

    if (result == FAT_OK) {
        result = read_name(item.data, item.size, name);
    }
    if (result == FAT_OK && name->target.kind != KIND_FILE) {
        return FAT_NOT_ALLOWED; // a subvolume
    }
    return result == FAT_OK && name->target.object != file_of(entry->cluster) ? FAT_NOT_FOUND : result;
}

static enum FatResult is_free_name(struct FatVolume* volume, const struct Root* root, uint64_t folder, const struct Name* name) {
    struct Item item;
    enum FatResult result = btrfs_find_exact(volume, root, (struct Key) { folder, KIND_HASH, hash_name(name) }, &item);

    if (result == FAT_OK && find_among(item.data, item.size, 30, 27, name) != item.size) {
        return FAT_EXISTS; // maybe something that we don't show
    }
    return result == FAT_NOT_FOUND ? FAT_OK : result;
}

// Take away one of the names of a file.
static enum FatResult unlink(struct FatVolume* volume, struct Root* root, const struct FatEntry* entry, const struct Name* name) {
    uint64_t file = name->target.object;
    uint8_t details[FILE_SIZE];
    enum FatResult result = remove_from_folder(volume, root, file_of(entry->folder), entry->first_index, name);

    if (result == FAT_OK) {
        result = get_file(volume, root, file, details);
    }
    if (result != FAT_OK) {
        return result;
    }
    uint32_t names = get32(details + 40);
    names = names > 0 ? names - 1 : 0;
    set32(details + 40, names);
    set_time(details + 124, now());
    result = put_file(volume, root, file, details);
    return result == FAT_OK && names == 0 ? set_nameless(volume, root, file, true) : result;
}

static enum FatResult find_folder(struct FatVolume* volume, const struct Root* root, FatPlace folder, uint8_t details[FILE_SIZE]) {
    if (file_of(folder) == NO_FILE) {
        return FAT_READ_ONLY;
    }
    enum FatResult result = get_file(volume, root, file_of(folder), details);
    return result == FAT_OK && (get64(details + 64) & FLAGS_FIXED) != 0 ? FAT_READ_ONLY : result;
}

static void set_name(struct Name* name, const char* text, uint64_t file, bool is_folder) {
    name->length = strlen(text) < sizeof(name->text) ? strlen(text) : sizeof(name->text);
    memcpy(name->text, text, name->length);
    name->type = is_folder ? TYPE_FOLDER : TYPE_FILE;
    name->target = file_key(file);
}

// A file knows its names in each folder, and without far parents there is a limit to those.
static enum FatResult check_room(struct FatVolume* volume, const struct Root* root, uint64_t file, uint64_t folder, const struct Name* name) {
    const struct Btrfs* drive = volume->other_data;
    struct Item item;

    if (drive->uses & USES_FAR_PARENTS) {
        return FAT_OK;
    }
    enum FatResult result = btrfs_find_exact(volume, root, (struct Key) { file, KIND_PARENT, folder }, &item);
    if (result == FAT_OK) {
        return item.size + 10 + name->length > drive->node_size - NODE_HEADER - ITEM_SIZE ? FAT_FULL : FAT_OK;
    }
    return result == FAT_NOT_FOUND ? FAT_OK : result;
}

// What a link contains is always inside the tree.
static enum FatResult put_target(struct FatVolume* volume, struct Root* root, uint64_t file, const char* target, uint8_t details[FILE_SIZE]) {
    const struct Btrfs* drive = volume->other_data;
    uint32_t size = strlen(target);
    uint8_t part[DATA_HEADER + FAT_NAME_SIZE] = { 0 };

    set64(part, drive->change);
    set64(part + 8, size);
    memcpy(part + DATA_HEADER, target, size);
    set64(details + 16, size);
    set64(details + 24, size);
    return btrfs_put(volume, root, (struct Key) { file, KIND_DATA, 0 }, part, DATA_HEADER + size);
}

static enum FatResult btrfs_make(struct FatVolume* volume, FatPlace folder, const char* text, const struct OtherNew* new) {
    bool is_folder = new->is_folder;
    FatPlace place = new->place;
    uint64_t tree = tree_of(folder);
    uint64_t file = file_of(place);
    uint8_t above[FILE_SIZE], details[FILE_SIZE];
    struct Name name;
    struct Root* root;
    enum FatResult result = begin(volume, tree, false, &root);
    bool is_copied = false;

    if (result == FAT_OK) {
        result = find_folder(volume, root, folder, above);
    }
    set_name(&name, text, 0, is_folder);
    name.type = new->target != NULL ? TYPE_LINK : name.type;
    if (result == FAT_OK) {
        result = is_free_name(volume, root, file_of(folder), &name);
    }
    if (result == FAT_OK && place != 0 && find_buffer(volume, place) != NULL) {
        result = write_buffer(volume, find_buffer(volume, place));
    }
    if (result == FAT_OK && place != 0 && tree_of(place) != tree) {
        result = copy_to_tree(volume, place, tree, &file);
        is_copied = true;
    }
    if (result != FAT_OK) {
        return result;
    }

    fill_details(details, is_folder ? MODE_FOLDER | 0755 | (get32(above + 52) & MODE_GROUP) : new->target != NULL ? MODE_LINK | 0777 : MODE_FILE | 0644);
    if (place == 0) {
        set64(details + 64, get64(above + 64) & NOT_COPIED_FLAGS);
        result = make_nameless(volume, root, details, &file);
        if (result == FAT_OK && new->target != NULL) {
            result = put_target(volume, root, file, new->target, details);
        }
    } else {
        result = get_file(volume, root, file, details);
    }
    if (result == FAT_OK) {
        set64(details + 64, get64(details + 64) | (get64(above + 64) & INHERITED_FLAGS));
        memcpy(details + 44, above + 44, 8); // it belongs to whom the folder belongs to, if nobody else is given
        if (new->has_owner) {
            set32(details + 44, new->user);
            set32(details + 48, get32(above + 52) & MODE_GROUP ? get32(above + 48) : new->group);
        }
        set32(details + 40, 1);
        result = put_file(volume, root, file, details);
    }
    if (result == FAT_OK) {
        name.target = file_key(file);
        result = add_name(volume, root, file_of(folder), &name);
    }
    if (result == FAT_OK) {
        result = set_nameless(volume, root, file, false);
    }
    result = end(volume, result);
    return result == FAT_OK && is_copied ? free_file(volume, place) : result;
}

static enum FatResult btrfs_add_link(struct FatVolume* volume, const struct FatEntry* entry, FatPlace folder, const char* text) {
    uint64_t file = file_of(entry->cluster);
    uint8_t above[FILE_SIZE], details[FILE_SIZE];
    struct Name name;
    struct Root* root;
    enum FatResult result = begin(volume, tree_of(folder), false, &root);

    if (result == FAT_OK && tree_of(entry->cluster) != tree_of(folder)) {
        return FAT_OTHER_PART;
    }
    if (result == FAT_OK) {
        result = find_folder(volume, root, folder, above);
    }
    if (result == FAT_OK) {
        result = get_file(volume, root, file, details);
    }
    if (result != FAT_OK) {
        return result;
    }
    uint32_t kind = get32(details + 52) & MODE_KIND;
    uint32_t names = get32(details + 40);
    if (kind == MODE_FOLDER || (get64(details + 64) & FLAGS_FIXED) != 0) {
        return FAT_READ_ONLY;
    }
    if (names == 0 || names >= MOST_NAMES) {
        return names == 0 ? FAT_NOT_FOUND : FAT_FULL;
    }
    set_name(&name, text, file, false);
    name.type = kind == MODE_LINK ? TYPE_LINK : TYPE_FILE;
    result = is_free_name(volume, root, file_of(folder), &name);
    if (result == FAT_OK) {
        result = check_room(volume, root, file, file_of(folder), &name);
    }
    if (result != FAT_OK) {
        return result;
    }

    set32(details + 40, names + 1);
    set_time(details + 124, now());
    result = put_file(volume, root, file, details);
    return end(volume, result == FAT_OK ? add_name(volume, root, file_of(folder), &name) : result);
}

static enum FatResult btrfs_remove_name(struct FatVolume* volume, const struct FatEntry* entry) {
    uint8_t details[FILE_SIZE];
    struct Name name;
    struct Root* root;
    struct Item item;
    enum FatResult result = begin(volume, tree_of(entry->folder), true, &root);

    if (result == FAT_OK) {
        result = find_folder(volume, root, entry->folder, details);
    }
    if (result == FAT_OK) {
        result = find_name(volume, root, entry, &name);
    }
    if (result == FAT_OK) {
        result = get_file(volume, root, name.target.object, details);
    }
    if (result == FAT_OK && (get64(details + 64) & FLAGS_FIXED) != 0) {
        result = FAT_READ_ONLY;
    }
    if (result == FAT_OK && entry->is_folder) {
        result = btrfs_find(volume, root, (struct Key) { file_of(entry->cluster), KIND_NAME, 0 }, true, &item);
        if (result == FAT_OK && item.key.object == file_of(entry->cluster) && item.key.kind == KIND_NAME) {
            return FAT_NOT_EMPTY;
        }
        result = result == FAT_NOT_FOUND ? FAT_OK : result;
    }
    return result == FAT_OK ? end(volume, unlink(volume, root, entry, &name)) : result;
}

// Is this folder the other one, or somewhere in it?
static enum FatResult is_inside(struct FatVolume* volume, const struct Root* root, uint64_t folder, uint64_t other) {
    for (int i = 0; i < 1000 && folder != FIRST_FILE; i++) {
        struct Item item;

        if (folder == other) {
            return FAT_NOT_ALLOWED;
        }
        enum FatResult result = btrfs_find(volume, root, (struct Key) { folder, KIND_PARENT, 0 }, true, &item);
        if (result != FAT_OK || item.key.object != folder || item.key.kind != KIND_PARENT) {
            return result == FAT_OK || result == FAT_NOT_FOUND ? FAT_DAMAGED : result;
        }
        folder = item.key.offset;
    }
    return folder == FIRST_FILE ? FAT_OK : FAT_DAMAGED;
}

static enum FatResult btrfs_rename(struct FatVolume* volume, const struct FatEntry* entry, FatPlace folder, const char* text, const struct FatEntry* replaced) {
    uint64_t tree = tree_of(folder);
    bool is_far = tree_of(entry->folder) != tree;
    uint64_t file = file_of(entry->cluster);
    uint8_t details[FILE_SIZE];
    struct Name old, old_replaced, name;
    struct Root* root;
    struct Root* from;
    enum FatResult result = begin(volume, tree_of(entry->folder), false, &from);

    if (result == FAT_OK) {
        result = begin(volume, tree, false, &root);
    }
    if (result == FAT_OK) {
        result = find_folder(volume, from, entry->folder, details);
    }
    if (result == FAT_OK) {
        result = find_folder(volume, root, folder, details);
    }
    if (result == FAT_OK) {
        result = find_name(volume, from, entry, &old);
    }
    if (result == FAT_OK && replaced != NULL) {
        result = find_name(volume, root, replaced, &old_replaced);
    }
    if (result == FAT_OK && entry->is_folder) {
        result = is_far ? FAT_NOT_ALLOWED : is_inside(volume, root, file_of(folder), file);
    }
    set_name(&name, text, file, entry->is_folder);
    name.type = result == FAT_OK ? old.type : name.type;
    if (result == FAT_OK && replaced == NULL) {
        result = is_free_name(volume, root, file_of(folder), &name);
    }
    if (result == FAT_OK) {
        result = get_file(volume, from, file, details);
    }
    if (result == FAT_OK && (get64(details + 64) & FLAGS_FIXED) != 0) {
        result = FAT_READ_ONLY;
    }
    if (result == FAT_OK && !is_far) {
        result = check_room(volume, root, file, file_of(folder), &name);
    }
    if (result == FAT_OK && is_far) {
        result = find_buffer(volume, entry->cluster) != NULL ? write_buffer(volume, find_buffer(volume, entry->cluster)) : FAT_OK;
        if (result == FAT_OK) {
            result = copy_to_tree(volume, entry->cluster, tree, &file);
        }
    }
    if (result != FAT_OK) {
        return result;
    }

    if (replaced != NULL) {
        result = unlink(volume, root, replaced, &old_replaced);
    }
    if (result == FAT_OK) {
        result = is_far ? unlink(volume, from, entry, &old) : remove_from_folder(volume, from, file_of(entry->folder), entry->first_index, &old);
    }
    name.target = file_key(file);
    if (result == FAT_OK) {
        result = add_name(volume, root, file_of(folder), &name);
    }
    if (result == FAT_OK) {
        result = get_file(volume, root, file, details);
    }
    if (result == FAT_OK) {
        set32(details + 40, is_far ? 1 : get32(details + 40));
        set_time(details + 124, now());
        result = put_file(volume, root, file, details);
    }
    if (result == FAT_OK && is_far) {
        result = set_nameless(volume, root, file, false);
    }
    result = end(volume, result);
    return result == FAT_OK && is_far ? free_file(volume, entry->cluster) : result;
}

// ---- What is in files ----

static bool can_change(const uint8_t details[FILE_SIZE]) {
    return (get32(details + 52) & MODE_KIND) == MODE_FILE && (get64(details + 64) & FLAGS_FIXED) == 0;
}

static enum FatResult begin_file(struct FatVolume* volume, FatPlace place, bool is_freeing, struct Root** root, uint8_t details[FILE_SIZE]) {
    enum FatResult result = begin(volume, tree_of(place), is_freeing, root);

    if (result == FAT_OK) {
        result = get_file(volume, *root, file_of(place), details);
    }
    return result == FAT_OK && !can_change(details) ? FAT_READ_ONLY : result;
}

static enum FatResult btrfs_write(struct FatVolume* volume, FatPlace* place, uint64_t sector, uint32_t count, const uint8_t* data) {
    struct Btrfs* drive = volume->other_data;
    uint64_t position = sector * SECTOR_SIZE;
    uint64_t left = (uint64_t) count * SECTOR_SIZE;
    uint8_t details[FILE_SIZE];
    struct Root* root;
    enum FatResult result;

    if (*place == 0) {
        uint64_t file;

        // it gets a name later
        result = begin(volume, TREE_MAIN, false, &root);
        if (result != FAT_OK) {
            return result;
        }
        fill_details(details, MODE_FILE | 0644);
        result = end(volume, make_nameless(volume, root, details, &file));
        if (result != FAT_OK) {
            return result;
        }
        *place = make_place(TREE_MAIN, file);
    }
    while (left > 0) {
        uint32_t size = BUFFER_STEP - position % BLOCK_SIZE;

        size = left < size ? left : size;
        result = begin_file(volume, *place, false, &root, details);
        if (result == FAT_OK) {
            result = keep_blocks(volume, size + 2 * BLOCK_SIZE);
        }
        if (result == FAT_OK) {
            result = buffers_add(volume, &drive->buffers, BLOCK_SIZE, write_buffer, *place, position, size, data);
        }
        if (result != FAT_OK) {
            return result;
        }
        position += size;
        data += size;
        left -= size;
    }
    return FAT_OK;
}

static enum FatResult btrfs_reserve(struct FatVolume* volume, FatPlace place, uint64_t sector) {
    struct Btrfs* drive = volume->other_data;
    uint64_t size = (sector + 1) * SECTOR_SIZE;
    uint8_t details[FILE_SIZE];
    struct Root* root;
    enum FatResult result = begin_file(volume, place, false, &root, details);

    if (result != FAT_OK) {
        return result;
    }
    const struct Buffer* buffer = find_buffer(volume, place);
    uint64_t has = get64(details + 16);
    has = buffer != NULL && buffer->end > has ? buffer->end : has;
    uint64_t needed = (size > has ? size - has : 0) + NUM_BUFFERS * BUFFER_SIZE;
    if (btrfs_all_room(drive, SPACE_FILES) >= needed) {
        return FAT_OK;
    }
    if (size > has && size - has > BUFFER_STEP) {
        return FAT_FULL; // maybe less fits
    }
    return keep_blocks(volume, BUFFER_STEP + 2 * BLOCK_SIZE); // as much as is written at once
}

// Cut a file that is in the tree.
static enum FatResult cut_inside(struct FatVolume* volume, struct Root* root, FatPlace place, uint8_t details[FILE_SIZE], uint32_t size) {
    struct Btrfs* drive = volume->other_data;
    uint8_t block[DATA_HEADER + 2 * SECTOR_SIZE];
    uint64_t last = BLOCK_SIZE;
    uint64_t bytes = get64(details + 24);
    enum FatResult result;

    if (size > 2 * SECTOR_SIZE) {
        return move_out(volume, root, place, details);
    }
    memset(block, 0, DATA_HEADER);
    result = other_read(volume, place, 0, 2, block + DATA_HEADER);
    if (result == FAT_OK) {
        result = drop_parts(volume, root, file_of(place), 0, &last, 1, &bytes);
    }
    if (result == FAT_OK && size > 0) {
        set64(block, drive->change);
        set64(block + 8, size);
        block[20] = DATA_INSIDE;
        bytes += size;
        result = btrfs_put(volume, root, (struct Key) { file_of(place), KIND_DATA, 0 }, block, DATA_HEADER + size);
    }
    set64(details + 24, bytes);
    return result;
}

// Only for what is in the tree, so write its buffer first.
static enum FatResult set_size(struct FatVolume* volume, FatPlace place, uint64_t size, struct Root** root, uint8_t details[FILE_SIZE]) {
    uint64_t file = file_of(place);
    uint64_t old_size = get64(details + 16);
    uint64_t last = MOST_SIZE;
    struct Item item;

    if (size == old_size) {
        return FAT_OK;
    }
    enum FatResult result = btrfs_find_exact(volume, *root, (struct Key) { file, KIND_DATA, 0 }, &item);
    if (result == FAT_OK && item.size >= DATA_HEADER && item.data[20] == DATA_INSIDE) {
        result = size < old_size ? cut_inside(volume, *root, place, details, size) : move_out(volume, *root, place, details);
    } else if (result == FAT_NOT_FOUND) {
        result = FAT_OK;
    }
    if (size > old_size) {
        if (result == FAT_OK) {
            result = fill_gap(volume, *root, file, round_up(old_size), round_up(size));
        }
        set64(details + 16, size);
        return end(volume, result == FAT_OK ? put_file(volume, *root, file, details) : result);
    }
    while (result == FAT_OK && last > round_up(size)) {
        uint64_t bytes = get64(details + 24);

        result = drop_parts(volume, *root, file, round_up(size), &last, AT_ONCE, &bytes);
        set64(details + 24, bytes);
        uint64_t now_size = last > round_up(size) ? last : size;
        set64(details + 16, now_size < old_size ? now_size : old_size);
        if (result == FAT_OK) {
            result = put_file(volume, *root, file, details);
        }
        if (result == FAT_OK && last > round_up(size)) {
            result = begin(volume, tree_of(place), true, root);
            if (result != FAT_OK) {
                return result;
            }
        }
    }
    return end(volume, result);
}

static enum FatResult btrfs_cut(struct FatVolume* volume, FatPlace place, uint64_t num_sectors) {
    struct Buffer* buffer = find_buffer(volume, place);
    uint8_t details[FILE_SIZE];
    struct Root* root;
    enum FatResult result = begin_file(volume, place, true, &root, details);

    if (result == FAT_OK && buffer != NULL && buffer->file == place) {
        result = write_buffer(volume, buffer);
        if (result == FAT_OK) {
            result = get_file(volume, root, file_of(place), details);
        }
    }
    if (result != FAT_OK || num_sectors * SECTOR_SIZE >= get64(details + 16)) {
        return result;
    }
    return set_size(volume, place, num_sectors * SECTOR_SIZE, &root, details);
}

// A small file that was never written before goes into the tree, together with its size.
static enum FatResult write_inside(struct FatVolume* volume, struct Root* root, struct Buffer* buffer, uint8_t details[FILE_SIZE], uint64_t size) {
    struct Btrfs* drive = volume->other_data;
    uint64_t file = file_of(buffer->file);
    uint64_t last = BLOCK_SIZE;
    uint64_t bytes = get64(details + 24);
    uint8_t* part = drive->file_item;
    enum FatResult result = drop_parts(volume, root, file, 0, &last, INT32_MAX, &bytes);

    memset(part, 0, DATA_HEADER);
    set64(part, drive->change);
    set64(part + 8, size);
    memcpy(part + DATA_HEADER, buffer->data, size);
    if (result == FAT_OK) {
        result = btrfs_put(volume, root, (struct Key) { file, KIND_DATA, 0 }, part, DATA_HEADER + size);
    }
    set64(details + 24, bytes + size);
    set64(details + 16, size);
    buffer->file = 0;
    return result;
}

static enum FatResult btrfs_save(struct FatVolume* volume, FatPlace place, uint64_t size, uint32_t date) {
    const struct Btrfs* drive = volume->other_data;
    uint8_t details[FILE_SIZE];
    struct Root* root;
    enum FatResult result = begin_file(volume, place, false, &root, details);

    if (result == FAT_FULL) { // making it smaller is still fine
        result = begin_file(volume, place, true, &root, details);
    }
    struct Buffer* buffer = find_buffer(volume, place);
    if (result != FAT_OK) {
        return result;
    }
    if (buffer != NULL && buffer->start == 0 && size > 0 && size <= MOST_INSIDE && size <= drive->node_size / 4 && get64(details + 16) <= BLOCK_SIZE) {
        result = end(volume, write_inside(volume, root, buffer, details, size));
    } else if (buffer != NULL) {
        result = write_buffer(volume, buffer);
        if (result == FAT_OK) {
            result = get_file(volume, root, file_of(place), details);
        }
    }
    if (result == FAT_OK) {
        result = set_size(volume, place, size, &root, details);
    }
    if (result != FAT_OK) {
        return result;
    }
    set_times(details, date);
    return end(volume, put_file(volume, root, file_of(place), details));
}

static enum FatResult btrfs_set_details(struct FatVolume* volume, const struct FatEntry* entry, int changes) {
    uint8_t details[FILE_SIZE];
    struct Root* root;
    enum FatResult result = begin(volume, tree_of(entry->cluster), true, &root);

    if (result == FAT_OK) {
        result = get_file(volume, root, file_of(entry->cluster), details);
    }
    if (result != FAT_OK || (get64(details + 64) & FLAGS_FIXED) != 0) {
        return result != FAT_OK ? result : FAT_READ_ONLY;
    }
    if (changes & CHANGE_READ_ONLY) {
        uint32_t mode = get32(details + 52);

        if ((mode & MODE_KIND) != MODE_FILE && !entry->is_folder) {
            return FAT_READ_ONLY; // a link, which Linux never looks at this for
        }
        set32(details + 52, entry->is_read_only ? mode & ~(uint32_t) 0222 : mode | 0200);
        set_time(details + 124, now());
    }
    if (changes & CHANGE_MODE) {
        uint32_t mode = get32(details + 52);

        if ((mode & MODE_KIND) == MODE_LINK) {
            return FAT_READ_ONLY;
        }
        set32(details + 52, (mode & ~(uint32_t) 07777) | (entry->mode & 07777));
        set_time(details + 124, now());
    }
    if (changes & CHANGE_OWNER) {
        set32(details + 44, entry->user);
        set32(details + 48, entry->group);
        if ((get32(details + 52) & MODE_KIND) == MODE_FILE) { // it would run as somebody else now
            set32(details + 52, get32(details + 52) & ~(uint32_t) MODE_OTHER_USER);
        }
        set_time(details + 124, now());
    }
    if (changes & CHANGE_DATE) {
        set_times(details, entry->changed);
    }
    if (changes & CHANGE_NO_SUMS) {
        set64(details + 64, get64(details + 64) | FLAG_NO_SUMS | FLAG_NO_COPY);
    }
    return end(volume, put_file(volume, root, file_of(entry->cluster), details));
}

const struct OtherChanges btrfs_changes = {
    .make = btrfs_make,
    .add_name = btrfs_add_link,
    .remove_name = btrfs_remove_name,
    .rename = btrfs_rename,
    .free = free_file,
    .write = btrfs_write,
    .reserve = btrfs_reserve,
    .cut = btrfs_cut,
    .save = btrfs_save,
    .set_details = btrfs_set_details,
    .commit = commit,
};
