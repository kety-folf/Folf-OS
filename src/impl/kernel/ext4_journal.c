#include "ext4_parts.h"
#include "memory.h"
#include "string.h"

// The journal of ext3 and ext4. All blocks that change are written there first, and then to
// their real places. If the power goes off, either the journal is complete and all of it can be
// done again, or nothing of it counts.
//
// Linux can have many changes in there that it didn't finish. We read those into a list, so that
// reading already gives the newest blocks. They are only written when something else changes.

#define JOURNAL_MAGIC 0xC03B3998
#define KIND_LIST 1
#define KIND_END 2
#define KIND_HEADER 4
#define KIND_REVOKED 5 // blocks that aren't what they were before
#define START_SIZE 12 // of each of its blocks

// What the journal uses
#define JOURNAL_REVOKES 0x1
#define JOURNAL_64_BITS 0x2
#define JOURNAL_SUMS_2 0x8
#define JOURNAL_SUMS_3 0x10
#define JOURNAL_KNOWN (JOURNAL_REVOKES | JOURNAL_64_BITS | JOURNAL_SUMS_2 | JOURNAL_SUMS_3)
#define JOURNAL_FAST 0x20
#define JOURNAL_OLD_SUMS 0x1

#define TAG_ESCAPED 1
#define TAG_SAME 2 // as the one before, so the number of the drive is left out
#define TAG_LAST 8

#define MOST_CHANGES 2048
#define AT_ONCE 32 // blocks to write

// The journal has the other order of bytes.
static uint32_t get_big(const uint8_t* data) {
    return (uint32_t) data[0] << 24 | (uint32_t) data[1] << 16 | (uint32_t) data[2] << 8 | data[3];
}

static void set_big(uint8_t* data, uint32_t value) {
    data[0] = value >> 24;
    data[1] = value >> 16;
    data[2] = value >> 8;
    data[3] = value;
}

// ---- Header of the drive ----

static uint32_t header_sum(const uint8_t* header) {
    return crc32c(UINT32_MAX, header, HEADER_SIZE - 4);
}

void ext4_set_header_sum(const struct Ext4* drive, uint8_t* header) {
    if (drive->old & OLD_SUMS) {
        set32(header + HEADER_SIZE - 4, header_sum(header));
    }
}

// It has two sectors. If the power went off between them, only USES_RECOVERY can be different,
// or the journal has all of it.
bool ext4_is_good_header(const struct Ext4* drive, const uint8_t* header) {
    uint8_t other[HEADER_SIZE];

    if (!(drive->old & OLD_SUMS) || (drive->uses & USES_RECOVERY) || header_sum(header) == get32(header + HEADER_SIZE - 4)) {
        return true;
    }
    memcpy(other, header, HEADER_SIZE);
    set32(other + 96, get32(other + 96) ^ USES_RECOVERY);
    return header_sum(other) == get32(header + HEADER_SIZE - 4);
}

static enum FatResult write_header(struct FatVolume* volume, uint8_t* header, bool needs_recovery) {
    const struct Ext4* drive = volume->other_data;

    set32(header + 96, (get32(header + 96) & ~USES_RECOVERY) | (needs_recovery ? USES_RECOVERY : 0));
    ext4_set_header_sum(drive, header);
    return other_write_bytes(volume, HEADER_PLACE, HEADER_SIZE, header);
}

static enum FatResult flush(struct FatVolume* volume) {
    return volume->device->flush(volume->device) ? FAT_OK : FAT_DEVICE_ERROR;
}

// ---- Reading the journal ----

enum FatResult ext4_journal_place(struct FatVolume* volume, uint32_t number, uint64_t* place) {
    const struct Ext4* drive = volume->other_data;
    struct Mapping mapping;
    enum FatResult result = ext4_find_block(volume, &drive->journal, number, &mapping);

    if (result == FAT_OK && (mapping.block == 0 || mapping.is_empty)) {
        return FAT_DAMAGED;
    }
    *place = mapping.block * drive->block_size;
    return result;
}

