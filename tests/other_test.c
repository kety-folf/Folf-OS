// Tests for reading ext4, NTFS and Btrfs, with drives that were made by Linux (see
// drives/make.sh). Each comes with a list of everything on it.
//
//   other_test                    the small ones in drives/
//   other_test <image> <list>     any other one

#include "other_files.h"
#include "fat_parts.h"
#include "file_date.h"
#include "unpack.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { if (!(condition)) { printf("FAILED: %s (line %d)\n", #condition, __LINE__); exit(1); } } while (0)

// ---- What the kernel has ----

static int num_allocated = 0;

uint64_t clock_ms() { return 0; }

void* memory_alloc(size_t size) { num_allocated++; return calloc(1, size); }
void memory_free(void* memory) { num_allocated -= memory != NULL; free(memory); }

// ---- A drive that can't be changed ----
// Either a whole file, or only the sectors that aren't empty.

static FILE* image = NULL;
static uint8_t* sectors; // packed ones: 4 bytes with the number, then the data
static uint32_t num_sectors;
static uint32_t damage[8]; // bytes that are changed
static int num_damaged = 0;
static bool is_unchecked = false; // make Btrfs think that it doesn't know how to check things
static uint32_t start_sector = 0;
static long num_reads = 0;

static bool read_sector(struct BlockDevice* device, uint64_t sector, void* to) {
    uint8_t* data = to;

    CHECK(sector >= start_sector && sector < device->num_sectors);
    sector -= start_sector;
    num_reads++;
    memset(data, 0, SECTOR_SIZE);
    if (image != NULL) {
        CHECK(fseeko(image, sector * SECTOR_SIZE, SEEK_SET) == 0 && fread(data, 1, SECTOR_SIZE, image) == SECTOR_SIZE);
        return true;
    }
    uint32_t first = 0, end = num_sectors;
    while (first < end) {
        uint32_t middle = (first + end) / 2;
        const uint8_t* here = sectors + middle * (4 + SECTOR_SIZE);

        if (get32(here) == sector) {
            memcpy(data, here + 4, SECTOR_SIZE);
            for (int i = 0; i < num_damaged; i++) {
                if (damage[i] / SECTOR_SIZE == middle) {
                    data[damage[i] % SECTOR_SIZE] ^= 1 + damage[i] % 255;
                }
            }
            if (is_unchecked && sector == 128) {
                data[196] = 1;
            }
            return true;
        }
        if (get32(here) < sector) { first = middle + 1; } else { end = middle; }
    }
    return true;
}

static bool read_many(struct BlockDevice* device, uint64_t sector, uint32_t count, void* data) {
    CHECK(count > 0 && count <= BLOCK_MOST_SECTORS);
    for (uint32_t i = 0; i < count; i++) {
        read_sector(device, sector + i, (uint8_t*) data + i * SECTOR_SIZE);
    }
    return true;
}

static bool write_sector(struct BlockDevice* device, uint64_t sector, const void* data) {
    (void) device, (void) sector, (void) data;
    CHECK(!"something was written");
    return false;
}

static bool flush(struct BlockDevice* device) {
    (void) device;
    CHECK(!"something was written");
    return false;
}

static struct BlockDevice device = { .name = "test", .read = read_sector, .read_many = read_many, .write = write_sector, .flush = flush };

// ---- Checks ----

static uint32_t crc32(uint32_t crc, const uint8_t* data, size_t size) {
    static uint32_t table[256];

    if (table[1] == 0) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t value = i;
            for (int bit = 0; bit < 8; bit++) { value = value >> 1 ^ (value & 1 ? 0xEDB88320 : 0); }
            table[i] = value;
        }
    }
    crc = ~crc;
    while (size-- > 0) { crc = crc >> 8 ^ table[(crc ^ *data++) & 0xFF]; }
    return ~crc;
}

// Read all of a file, in pieces of some size. Damaged files can say that they are huge.
static enum FatResult read_all(struct FatVolume* volume, const struct FatEntry* entry, uint32_t at_once, uint32_t* crc) {
    static uint8_t data[300 * SECTOR_SIZE];
    struct FatChain chain = fat_chain_start(volume, entry);
    uint64_t left = entry->size;

    *crc = 0;
    for (uint64_t sector = 0; left > 0 && sector < (num_damaged > 0 ? 2000 : UINT32_MAX); sector += at_once) {
        enum FatResult result = fat_chain_read_many(&chain, sector, at_once, data);
        uint64_t length = left < at_once * SECTOR_SIZE ? left : at_once * SECTOR_SIZE;

        if (result != FAT_OK) {
            return result;
        }
        for (uint32_t i = length; i < at_once * SECTOR_SIZE; i++) {
            CHECK(data[i] == 0);
        }
        *crc = crc32(*crc, data, length);
        left -= length;
    }
    return FAT_OK;
}

