#include "partition_table.h"
#include "fat_parts.h"
#include "memory.h"
#include "random.h"
#include "string.h"

#include <stddef.h>

// ---- MBR: a table of four in the first sector ----

#define MBR_TABLE 446
#define MBR_ENTRIES 4
#define MBR_ENTRY_SIZE 16
#define MBR_END (1ull << 32) // it can't count further than 2 TB
#define TYPE_GPT 0xEE // the disk has a GPT, and this only protects it
#define TYPE_UEFI 0xEF

// ---- GPT: after the first sector, and again at the end ----

#define GPT_ENTRY_SIZE 128
#define GPT_ENTRIES_SIZE (PARTITION_MOST * GPT_ENTRY_SIZE)
#define GPT_ENTRIES_SECTORS (GPT_ENTRIES_SIZE / SECTOR_SIZE)
#define GPT_HEADER_SIZE 92
#define TYPE_SIZE 16

static const struct {
    uint8_t type[TYPE_SIZE];
    const char* name;
} gpt_types[] = {
    { { 0xA2, 0xA0, 0xD0, 0xEB, 0xE5, 0xB9, 0x33, 0x44, 0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26, 0x99, 0xC7 }, "Unknown" },
    { { 0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8, 0xD2, 0x11, 0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B }, "UEFI" },
    { { 0x16, 0xE3, 0xC9, 0xE3, 0x5C, 0x0B, 0xB8, 0x4D, 0x81, 0x7D, 0xF9, 0x2D, 0xF0, 0x02, 0x15, 0xAE }, "Windows" },
    { { 0xA4, 0xBB, 0x94, 0xDE, 0xD1, 0x06, 0x40, 0x4D, 0xA1, 0x6A, 0xBF, 0xD5, 0x01, 0x79, 0xD6, 0xAC }, "Recovery" },
    { { 0xAF, 0x3D, 0xC6, 0x0F, 0x83, 0x84, 0x72, 0x47, 0x8E, 0x79, 0x3D, 0x69, 0xD8, 0x47, 0x7D, 0xE4 }, "Linux" },
    { { 0x6D, 0xFD, 0x57, 0x06, 0xAB, 0xA4, 0xC4, 0x43, 0x84, 0xE5, 0x09, 0x33, 0xC8, 0x4B, 0x4F, 0x4F }, "Linux swap" },
};

#define TYPE_FILES 0
#define TYPE_GPT_UEFI 1
#define TYPE_GPT_LINUX 4

// One of the two tables
struct Gpt {
    uint8_t header[SECTOR_SIZE];
    uint8_t entries[GPT_ENTRIES_SIZE];
    bool is_first; // it was read from the start of the disk
};

static const char* mbr_type_name(uint8_t type) {
    switch (type) {
        case 0x05: case 0x0F: case 0x85: return "Extended";
        case 0x07: return "Windows";
        case 0x27: return "Recovery";
        case 0x82: return "Linux swap";
        case 0x83: return "Linux";
        case 0x8E: return "Linux LVM";
        case TYPE_UEFI: return "UEFI";
        default: return "Unknown";
    }
}

static const char* gpt_type_name(const uint8_t* type) {
    for (size_t i = 0; i < sizeof(gpt_types) / sizeof(gpt_types[0]); i++) {
        if (memcmp(type, gpt_types[i].type, TYPE_SIZE) == 0) {
            return gpt_types[i].name;
        }
    }
    return "Unknown";
}

// ---- Reading ----

static uint8_t* mbr_entry(uint8_t* mbr, int number) {
    return mbr + MBR_TABLE + number * MBR_ENTRY_SIZE;
}

// The first sector of a drive without partitions looks similar.
static enum TableKind find_kind(uint8_t* mbr) {
    if (mbr[510] != 0x55 || mbr[511] != 0xAA || memcmp(mbr + 3, "EXFAT   ", 8) == 0
        || ((mbr[0] == 0xEB || mbr[0] == 0xE9) && get16(mbr + 11) == SECTOR_SIZE)) {
        return TABLE_NONE;
    }
    for (int i = 0; i < MBR_ENTRIES; i++) {
        if (mbr_entry(mbr, i)[0] & 0x7F) {
            return TABLE_NONE;
        }
    }
    for (int i = 0; i < MBR_ENTRIES; i++) {
        if (mbr_entry(mbr, i)[4] == TYPE_GPT) {
            return TABLE_GPT;
        }
    }
    return TABLE_MBR;
}