static enum FatResult read_block(struct FatVolume* volume, uint32_t number, uint8_t* data) {
    const struct Ext4* drive = volume->other_data;
    uint64_t place;
    enum FatResult result = ext4_journal_place(volume, number, &place);

    return result == FAT_OK ? other_read_bytes(volume, place, drive->block_size, data) : result;
}

static uint32_t journal_uses(const struct Ext4* drive) {
    return get_big(drive->journal_header + 4) == KIND_HEADER ? get_big(drive->journal_header + 40) : 0;
}

static bool has_sums(const struct Ext4* drive) {
    return journal_uses(drive) & (JOURNAL_SUMS_2 | JOURNAL_SUMS_3);
}

static uint32_t tag_size(const struct Ext4* drive) {
    uint32_t uses = journal_uses(drive);

    return uses & JOURNAL_SUMS_3 ? 16 : 8 + (uses & JOURNAL_SUMS_2 ? 2 : 0) + (uses & JOURNAL_64_BITS ? 4 : 0);
}

static uint32_t journal_seed(const struct Ext4* drive) {
    return crc32c(UINT32_MAX, drive->journal_header + 48, 16);
}

// The checksum is somewhere in the block, and counts as 0.
static uint32_t block_sum(const struct Ext4* drive, uint8_t* data, uint32_t place) {
    uint32_t old = get_big(data + place);

    set_big(data + place, 0);
    uint32_t sum = crc32c(journal_seed(drive), data, drive->block_size);
    set_big(data + place, old);
    return sum;
}

static uint32_t first_place(const struct Ext4* drive) {
    return get_big(drive->journal_header + 20);
}

static uint32_t step(const struct Ext4* drive, uint32_t place, uint32_t by) {
    place += by;
    return place < drive->journal_length ? place : place - drive->journal_length + first_place(drive);
}

struct Revoked {
    uint64_t block;
    uint32_t change;
};

// What is found while going through the journal
struct Scan {
    uint8_t* data;
    uint32_t end; // the change that isn't complete any more
    struct Revoked* revoked;
    uint32_t num_revoked;
    uint32_t revoked_room;
};

static bool grow(void** list, uint32_t* room, uint32_t used, size_t size) {
    if (used < *room) {
        return true;
    }
    uint32_t new_room = *room == 0 ? 128 : *room * 2;
    void* bigger = memory_alloc(new_room * size);
    if (bigger == NULL) {
        return false;
    }
    if (used > 0) {
        memcpy(bigger, *list, used * size);
    }
    memory_free(*list);
    *list = bigger;
    *room = new_room;
    return true;
}

static enum FatResult add_revoked(struct Ext4* drive, struct Scan* scan, uint32_t change) {
    uint32_t size = journal_uses(drive) & JOURNAL_64_BITS ? 8 : 4;
    uint32_t end = get_big(scan->data + 12);

    if (end > drive->block_size) {
        return FAT_DAMAGED;
    }
    for (uint32_t place = 16; place + size <= end; place += size) {
        uint64_t block = size == 8 ? (uint64_t) get_big(scan->data + place) << 32 | get_big(scan->data + place + 4) : get_big(scan->data + place);

        if (!grow((void**) &scan->revoked, &scan->revoked_room, scan->num_revoked, sizeof(*scan->revoked))) {
            return FAT_DEVICE_ERROR;
        }
        scan->revoked[scan->num_revoked++] = (struct Revoked) { block, change };
    }
    return FAT_OK;
}

// Go through one list of blocks. Returns how many there are, and adds them if wanted.
static enum FatResult read_tags(struct Ext4* drive, const struct Scan* scan, uint32_t place, uint32_t change, bool is_adding, uint32_t* count) {
    uint32_t uses = journal_uses(drive);
    uint32_t size = tag_size(drive);
    uint32_t end = drive->block_size - (has_sums(drive) ? 4 : 0);