static int count_all(struct FatVolume* volume, FatPlace folder, int depth, int* left) {
    struct FatEntry entry;
    uint32_t index = 0, crc;
    int count = 0;

    while (depth < 20 && (*left)-- > 0) {
        uint32_t before = index;
        enum FatResult result = fat_next_entry(volume, folder, &index, &entry);

        if (result != FAT_OK) {
            CHECK(num_damaged > 0 || result == FAT_NOT_FOUND);
            break;
        }
        CHECK(index > before && entry.is_read_only && entry.number != 0 && strlen(entry.name) < FAT_NAME_SIZE);
        count++;
        if (entry.is_folder) {
            count += count_all(volume, entry.cluster, depth + 1, left);
        } else if (num_damaged > 0) {
            read_all(volume, &entry, 8, &crc);
        }
    }
    return count;
}

// Nothing may be changed, whatever is tried.
static void test_only_read(struct FatVolume* volume, const struct FatEntry* entry) {
    struct FatChain chain = fat_chain_start(volume, entry);
    struct FatEntry copy = *entry;
    struct FatFile file;
    uint8_t data[SECTOR_SIZE] = { 0 };

    CHECK(fat_can_create(volume, "/new") == FAT_READ_ONLY && fat_make_folder(volume, "/new") == FAT_READ_ONLY);
    CHECK(fat_remove(volume, entry) == FAT_READ_ONLY && fat_remove_name(volume, entry) == FAT_READ_ONLY);
    CHECK(fat_set_read_only(volume, entry, false) == FAT_READ_ONLY && fat_set_date(volume, entry, 0) == FAT_READ_ONLY);
    CHECK(fat_rewrite_sector(volume, entry, data) == FAT_READ_ONLY && fat_write_whole(volume, "/new", data, 10) == FAT_READ_ONLY);
    CHECK(fat_chain_write(&chain, 0, data) == FAT_READ_ONLY && fat_chain_reserve(&chain, 0) == FAT_READ_ONLY && fat_chain_cut(&chain, 0) == FAT_READ_ONLY);
    CHECK(fat_save_file(volume, &copy, 0, 0) == FAT_READ_ONLY && fat_rename(volume, &copy, "/new", NULL) == FAT_READ_ONLY);
    fat_create(volume, &file);
    CHECK(fat_write(&file, data, 10) == FAT_READ_ONLY && fat_finish(&file, "/new") == FAT_READ_ONLY);
    fat_cancel(&file);
}

// Each line: kind, size, date in seconds, CRC of the data, path. The first line has the kind
// of file system, and how many MB are free (or -).
static void check_list(struct FatVolume* volume, FILE* list) {
    char line[2000], kind[20], free_text[20];
    struct FatEntry entry;
    int count = 0;
    uint32_t start = 2, num_free = 0;
    int parts = 0;

    CHECK(fgets(line, sizeof(line), list) != NULL && sscanf(line, "%19s %19s", kind, free_text) == 2);
    CHECK(strcmp(volume->other->name, kind) == 0);
    while (start != 0) {
        CHECK(fat_count_free(volume, &start, 1000, &num_free) == FAT_OK && ++parts < 10000000);
    }
    CHECK(num_free <= volume->num_clusters);
    if (free_text[0] != '-') {
        long megabytes = (uint64_t) num_free * volume->sectors_per_cluster / 2048;
        if (labs(megabytes - atol(free_text)) > 1 + atol(free_text) / 50) {
            printf("free: %ld MB, and Linux says %s\n", megabytes, free_text);
            exit(1);
        }
    }

    while (fgets(line, sizeof(line), list) != NULL) {
        char type;
        unsigned long long size;
        long long date;
        unsigned crc;
        int place;
        uint32_t ours = 0;

        while (strlen(line) > 0 && line[strlen(line) - 1] < ' ') {
            line[strlen(line) - 1] = '\0'; // Git can add a '\r' on Windows
        }
        CHECK(sscanf(line, "%c %llu %lld %x %n", &type, &size, &date, &crc, &place) == 4);
        enum FatResult result = fat_find(volume, line + place, &entry);
        if (result == FAT_OK && type == 'x') {
            CHECK(!entry.is_folder && read_all(volume, &entry, 8, &ours) == FAT_CANT_READ);
            count++;
            continue;
        }
        if (result == FAT_OK && !entry.is_folder) {
            static const uint32_t at_once[] = { 1, 3, 8, 64, 300 };
            uint32_t first;

            result = read_all(volume, &entry, 300, &ours);
            if (result == FAT_OK && size < 3000000) {
                CHECK(read_all(volume, &entry, at_once[count % 5], &first) == FAT_OK && first == ours);
            }
        }
        if (result != FAT_OK || entry.is_folder != (type == 'd') || entry.size != size || ours != crc || entry.changed != file_date_from_seconds(date < 0 ? 0 : date)) {
            printf("FAILED: %s\n  we have: %s, folder %d, size %llu, date %llu, crc %08x\n", line, fat_error(result), entry.is_folder,
                (unsigned long long) entry.size, (unsigned long long) file_date_to_seconds(entry.changed), ours);
            exit(1);
        }
        if (count++ == 5) {
            test_only_read(volume, &entry);
        }
    }

    int most = INT32_MAX;
    int found = count_all(volume, 0, 0, &most);
    if (found != count) {
        printf("FAILED: %d files and folders, but the list has %d\n", found, count);
        exit(1);
    }
    CHECK(fat_find(volume, "/no such file", &entry) == FAT_NOT_FOUND);
}

