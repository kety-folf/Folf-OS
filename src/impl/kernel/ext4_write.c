#include "ext4_parts.h"
#include "file_date.h"
#include "memory.h"
#include "string.h"

// Changes files on ext2, ext3 and ext4 (see ext4_parts.h).
//
// Names, sizes and where files are get saved together. What is in files is written before that,
// and in its old place if there is one, as Linux does it.
//
// If something goes wrong halfway, all changes since the last time are forgotten, and the drive
// can only be read from then on. What it has is still fine.

#define KEPT_BLOCKS 32 // space for names and for where files are
#define MOST_LINKS 65000

#define MODE_GROUP 02000 // what is made in there has the same group
#define MODE_OTHER_USER 06000 // programs run as whom they belong to
#define DATE_CHANGED 12 // places in an inode, and where more bits of it are
#define DATE_WRITTEN 16
#define DATE_READ 8
#define DATE_GONE 20 // or the next file without a name
#define NUM_LINKS 26
#define DATE_MADE 144
#define FIRST_NAMELESS 232 // in the header

static enum FatResult commit(struct FatVolume* volume);
static enum FatResult free_file(struct FatVolume* volume, FatPlace place);

// ---- When something goes wrong ----

void ext4_end_changes(struct Ext4* drive) {
    buffers_forget(&drive->buffers);
    memory_free(drive->freed);
    drive->freed = NULL;
    drive->num_freed = 0;
    drive->freed_room = 0;
    drive->num_waiting = 0;
    drive->is_started = false;
}

// Say how a change went.
static enum FatResult end(struct FatVolume* volume, enum FatResult result) {
    if (result != FAT_OK && volume->can_write) {
        ext4_end_changes(volume->other_data);
        volume->can_write = false;
        volume->is_dirty = false;
        ext4_read_again(volume);
    }
    return result;
}

// ---- Details ----

static uint32_t now() {
    return fat_date_now();
}

static uint64_t number_of(FatPlace place) {
    return place == 0 ? ROOT_FOLDER : place;
}

static void set_date(const struct Ext4* drive, struct Inode* inode, uint32_t place, uint32_t date) {
    static const uint8_t more[][2] = { { DATE_CHANGED, 132 }, { DATE_WRITTEN, 136 }, { DATE_READ, 140 }, { DATE_MADE, 148 } };
    uint64_t seconds = file_date_to_seconds(date);

    if (place != DATE_MADE || ext4_has_extra(drive, inode, DATE_MADE + 4)) {
        set32(inode->data + place, seconds);
    }
    for (size_t i = 0; i < sizeof(more) / sizeof(more[0]); i++) {
        if (more[i][0] == place && ext4_has_extra(drive, inode, more[i][1] + 4)) {
            set32(inode->data + more[i][1], (seconds - (int32_t) seconds) >> 32 & 3);
        }
    }
}

static void set_dates(const struct Ext4* drive, struct Inode* inode, uint32_t date) {
    set_date(drive, inode, DATE_CHANGED, now());
    set_date(drive, inode, DATE_WRITTEN, date);
}

static uint32_t get_links(const struct Inode* inode) {
    return get16(inode->data + NUM_LINKS);
}

// A folder with too many others in it has 1.
static void change_links(struct Inode* inode, int by) {
    uint32_t links = get_links(inode);

    if (ext4_inode_kind(inode) == KIND_FOLDER && (links == 1 || links + by >= MOST_LINKS)) {
        links = 1;
    } else {
        links += by;
    }
    set16(inode->data + NUM_LINKS, links);
}

static uint64_t count_to(const struct Ext4* drive, uint64_t size) { // in blocks
    return (size + drive->block_size - 1) / drive->block_size;
}

static enum FatResult load_folder(struct FatVolume* volume, FatPlace place, struct Inode* inode) {
    enum FatResult result = ext4_load_inode(volume, place, inode);

    if (result == FAT_OK && ext4_inode_kind(inode) != KIND_FOLDER) {
        return FAT_NOT_A_FOLDER;
    }
    return result == FAT_OK && (ext4_flags(inode) & FLAGS_FIXED) ? FAT_READ_ONLY : result;
}

// ---- Data that isn't on the drive yet ----

static enum FatResult write_part(struct FatVolume* volume, struct Inode* inode, uint64_t first, uint32_t left, const uint8_t* data, uint64_t* near, uint32_t* written) {
    struct Ext4* drive = volume->other_data;
    struct Mapping mapping;
    enum FatResult result = ext4_find_block(volume, inode, first, &mapping);

    if (result != FAT_OK) {
        return end(volume, result);
    }
    uint32_t count = mapping.count < left ? mapping.count : left;
    uint64_t block = mapping.block;
    if (block == 0) {
        result = ext4_take_blocks(volume, *near, count, &block, &count);
        if (result == FAT_FULL) {
            return result;
        }
    }
    if (result == FAT_OK) {
        result = other_write_bytes(volume, block * drive->block_size, (uint64_t) count * drive->block_size, data);
    }
    if (result == FAT_OK && mapping.block == 0) {
        result = ext4_add_part(volume, inode, first, block, count);
    } else if (result == FAT_OK && mapping.is_empty) {
        result = ext4_use_part(volume, inode, first, count);
    }
    *near = block + count;
    *written = count;
    return end(volume, result);
}

