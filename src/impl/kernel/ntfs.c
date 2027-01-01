#include "fat_parts.h"
#include "file_date.h"
#include "memory.h"
#include "other_files.h"
#include "string.h"
#include "unpack.h"

#include <stddef.h>

// Reads NTFS, the file system of Windows. Everything is a file, also the table with a record
// for each of them. A record has "attributes": dates, names and the data. Small ones are in
// the record, and for others it says in which clusters they are ("runs"). Folders have an
// index with names: the start is in the folder's record, and the rest in blocks.

#define RECORD_TABLE 0
#define RECORD_ROOT 5
#define RECORD_BITMAP 6
#define FIRST_NORMAL_RECORD 16 // before that are files of NTFS itself

#define KIND_DETAILS 0x10
#define KIND_LIST 0x20 // where the attributes are that didn't fit in this record
#define KIND_DATA 0x80
#define KIND_INDEX_START 0x90
#define KIND_INDEX_BLOCKS 0xA0
#define KIND_INDEX_BITMAP 0xB0
#define KIND_LINK 0xC0
#define KIND_END 0xFFFFFFFF

#define IS_PACKED 0x00FF
#define IS_ENCRYPTED 0x4000

#define LINK_TO_FOLDER 0xA0000003
#define LINK_TO_ANY 0xA000000C

#define PIECE_SIZE 512 // the last two bytes of each are stored at the start of a record
#define MOST_RECORD_SIZE 4096
#define MOST_LIST_SIZE (256 * 1024)
#define MOST_RUNS (1 << 20)
#define MOST_UNIT_SIZE 65536

#define NAME_SHORT 2 // the one with 8 letters, when there is also a real one
#define START_ROOM 65536 // in the numbers for places in a folder, for what is in the record
#define MOST_BLOCK_SIZE 65536

#define SECONDS_TO_1970 11644473600ull

struct Run {
    uint64_t start; // which cluster of the file
    uint64_t count;
    uint64_t place; // where on the drive, or 0 if it is all zeros
};

// An attribute that can be read
struct Stream {
    bool is_open;
    uint64_t record;
    uint32_t kind;
    uint32_t flags;
    uint64_t size;
    uint64_t written; // zeros after that
    uint8_t* data; // if it was in the record
    struct Run* runs;
    uint32_t num_runs;
    uint32_t room;
    uint32_t unit; // clusters that are packed together
};

struct Ntfs {
    uint32_t cluster_size;
    uint64_t num_clusters;
    uint32_t record_size;
    uint8_t* record; // the last one loaded
    uint8_t* base; // the one of the file that is being opened
    struct Stream table;
    struct Stream file;
    struct Stream item; // only for the size of something in a folder
    struct Stream bitmap;

    // the last folder
    struct Stream index_start;
    struct Stream index_blocks;
    struct Stream index_bitmap;
    uint64_t block_position;
    uint8_t* block;

    // the last packed part that was read
    uint64_t unit_record;
    uint64_t unit_number;
    uint8_t* unit; // unpacked
    uint8_t* packed;

    // a link, as text
    uint64_t link_record;
    uint32_t link_size;
    char link[FAT_NAME_SIZE];
};

// ---- Records ----

// Every 512 bytes end with the same number, to notice if only a part was written. The real
// bytes are at the start.
static bool repair(uint8_t* data, uint32_t size) {
    uint32_t place = get16(data + 4);
    uint32_t count = get16(data + 6);

    if (count != size / PIECE_SIZE + 1 || place % 2 != 0 || place + count * 2 > PIECE_SIZE - 2) {
        return false;
    }
    for (uint32_t i = 1; i < count; i++) {
        uint8_t* end = data + i * PIECE_SIZE - 2;

        if (get16(end) != get16(data + place)) {
            return false;
        }
        memcpy(end, data + place + i * 2, 2);
    }
    return true;
}

static enum FatResult read_stream(struct FatVolume* volume, const struct Stream* stream, uint64_t position, uint32_t size, uint8_t* to);

static enum FatResult load_record(struct FatVolume* volume, uint64_t number, uint8_t* record) {
    struct Ntfs* drive = volume->other_data;