// The checksum of zip files
static uint32_t checksum(const uint8_t* data, size_t size) {
    uint32_t sum = UINT32_MAX;

    for (size_t i = 0; i < size; i++) {
        sum ^= data[i];
        for (int bit = 0; bit < 8; bit++) {
            sum = sum >> 1 ^ (sum & 1 ? 0xEDB88320 : 0);
        }
    }
    return ~sum;
}

static uint32_t header_checksum(const struct Gpt* gpt) {
    uint8_t header[SECTOR_SIZE];

    memcpy(header, gpt->header, SECTOR_SIZE);
    set32(header + 16, 0);
    return checksum(header, get32(gpt->header + 12));
}

// How many entries there are, and the sectors that they take
static uint32_t gpt_count(const struct Gpt* gpt) {
    return get32(gpt->header + 80);
}

static uint32_t gpt_sectors(const struct Gpt* gpt) {
    return (gpt_count(gpt) * GPT_ENTRY_SIZE + SECTOR_SIZE - 1) / SECTOR_SIZE;
}

// Where the header at the end is
static uint64_t gpt_last(const struct Gpt* gpt) {
    return get64(gpt->header + (gpt->is_first ? 32 : 24));
}

static bool read_sectors(struct BlockDevice* disk, uint64_t sector, uint32_t count, uint8_t* data) {
    for (uint32_t i = 0; i < count; i++) {
        if (!disk->read(disk, sector + i, data + i * SECTOR_SIZE)) {
            return false;
        }
    }
    return true;
}

// Only a table without any mistake is good enough to be changed.
static bool read_gpt_at(struct BlockDevice* disk, uint64_t sector, struct Gpt* gpt) {
    const uint8_t* header = gpt->header;

    memset(gpt, 0, sizeof(*gpt));
    gpt->is_first = sector == 1;
    if (!disk->read(disk, sector, gpt->header) || memcmp(header, "EFI PART", 8) != 0) {
        return false;
    }

    uint32_t size = get32(header + 12);
    uint64_t entries = get64(header + 72);
    uint64_t last = gpt_last(gpt);
    if (size < GPT_HEADER_SIZE || size > SECTOR_SIZE || header_checksum(gpt) != get32(header + 16) || get64(header + 24) != sector) {
        return false;
    }
    if (get32(header + 84) != GPT_ENTRY_SIZE || gpt_count(gpt) == 0 || gpt_count(gpt) > PARTITION_MOST) {
        return false;
    }

    // both tables have to be outside of what is for partitions
    uint32_t sectors = gpt_sectors(gpt);
    uint64_t first_usable = get64(header + 40);
    uint64_t last_usable = get64(header + 48);
    if (last >= disk->num_sectors || last <= sectors || last_usable >= last - sectors || first_usable < 2 + sectors || first_usable > last_usable
        || entries != (gpt->is_first ? 2 : last - sectors)) {
        return false;
    }
    return read_sectors(disk, entries, sectors, gpt->entries)
        && checksum(gpt->entries, gpt_count(gpt) * GPT_ENTRY_SIZE) == get32(header + 88);
}

static struct Gpt* read_gpt(struct BlockDevice* disk) {
    struct Gpt* gpt = memory_alloc(sizeof(*gpt));

    if (gpt != NULL && !read_gpt_at(disk, 1, gpt) && !read_gpt_at(disk, disk->num_sectors - 1, gpt)) {
        memory_free(gpt);
        return NULL;
    }
    return gpt;
}

static uint8_t* gpt_entry(struct Gpt* gpt, uint32_t number) {
    return gpt->entries + number * GPT_ENTRY_SIZE;
}

static bool is_empty(const uint8_t* entry) {
    for (int i = 0; i < TYPE_SIZE; i++) {
        if (entry[i] != 0) {
            return false;
        }
    }
    return true;
}

static void add_part(struct PartitionTable* table, uint64_t start, uint64_t num_sectors, const char* type) {
    uint32_t place = table->count++;

    for (; place > 0 && table->parts[place - 1].start > start; place--) {
        table->parts[place] = table->parts[place - 1];
    }
    table->parts[place] = (struct Partition) { .start = start, .num_sectors = num_sectors, .type = type };
}