static void test_small(const char* name) {
    char path[200];
    struct FatVolume volume;
    static uint8_t packed[1 << 20];
    size_t done;

    snprintf(path, sizeof(path), "tests/drives/%s.drive", name);
    FILE* file = fopen(path, "rb");
    CHECK(file != NULL);
    size_t size = fread(packed, 1, sizeof(packed), file);
    fclose(file);
    size_t room = get32(packed + 4);
    sectors = malloc(room);
    CHECK(unpack_zlib(packed + 8, size - 8, sectors, room, &done) && done == room);
    num_sectors = room / (4 + SECTOR_SIZE);

    // it can start anywhere on a disk
    start_sector = 2048;
    device.num_sectors = start_sector + get32(packed);
    CHECK(!fat_mount(&volume, &device, start_sector, get32(packed)));
    CHECK(other_mount(&volume, &device, start_sector, get32(packed)));
    volume.can_write = false; // other_write_test.c is for changes
    snprintf(path, sizeof(path), "tests/drives/%s.txt", name);
    file = fopen(path, "rb");
    CHECK(file != NULL);
    check_list(&volume, file);
    fclose(file);
    other_unmount(&volume);
    CHECK(num_allocated == 0);

    // it must be all there
    CHECK(!other_mount(&volume, &device, start_sector, get32(packed) / 2) && num_allocated == 0);

    // damaged ones can give wrong things or problems, but nothing worse
    int mounted = 0;
    int rounds = getenv("ROUNDS") != NULL ? atoi(getenv("ROUNDS")) : 150;
    for (int round = 0; round < rounds; round++) {
        int left = 300;

        srand(round + (getenv("SEED") != NULL ? atoi(getenv("SEED")) : 0));
        num_damaged = 1 + rand() % 8;
        is_unchecked = strcmp(name, "btrfs") == 0 && round % 2 == 1;
        for (int i = 0; i < num_damaged; i++) {
            damage[i] = ((uint32_t) rand() * 32768u + rand()) % (num_sectors * SECTOR_SIZE);
        }
        if (other_mount(&volume, &device, start_sector, get32(packed))) {
            volume.can_write = false;
            uint32_t start = 2, num_free = 0;
            struct FatEntry entry;

            mounted++;
            count_all(&volume, 0, 0, &left);
            fat_count_free(&volume, &start, 100000, &num_free);
            fat_find(&volume, "/folder/inside/deep.txt", &entry);
            other_unmount(&volume);
        }
        CHECK(num_allocated == 0);
    }
    num_damaged = 0;
    is_unchecked = false;
    free(sectors);
    printf("%s: fine, and %d of %d damaged ones could be used\n", name, mounted, rounds);
}

int main(int argc, char** argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc == 3) {
        struct FatVolume volume;
        FILE* list = fopen(argv[2], "rb");

        image = fopen(argv[1], "rb");
        CHECK(image != NULL && list != NULL && fseeko(image, 0, SEEK_END) == 0);
        device.num_sectors = ftello(image) / SECTOR_SIZE;
        CHECK(!fat_mount(&volume, &device, 0, device.num_sectors));
        if (!other_mount(&volume, &device, 0, device.num_sectors)) {
            printf("FAILED: it can't be used\n");
            return 1;
        }
        volume.can_write = false;
        check_list(&volume, list);
        other_unmount(&volume);
        CHECK(num_allocated == 0);
        printf("fine (%ld reads)\n", num_reads);
        return 0;
    }

    test_small("ext4");
    test_small("ntfs");
    test_small("btrfs");
    printf("All tests for other file systems passed\n");
    return 0;
}