    if (number >= drive->table.size / drive->record_size) {
        return FAT_DAMAGED;
    }
    enum FatResult result = read_stream(volume, &drive->table, number * drive->record_size, drive->record_size, record);
    if (result != FAT_OK) {
        return result;
    }
    return memcmp(record, "FILE", 4) == 0 && repair(record, drive->record_size) && (get16(record + 22) & 1) ? FAT_OK : FAT_DAMAGED;
}

// Go to the next attribute, or the first if it is NULL. NULL if there are no more.
static const uint8_t* next_attribute(const struct Ntfs* drive, const uint8_t* record, const uint8_t* attribute) {
    uint32_t place = attribute == NULL ? get16(record + 20) : (uint32_t) (attribute - record) + get32(attribute + 4);

    if (place % 8 != 0 || place + 24 > drive->record_size || get32(record + place) == KIND_END) {
        return NULL;
    }
    uint32_t length = get32(record + place + 4);
    return length >= 24 && length <= drive->record_size - place ? record + place : NULL;
}

// Names of attributes here are empty, or $I30 for the index of a folder.
static bool has_name(const uint8_t* text, uint32_t length, uint32_t kind) {
    bool is_index = kind == KIND_INDEX_START || kind == KIND_INDEX_BLOCKS || kind == KIND_INDEX_BITMAP;

    return is_index ? length == 4 && memcmp(text, "$\0I\0003\0000\0", 8) == 0 : length == 0;
}

static bool is_attribute(const uint8_t* attribute, uint32_t kind) {
    uint32_t name_length = attribute[9];
    uint32_t name = get16(attribute + 10);

    return get32(attribute) == kind && name + name_length * 2 <= get32(attribute + 4) && has_name(attribute + name, name_length, kind);
}

// The value of an attribute that is in the record
static const uint8_t* get_value(const uint8_t* attribute, uint32_t* size) {
    uint32_t place = get16(attribute + 20);
    uint32_t length = get32(attribute + 4);

    *size = get32(attribute + 16);
    return attribute[8] == 0 && place <= length && *size <= length - place ? attribute + place : NULL;
}

static const uint8_t* find_value(const struct Ntfs* drive, const uint8_t* record, uint32_t kind, uint32_t* size) {
    const uint8_t* attribute = NULL;

    while ((attribute = next_attribute(drive, record, attribute)) != NULL) {
        if (is_attribute(attribute, kind)) {
            return get_value(attribute, size);
        }
    }
    return NULL;
}

// ---- Opening a stream ----

static void close_stream(struct Stream* stream) {
    memory_free(stream->data);
    memory_free(stream->runs);
    memset(stream, 0, sizeof(*stream));
}

static bool add_run(struct Stream* stream, uint64_t start, uint64_t count, uint64_t place) {
    if (stream->num_runs == stream->room) {
        uint32_t room = stream->room == 0 ? 16 : stream->room * 2;
        struct Run* runs = room <= MOST_RUNS ? memory_alloc(room * sizeof(*runs)) : NULL;

        if (runs == NULL) {
            return false;
        }
        if (stream->num_runs > 0) {
            memcpy(runs, stream->runs, stream->num_runs * sizeof(*runs));
        }
        memory_free(stream->runs);
        stream->runs = runs;
        stream->room = room;
    }
    stream->runs[stream->num_runs++] = (struct Run) { start, count, place };
    return true;
}

// Numbers have as many bytes as needed. The last one says if it is negative.
static int64_t get_number(const uint8_t* data, uint32_t length, bool is_signed) {
    uint64_t value = 0;

    for (uint32_t i = 0; i < length; i++) {
        value |= (uint64_t) data[i] << i * 8;
    }
    if (is_signed && length > 0 && length < 8 && (data[length - 1] & 0x80)) {
        value |= UINT64_MAX << length * 8;
    }
    return value;
}