// Partitions must be on the disk, and not overlap.
static bool has_mistakes(const struct PartitionTable* table, const struct BlockDevice* disk) {
    uint64_t end = 1;

    for (uint32_t i = 0; i < table->count; i++) {
        const struct Partition* part = &table->parts[i];

        if (part->start < end || part->start >= disk->num_sectors || part->num_sectors > disk->num_sectors - part->start) {
            return true;
        }
        end = part->start + part->num_sectors;
    }
    return false;
}

bool partition_table_read(struct BlockDevice* disk, struct PartitionTable* table) {
    uint8_t mbr[SECTOR_SIZE];

    memset(table, 0, sizeof(*table));
    if (!disk->read(disk, 0, mbr)) {
        return false;
    }
    table->kind = find_kind(mbr);

    if (table->kind == TABLE_MBR) {
        table->start = PARTITION_ALIGN; // things that start the computer are before that
        table->end = disk->num_sectors < MBR_END ? disk->num_sectors : MBR_END;
        for (int i = 0; i < MBR_ENTRIES; i++) {
            const uint8_t* entry = mbr_entry(mbr, i);

            if (entry[4] != 0 && get32(entry + 12) != 0) {
                add_part(table, get32(entry + 8), get32(entry + 12), mbr_type_name(entry[4]));
            } else {
                table->room++;
            }
        }
    } else if (table->kind == TABLE_GPT) {
        struct Gpt* gpt = read_gpt(disk);

        if (gpt == NULL) {
            table->is_damaged = true;
            return true;
        }
        table->start = get64(gpt->header + 40);
        table->end = get64(gpt->header + 48) + 1;
        for (uint32_t i = 0; i < gpt_count(gpt); i++) {
            const uint8_t* entry = gpt_entry(gpt, i);
            uint64_t start = get64(entry + 32);

            if (is_empty(entry)) {
                table->room++;
            } else if (get64(entry + 40) < start) {
                table->is_damaged = true;
            } else {
                add_part(table, start, get64(entry + 40) - start + 1, gpt_type_name(entry));
            }
        }
        memory_free(gpt);
    }
    table->is_damaged |= has_mistakes(table, disk);
    return true;
}

// ---- Changing ----

static bool write_gpt_at(struct BlockDevice* disk, struct Gpt* gpt, bool is_first) {
    uint64_t last = gpt_last(gpt);
    uint32_t sectors = gpt_sectors(gpt);
    uint64_t entries = is_first ? 2 : last - sectors;

    gpt->is_first = is_first;
    set64(gpt->header + 24, is_first ? 1 : last);
    set64(gpt->header + 32, is_first ? last : 1);
    set64(gpt->header + 72, entries);
    set32(gpt->header + 88, checksum(gpt->entries, gpt_count(gpt) * GPT_ENTRY_SIZE));
    set32(gpt->header + 16, header_checksum(gpt));
    for (uint32_t i = 0; i < sectors; i++) {
        if (!disk->write(disk, entries + i, gpt->entries + i * SECTOR_SIZE)) {
            return false;
        }
    }
    return disk->write(disk, is_first ? 1 : last, gpt->header) && disk->flush(disk);
}

// The one that was read is good, so write the other one first.
static bool write_gpt(struct BlockDevice* disk, struct Gpt* gpt) {
    bool was_first = gpt->is_first;

    return write_gpt_at(disk, gpt, !was_first) && write_gpt_at(disk, gpt, was_first);
}

static void set_files(uint8_t* entry, enum TableKind kind, enum PartitionFiles files) {
    bool is_fat = files == PARTITION_FAT16 || files == PARTITION_FAT32;

    // computers start from the type for UEFI, so leave it if they can still read what is there
    if (kind == TABLE_GPT) {
        if (!is_fat || memcmp(entry, gpt_types[TYPE_GPT_UEFI].type, TYPE_SIZE) != 0) {
            memcpy(entry, gpt_types[files == PARTITION_LINUX ? TYPE_GPT_LINUX : TYPE_FILES].type, TYPE_SIZE);
        }
    } else if (!is_fat || entry[4] != TYPE_UEFI) {
        entry[4] = files == PARTITION_LINUX ? 0x83 : files == PARTITION_EXFAT ? 0x07 : files == PARTITION_FAT32 ? 0x0C : 0x0E;
    }
}