    *count = 0;
    for (uint32_t at = START_SIZE; at + size <= end;) {
        const uint8_t* tag = scan->data + at;
        uint32_t flags = uses & JOURNAL_SUMS_3 ? get_big(tag + 4) : get_big(tag + 4) & 0xFFFF;
        uint64_t block = get_big(tag) | (uses & JOURNAL_64_BITS ? (uint64_t) get_big(tag + 8) << 32 : 0);

        ++*count;
        if (is_adding) {
            if (!grow((void**) &drive->moved, &drive->moved_room, drive->num_moved, sizeof(*drive->moved))) {
                return FAT_DEVICE_ERROR;
            }
            if (block >= drive->num_blocks) {
                return FAT_DAMAGED;
            }
            drive->moved[drive->num_moved++] = (struct Moved) { block, step(drive, place, *count), change, flags & TAG_ESCAPED, false };
        }
        at += size + (flags & TAG_SAME ? 0 : 16);
        if (flags & TAG_LAST) {
            break;
        }
    }
    return FAT_OK;
}

// First find out which changes are complete, and then get what is in those.
static enum FatResult go_through(struct FatVolume* volume, struct Scan* scan, bool is_adding) {
    struct Ext4* drive = volume->other_data;
    uint32_t place = get_big(drive->journal_header + 28);
    uint32_t change = get_big(drive->journal_header + 24);

    for (uint32_t left = drive->journal_length; left > 0 && !(is_adding && change == scan->end);) {
        uint32_t count = 0;
        enum FatResult result = place < first_place(drive) || place >= drive->journal_length ? FAT_DAMAGED : read_block(volume, place, scan->data);

        if (result != FAT_OK) {
            return result;
        }
        if (get_big(scan->data) != JOURNAL_MAGIC || get_big(scan->data + 8) != change) {
            break;
        }
        uint32_t kind = get_big(scan->data + 4);
        if ((kind == KIND_LIST || kind == KIND_REVOKED) && has_sums(drive)
            && block_sum(drive, scan->data, drive->block_size - 4) != get_big(scan->data + drive->block_size - 4)) {
            break;
        }
        if (kind == KIND_LIST) {
            result = read_tags(drive, scan, place, change, is_adding, &count);
        } else if (kind == KIND_REVOKED) {
            result = is_adding ? FAT_OK : add_revoked(drive, scan, change);
        } else if (kind == KIND_END) {
            if (has_sums(drive) && block_sum(drive, scan->data, 16) != get_big(scan->data + 16)) {
                break;
            }
            change++;
        } else {
            break;
        }
        if (result != FAT_OK) {
            return result;
        }
        if (count + 1 > left) {
            break;
        }
        place = step(drive, place, count + 1);
        left -= count + 1;
    }
    if (!is_adding) {
        scan->end = change;
    }
    return FAT_OK;
}

static bool is_before(const struct Moved* a, const struct Moved* b) {
    return a->block != b->block ? a->block < b->block : a->place < b->place;
}

static void sink(struct Moved* list, uint32_t at, uint32_t count) {
    while (2 * at + 1 < count) {
        uint32_t child = 2 * at + 1;

        child += child + 1 < count && is_before(&list[child], &list[child + 1]);
        if (!is_before(&list[at], &list[child])) {
            return;
        }
        struct Moved moved = list[at];
        list[at] = list[child];
        list[child] = moved;
        at = child;
    }
}

