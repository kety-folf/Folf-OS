#include "pages.h"
#include "crash.h"
#include "string.h"

#include <stdbool.h>
#include <stddef.h>

// One bit for each page of the first 3 GB: 1 if it can be used. The 4th GB is
// where devices are, and main.asm doesn't map anything above that.
#define MAX_PAGES (3ull * 1024 * 1024 * 1024 / PAGE_SIZE)
#define FIRST_PAGE 256 // the first 1 MB belongs to the BIOS and the screen

static uint64_t is_free[MAX_PAGES / 64];
static uint64_t is_ram[MAX_PAGES / 64]; // to catch freeing something wrong
static uint64_t total = 0;
static uint64_t available = 0;
static uint64_t search_start = FIRST_PAGE;

static bool get_bit(const uint64_t* bits, uint64_t page) {
    return bits[page / 64] >> (page % 64) & 1;
}

static void set_bit(uint64_t* bits, uint64_t page, bool value) {
    uint64_t bit = 1ull << (page % 64);

    if (value) {
        bits[page / 64] |= bit;
    } else {
        bits[page / 64] &= ~bit;
    }
}

void pages_init() {
    memset(is_free, 0, sizeof(is_free));
    memset(is_ram, 0, sizeof(is_ram));
    total = 0;
    available = 0;
    search_start = FIRST_PAGE;
}

void pages_add(uint64_t start, uint64_t end) {
    // only pages that are completely inside
    uint64_t first = start / PAGE_SIZE + (start % PAGE_SIZE != 0);
    uint64_t last = end / PAGE_SIZE;

    if (first < FIRST_PAGE) {
        first = FIRST_PAGE;
    }
    if (last > MAX_PAGES) {
        last = MAX_PAGES;
    }

    for (uint64_t page = first; page < last; page++) {
        if (!get_bit(is_ram, page)) {
            set_bit(is_ram, page, true);
            set_bit(is_free, page, true);
            total++;
            available++;
        }
    }
}

void pages_take(uint64_t start, uint64_t end) {
    // every page that is even partly inside
    uint64_t last = end / PAGE_SIZE + (end % PAGE_SIZE != 0);

    if (last > MAX_PAGES) {
        last = MAX_PAGES;
    }

    for (uint64_t page = start / PAGE_SIZE; page < last; page++) {
        set_bit(is_ram, page, false); // never ours, so it can't be freed
        if (get_bit(is_free, page)) {
            set_bit(is_free, page, false);
            available--;
        }
    }
}

static void* alloc_between(uint64_t start, uint64_t end, uint64_t count) {
    uint64_t found = 0;

    for (uint64_t page = start; page < end; page++) {
        // skip 64 used pages at once
        if (page % 64 == 0 && is_free[page / 64] == 0) {
            found = 0;
            page += 63;
            continue;
        }

        found = get_bit(is_free, page) ? found + 1 : 0;
        if (found == count) {
            uint64_t first = page + 1 - count;

            for (uint64_t i = first; i <= page; i++) {
                set_bit(is_free, i, false);
            }
            available -= count;
            search_start = page + 1;
            return (void*) (first * PAGE_SIZE);
        }
    }

    return NULL;
}

void* pages_alloc(uint64_t count) {
    if (count == 0 || count > available) {
        return NULL;
    }

    // carry on from last time, then try from the beginning
    void* pages = alloc_between(search_start, MAX_PAGES, count);
    return pages != NULL ? pages : alloc_between(FIRST_PAGE, MAX_PAGES, count);
}

void pages_free(void* start, uint64_t count) {
    uint64_t first = (uint64_t) start / PAGE_SIZE;

    if ((uint64_t) start % PAGE_SIZE != 0 || first >= MAX_PAGES || count > MAX_PAGES - first) {
        crash("pages_free was given a bad address");
    }

    for (uint64_t page = first; page < first + count; page++) {
        if (!get_bit(is_ram, page) || get_bit(is_free, page)) {
            crash("pages_free was given pages that are not in use");
        }
        set_bit(is_free, page, true);
    }

    available += count;
    if (first < search_start) {
        search_start = first;
    }
}

uint64_t pages_total() {
    return total;
}

uint64_t pages_available() {
    return available;
}