static void fill_entry(uint8_t* entry, enum TableKind kind, uint64_t start, uint64_t num_sectors, enum PartitionFiles files) {
    if (kind == TABLE_GPT) {
        static const char name[] = "Files";

        memset(entry, 0, GPT_ENTRY_SIZE);
        random_bytes(entry + 16, 16);
        entry[16 + 7] = (entry[16 + 7] & 0x0F) | 0x40; // this says that it is random
        entry[16 + 8] = (entry[16 + 8] & 0x3F) | 0x80;
        set64(entry + 32, start);
        set64(entry + 40, start + num_sectors - 1);
        for (size_t i = 0; i < sizeof(name) - 1; i++) {
            entry[56 + i * 2] = name[i];
        }
    } else {
        // the old way to say where it is, by heads and cylinders, doesn't go this far
        memset(entry, 0, MBR_ENTRY_SIZE);
        memcpy(entry + 1, "\xFE\xFF\xFF", 3);
        memcpy(entry + 5, "\xFE\xFF\xFF", 3);
        set32(entry + 8, start);
        set32(entry + 12, num_sectors);
    }
    set_files(entry, kind, files);
}

enum Change {
    CHANGE_ADD,
    CHANGE_REMOVE,
    CHANGE_FILES,
};

static bool is_found(const struct PartitionTable* table, uint64_t start, uint64_t num_sectors) {
    for (uint32_t i = 0; i < table->count; i++) {
        if (table->parts[i].start == start && table->parts[i].num_sectors == num_sectors) {
            return true;
        }
    }
    return false;
}

bool partition_table_is_free(const struct PartitionTable* table, uint64_t start, uint64_t num_sectors) {
    if (num_sectors == 0 || start < table->start || start >= table->end || num_sectors > table->end - start) {
        return false;
    }
    for (uint32_t i = 0; i < table->count; i++) {
        const struct Partition* part = &table->parts[i];

        if (start < part->start + part->num_sectors && part->start < start + num_sectors) {
            return false;
        }
    }
    return true;
}

// Is it allowed? Then kind is the one of the table.
static bool check(struct BlockDevice* disk, enum Change change, uint64_t start, uint64_t num_sectors, enum TableKind* kind) {
    struct PartitionTable* table = memory_alloc(sizeof(*table)); // too big for the stack
    bool is_allowed = false;

    if (table != NULL && partition_table_read(disk, table) && table->kind != TABLE_NONE && !table->is_damaged) {
        *kind = table->kind;
        is_allowed = change == CHANGE_ADD ? table->room > 0 && partition_table_is_free(table, start, num_sectors) : is_found(table, start, num_sectors);
    }
    memory_free(table);
    return is_allowed;
}

static void change_entry(uint8_t* entry, enum TableKind kind, enum Change change, uint64_t start, uint64_t num_sectors, enum PartitionFiles files) {
    if (change == CHANGE_ADD) {
        fill_entry(entry, kind, start, num_sectors, files);
    } else if (change == CHANGE_REMOVE) {
        memset(entry, 0, kind == TABLE_GPT ? GPT_ENTRY_SIZE : MBR_ENTRY_SIZE);
    } else {
        set_files(entry, kind, files);
    }
}

static bool change_gpt(struct BlockDevice* disk, enum Change change, uint64_t start, uint64_t num_sectors, enum PartitionFiles files) {
    struct Gpt* gpt = read_gpt(disk);
    bool is_done = false;

    for (uint32_t i = 0; gpt != NULL && i < gpt_count(gpt); i++) {
        uint8_t* entry = gpt_entry(gpt, i);

        if (change == CHANGE_ADD ? is_empty(entry) : !is_empty(entry) && get64(entry + 32) == start && get64(entry + 40) == start + num_sectors - 1) {
            change_entry(entry, TABLE_GPT, change, start, num_sectors, files);
            is_done = write_gpt(disk, gpt);
            break;
        }
    }
    memory_free(gpt);
    return is_done;
}