// Put them in order, and keep only the newest for each block, if it wasn't revoked later.
static void tidy(struct Ext4* drive, const struct Scan* scan) {
    struct Moved* list = drive->moved;
    uint32_t count = drive->num_moved;
    uint32_t kept = 0;
    uint32_t first = get_big(drive->journal_header + 24);

    for (uint32_t i = count / 2; i > 0; i--) {
        sink(list, i - 1, count);
    }
    for (uint32_t i = count; i > 1; i--) {
        struct Moved last = list[i - 1];
        list[i - 1] = list[0];
        list[0] = last;
        sink(list, 0, i - 1);
    }
    for (uint32_t i = 0; i < count;) {
        struct Moved newest = list[i];

        for (i++; i < count && list[i].block == newest.block; i++) {
            uint32_t age = list[i].change - first, other = newest.change - first;
            if (age >= other) {
                newest = list[i];
            }
        }
        list[kept++] = newest;
    }
    drive->num_moved = kept;

    for (uint32_t i = 0; i < scan->num_revoked; i++) {
        struct Moved* moved = (struct Moved*) ext4_find_moved(drive, scan->revoked[i].block);

        if (moved != NULL && moved->block == scan->revoked[i].block && scan->revoked[i].change - first >= moved->change - first
            && scan->revoked[i].change - first < scan->end - first) {
            moved->is_revoked = true;
        }
    }
    kept = 0;
    for (uint32_t i = 0; i < drive->num_moved; i++) {
        if (!list[i].is_revoked) {
            list[kept++] = list[i];
        }
    }
    drive->num_moved = kept;
}

const struct Moved* ext4_find_moved(const struct Ext4* drive, uint64_t block) {
    uint32_t first = 0;
    uint32_t end = drive->num_moved;

    while (first < end) {
        uint32_t middle = first + (end - first) / 2;

        if (drive->moved[middle].block < block) {
            first = middle + 1;
        } else {
            end = middle;
        }
    }
    return first < drive->num_moved ? &drive->moved[first] : NULL;
}

static bool is_good_journal(const struct Ext4* drive) {
    const uint8_t* header = drive->journal_header;
    uint32_t kind = get_big(header + 4);

    return get_big(header) == JOURNAL_MAGIC && (kind == KIND_HEADER || kind == KIND_HEADER - 1) && get_big(header + 12) == drive->block_size
        && (journal_uses(drive) & ~(JOURNAL_KNOWN | JOURNAL_FAST)) == 0 && first_place(drive) > 0
        && get_big(header + 16) <= ext4_size(drive, &drive->journal) / drive->block_size && drive->journal_length > first_place(drive) + 200;
}

bool ext4_open_journal(struct FatVolume* volume) {
    struct Ext4* drive = volume->other_data;
    bool is_needed = drive->uses & USES_RECOVERY;
    struct Scan scan = { 0 };
    uint64_t place;

    drive->num_moved = 0;
    memory_free(drive->journal_header);
    drive->journal_header = NULL;
    if (!(drive->new & NEW_JOURNAL)) {
        return !is_needed && (get16(drive->header + 58) & STATE_CLEAN);
    }
    drive->journal.number = 0;
    if (ext4_load_inode(volume, get32(drive->header + 224), &drive->journal) != FAT_OK || ext4_inode_kind(&drive->journal) != KIND_FILE
        || ext4_journal_place(volume, 0, &place) != FAT_OK) {
        return false; // it can be on another drive
    }
    drive->journal_header = memory_alloc(HEADER_SIZE);
    if (drive->journal_header == NULL || other_read_bytes(volume, place, HEADER_SIZE, drive->journal_header) != FAT_OK) {
        return false;
    }

    // Linux can have "fast" changes at the end, which are different
    uint32_t uses = journal_uses(drive);
    uint32_t length = get_big(drive->journal_header + 16);
    uint32_t fast = get_big(drive->journal_header + 84);
    if (uses & JOURNAL_FAST) {
        fast = fast == 0 ? 256 : fast;
        length -= fast < length ? fast : length;
    }
    drive->journal_length = length;
    if (!is_good_journal(drive)) {
        return false;
    }

    drive->next_change = get_big(drive->journal_header + 24);
    if (get_big(drive->journal_header + 28) != 0) {
        enum FatResult result = FAT_DEVICE_ERROR;

        scan.data = memory_alloc(drive->block_size);
        if (scan.data != NULL) {
            result = go_through(volume, &scan, false);
        }
        drive->next_change = scan.end + 1;
        if (result == FAT_OK && is_needed) {
            result = go_through(volume, &scan, true);
            tidy(drive, &scan);
        }
        memory_free(scan.data);
        memory_free(scan.revoked);
        if (result != FAT_OK) {
            drive->num_moved = 0;
            return false;
        }
    }
    return get_big(drive->journal_header + 32) == 0 && !(is_needed && (uses & JOURNAL_FAST));
}

