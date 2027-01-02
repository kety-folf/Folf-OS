#include "swap.h"
#include "disk_cache.h"
#include "memory.h"
#include "pages.h"
#include "string.h"

#include <stddef.h>

#define PAGE_SECTORS (PAGE_SIZE / SECTOR_SIZE)
#define MOST_PIECES 2048
#define UNUSABLE 255
#define MOST_USERS 254
_Static_assert(SWAP_MOST_AT_ONCE * PAGE_SECTORS <= BLOCK_MOST_SECTORS, "One command must be enough");

// Places that are next to each other on the disk
struct Piece {
    uint64_t sector;
    uint32_t first;
    uint32_t count;
};

static struct BlockDevice* disk = NULL;
static struct Piece* pieces = NULL;
static uint32_t num_pieces;
static uint8_t* users = NULL; // of each place
static uint32_t num_places;
static uint32_t total;
static uint32_t used;
static uint32_t search_start;
static uint8_t* buffer = NULL;
static bool is_on = false;
static bool is_stopped = false; // nothing more goes there
static bool is_broken = false;

bool swap_is_on() {
    return is_on;
}

uint64_t swap_total() {
    return is_on ? total : 0;
}

uint64_t swap_used() {
    return is_on ? used : 0;
}

uint64_t swap_available() {
    return is_on && !is_stopped && !is_broken ? total - used : 0;
}

uint8_t* swap_buffer() {
    return buffer;
}

// ---- Places ----

uint32_t swap_take(uint32_t most, uint32_t* first) {
    uint32_t count = 0;

    if (swap_available() == 0) {
        return 0;
    }
    while (users[search_start] != 0) {
        search_start = (search_start + 1) % num_places;
    }
    *first = search_start;
    while (count < most && search_start < num_places && users[search_start] == 0) {
        users[search_start++] = 1;
        count++;
    }
    search_start %= num_places;
    used += count;
    return count;
}

bool swap_share(uint32_t place) {
    if (users[place] == MOST_USERS) {
        return false;
    }
    users[place]++;
    return true;
}

bool swap_is_shared(uint32_t place) {
    return users[place] > 1;
}

void swap_give_back(uint32_t place) {
    used -= --users[place] == 0;
}

// ---- The disk ----

static const struct Piece* find_piece(uint32_t place) {
    uint32_t start = 0;
    uint32_t end = num_pieces;

    while (end - start > 1) {
        uint32_t middle = (start + end) / 2;

        if (pieces[middle].first <= place) {
            start = middle;
        } else {
            end = middle;
        }
    }
    return &pieces[start];
}

static bool transfer(uint32_t first, uint32_t count, bool is_write) {
    uint8_t* data = buffer;

    while (count > 0) {
        const struct Piece* piece = find_piece(first);
        uint32_t left = piece->first + piece->count - first;
        uint32_t part = count < left ? count : left;
        uint64_t sector = piece->sector + (uint64_t) (first - piece->first) * PAGE_SECTORS;
        uint32_t sectors = part * PAGE_SECTORS;

        if (is_write && disk->write_many != NULL) {
            if (!disk->write_many(disk, sector, sectors, data)) {
                return false;
            }
        } else if (!is_write && disk->read_many != NULL) {
            if (!disk->read_many(disk, sector, sectors, data)) {
                return false;
            }
        } else {
            for (uint32_t i = 0; i < sectors; i++) {
                if (!(is_write ? disk->write(disk, sector + i, data + i * SECTOR_SIZE) : disk->read(disk, sector + i, data + i * SECTOR_SIZE))) {
                    return false;
                }
            }
        }
        first += part;
        count -= part;
        data += part * PAGE_SIZE;
    }
    return true;
}

bool swap_write(uint32_t first, uint32_t count) {
    if (!transfer(first, count, true)) {
        is_broken = true; // don't try that again
        return false;
    }
    return true;
}

bool swap_read(uint32_t first, uint32_t count) {
    return transfer(first, count, false);
}

// ---- On and off ----

static uint32_t user_pages() {
    return (num_places + PAGE_SIZE - 1) / PAGE_SIZE;
}

enum SwapProblem swap_open(struct BlockDevice* cached, uint64_t size) {
    disk = disk_cache_real(cached);
    if (disk == NULL || size / PAGE_SIZE > UINT32_MAX / 2) {
        return SWAP_BAD_DRIVE;
    }
    num_places = size / PAGE_SIZE;
    num_pieces = total = used = search_start = 0;
    is_stopped = is_broken = false;
    pieces = memory_alloc(MOST_PIECES * sizeof(*pieces));
    users = pages_alloc(user_pages());
    buffer = pages_alloc(SWAP_MOST_AT_ONCE);
    if (pieces == NULL || users == NULL || buffer == NULL) {
        swap_close();
        return SWAP_NO_MEMORY;
    }
    memset(users, UNUSABLE, user_pages() * PAGE_SIZE);
    return SWAP_FINE;
}

bool swap_add_piece(uint64_t file_sector, uint64_t disk_sector, uint64_t count) {
    // only whole pages
    uint64_t skipped = (PAGE_SECTORS - file_sector % PAGE_SECTORS) % PAGE_SECTORS;

    if (count < skipped + PAGE_SECTORS) {
        return true;
    }
    uint32_t first = (file_sector + skipped) / PAGE_SECTORS;
    uint32_t number = (count - skipped) / PAGE_SECTORS;
    uint64_t sector = disk_sector + skipped;
    struct Piece* last = num_pieces > 0 ? &pieces[num_pieces - 1] : NULL;

    if (first >= num_places) {
        return true;
    }
    number = number < num_places - first ? number : num_places - first;
    if (last != NULL && last->first + last->count == first && last->sector + (uint64_t) last->count * PAGE_SECTORS == sector) {
        last->count += number;
    } else if (num_pieces < MOST_PIECES) {
        pieces[num_pieces++] = (struct Piece) { .sector = sector, .first = first, .count = number };
    } else {
        return false;
    }
    for (uint32_t i = first; i < first + number; i++) {
        users[i] = i == 0 ? UNUSABLE : 0;
        total += i != 0;
    }
    return true;
}

void swap_begin() {
    is_on = total > 0;
}

void swap_stop_taking(bool stop) {
    is_stopped = stop;
}

void swap_close() {
    is_on = false;
    if (users != NULL) {
        pages_free(users, user_pages());
    }
    if (buffer != NULL) {
        pages_free(buffer, SWAP_MOST_AT_ONCE);
    }
    memory_free(pieces);
    users = buffer = NULL;
    pieces = NULL;
}