// Each run starts with a byte that has the sizes of two numbers: how long it is, and how far
// from the one before.
static bool read_runs(const struct Ntfs* drive, struct Stream* stream, const uint8_t* attribute) {
    uint32_t position = get16(attribute + 32);
    uint32_t length = get32(attribute + 4);
    uint64_t start = get64(attribute + 16);
    uint64_t place = 0;
    uint64_t expected = stream->num_runs == 0 ? 0 : stream->runs[stream->num_runs - 1].start + stream->runs[stream->num_runs - 1].count;

    if (start != expected) {
        return false;
    }
    while (position < length && attribute[position] != 0) {
        uint32_t count_size = attribute[position] & 15;
        uint32_t place_size = attribute[position] >> 4;

        position++;
        if (count_size == 0 || count_size > 8 || place_size > 8 || count_size + place_size > length - position) {
            return false;
        }
        uint64_t count = get_number(attribute + position, count_size, false);
        place += get_number(attribute + position + count_size, place_size, true);
        position += count_size + place_size;

        if (count == 0 || count > UINT64_MAX / 2 / drive->cluster_size - start) {
            return false;
        }
        // the file with the start of the drive is the only one with cluster 0, and nobody reads it
        if (place_size > 0 && (place == 0 || place >= drive->num_clusters || count > drive->num_clusters - place)) {
            return false;
        }
        if (!add_run(stream, start, count, place_size == 0 ? 0 : place)) {
            return false;
        }
        start += count;
    }
    return position < length;
}

// Use an attribute, or the next part of it.
static enum FatResult add_attribute(struct Ntfs* drive, struct Stream* stream, const uint8_t* attribute) {
    uint32_t length = get32(attribute + 4);

    if (attribute[8] == 0) {
        uint32_t size;
        const uint8_t* value = get_value(attribute, &size);

        if (value == NULL || stream->data != NULL || stream->num_runs > 0) {
            return FAT_DAMAGED;
        }
        stream->data = memory_alloc(size + 1);
        if (stream->data == NULL) {
            return FAT_DEVICE_ERROR;
        }
        memcpy(stream->data, value, size);
        stream->size = size;
        stream->written = size;
        stream->flags = get16(attribute + 12);
        return FAT_OK;
    }

    if (length < 64 || stream->data != NULL) {
        return FAT_DAMAGED;
    }
    if (stream->num_runs == 0) {
        stream->flags = get16(attribute + 12);
        stream->size = get64(attribute + 48);
        stream->written = get64(attribute + 56);
        if ((stream->flags & IS_PACKED) && attribute[34] != 0) {
            stream->unit = attribute[34] <= 8 ? 1u << attribute[34] : 0;
            if (stream->unit == 0 || stream->unit * drive->cluster_size > MOST_UNIT_SIZE) {
                return FAT_CANT_READ;
            }
        }
    }
    return read_runs(drive, stream, attribute) ? FAT_OK : FAT_DAMAGED;
}

// Some attributes are in other records. A list says which, in the right order.
static enum FatResult add_from_list(struct FatVolume* volume, struct Stream* stream, const struct Stream* list) {
    struct Ntfs* drive = volume->other_data;
    uint8_t entry[26];
    bool is_found = false;

    for (uint64_t position = 0; position + sizeof(entry) <= list->size;) {
        uint8_t name[8] = { 0 };
        enum FatResult result = read_stream(volume, list, position, sizeof(entry), entry);

        if (result != FAT_OK) {
            return result;
        }
        uint32_t length = get16(entry + 4);
        if (length < sizeof(entry) || length % 8 != 0 || length > list->size - position) {
            return FAT_DAMAGED;
        }
        if (get32(entry) == stream->kind) {
            if (entry[6] == 4) {
                result = read_stream(volume, list, position + entry[7], sizeof(name), name);
            }
            if (result == FAT_OK && has_name(name, entry[6], stream->kind)) {
                const uint8_t* attribute = NULL;

                result = load_record(volume, get64(entry + 16) & 0xFFFFFFFFFFFF, drive->record);
                while (result == FAT_OK && (attribute = next_attribute(drive, drive->record, attribute)) != NULL) {
                    if (is_attribute(attribute, stream->kind) && get16(attribute + 14) == get16(entry + 24)) {
                        break;
                    }
                }
                if (result == FAT_OK) {
                    result = attribute != NULL ? add_attribute(drive, stream, attribute) : FAT_DAMAGED;
                }
                is_found = true;
            }
            if (result != FAT_OK) {
                return result;
            }
        }
        position += length;
    }
    return is_found ? FAT_OK : FAT_NOT_FOUND;
}

// Open an attribute of the file with its record in base.
static enum FatResult open_stream(struct FatVolume* volume, uint64_t number, uint32_t kind, struct Stream* stream) {
    struct Ntfs* drive = volume->other_data;
    const uint8_t* wanted = NULL;
    const uint8_t* list_attribute = NULL;
    const uint8_t* attribute = NULL;
    enum FatResult result = FAT_NOT_FOUND;