static enum FatResult write_buffer(struct FatVolume* volume, struct Buffer* buffer) {
    struct Ext4* drive = volume->other_data;
    struct Inode* inode = &drive->one;
    struct Buffer full = *buffer;
    uint64_t first = full.start / drive->block_size;
    uint32_t count = full.size / drive->block_size;
    uint64_t near = ext4_group_start(drive, (full.file - 1) / drive->inodes_per_group);
    struct Mapping mapping;
    enum FatResult result = ext4_load_inode(volume, full.file, inode);

    buffer->file = 0;
    if (result == FAT_OK && first > 0) {
        result = ext4_find_block(volume, inode, first - 1, &mapping);
        near = result == FAT_OK && mapping.block != 0 ? mapping.block + 1 : near;
    }
    if (result != FAT_OK) {
        return end(volume, result);
    }
    for (uint32_t done = 0; done < count && result == FAT_OK;) {
        uint32_t written = 0;

        result = write_part(volume, inode, first + done, count - done, full.data + (uint64_t) done * drive->block_size, &near, &written);
        done += written;
        if (result == FAT_OK) {
            uint64_t last = (first + done) * drive->block_size;

            last = last < full.end ? last : full.end;
            if (last > ext4_size(drive, inode)) {
                ext4_set_size(drive, inode, last);
            }
        }
    }
    if (!volume->can_write) {
        return result;
    }
    enum FatResult problem = ext4_save_inode(volume, inode);
    return problem != FAT_OK ? end(volume, problem) : result;
}

enum FatResult ext4_read(struct FatVolume* volume, FatPlace file, uint64_t sector, uint32_t count, uint8_t* data) {
    struct Ext4* drive = volume->other_data;
    enum FatResult result = other_read(volume, file, sector, count, data);

    if (result == FAT_OK) {
        buffers_show(&drive->buffers, file, sector, count, data);
    }
    return result;
}

static enum FatResult commit(struct FatVolume* volume) {
    struct Ext4* drive = volume->other_data;

    if (!drive->is_started || !volume->is_dirty) {
        return FAT_OK;
    }
    enum FatResult problem = buffers_write(volume, &drive->buffers, write_buffer); // if only this didn't fit, the rest is fine
    if (!volume->can_write) {
        return problem;
    }
    enum FatResult result = ext4_save_changes(volume);
    if (result == FAT_OK && !volume->device->flush(volume->device)) { // files can change without anything else
        result = FAT_DEVICE_ERROR;
    }
    if (result != FAT_OK) {
        return end(volume, result);
    }
    buffers_forget(&drive->buffers);
    volume->is_dirty = false;
    return problem;
}

// ---- Before a change ----

// How much to free before looking if everything still fits in the journal
static int most_at_once(const struct Ext4* drive) {
    uint32_t most = ext4_most_changes(drive) / 16;

    return most < 8 ? 8 : most > 64 ? 64 : most;
}

static enum FatResult keep_changes(struct FatVolume* volume) {
    const struct Ext4* drive = volume->other_data;

    if (drive->changed.count + ext4_count_maps(drive) <= ext4_most_changes(drive) / 2) {
        return FAT_OK;
    }
    enum FatResult result = commit(volume);
    volume->is_dirty = volume->can_write;
    return result;
}

// Files without a name were open when the power went off. Linux also puts those there that it
// was making smaller.
static enum FatResult finish_nameless(struct FatVolume* volume) {
    struct Ext4* drive = volume->other_data;
    struct Inode* inode = &drive->one;

    for (uint32_t i = 0; get32(drive->header + FIRST_NAMELESS) != 0; i++) {
        uint64_t number = get32(drive->header + FIRST_NAMELESS);
        enum FatResult result = i >= drive->num_inodes ? FAT_DAMAGED : ext4_load_inode(volume, number, inode);

        if (result != FAT_OK) {
            return end(volume, result);
        }
        if (get_links(inode) == 0) {
            result = free_file(volume, number);
        } else {
            uint64_t last = count_to(drive, ext4_size(drive, inode));
            uint64_t left = last + 1;

            while (left > last && result == FAT_OK) {
                result = ext4_cut(volume, inode, last, most_at_once(drive), &left);
                if (result == FAT_OK) {
                    result = ext4_save_inode(volume, inode);
                }
                result = result == FAT_OK ? keep_changes(volume) : end(volume, result);
                if (result == FAT_OK) {
                    result = ext4_load_inode(volume, number, inode);
                }
            }
            if (result == FAT_OK) {
                set32(drive->header + FIRST_NAMELESS, get32(inode->data + DATE_GONE));
                ext4_change(drive, drive->header_block);
                set32(inode->data + DATE_GONE, 0);
                result = end(volume, ext4_save_inode(volume, inode));
            }
        }
        if (result != FAT_OK) {
            return result;
        }
    }
    return FAT_OK;
}

