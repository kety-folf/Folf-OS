#include "swap.h"
#include "fat.h"
#include "memory.h"
#include "pages.h"
#include "shared_files.h"
#include "string.h"
#include "tasks.h"
#include "user_memory.h"

#include <stddef.h>

#define CHUNK_SECTORS BLOCK_MOST_SECTORS
#define PARTS_PER_TURN 65536 // of the drive, when counting what is free
#define MODE_ONLY_OWNER 0600
#define MOST_SIZE (16ull << 30)
#define GOOD_LEAST (512ull << 20)
#define GOOD_MOST (4ull << 30)

static const char magic[] = "Folf-OS swap file 1\n";

static struct Drive* home = NULL;
static bool is_changing = false;

static bool is_usb(const struct Drive* drive) {
    return memcmp(drive->name, "usb", 3) == 0;
}

static enum SwapProblem from_file(enum FatResult result) {
    return result == FAT_OK ? SWAP_FINE : result == FAT_FULL || result == FAT_TOO_BIG ? SWAP_NO_SPACE : SWAP_DISK_ERROR;
}

// ---- Using it ----

static enum SwapProblem find_pieces(struct FatChain* chain, uint64_t sectors) {
    for (uint64_t sector = 0; sector < sectors;) {
        uint64_t left = sectors - sector;
        uint64_t start;
        uint32_t length;

        if (fat_chain_find(chain, sector, left < UINT32_MAX ? left : UINT32_MAX, &start, &length) != FAT_OK) {
            return SWAP_DISK_ERROR;
        }
        if (start != 0 && !swap_add_piece(sector, start, length)) {
            return SWAP_FINE; // the rest is in too many pieces, so do without
        }
        sector += length;
    }
    return SWAP_FINE;
}

static enum SwapProblem use_file() {
    struct FatVolume* volume = &home->volume;
    struct FatEntry entry;
    uint8_t data[SECTOR_SIZE];

    if (is_usb(home) || (volume->other != NULL && !volume->can_write)) {
        return SWAP_BAD_DRIVE;
    }
    if (fat_find(volume, SWAP_PATH, &entry) != FAT_OK || entry.is_folder || entry.is_link || entry.size < SWAP_LEAST_SIZE) {
        return SWAP_BAD_SIZE;
    }

    struct FatChain chain = fat_chain_start(volume, &entry);
    if (fat_chain_read(&chain, 0, data) != FAT_OK) {
        return SWAP_DISK_ERROR;
    }
    if (memcmp(data, magic, sizeof(magic)) != 0) {
        return SWAP_BAD_DRIVE; // someone else made it
    }

    enum SwapProblem problem = swap_open(volume->device, entry.size);
    if (problem != SWAP_FINE) {
        return problem;
    }
    problem = find_pieces(&chain, entry.size / SECTOR_SIZE);
    if (problem != SWAP_FINE) {
        swap_close();
        return problem;
    }
    fat_keep_file(volume, &entry); // from now on, nothing else may change it
    swap_begin();
    if (!swap_is_on()) {
        fat_keep_file(NULL, NULL);
        swap_close();
        return SWAP_BAD_DRIVE;
    }
    return SWAP_FINE;
}

void swap_start(struct Drive* drive) {
    struct FatEntry entry;

    home = drive;
    if (fat_find(&home->volume, SWAP_NEW_PATH, &entry) == FAT_OK) { // the power went off while it was made
        fat_remove(&home->volume, &entry);
    }
    use_file();
}

// ---- Making it ----

static enum SwapProblem write_file(struct FatChain* chain, uint64_t size, void (*tell)(uint32_t percent)) {
    uint8_t* data = memory_alloc(CHUNK_SECTORS * SECTOR_SIZE);
    enum SwapProblem problem = data != NULL ? SWAP_FINE : SWAP_NO_MEMORY;

    if (data != NULL) {
        memset(data, 0, CHUNK_SECTORS * SECTOR_SIZE);
        memcpy(data, magic, sizeof(magic));
    }
    for (uint64_t sector = 0; sector < size / SECTOR_SIZE && problem == SWAP_FINE; sector += CHUNK_SECTORS) {
        enum FatResult result = fat_chain_reserve(chain, sector + CHUNK_SECTORS - 1);

        if (result == FAT_OK) {
            result = fat_chain_write_many(chain, sector, CHUNK_SECTORS, data);
        }
        problem = from_file(result);
        memset(data, 0, sizeof(magic));
        if (tell != NULL) {
            tell(sector * 100 / (size / SECTOR_SIZE));
        }
        tasks_yield();
        if (tasks_is_interrupted()) {
            problem = SWAP_STOPPED;
        }
    }
    memory_free(data);
    return problem;
}