    close_stream(stream);
    stream->record = number;
    stream->kind = kind;
    while ((attribute = next_attribute(drive, drive->base, attribute)) != NULL) {
        if (wanted == NULL && is_attribute(attribute, kind)) {
            wanted = attribute;
        } else if (is_attribute(attribute, KIND_LIST)) {
            list_attribute = attribute;
        }
    }

    if (list_attribute != NULL) {
        struct Stream list = { .record = number, .kind = KIND_LIST };

        result = add_attribute(drive, &list, list_attribute);
        if (result == FAT_OK) {
            result = list.size <= MOST_LIST_SIZE ? add_from_list(volume, stream, &list) : FAT_DAMAGED;
        }
        close_stream(&list);
    } else if (wanted != NULL) {
        result = add_attribute(drive, stream, wanted);
    }

    if (result == FAT_OK) {
        stream->is_open = true;
    } else {
        close_stream(stream);
    }
    return result;
}

// ---- Reading a stream ----

static const struct Run* find_run(const struct Stream* stream, uint64_t cluster) {
    uint32_t first = 0;
    uint32_t end = stream->num_runs;

    while (first < end) {
        uint32_t middle = first + (end - first) / 2;
        const struct Run* run = &stream->runs[middle];

        if (cluster < run->start) {
            end = middle;
        } else if (cluster - run->start >= run->count) {
            first = middle + 1;
        } else {
            return run;
        }
    }
    return NULL;
}

// Files can be packed, 16 clusters at a time. If that saves something, the last of those
// clusters are missing. If not, they are stored as they are, and if all are missing they are zeros.
static enum FatResult find_packed(struct FatVolume* volume, const struct Stream* stream, uint64_t position, struct OtherPiece* piece) {
    struct Ntfs* drive = volume->other_data;
    uint32_t unit_size = stream->unit * drive->cluster_size;
    uint64_t number = position / unit_size;
    uint32_t used = 0;

    piece->length = unit_size - position % unit_size;
    while (used < stream->unit) {
        const struct Run* run = find_run(stream, number * stream->unit + used);

        if (run == NULL || run->place == 0) {
            break;
        }
        uint64_t left = run->count - (number * stream->unit + used - run->start);
        used += left < stream->unit - used ? left : stream->unit - used;
    }
    if (used == 0) {
        return FAT_OK;
    }

    if (drive->unit_record != stream->record || drive->unit_number != number) {
        uint8_t* to = used == stream->unit ? drive->unit : drive->packed;
        size_t done = 0;

        drive->unit_record = UINT64_MAX;
        for (uint32_t i = 0; i < used;) {
            uint64_t cluster = number * stream->unit + i;
            const struct Run* run = find_run(stream, cluster);
            uint64_t left = run->count - (cluster - run->start);
            uint32_t count = left < used - i ? left : used - i;
            enum FatResult result = other_read_bytes(volume, (run->place + cluster - run->start) * drive->cluster_size,
                (uint64_t) count * drive->cluster_size, to + i * drive->cluster_size);

            if (result != FAT_OK) {
                return result;
            }
            i += count;
        }
        if (used < stream->unit) {
            if (!unpack_lznt1(drive->packed, used * drive->cluster_size, drive->unit, unit_size, &done)) {
                return FAT_DAMAGED;
            }
            memset(drive->unit + done, 0, unit_size - done);
        }
        drive->unit_record = stream->record;
        drive->unit_number = number;
    }
    piece->data = drive->unit + position % unit_size;
    return FAT_OK;
}

static enum FatResult find_in_stream(struct FatVolume* volume, const struct Stream* stream, uint64_t position, struct OtherPiece* piece) {
    struct Ntfs* drive = volume->other_data;
    uint64_t end = stream->size < stream->written ? stream->size : stream->written;
    enum FatResult result = FAT_OK;