// ---- Writing ----

static enum FatResult write_journal_header(struct FatVolume* volume, uint32_t start) {
    const struct Ext4* drive = volume->other_data;
    uint8_t* header = drive->journal_header;
    uint64_t place;
    enum FatResult result = ext4_journal_place(volume, 0, &place);

    set_big(header + 24, drive->next_change);
    set_big(header + 28, start);
    if (get_big(header + 4) == KIND_HEADER) {
        set_big(header + 36, get_big(header + 36) & ~JOURNAL_OLD_SUMS);
    }
    if (has_sums(drive)) {
        set_big(header + 252, 0);
        set_big(header + 252, crc32c(UINT32_MAX, header, HEADER_SIZE));
    }
    return result == FAT_OK ? other_write_bytes(volume, place, HEADER_SIZE, header) : result;
}

enum FatResult ext4_finish_journal(struct FatVolume* volume) {
    struct Ext4* drive = volume->other_data;
    enum FatResult result = FAT_OK;
    struct Block* block;

    if (drive->journal_header == NULL || get_big(drive->journal_header + 28) == 0) {
        drive->num_moved = 0;
        memcpy(drive->old_header, drive->header, HEADER_SIZE);
        return FAT_OK;
    }
    for (uint32_t i = 0; i < drive->num_moved && result == FAT_OK; i++) {
        uint64_t number = drive->moved[i].block;

        block = drive->header_block;
        result = number == block->number ? FAT_OK : ext4_load(volume, number, &block);
        if (result == FAT_OK) {
            result = other_write_bytes(volume, number * drive->block_size, drive->block_size, block->data);
        }
    }
    if (result == FAT_OK) {
        result = flush(volume);
    }
    if (result == FAT_OK) {
        result = write_journal_header(volume, 0);
    }
    if (result == FAT_OK) {
        result = write_header(volume, drive->header, false);
    }
    drive->uses &= ~USES_RECOVERY;
    drive->num_moved = 0;
    memcpy(drive->old_header, drive->header, HEADER_SIZE);
    return result == FAT_OK ? flush(volume) : result;
}

// Blocks of the journal that are next to each other, to write them together
struct Writer {
    uint8_t* data;
    uint32_t count;
    uint64_t start;
    uint32_t next; // in the journal
};

static enum FatResult write_out(struct FatVolume* volume, struct Writer* writer) {
    const struct Ext4* drive = volume->other_data;
    uint64_t size = (uint64_t) writer->count * drive->block_size;

    writer->count = 0;
    return size > 0 ? other_write_bytes(volume, writer->start, size, writer->data) : FAT_OK;
}

// Get room for the next block. It is written later.
static enum FatResult next_block(struct FatVolume* volume, struct Writer* writer, uint8_t** data) {
    const struct Ext4* drive = volume->other_data;
    uint64_t place;
    enum FatResult result = writer->next < drive->journal_length ? ext4_journal_place(volume, writer->next, &place) : FAT_FULL;

    if (result == FAT_OK && (writer->count == AT_ONCE || place != writer->start + (uint64_t) writer->count * drive->block_size)) {
        result = write_out(volume, writer);
    }
    if (result != FAT_OK) {
        return result;
    }
    writer->start = writer->count == 0 ? place : writer->start;
    *data = writer->data + writer->count * drive->block_size;
    writer->count++;
    writer->next++;
    return FAT_OK;
}