static uint64_t room(const struct Ext4* drive) {
    return drive->num_free > drive->num_reserved ? drive->num_free - drive->num_reserved : 0;
}

// Make sure that so many blocks are free, and some for where they are.
static enum FatResult keep_blocks(struct FatVolume* volume, uint64_t count) {
    struct Ext4* drive = volume->other_data;

    for (int tries = 0;; tries++) {
        uint64_t needed = count + buffers_count(&drive->buffers) / drive->block_size;

        if (room(drive) >= needed + needed / 64 + KEPT_BLOCKS) {
            return FAT_OK;
        }
        if (tries > 0 || (drive->num_waiting == 0 && buffers_count(&drive->buffers) == 0)) {
            return FAT_FULL;
        }
        enum FatResult result = commit(volume);
        volume->is_dirty = volume->can_write;
        if (result != FAT_OK) {
            return result;
        }
    }
}

// Call this before each change, when nothing is halfway.
static enum FatResult begin(struct FatVolume* volume, bool is_freeing) {
    struct Ext4* drive = volume->other_data;

    if (!volume->can_write) {
        return FAT_READ_ONLY;
    }
    volume->is_dirty = true;
    volume->is_quiet = false;
    if (!drive->is_started) {
        enum FatResult result = ext4_finish_journal(volume);
        if (result != FAT_OK) {
            return end(volume, result);
        }
        drive->is_started = true;
        result = finish_nameless(volume);
        if (result != FAT_OK) {
            return result;
        }
    }
    enum FatResult result = keep_changes(volume);
    return result == FAT_OK && !is_freeing ? keep_blocks(volume, 0) : result;
}

// ---- Files without a name ----

// They are in a list, so that whoever uses the drive next can free them.
static enum FatResult add_nameless(struct FatVolume* volume, struct Inode* inode) { // doesn't save it
    struct Ext4* drive = volume->other_data;

    set32(inode->data + DATE_GONE, get32(drive->header + FIRST_NAMELESS));
    set32(drive->header + FIRST_NAMELESS, inode->number);
    ext4_change(drive, drive->header_block);
    return FAT_OK;
}

static enum FatResult remove_nameless(struct FatVolume* volume, struct Inode* inode) { // the same
    struct Ext4* drive = volume->other_data;
    struct Inode* before = &drive->other;
    uint32_t next = get32(drive->header + FIRST_NAMELESS);
    uint32_t after = get32(inode->data + DATE_GONE);

    set32(inode->data + DATE_GONE, 0);
    if (next == inode->number) {
        set32(drive->header + FIRST_NAMELESS, after);
        ext4_change(drive, drive->header_block);
        return FAT_OK;
    }
    for (uint32_t i = 0; next != 0 && i < drive->num_inodes; i++) {
        enum FatResult result = ext4_load_inode(volume, next, before);

        if (result != FAT_OK) {
            return result;
        }
        next = get32(before->data + DATE_GONE);
        if (next == inode->number) {
            set32(before->data + DATE_GONE, after);
            return ext4_save_inode(volume, before);
        }
    }
    return FAT_DAMAGED;
}

// What is the same for all new files.
static enum FatResult new_inode(struct FatVolume* volume, const struct Inode* above, uint32_t mode, struct Inode* inode) {
    struct Ext4* drive = volume->other_data;
    uint64_t number;
    enum FatResult result = ext4_take_inode(volume, above->number, (mode & KIND_MASK) == KIND_FOLDER, &number);

    if (result != FAT_OK) {
        return result;
    }
    inode->number = number;
    memset(inode->data, 0, drive->inode_size);
    set16(inode->data, mode);
    if (drive->inode_size > OLD_INODE_SIZE) {
        uint32_t extra = get16(drive->header + 0x15E);
        set16(inode->data + OLD_INODE_SIZE, extra >= 28 && extra % 4 == 0 && OLD_INODE_SIZE + extra <= drive->inode_size ? extra : 28);
    }
    set32(inode->data + 100, crc32c(now(), &drive->next_change, sizeof(drive->next_change)) + number); // a different one each time
    set_dates(drive, inode, now());
    set_date(drive, inode, DATE_READ, now());
    set_date(drive, inode, DATE_MADE, now());
    ext4_start_map(drive, inode);
    return FAT_OK;
}

static void set_owner(struct Inode* inode, uint32_t user, uint32_t group) {
    set16(inode->data + 2, user);
    set16(inode->data + 120, user >> 16);
    set16(inode->data + 24, group);
    set16(inode->data + 122, group >> 16);
}

// It belongs to whom the folder belongs to, if nobody else is given.
static void set_first_owner(struct Inode* inode, const struct Inode* above, const struct OtherNew* new) {
    uint32_t user = get16(above->data + 2) | (uint32_t) get16(above->data + 120) << 16;
    uint32_t group = get16(above->data + 24) | (uint32_t) get16(above->data + 122) << 16;
    bool has_same_group = !new->has_owner || (get16(above->data) & MODE_GROUP);

    set_owner(inode, new->has_owner ? new->user : user, has_same_group ? group : new->group);
}