    piece->length = UINT64_MAX;
    if (position >= end) {
        return FAT_OK;
    }
    if (stream->data != NULL) {
        piece->data = stream->data + position;
    } else if (stream->flags & IS_ENCRYPTED) {
        return FAT_CANT_READ;
    } else if (stream->unit != 0) {
        result = find_packed(volume, stream, position, piece);
    } else {
        const struct Run* run = find_run(stream, position / drive->cluster_size);

        if (run == NULL) {
            return FAT_DAMAGED;
        }
        uint64_t inside = position - run->start * drive->cluster_size;
        piece->length = run->count * drive->cluster_size - inside;
        piece->place = run->place == 0 ? 0 : run->place * drive->cluster_size + inside;
    }
    if (piece->length > end - position) {
        piece->length = end - position;
    }
    return result;
}

static enum FatResult read_stream(struct FatVolume* volume, const struct Stream* stream, uint64_t position, uint32_t size, uint8_t* to) {
    while (size > 0) {
        struct OtherPiece piece = { 0 };
        enum FatResult result = find_in_stream(volume, stream, position, &piece);
        uint32_t length = piece.length < size ? piece.length : size;

        if (result == FAT_OK && piece.data != NULL) {
            memcpy(to, piece.data, length);
        } else if (result == FAT_OK && piece.place == 0) {
            memset(to, 0, length);
        } else if (result == FAT_OK) {
            result = other_read_bytes(volume, piece.place, length, to);
        }
        if (result != FAT_OK) {
            return result;
        }
        to += length;
        position += length;
        size -= length;
    }
    return FAT_OK;
}

// ---- Files ----

static void add_wide_text(char text[FAT_NAME_SIZE], const uint8_t* wide, uint32_t length) {
    for (uint32_t i = 0; i < length; i++) {
        uint32_t letter = get16(wide + i * 2);

        // rare letters have two parts, so skip the second
        if (letter < 0xDC00 || letter > 0xDFFF) {
            other_add_letter(text, letter);
        }
    }
}

// Shortcuts of the file system itself ("junctions" and "symbolic links") are shown as small
// files that say where they go.
static bool is_link(const struct Ntfs* drive, const uint8_t* record) {
    uint32_t size;
    const uint8_t* value = find_value(drive, record, KIND_LINK, &size);

    return value != NULL && size >= 16 && (get32(value) == LINK_TO_FOLDER || get32(value) == LINK_TO_ANY);
}

static bool load_link(struct Ntfs* drive, const uint8_t* record) {
    uint32_t size = 0;
    const uint8_t* value = find_value(drive, record, KIND_LINK, &size);
    uint32_t start = get32(value) == LINK_TO_ANY ? 20 : 16;
    bool is_nice = get16(value + 14) != 0; // is there one for people to read?
    uint32_t place = start + get16(value + (is_nice ? 12 : 8));
    uint32_t length = get16(value + (is_nice ? 14 : 10));

    if (place > size || length > size - place) {
        return false;
    }
    memset(drive->link, 0, sizeof(drive->link));
    add_wide_text(drive->link, value + place, length / 2);
    drive->link_size = strlen(drive->link);
    return true;
}

// Other programs can also pack files, or keep only the name here and the rest on the internet.
// Those would seem to have only zeros.
static bool is_strange(const struct Ntfs* drive, const uint8_t* record) {
    const uint8_t* attribute = NULL;

    while ((attribute = next_attribute(drive, record, attribute)) != NULL) {
        if (get32(attribute) == KIND_LINK) {
            return true;
        }
    }
    return false;
}

static enum FatResult ntfs_find_piece(struct FatVolume* volume, FatPlace file, uint64_t position, struct OtherPiece* piece) {
    struct Ntfs* drive = volume->other_data;

    if (drive->link_record != file && (!drive->file.is_open || drive->file.record != file)) {
        enum FatResult result = load_record(volume, file, drive->base);

        if (result != FAT_OK) {
            return result;
        }
        drive->link_record = UINT64_MAX;
        if (is_link(drive, drive->base)) {
            if (!load_link(drive, drive->base)) {
                return FAT_DAMAGED;
            }
            drive->link_record = file;
        } else if (is_strange(drive, drive->base)) {
            return FAT_CANT_READ;
        } else {
            result = open_stream(volume, file, KIND_DATA, &drive->file);
            if (result != FAT_OK) {
                return result == FAT_NOT_FOUND ? FAT_DAMAGED : result;
            }
        }
    }