static void start_block(const struct Ext4* drive, uint8_t* data, uint32_t kind) {
    memset(data, 0, drive->block_size);
    set_big(data, JOURNAL_MAGIC);
    set_big(data + 4, kind);
    set_big(data + 8, drive->next_change);
}

static void write_tag(const struct Ext4* drive, uint8_t* tag, const struct Block* block, uint32_t flags) {
    uint32_t uses = journal_uses(drive);
    uint32_t sum = 0;

    if (has_sums(drive)) {
        uint8_t change[4], zeros[4] = { 0 };

        set_big(change, drive->next_change);
        sum = crc32c(journal_seed(drive), change, 4);
        sum = crc32c(sum, flags & TAG_ESCAPED ? zeros : block->data, 4);
        sum = crc32c(sum, block->data + 4, drive->block_size - 4);
    }
    set_big(tag, block->number);
    if (uses & JOURNAL_SUMS_3) {
        set_big(tag + 4, flags);
        set_big(tag + 8, block->number >> 32);
        set_big(tag + 12, sum);
        return;
    }
    set_big(tag + 4, (sum & 0xFFFF) << 16 | flags);
    if (uses & JOURNAL_64_BITS) {
        set_big(tag + 8, block->number >> 32);
    }
}

// Write a list of blocks, then the blocks, and so on, and that it is complete.
static enum FatResult write_journal(struct FatVolume* volume) {
    const struct Ext4* drive = volume->other_data;
    struct Writer writer = { .data = memory_alloc(AT_ONCE * drive->block_size), .next = first_place(drive) };
    uint8_t* list = memory_alloc(drive->block_size);
    uint32_t end = drive->block_size - (has_sums(drive) ? 4 : 0);
    enum FatResult result = writer.data == NULL || list == NULL ? FAT_DEVICE_ERROR : FAT_OK;
    uint8_t* data;

    for (const struct Block* block = drive->changed.first; block != NULL && result == FAT_OK;) {
        const struct Block* first = block;
        uint32_t at = START_SIZE;

        start_block(drive, list, KIND_LIST);
        for (bool is_last = false; !is_last; block = block->after) {
            uint32_t next = at + tag_size(drive) + (at == START_SIZE ? 16 : 0);
            uint32_t flags = (get_big(block->data) == JOURNAL_MAGIC ? TAG_ESCAPED : 0) | (at == START_SIZE ? 0 : TAG_SAME);

            is_last = block->after == NULL || next + tag_size(drive) > end;
            write_tag(drive, list + at, block, flags | (is_last ? TAG_LAST : 0));
            if (at == START_SIZE) {
                memcpy(list + next - 16, drive->journal_header + 48, 16);
            }
            at = next;
        }
        if (has_sums(drive)) {
            set_big(list + drive->block_size - 4, block_sum(drive, list, drive->block_size - 4));
        }
        result = next_block(volume, &writer, &data);
        if (result == FAT_OK) {
            memcpy(data, list, drive->block_size);
        }
        for (; first != block && result == FAT_OK; first = first->after) {
            result = next_block(volume, &writer, &data);
            if (result == FAT_OK) {
                memcpy(data, first->data, drive->block_size);
                if (get_big(data) == JOURNAL_MAGIC) {
                    set_big(data, 0);
                }
            }
        }
    }
    if (result == FAT_OK) {
        result = next_block(volume, &writer, &data);
    }
    if (result == FAT_OK) {
        start_block(drive, data, KIND_END);
        if (has_sums(drive)) {
            set_big(data + 16, block_sum(drive, data, 16));
        }
        result = write_out(volume, &writer);
    }
    memory_free(writer.data);
    memory_free(list);
    return result;
}

uint32_t ext4_most_changes(const struct Ext4* drive) {
    if (drive->journal_header == NULL) {
        return MOST_CHANGES;
    }
    uint32_t length = drive->journal_length - first_place(drive);
    uint32_t most = length - length / 32 - 4; // the lists need some too, with at least 60 tags each
    return most < MOST_CHANGES ? most : MOST_CHANGES;
}