// A short path is in the inode itself, where other files say which blocks they have.
static enum FatResult put_target(struct FatVolume* volume, struct Inode* inode, const char* target) {
    struct Ext4* drive = volume->other_data;
    uint32_t size = strlen(target);
    uint64_t block;
    uint32_t count;

    if (size < BLOCK_LIST_SIZE) {
        memset(inode->data + BLOCK_LIST, 0, BLOCK_LIST_SIZE);
        memcpy(inode->data + BLOCK_LIST, target, size);
        set32(inode->data + 32, ext4_flags(inode) & ~(uint32_t) FLAG_PARTS);
        ext4_set_size(drive, inode, size);
        return FAT_OK;
    }
    enum FatResult result = ext4_take_blocks(volume, ext4_group_start(drive, (inode->number - 1) / drive->inodes_per_group), 1, &block, &count);
    if (result == FAT_OK) {
        memset(drive->spare, 0, drive->block_size);
        memcpy(drive->spare, target, size);
        result = other_write_bytes(volume, block * drive->block_size, drive->block_size, drive->spare);
    }
    if (result == FAT_OK) {
        ext4_set_size(drive, inode, size);
        result = ext4_add_part(volume, inode, 0, block, 1);
    }
    return result;
}

// More details of a file can be in a block of their own, which others can have too.
static enum FatResult free_labels(struct FatVolume* volume, struct Inode* inode) {
    struct Ext4* drive = volume->other_data;
    uint64_t number = get32(inode->data + 104) | (uint64_t) get16(inode->data + 118) << 32;
    struct Block* block;

    if (number == 0) {
        return FAT_OK;
    }
    enum FatResult result = ext4_load(volume, number, &block);
    if (result != FAT_OK || get32(block->data) != 0xEA020000 || get32(block->data + 4) == 0) {
        return result == FAT_OK ? FAT_DAMAGED : result;
    }
    set32(inode->data + 104, 0);
    set16(inode->data + 118, 0);
    if (get32(block->data + 4) == 1) {
        return ext4_free_blocks(volume, number, 1);
    }
    block->kind = BLOCK_LABELS;
    ext4_change(drive, block);
    set32(block->data + 4, get32(block->data + 4) - 1);
    return FAT_OK;
}

static enum FatResult free_file(struct FatVolume* volume, FatPlace place) {
    struct Ext4* drive = volume->other_data;
    struct Inode* inode = &drive->one;
    uint64_t last = UINT64_MAX;
    enum FatResult result = begin(volume, true);

    if (result == FAT_OK) {
        result = ext4_load_inode(volume, place, inode);
    }
    if (result != FAT_OK || get_links(inode) > 0) {
        return result;
    }
    struct Buffer* buffer = buffers_find(&drive->buffers, place);
    if (buffer != NULL) {
        buffer->file = 0;
    }
    while (last > 0) {
        result = ext4_cut(volume, inode, 0, most_at_once(drive), &last);
        if (result == FAT_OK) {
            result = ext4_save_inode(volume, inode);
        }
        if (result != FAT_OK) {
            return end(volume, result);
        }
        result = begin(volume, true);
        if (result == FAT_OK) {
            result = ext4_load_inode(volume, place, inode);
        }
        if (result != FAT_OK) {
            return result;
        }
    }
    bool is_folder = ext4_inode_kind(inode) == KIND_FOLDER;
    result = free_labels(volume, inode);
    if (result == FAT_OK) {
        result = remove_nameless(volume, inode);
    }
    if (result == FAT_OK) {
        memset(inode->data + BLOCK_LIST, 0, BLOCK_LIST_SIZE);
        set32(inode->data + 28, 0);
        set16(inode->data + 116, 0);
        ext4_set_size(drive, inode, 0);
        set32(inode->data + 32, ext4_flags(inode) & ~(uint32_t) FLAG_PARTS);
        set32(inode->data + DATE_GONE, file_date_to_seconds(now()));
        result = ext4_save_inode(volume, inode);
    }
    if (result == FAT_OK) {
        result = ext4_free_inode(volume, place, is_folder);
    }
    inode->number = 0;
    return end(volume, result);
}

// ---- Names ----

static enum FatResult find_entry(struct FatVolume* volume, const struct Inode* folder, const struct FatEntry* entry, struct Block** block, uint32_t* offset) {
    enum FatResult result = ext4_find_name(volume, folder, entry->name, entry->cluster, (uint64_t) entry->first_index * 4, block, offset);

    return result;
}

static enum FatResult is_free_name(struct FatVolume* volume, const struct Inode* folder, const char* name) {
    struct Block* block;
    uint32_t offset;
    enum FatResult result = ext4_find_name(volume, folder, name, 0, 0, &block, &offset);