    if (drive->link_record == file) {
        piece->length = position < drive->link_size ? drive->link_size - position : UINT64_MAX;
        piece->data = position < drive->link_size ? (const uint8_t*) drive->link + position : NULL;
        return FAT_OK;
    }
    return find_in_stream(volume, &drive->file, position, piece);
}

// ---- Folders ----

static enum FatResult open_folder(struct FatVolume* volume, uint64_t record) {
    struct Ntfs* drive = volume->other_data;

    if (drive->index_start.is_open && drive->index_start.record == record) {
        return FAT_OK;
    }
    drive->block_position = UINT64_MAX;
    enum FatResult result = load_record(volume, record, drive->base);
    if (result != FAT_OK) {
        return result;
    }
    if (!(get16(drive->base + 22) & 2)) {
        return FAT_DAMAGED;
    }

    close_stream(&drive->index_start);
    enum FatResult blocks = open_stream(volume, record, KIND_INDEX_BLOCKS, &drive->index_blocks);
    enum FatResult bitmap = open_stream(volume, record, KIND_INDEX_BITMAP, &drive->index_bitmap);
    if ((blocks != FAT_OK && blocks != FAT_NOT_FOUND) || (bitmap != FAT_OK && bitmap != FAT_NOT_FOUND)) {
        return blocks != FAT_OK && blocks != FAT_NOT_FOUND ? blocks : bitmap;
    }
    result = open_stream(volume, record, KIND_INDEX_START, &drive->index_start);
    return result == FAT_NOT_FOUND ? FAT_DAMAGED : result;
}

// Get the part of the index around a position. NULL if nothing is in it. They all start with
// where the first name is, and how long it is.
static enum FatResult load_part(struct FatVolume* volume, uint64_t position, const uint8_t** part, uint32_t* length, uint32_t* block_size) {
    struct Ntfs* drive = volume->other_data;
    const struct Stream* start = &drive->index_start;
    uint8_t used;

    if (start->data == NULL || start->size < 32) {
        return FAT_DAMAGED;
    }
    *block_size = get32(start->data + 8);
    *part = NULL;
    if (position < START_ROOM) {
        *part = start->data + 16;
        *length = start->size - 16;
        return FAT_OK;
    }

    uint32_t size = *block_size;
    if (size < PIECE_SIZE || size > MOST_BLOCK_SIZE || (size & (size - 1)) != 0) {
        return FAT_DAMAGED;
    }
    uint64_t number = (position - START_ROOM) / size;
    enum FatResult result = read_stream(volume, &drive->index_bitmap, number / 8, 1, &used);
    if (result != FAT_OK || !(used >> number % 8 & 1)) {
        return result;
    }
    if (drive->block_position != number) {
        drive->block_position = UINT64_MAX;
        result = read_stream(volume, &drive->index_blocks, number * size, size, drive->block);
        if (result != FAT_OK) {
            return result;
        }
        if (memcmp(drive->block, "INDX", 4) != 0 || !repair(drive->block, size)) {
            return FAT_DAMAGED;
        }
        drive->block_position = number;
    }
    *part = drive->block + 24;
    *length = size - 24;
    return FAT_OK;
}

static enum FatResult describe(struct FatVolume* volume, uint64_t record, FatPlace folder, struct FatEntry* entry) {
    struct Ntfs* drive = volume->other_data;
    enum FatResult result = load_record(volume, record, drive->base);
    uint32_t size = 0;

    entry->is_read_only = true;
    entry->cluster = record;
    entry->number = record;
    entry->folder = folder;
    if (result == FAT_DAMAGED) {
        return FAT_OK; // the others in the folder can be fine
    }
    if (result != FAT_OK) {
        return result;
    }
    const uint8_t* details = find_value(drive, drive->base, KIND_DETAILS, &size);
    if (details != NULL && size >= 16) {
        uint64_t seconds = get64(details + 8) / 10000000; // since 1601
        entry->changed = file_date_from_seconds(seconds > SECONDS_TO_1970 ? seconds - SECONDS_TO_1970 : 0);
    } else {
        entry->changed = file_date_from_seconds(0);
    }