static bool change_mbr(struct BlockDevice* disk, enum Change change, uint64_t start, uint64_t num_sectors, enum PartitionFiles files) {
    uint8_t mbr[SECTOR_SIZE];

    if (!disk->read(disk, 0, mbr)) {
        return false;
    }
    for (int i = 0; i < MBR_ENTRIES; i++) {
        uint8_t* entry = mbr_entry(mbr, i);
        bool is_used = entry[4] != 0 && get32(entry + 12) != 0;

        if (change == CHANGE_ADD ? !is_used : is_used && get32(entry + 8) == start && get32(entry + 12) == num_sectors) {
            change_entry(entry, TABLE_MBR, change, start, num_sectors, files);
            return disk->write(disk, 0, mbr) && disk->flush(disk);
        }
    }
    return false;
}

static bool change_table(struct BlockDevice* disk, enum Change change, uint64_t start, uint64_t num_sectors, enum PartitionFiles files) {
    enum TableKind kind;

    if (!check(disk, change, start, num_sectors, &kind)) {
        return false;
    }
    return kind == TABLE_GPT ? change_gpt(disk, change, start, num_sectors, files) : change_mbr(disk, change, start, num_sectors, files);
}

bool partition_table_add(struct BlockDevice* disk, uint64_t start, uint64_t num_sectors, enum PartitionFiles files) {
    return change_table(disk, CHANGE_ADD, start, num_sectors, files);
}

bool partition_table_remove(struct BlockDevice* disk, uint64_t start, uint64_t num_sectors) {
    return change_table(disk, CHANGE_REMOVE, start, num_sectors, PARTITION_FAT32);
}

bool partition_table_set_files(struct BlockDevice* disk, uint64_t start, uint64_t num_sectors, enum PartitionFiles files) {
    return change_table(disk, CHANGE_FILES, start, num_sectors, files);
}

// ---- A new table ----

static bool create_gpt(struct BlockDevice* disk) {
    struct Gpt* gpt = memory_alloc(sizeof(*gpt));

    if (gpt == NULL) {
        return false;
    }
    memset(gpt, 0, sizeof(*gpt));
    memcpy(gpt->header, "EFI PART", 8);
    set32(gpt->header + 8, 0x00010000); // version 1.0
    set32(gpt->header + 12, GPT_HEADER_SIZE);
    set64(gpt->header + 24, disk->num_sectors - 1);
    set64(gpt->header + 40, 2 + GPT_ENTRIES_SECTORS);
    set64(gpt->header + 48, disk->num_sectors - 1 - GPT_ENTRIES_SECTORS - 1);
    random_bytes(gpt->header + 56, 16);
    gpt->header[56 + 7] = (gpt->header[56 + 7] & 0x0F) | 0x40;
    gpt->header[56 + 8] = (gpt->header[56 + 8] & 0x3F) | 0x80;
    set32(gpt->header + 80, PARTITION_MOST);
    set32(gpt->header + 84, GPT_ENTRY_SIZE);

    bool is_done = write_gpt_at(disk, gpt, false) && write_gpt_at(disk, gpt, true);
    memory_free(gpt);
    return is_done;
}

bool partition_table_create(struct BlockDevice* disk, enum TableKind kind) {
    uint8_t mbr[SECTOR_SIZE] = { 0 };

    // Old file systems and tables are in the first and last MB. Without them, nobody thinks
    // that they are still there.
    if (kind == TABLE_NONE || disk->num_sectors < FAT_MIN_SECTORS + 2 * PARTITION_ALIGN || !fat_clear(disk, 0, PARTITION_ALIGN)
        || !fat_clear(disk, disk->num_sectors - PARTITION_ALIGN, PARTITION_ALIGN)) {
        return false;
    }
    if (kind == TABLE_GPT) {
        uint64_t size = disk->num_sectors - 1;
        uint8_t* entry = mbr_entry(mbr, 0);

        if (!create_gpt(disk)) {
            return false;
        }
        memcpy(entry + 1, "\x00\x02\x00", 3);
        entry[4] = TYPE_GPT;
        memcpy(entry + 5, "\xFF\xFF\xFF", 3);
        set32(entry + 8, 1);
        set32(entry + 12, size < UINT32_MAX ? size : UINT32_MAX);
    } else {
        random_bytes(mbr + 440, 4); // how Windows tells disks apart
    }
    set16(mbr + 510, 0xAA55);
    return disk->write(disk, 0, mbr) && disk->flush(disk);
}