    return result == FAT_OK ? FAT_EXISTS : result == FAT_NOT_FOUND ? FAT_OK : result;
}

// Change the date of a folder, and how many folders are in it.
static enum FatResult save_folder(struct FatVolume* volume, struct Inode* folder, int by) {
    if (by != 0) {
        change_links(folder, by);
    }
    set_dates(volume->other_data, folder, now());
    return ext4_save_inode(volume, folder);
}

static enum FatResult remove_entry(struct FatVolume* volume, const struct FatEntry* entry, bool is_folder_gone) {
    struct Ext4* drive = volume->other_data;
    struct Block* block;
    uint32_t offset;
    enum FatResult result = ext4_load_inode(volume, entry->folder, &drive->above);

    if (result == FAT_OK) {
        result = find_entry(volume, &drive->above, entry, &block, &offset);
    }
    if (result == FAT_OK) {
        result = ext4_remove_name(volume, &drive->above, block, offset);
    }
    return result == FAT_OK ? save_folder(volume, &drive->above, is_folder_gone ? -1 : 0) : result;
}

static enum FatResult unlink(struct FatVolume* volume, const struct FatEntry* entry) {
    struct Ext4* drive = volume->other_data;
    struct Inode* inode = &drive->one;
    enum FatResult result = ext4_load_inode(volume, entry->cluster, inode);

    if (result != FAT_OK || get_links(inode) == 0 || (ext4_inode_kind(inode) == KIND_FOLDER) != entry->is_folder) {
        return result == FAT_OK ? FAT_DAMAGED : result;
    }
    set16(inode->data + NUM_LINKS, entry->is_folder ? 0 : get_links(inode) - 1);
    set_date(drive, inode, DATE_CHANGED, now());
    result = get_links(inode) == 0 ? add_nameless(volume, inode) : FAT_OK;
    if (result == FAT_OK) {
        result = ext4_save_inode(volume, inode);
    }
    return result == FAT_OK ? remove_entry(volume, entry, entry->is_folder) : result;
}

static bool has_too_many(const struct Ext4* drive, const struct Inode* folder) {
    return !(drive->old & OLD_MANY_FOLDERS) && get_links(folder) >= MOST_LINKS - 1;
}

static enum FatResult begin_name(struct FatVolume* volume, FatPlace folder, bool is_folder) {
    struct Ext4* drive = volume->other_data;
    enum FatResult result = begin(volume, false);

    if (result == FAT_OK) {
        result = load_folder(volume, folder, &drive->above);
    }
    if (result == FAT_OK) {
        result = ext4_can_add(volume, &drive->above);
    }
    return result == FAT_OK && is_folder && has_too_many(drive, &drive->above) ? FAT_FULL : result;
}

static enum FatResult ext4_make(struct FatVolume* volume, FatPlace folder, const char* name, const struct OtherNew* new) {
    struct Ext4* drive = volume->other_data;
    bool is_folder = new->is_folder;
    FatPlace place = new->place;
    struct Inode* above = &drive->above;
    struct Inode* inode = &drive->one;
    enum FatResult result = begin_name(volume, folder, is_folder);

    if (result == FAT_OK) {
        result = is_free_name(volume, above, name);
    }
    if (result == FAT_OK && place == 0 && drive->num_free_inodes == 0) {
        result = FAT_FULL;
    }
    if (result != FAT_OK) {
        return result;
    }

    if (place == 0) {
        result = new_inode(volume, above, is_folder ? KIND_FOLDER | 0755 | (get16(above->data) & MODE_GROUP) : new->target != NULL ? KIND_LINK | 0777 : KIND_FILE | 0644, inode);
        if (result == FAT_OK && is_folder) {
            result = ext4_start_folder(volume, inode, above->number);
        } else if (result == FAT_OK && new->target != NULL) {
            result = put_target(volume, inode, new->target);
        }
    } else {
        result = ext4_load_inode(volume, place, inode);
        if (result == FAT_OK) {
            result = get_links(inode) > 0 ? FAT_DAMAGED : remove_nameless(volume, inode);
        }
    }
    if (result == FAT_OK) {
        set_first_owner(inode, above, new);
        set16(inode->data + NUM_LINKS, is_folder ? 2 : 1);
        result = ext4_save_inode(volume, inode);
    }
    if (result == FAT_OK) { // the list of files without a name can have changed it
        result = ext4_load_inode(volume, folder, above);
    }
    if (result == FAT_OK) {
        result = ext4_add_name(volume, above, name, inode->number, ext4_inode_kind(inode));
    }
    return end(volume, result == FAT_OK ? save_folder(volume, above, is_folder) : result);
}

static enum FatResult ext4_add_link(struct FatVolume* volume, const struct FatEntry* entry, FatPlace folder, const char* name) {
    struct Ext4* drive = volume->other_data;
    struct Inode* inode = &drive->one;
    enum FatResult result = begin_name(volume, folder, false);