    if (is_link(drive, drive->base)) {
        drive->link_record = UINT64_MAX;
        entry->size = load_link(drive, drive->base) ? drive->link_size : 0;
    } else if (get16(drive->base + 22) & 2) {
        entry->is_folder = true;
    } else {
        result = open_stream(volume, record, KIND_DATA, &drive->item);
        entry->size = result == FAT_OK ? drive->item.size : 0;
        if (result != FAT_OK && result != FAT_NOT_FOUND && result != FAT_CANT_READ && result != FAT_DAMAGED) {
            return result;
        }
    }
    entry->written = entry->size;
    return FAT_OK;
}

// The index is the position in steps of 8 bytes: first what is in the record, and then the
// blocks.
static enum FatResult ntfs_next_entry(struct FatVolume* volume, FatPlace folder, uint32_t* index, const char* name, struct FatEntry* entry) {
    struct Ntfs* drive = volume->other_data;
    enum FatResult result = open_folder(volume, folder == 0 ? RECORD_ROOT : folder);
    uint64_t position = (uint64_t) *index * 8;

    if (result != FAT_OK) {
        return result;
    }
    while (position < START_ROOM || position - START_ROOM < drive->index_blocks.size) {
        const uint8_t* part;
        uint32_t length = 0;
        uint32_t block_size;

        result = load_part(volume, position, &part, &length, &block_size);
        if (result != FAT_OK) {
            return result;
        }
        uint64_t start = position < START_ROOM ? 0 : position - (position - START_ROOM) % block_size;
        uint32_t offset = part != NULL ? get32(part) : 0;
        uint32_t end = part != NULL ? get32(part + 4) : 0;

        if (end > length || offset > end || offset % 8 != 0) {
            return FAT_DAMAGED;
        }
        while (end - offset >= 16 && !(get32(part + offset + 12) & 2)) {
            const uint8_t* item = part + offset;
            uint32_t item_length = get16(item + 8);
            const uint8_t* details = item + 16;

            if (item_length < 16 + 66 || item_length % 8 != 0 || item_length > end - offset || 16 + 66 + details[64] * 2u > item_length) {
                return FAT_DAMAGED;
            }
            uint64_t record = get64(item) & 0xFFFFFFFFFFFF;
            uint64_t here = start + offset;
            offset += item_length;
            if (here < position || record < FIRST_NORMAL_RECORD || details[65] == NAME_SHORT) {
                continue;
            }

            memset(entry, 0, sizeof(*entry));
            add_wide_text(entry->name, details + 66, details[64]);
            if (name != NULL && !same_name(entry->name, name)) {
                continue;
            }
            entry->first_index = here / 8;
            entry->last_index = entry->first_index;
            *index = (start + offset) / 8 < UINT32_MAX ? (start + offset) / 8 : UINT32_MAX;
            return describe(volume, record, folder, entry);
        }
        position = position < START_ROOM ? START_ROOM : start + block_size;
    }
    return FAT_NOT_FOUND;
}

// ---- The whole drive ----

// A bit for each cluster
static enum FatResult ntfs_count_free(struct FatVolume* volume, uint32_t* start, uint32_t count, uint32_t* num_free) {
    struct Ntfs* drive = volume->other_data;
    uint64_t cluster = *start - 2;
    uint64_t end = drive->num_clusters < volume->num_clusters ? drive->num_clusters : volume->num_clusters;
    uint8_t bits[256];

    if (!drive->bitmap.is_open) {
        enum FatResult result = load_record(volume, RECORD_BITMAP, drive->base);

        if (result == FAT_OK) {
            result = open_stream(volume, RECORD_BITMAP, KIND_DATA, &drive->bitmap);
        }
        if (result != FAT_OK) {
            return result;
        }
    }
    while (count > 0 && cluster < end) {
        uint32_t inside = cluster % (sizeof(bits) * 8);
        enum FatResult result = read_stream(volume, &drive->bitmap, (cluster - inside) / 8, sizeof(bits), bits);

        if (result != FAT_OK) {
            return result;
        }
        for (; inside < sizeof(bits) * 8 && count > 0 && cluster < end; inside++, count--, cluster++) {
            *num_free += !(bits[inside / 8] >> inside % 8 & 1);
        }
    }
    *start = cluster < end ? cluster + 2 : 0;
    return FAT_OK;
}