// It gets its real name when it is complete.
static enum SwapProblem make_file(uint64_t size, void (*tell)(uint32_t percent)) {
    struct FatVolume* volume = &home->volume;
    struct FatEntry entry;
    enum FatResult result = fat_write_whole(volume, SWAP_NEW_PATH, NULL, 0);

    if (result == FAT_OK) {
        result = fat_find(volume, SWAP_NEW_PATH, &entry);
    }
    if (result != FAT_OK) {
        return from_file(result);
    }
    // it has what was in the memory of everyone
    fat_set_mode(volume, &entry, MODE_ONLY_OWNER);
    fat_set_owner(volume, &entry, 0, 0);

    struct FatChain chain = fat_chain_start(volume, &entry);
    enum SwapProblem problem = from_file(fat_leave_out_sums(volume, &entry));
    if (problem == SWAP_FINE) {
        problem = write_file(&chain, size, tell);
    }
    if (problem == SWAP_FINE) {
        entry.written = chain.written;
        entry.changed = fat_date_now();
        problem = from_file(fat_save_file(volume, &entry, chain.first_cluster, size));
    }
    if (problem != SWAP_FINE) {
        if (volume->other == NULL) {
            fat_chain_free(&chain); // the name doesn't have these yet
        }
        fat_remove(volume, &entry);
        return problem;
    }
    problem = from_file(fat_rename(volume, &entry, SWAP_PATH, NULL));
    return problem == SWAP_FINE && !fat_set_clean(volume) ? SWAP_DISK_ERROR : problem;
}

static enum SwapProblem remove_file() {
    struct FatEntry entry;
    enum FatResult result = fat_find(&home->volume, SWAP_PATH, &entry);

    if (result == FAT_OK) {
        result = shared_files_remove(home, &entry);
    }
    return result == FAT_NOT_FOUND ? SWAP_FINE : from_file(result);
}

static enum SwapProblem switch_off() {
    if (!swap_is_on()) {
        return SWAP_FINE;
    }
    swap_stop_taking(true);
    if (!user_memory_bring_back()) {
        swap_stop_taking(false);
        return tasks_is_interrupted() ? SWAP_STOPPED : SWAP_STILL_NEEDED;
    }
    swap_close();
    fat_keep_file(NULL, NULL);
    return SWAP_FINE;
}

static enum SwapProblem change(uint64_t size, void (*tell)(uint32_t percent)) {
    enum SwapProblem problem = switch_off();

    if (problem == SWAP_FINE) {
        problem = remove_file();
    }
    if (problem != SWAP_FINE || size == 0) {
        return problem;
    }
    if (size > swap_most_size()) {
        return SWAP_NO_SPACE;
    }
    problem = make_file(size, tell);
    return problem == SWAP_FINE ? use_file() : problem;
}

enum SwapProblem swap_change(uint64_t size, void (*tell)(uint32_t percent)) {
    size = size >> 20 << 20; // whole megabytes
    if (home == NULL) {
        return SWAP_IS_PORTABLE;
    }
    if (is_usb(home) || (home->volume.other != NULL && !home->volume.can_write)) {
        return SWAP_BAD_DRIVE;
    }
    if (size != 0 && size < SWAP_LEAST_SIZE) {
        return SWAP_BAD_SIZE;
    }
    if (is_changing) {
        return SWAP_IS_CHANGING;
    }
    is_changing = true;
    enum SwapProblem problem = change(size, tell);
    is_changing = false;
    return problem;
}

// ---- Sizes ----

uint64_t swap_most_size() {
    uint64_t free = swap_total() * PAGE_SIZE; // the old one goes first
    uint32_t start = 2;

    if (home == NULL || is_usb(home)) {
        return 0;
    }
    while (start != 0) {
        uint32_t found = 0;

        if (fat_count_free(&home->volume, &start, PARTS_PER_TURN, &found) != FAT_OK) {
            return 0;
        }
        free += (uint64_t) found * home->volume.sectors_per_cluster * SECTOR_SIZE;
        tasks_yield();
    }
    uint64_t most = (free - free / 8) >> 20 << 20; // programs need some too
    uint64_t limit = fat_most_size(&home->volume) >> 20 << 20;

    most = most < limit ? most : limit;
    most = most < MOST_SIZE ? most : MOST_SIZE;
    return most < SWAP_LEAST_SIZE ? 0 : most;
}

uint64_t swap_good_size() {
    uint64_t size = (pages_total() * PAGE_SIZE + GOOD_LEAST - 1) / GOOD_LEAST * GOOD_LEAST; // as much as the memory
    uint64_t most = swap_most_size();

    size = size < GOOD_MOST ? size : GOOD_MOST;
    return size < most / 2 ? size : most / 2 >> 20 << 20;
}