    if (result == FAT_OK) {
        result = is_free_name(volume, &drive->above, name);
    }
    if (result == FAT_OK) {
        result = ext4_load_inode(volume, entry->cluster, inode);
    }
    if (result == FAT_OK && (ext4_inode_kind(inode) == KIND_FOLDER || (ext4_flags(inode) & FLAGS_FIXED))) {
        result = FAT_READ_ONLY;
    }
    if (result == FAT_OK && (get_links(inode) == 0 || get_links(inode) >= MOST_LINKS)) {
        result = get_links(inode) == 0 ? FAT_NOT_FOUND : FAT_FULL;
    }
    if (result != FAT_OK) {
        return result;
    }

    change_links(inode, 1);
    set_date(drive, inode, DATE_CHANGED, now());
    result = ext4_save_inode(volume, inode);
    if (result == FAT_OK) {
        result = ext4_add_name(volume, &drive->above, name, inode->number, ext4_inode_kind(inode));
    }
    return end(volume, result == FAT_OK ? save_folder(volume, &drive->above, 0) : result);
}

static enum FatResult ext4_remove_entry(struct FatVolume* volume, const struct FatEntry* entry) {
    struct Ext4* drive = volume->other_data;
    struct Block* block;
    uint32_t offset;
    enum FatResult result = begin(volume, true);

    if (result == FAT_OK) {
        result = load_folder(volume, entry->folder, &drive->above);
    }
    if (result == FAT_OK) {
        result = find_entry(volume, &drive->above, entry, &block, &offset);
    }
    if (result == FAT_OK) {
        result = ext4_load_inode(volume, entry->cluster, &drive->one);
    }
    if (result == FAT_OK && (ext4_flags(&drive->one) & FLAGS_FIXED)) {
        return FAT_READ_ONLY;
    }
    if (result == FAT_OK && entry->is_folder) {
        result = ext4_inode_kind(&drive->one) == KIND_FOLDER ? ext4_is_empty(volume, &drive->one) : FAT_DAMAGED;
    }
    return result == FAT_OK ? end(volume, unlink(volume, entry)) : result;
}

// Is this folder the other one, or somewhere in it?
static enum FatResult is_inside(struct FatVolume* volume, uint64_t folder, uint64_t other) {
    struct Ext4* drive = volume->other_data;

    for (int i = 0; i < 1000 && folder != ROOT_FOLDER; i++) {
        if (folder == other) {
            return FAT_NOT_ALLOWED;
        }
        enum FatResult result = ext4_load_inode(volume, folder, &drive->other);
        if (result == FAT_OK) {
            result = ext4_inode_kind(&drive->other) == KIND_FOLDER ? ext4_find_above(volume, &drive->other, &folder) : FAT_DAMAGED;
        }
        if (result != FAT_OK) {
            return result;
        }
    }
    return folder == ROOT_FOLDER ? FAT_OK : FAT_DAMAGED;
}

static enum FatResult ext4_rename(struct FatVolume* volume, const struct FatEntry* entry, FatPlace folder, const char* name, const struct FatEntry* replaced) {
    struct Ext4* drive = volume->other_data;
    bool is_far = entry->is_folder && number_of(entry->folder) != number_of(folder);
    struct Block* block;
    uint32_t offset;
    enum FatResult result = begin_name(volume, folder, is_far);

    if (result == FAT_OK) {
        result = replaced != NULL ? find_entry(volume, &drive->above, replaced, &block, &offset) : is_free_name(volume, &drive->above, name);
    }
    if (result == FAT_OK) {
        result = load_folder(volume, entry->folder, &drive->above);
    }
    if (result == FAT_OK) {
        result = find_entry(volume, &drive->above, entry, &block, &offset);
    }
    if (result == FAT_OK && entry->is_folder) {
        result = is_inside(volume, number_of(folder), entry->cluster);
    }
    if (result == FAT_OK) {
        result = ext4_load_inode(volume, entry->cluster, &drive->one);
    }
    if (result == FAT_OK && (ext4_flags(&drive->one) & FLAGS_FIXED)) {
        result = FAT_READ_ONLY;
    }
    if (result != FAT_OK) {
        return result;
    }

    if (replaced != NULL) {
        result = unlink(volume, replaced);
    }
    if (result == FAT_OK) {
        result = remove_entry(volume, entry, is_far);
    }
    if (result == FAT_OK) {
        result = ext4_load_inode(volume, entry->cluster, &drive->one);
    }
    if (result == FAT_OK) {
        set_date(drive, &drive->one, DATE_CHANGED, now());
        result = ext4_save_inode(volume, &drive->one);
    }
    if (result == FAT_OK && is_far) {
        result = ext4_set_above(volume, &drive->one, number_of(folder));
    }
    if (result == FAT_OK) {
        result = ext4_load_inode(volume, folder, &drive->above);
    }
    if (result == FAT_OK) {
        result = ext4_add_name(volume, &drive->above, name, entry->cluster, ext4_inode_kind(&drive->one));
    }
    return end(volume, result == FAT_OK ? save_folder(volume, &drive->above, is_far) : result);
}

// ---- What is in files ----