static void ntfs_unmount(struct FatVolume* volume) {
    struct Ntfs* drive = volume->other_data;

    if (drive != NULL) {
        struct Stream* streams[] = { &drive->table, &drive->file, &drive->item, &drive->bitmap, &drive->index_start, &drive->index_blocks,
            &drive->index_bitmap };

        for (size_t i = 0; i < sizeof(streams) / sizeof(streams[0]); i++) {
            close_stream(streams[i]);
        }
        memory_free(drive->record);
        memory_free(drive->base);
        memory_free(drive->block);
        memory_free(drive->unit);
        memory_free(drive->packed);
        memory_free(drive);
    }
    volume->other_data = NULL;
}

// Sizes are a number of clusters, or if negative, of bits
static uint64_t get_big_size(uint8_t value, uint32_t unit) {
    return value < 0x80 ? (uint64_t) value * unit : value >= 0xE0 ? 1ull << (256 - value) : 0;
}

static bool ntfs_mount(struct FatVolume* volume) {
    uint8_t boot[SECTOR_SIZE];

    if (other_read_bytes(volume, 0, sizeof(boot), boot) != FAT_OK || memcmp(boot + 3, "NTFS    ", 8) != 0) {
        return false;
    }
    struct Ntfs* drive = memory_alloc(sizeof(*drive));
    if (drive == NULL) {
        return false;
    }
    volume->other_data = drive;

    uint32_t sector_size = get16(boot + 11);
    uint64_t per_cluster = boot[13] <= 0x80 ? boot[13] : boot[13] >= 0xF0 ? 1ull << (256 - boot[13]) : 0;
    if (sector_size < SECTOR_SIZE || sector_size > 4096 || (sector_size & (sector_size - 1)) != 0 || per_cluster == 0
        || (per_cluster & (per_cluster - 1)) != 0 || per_cluster * sector_size > 2 * 1024 * 1024) {
        return false;
    }
    drive->cluster_size = per_cluster * sector_size;
    drive->num_clusters = get64(boot + 40) / per_cluster;
    uint64_t record_size = get_big_size(boot[64], drive->cluster_size);
    if (record_size < 2 * PIECE_SIZE || record_size > MOST_RECORD_SIZE || (record_size & (record_size - 1)) != 0
        || drive->num_clusters > volume->num_sectors * SECTOR_SIZE / drive->cluster_size) {
        return false;
    }
    drive->record_size = record_size;
    drive->unit_record = UINT64_MAX;
    drive->link_record = UINT64_MAX;
    drive->block_position = UINT64_MAX;
    drive->record = memory_alloc(record_size);
    drive->base = memory_alloc(record_size);
    drive->block = memory_alloc(MOST_BLOCK_SIZE);
    drive->unit = memory_alloc(MOST_UNIT_SIZE);
    drive->packed = memory_alloc(MOST_UNIT_SIZE);
    if (drive->record == NULL || drive->base == NULL || drive->block == NULL || drive->unit == NULL || drive->packed == NULL) {
        return false;
    }
    other_set_size(volume, drive->num_clusters * drive->cluster_size, drive->cluster_size);

    // The table with records is also a file, with the first record. That says where the rest
    // is, so read it like that. If it is in many parts, a list of them can be in other records
    // that are in the first part.
    uint64_t place = get64(boot + 48);
    if (place == 0 || place >= drive->num_clusters
        || other_read_bytes(volume, place * drive->cluster_size, record_size, drive->base) != FAT_OK
        || memcmp(drive->base, "FILE", 4) != 0 || !repair(drive->base, record_size)) {
        return false;
    }
    const uint8_t* attribute = NULL;
    while ((attribute = next_attribute(drive, drive->base, attribute)) != NULL && !is_attribute(attribute, KIND_DATA)) {
    }
    struct Stream table = { .kind = KIND_DATA };
    if (attribute == NULL || add_attribute(drive, &drive->table, attribute) != FAT_OK || open_stream(volume, RECORD_TABLE, KIND_DATA, &table) != FAT_OK) {
        close_stream(&table);
        return false;
    }
    close_stream(&drive->table);
    drive->table = table;
    return open_folder(volume, RECORD_ROOT) == FAT_OK;
}

const struct OtherKind ntfs_kind = {
    .name = "NTFS",
    .mount = ntfs_mount,
    .unmount = ntfs_unmount,
    .next_entry = ntfs_next_entry,
    .find_piece = ntfs_find_piece,
    .read = other_read,
    .count_free = ntfs_count_free,
};