// ---- Saving ----

static enum FatResult write_changed(struct FatVolume* volume) {
    struct Ext4* drive = volume->other_data;
    enum FatResult result = FAT_OK;

    for (struct Block* block = drive->changed.first; block != NULL && result == FAT_OK; block = block->after) {
        result = other_write_bytes(volume, block->number * drive->block_size, drive->block_size, block->data);
    }
    return result == FAT_OK ? flush(volume) : result;
}

// Without a journal, all we can do is to say that the drive isn't complete while it changes.
static enum FatResult save_without(struct FatVolume* volume) {
    struct Ext4* drive = volume->other_data;
    uint16_t state = get16(drive->header + 58);

    set16(drive->old_header + 58, state & ~STATE_CLEAN);
    set16(drive->header + 58, state & ~STATE_CLEAN);
    ext4_set_header_sum(drive, drive->header);
    enum FatResult result = write_header(volume, drive->old_header, false);
    if (result == FAT_OK) {
        result = flush(volume);
    }
    if (result == FAT_OK) {
        result = write_changed(volume);
    }
    set16(drive->header + 58, state);
    return result == FAT_OK ? write_header(volume, drive->header, false) : result;
}

static enum FatResult save_with_journal(struct FatVolume* volume) {
    struct Ext4* drive = volume->other_data;
    enum FatResult result = write_journal(volume);

    if (result == FAT_OK) {
        result = flush(volume);
    }
    // from here, the journal counts
    if (result == FAT_OK) {
        result = write_journal_header(volume, first_place(drive));
    }
    if (result == FAT_OK) {
        result = write_header(volume, drive->old_header, true);
    }
    if (result == FAT_OK) {
        result = flush(volume);
    }
    if (result == FAT_OK) {
        result = write_changed(volume);
    }
    // and now it isn't needed any more
    drive->next_change++;
    if (result == FAT_OK) {
        result = write_journal_header(volume, 0);
    }
    return result == FAT_OK ? write_header(volume, drive->header, false) : result;
}

enum FatResult ext4_save_changes(struct FatVolume* volume) {
    struct Ext4* drive = volume->other_data;
    enum FatResult result = ext4_free_freed(volume);

    if (result != FAT_OK || drive->changed.count == 0) {
        return result;
    }
    for (struct Block* block = drive->changed.first; block != NULL && result == FAT_OK; block = block->after) {
        if (block->kind == BLOCK_FILE_MAP || block->kind == BLOCK_INODE_MAP) {
            result = ext4_set_map_sum(volume, block);
        } else if (drive->old & OLD_SUMS) {
            result = ext4_set_sum(drive, block) ? FAT_OK : FAT_DAMAGED;
        }
    }

    uint8_t* header = drive->header;
    set32(header + 12, drive->num_free);
    set32(header + 16, drive->num_free_inodes);
    if (drive->uses & USES_64_BITS) {
        set32(header + 0x158, drive->num_free >> 32);
    }
    if (drive->journal_header != NULL) {
        set32(header + 96, get32(header + 96) | USES_RECOVERY);
    }
    ext4_set_header_sum(drive, header);
    ext4_change(drive, drive->header_block);

    // new files must be on the drive before something says where they are
    if (result == FAT_OK) {
        result = flush(volume);
    }
    if (result == FAT_OK) {
        result = drive->journal_header != NULL ? save_with_journal(volume) : save_without(volume);
    }
    if (result == FAT_OK) {
        result = flush(volume);
    }
    if (result != FAT_OK) {
        return result;
    }
    memcpy(drive->old_header, header, HEADER_SIZE);
    while (drive->changed.first != NULL) {
        ext4_is_saved(drive, drive->changed.first);
    }
    return FAT_OK;
}