static enum FatResult begin_file(struct FatVolume* volume, FatPlace place) {
    struct Ext4* drive = volume->other_data;
    enum FatResult result = begin(volume, true);

    if (result == FAT_OK) {
        result = ext4_load_inode(volume, place, &drive->one);
    }
    return result == FAT_OK && (ext4_inode_kind(&drive->one) != KIND_FILE || (ext4_flags(&drive->one) & FLAGS_FIXED)) ? FAT_READ_ONLY : result;
}

// Count the blocks between two places that the file doesn't have yet, up to a limit.
static enum FatResult count_missing(struct FatVolume* volume, uint64_t start, uint64_t end_place, uint64_t most, uint64_t* missing) {
    const struct Ext4* drive = volume->other_data;
    uint64_t last = count_to(drive, end_place);

    *missing = 0;
    for (uint64_t i = start / drive->block_size; i < last && *missing < most;) {
        struct Mapping mapping;
        enum FatResult result = ext4_find_block(volume, &drive->one, i, &mapping);

        if (result != FAT_OK) {
            return result;
        }
        uint64_t count = mapping.count < last - i ? mapping.count : last - i;
        *missing += mapping.block == 0 ? count : mapping.is_empty;
        i += count;
    }
    return FAT_OK;
}

static enum FatResult ext4_write(struct FatVolume* volume, FatPlace* place, uint64_t sector, uint32_t count, const uint8_t* data) {
    struct Ext4* drive = volume->other_data;
    uint64_t position = sector * SECTOR_SIZE;
    uint64_t left = (uint64_t) count * SECTOR_SIZE;

    if (*place == 0) {
        // it gets a name later
        enum FatResult result = begin(volume, false);
        if (result == FAT_OK) {
            result = ext4_load_inode(volume, 0, &drive->above);
        }
        if (result == FAT_OK && drive->num_free_inodes == 0) {
            result = FAT_FULL;
        }
        if (result != FAT_OK) {
            return result;
        }
        result = new_inode(volume, &drive->above, KIND_FILE | 0644, &drive->one);
        if (result == FAT_OK) {
            result = add_nameless(volume, &drive->one);
        }
        result = end(volume, result == FAT_OK ? ext4_save_inode(volume, &drive->one) : result);
        if (result != FAT_OK) {
            return result;
        }
        *place = drive->one.number;
    }
    while (left > 0) {
        uint32_t size = BUFFER_STEP - position % drive->block_size;
        uint64_t missing;

        size = left < size ? left : size;
        enum FatResult result = begin_file(volume, *place);
        if (result == FAT_OK) {
            result = count_missing(volume, position, position + size, UINT64_MAX, &missing);
        }
        if (result == FAT_OK && missing > 0) {
            result = keep_blocks(volume, missing);
        }
        if (result == FAT_OK) {
            result = buffers_add(volume, &drive->buffers, drive->block_size, write_buffer, *place, position, size, data);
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

static enum FatResult ext4_reserve(struct FatVolume* volume, FatPlace place, uint64_t sector) {
    struct Ext4* drive = volume->other_data;
    uint64_t size = (sector + 1) * SECTOR_SIZE;
    uint64_t missing = 0;
    enum FatResult result = begin_file(volume, place);

    if (result != FAT_OK) {
        return result;
    }
    const struct Buffer* buffer = buffers_find(&drive->buffers, place);
    uint64_t has = ext4_size(drive, &drive->one);
    has = buffer != NULL && buffer->end > has ? buffer->end : has;
    uint64_t start = size > has ? has : size - SECTOR_SIZE;
    result = count_missing(volume, start, size, UINT64_MAX, &missing);
    if (result != FAT_OK || missing == 0) {
        return result;
    }
    if (room(drive) >= missing + missing / 64 + 2 * (NUM_BUFFERS * BUFFER_SIZE / drive->block_size) + KEPT_BLOCKS) {
        return FAT_OK;
    }
    if (size - start > BUFFER_STEP) {
        return FAT_FULL; // maybe less fits
    }
    return keep_blocks(volume, BUFFER_STEP / drive->block_size + 2); // as much as is written at once
}

// What comes after the end in the last block must be zeros, for when it gets bigger again.
static enum FatResult clear_end(struct FatVolume* volume, uint64_t size) {
    struct Ext4* drive = volume->other_data;
    uint32_t used = size % drive->block_size;
    struct Mapping mapping;
    enum FatResult result = ext4_find_block(volume, &drive->one, size / drive->block_size, &mapping);

    if (result != FAT_OK || used == 0 || mapping.block == 0 || mapping.is_empty) {
        return result;
    }
    uint64_t place = mapping.block * drive->block_size;
    result = other_read_bytes(volume, place, drive->block_size, drive->spare);
    if (result == FAT_OK) {
        memset(drive->spare + used, 0, drive->block_size - used);
        result = other_write_bytes(volume, place + used / SECTOR_SIZE * SECTOR_SIZE, drive->block_size - used / SECTOR_SIZE * SECTOR_SIZE,
            drive->spare + used / SECTOR_SIZE * SECTOR_SIZE);
    }
    return result;
}

// Its buffer must be written before.
static enum FatResult set_size(struct FatVolume* volume, FatPlace place, uint64_t size) {
    struct Ext4* drive = volume->other_data;
    struct Inode* inode = &drive->one;
    uint64_t old_size = ext4_size(drive, inode);
    uint64_t num_blocks = count_to(drive, size);
    uint64_t last = UINT64_MAX;

    if (size >= old_size) {
        ext4_set_size(drive, inode, size);
        return size > old_size ? end(volume, ext4_save_inode(volume, inode)) : FAT_OK;
    }
    while (last > num_blocks) {
        enum FatResult result = ext4_cut(volume, inode, num_blocks, most_at_once(drive), &last);

        if (result == FAT_OK && last <= num_blocks) {
            result = clear_end(volume, size);
        }
        if (result == FAT_OK) {
            uint64_t now_size = last > num_blocks ? last * drive->block_size : size;

            ext4_set_size(drive, inode, now_size < old_size ? now_size : old_size);
            result = ext4_save_inode(volume, inode);
        }
        if (result != FAT_OK) {
            return end(volume, result);
        }
        if (last > num_blocks) {
            result = begin_file(volume, place);
            if (result != FAT_OK) {
                return result;
            }
        }
    }
    return FAT_OK;
}

// Load a file again after writing what is in memory.
static enum FatResult begin_size(struct FatVolume* volume, FatPlace place) {
    struct Ext4* drive = volume->other_data;
    enum FatResult result = begin_file(volume, place);
    struct Buffer* buffer = buffers_find(&drive->buffers, place);

    if (result == FAT_OK && buffer != NULL) {
        result = write_buffer(volume, buffer);
        if (result == FAT_OK) {
            result = ext4_load_inode(volume, place, &drive->one);
        }
    }
    return result;
}

static enum FatResult ext4_cut_file(struct FatVolume* volume, FatPlace place, uint64_t num_sectors) {
    const struct Ext4* drive = volume->other_data;
    enum FatResult result = begin_size(volume, place);

    return result == FAT_OK && num_sectors * SECTOR_SIZE < ext4_size(drive, &drive->one) ? set_size(volume, place, num_sectors * SECTOR_SIZE) : result;
}

static enum FatResult ext4_save(struct FatVolume* volume, FatPlace place, uint64_t size, uint32_t date) {
    struct Ext4* drive = volume->other_data;
    enum FatResult result = begin_size(volume, place);

    if (result == FAT_OK) {
        result = set_size(volume, place, size);
    }
    if (result != FAT_OK) {
        return result;
    }
    set_dates(drive, &drive->one, date);
    return end(volume, ext4_save_inode(volume, &drive->one));
}

static enum FatResult ext4_set_details(struct FatVolume* volume, const struct FatEntry* entry, int changes) {
    struct Ext4* drive = volume->other_data;
    struct Inode* inode = &drive->one;
    enum FatResult result = begin(volume, true);

    if (result == FAT_OK) {
        result = ext4_load_inode(volume, entry->cluster, inode);
    }
    if (result != FAT_OK || (ext4_flags(inode) & FLAGS_FIXED)) {
        return result != FAT_OK ? result : FAT_READ_ONLY;
    }
    if (changes & CHANGE_READ_ONLY) {
        uint16_t mode = get16(inode->data);

        if (ext4_inode_kind(inode) != KIND_FILE && !entry->is_folder) {
            return FAT_READ_ONLY; // a link, which Linux never looks at this for
        }
        set16(inode->data, entry->is_read_only ? mode & ~0222 : mode | 0200);
        set_date(drive, inode, DATE_CHANGED, now());
    }
    if (changes & CHANGE_MODE) {
        if (ext4_inode_kind(inode) == KIND_LINK) {
            return FAT_READ_ONLY;
        }
        set16(inode->data, ext4_inode_kind(inode) | (entry->mode & ~KIND_MASK));
        set_date(drive, inode, DATE_CHANGED, now());
    }
    if (changes & CHANGE_OWNER) {
        set_owner(inode, entry->user, entry->group);
        if (ext4_inode_kind(inode) == KIND_FILE) { // it would run as somebody else now
            set16(inode->data, get16(inode->data) & ~MODE_OTHER_USER);
        }
        set_date(drive, inode, DATE_CHANGED, now());
    }
    if (changes & CHANGE_DATE) {
        set_dates(drive, inode, entry->changed);
    }
    return end(volume, ext4_save_inode(volume, inode));
}

const struct OtherChanges ext4_changes = {
    .make = ext4_make,
    .add_name = ext4_add_link,
    .remove_name = ext4_remove_entry,
    .rename = ext4_rename,
    .free = free_file,
    .write = ext4_write,
    .reserve = ext4_reserve,
    .cut = ext4_cut_file,
    .save = ext4_save,
    .set_details = ext4_set_details,
    .commit = commit,
};
