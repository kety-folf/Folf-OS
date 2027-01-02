#include "pages.h"
#include "crash.h"
#include "string.h"

#include <stdbool.h>
#include <stddef.h>

// One bit for each page: 1 if it can be used. At first there is only room for the
// first 3 GB here. For more, pages_grow() makes longer lists.
#define PAGES_4_GB (0x100000000ull / PAGE_SIZE)
#define FIRST_PAGES (PAGES_FIRST_END / PAGE_SIZE)
#define FIRST_PAGE 256 // the first 1 MB belongs to the BIOS and the screen

static uint64_t first_lists[2][FIRST_PAGES / 64];
static uint64_t* is_free = first_lists[0];
static uint64_t* is_ram = first_lists[1]; // to catch freeing something wrong
static uint64_t num_pages = FIRST_PAGES; // in the lists
static uint64_t total = 0;
static uint64_t available = 0;
static uint64_t search_start = FIRST_PAGE;
static uint64_t single_search_end = FIRST_PAGES; // pages_alloc_single looks below this

// How many more programs have each page. Only made when it is needed.
#define MOST_SHARED 255
static uint8_t* num_shared = NULL;
static uint64_t shared_end = 0; // pages after this can't be shared

// The part for programs
static uint64_t kept_start = 0;
static uint64_t kept_end = 0;
static uint64_t kept_available = 0;
static uint64_t kept_search_start = 0;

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
    memset(first_lists, 0, sizeof(first_lists));
    is_free = first_lists[0];
    is_ram = first_lists[1];
    num_pages = FIRST_PAGES;
    total = 0;
    available = 0;
    search_start = FIRST_PAGE;
    single_search_end = FIRST_PAGES;
    kept_start = kept_end = kept_search_start = 0;
    kept_available = 0;
    num_shared = NULL;
    shared_end = 0;
}

static bool is_kept(uint64_t page) {
    return page >= kept_start && page < kept_end;
}

bool pages_grow(uint64_t end) {
    uint64_t count = (end / PAGE_SIZE + 63) / 64 * 64;
    uint64_t size = count / 8; // of one list
    uint64_t list_pages = (size + PAGE_SIZE - 1) / PAGE_SIZE;

    if (count <= num_pages) {
        return true;
    }
    uint8_t* lists = pages_alloc(2 * list_pages);
    if (lists == NULL) {
        return false;
    }

    memset(lists, 0, 2 * list_pages * PAGE_SIZE);
    memcpy(lists, is_free, num_pages / 8);
    memcpy(lists + list_pages * PAGE_SIZE, is_ram, num_pages / 8);
    is_free = (uint64_t*) lists;
    is_ram = (uint64_t*) (lists + list_pages * PAGE_SIZE);
    num_pages = count;
    single_search_end = num_pages;
    return true;
}

void pages_add(uint64_t start, uint64_t end) {
    // only pages that are completely inside
    uint64_t first = start / PAGE_SIZE + (start % PAGE_SIZE != 0);
    uint64_t last = end / PAGE_SIZE;

    if (first < FIRST_PAGE) {
        first = FIRST_PAGE;
    }
    if (last > num_pages) {
        last = num_pages;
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

    if (last > num_pages) {
        last = num_pages;
    }

    for (uint64_t page = start / PAGE_SIZE; page < last; page++) {
        set_bit(is_ram, page, false); // never ours, so it can't be freed
        if (get_bit(is_free, page)) {
            set_bit(is_free, page, false);
            available--;
            kept_available -= is_kept(page);
        }
    }
}

void pages_keep_for_programs(uint64_t start, uint64_t end) {
    kept_start = kept_search_start = start / PAGE_SIZE;
    kept_end = end / PAGE_SIZE;
    kept_available = 0;
    for (uint64_t page = kept_start; page < kept_end; page++) {
        kept_available += get_bit(is_free, page);
    }
}

static void* alloc_between(uint64_t start, uint64_t end, uint64_t count) {
    uint64_t found = 0;

    for (uint64_t page = start; page < end; page++) {
        if (is_kept(page)) {
            found = 0;
            page = kept_end - 1;
            continue;
        }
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
    if (count == 0 || count > pages_available_for_kernel()) {
        return NULL;
    }

    // carry on from last time, then try from the beginning
    void* pages = alloc_between(search_start, num_pages, count);
    return pages != NULL ? pages : alloc_between(FIRST_PAGE, num_pages, count);
}

void* pages_alloc_low(uint64_t count) {
    uint64_t end = num_pages < PAGES_4_GB ? num_pages : PAGES_4_GB;
    uint64_t old_start = search_start;

    if (count == 0 || count > pages_available_for_kernel()) {
        return NULL;
    }
    void* pages = alloc_between(FIRST_PAGE, end, count);
    search_start = old_start;
    return pages;
}

void* pages_alloc_single() {
    for (uint64_t page = single_search_end; page > FIRST_PAGE && pages_available_for_kernel() > 0;) {
        page--;
        if (is_kept(page)) {
            page = kept_start;
        } else if (page % 64 == 63 && is_free[page / 64] == 0) {
            page -= 63;
        } else if (get_bit(is_free, page)) {
            set_bit(is_free, page, false);
            available--;
            single_search_end = page;
            return (void*) (page * PAGE_SIZE);
        }
    }

    return NULL;
}

void* pages_alloc_for_program(uint64_t keep_free) {
    for (uint64_t page = kept_search_start; kept_available > 0 && page < kept_end; page++) {
        if (get_bit(is_free, page)) {
            set_bit(is_free, page, false);
            available--;
            kept_available--;
            kept_search_start = page + 1;
            return (void*) (page * PAGE_SIZE);
        }
    }

    return pages_available_for_kernel() > keep_free ? pages_alloc_single() : NULL;
}

void pages_free(void* start, uint64_t count) {
    uint64_t first = (uint64_t) start / PAGE_SIZE;

    if ((uint64_t) start % PAGE_SIZE != 0 || first >= num_pages || count > num_pages - first) {
        crash("pages_free was given a bad address");
    }

    for (uint64_t page = first; page < first + count; page++) {
        if (!get_bit(is_ram, page) || get_bit(is_free, page)) {
            crash("pages_free was given pages that are not in use");
        }
        set_bit(is_free, page, true);
        kept_available += is_kept(page);
    }

    available += count;
    if (is_kept(first)) {
        kept_search_start = first < kept_search_start ? first : kept_search_start;
        return;
    }
    search_start = first < search_start ? first : search_start;
    single_search_end = first + count > single_search_end ? first + count : single_search_end;
}

static bool make_shared_list() {
    uint64_t end = num_pages;

    while (end > 0 && !get_bit(is_ram, end - 1)) {
        end--;
    }
    uint64_t count = (end + PAGE_SIZE - 1) / PAGE_SIZE;
    num_shared = pages_alloc(count);
    if (num_shared == NULL) {
        return false;
    }
    memset(num_shared, 0, count * PAGE_SIZE);
    shared_end = end;
    return true;
}

bool pages_share(void* start) {
    uint64_t page = (uint64_t) start / PAGE_SIZE;

    if ((num_shared == NULL && !make_shared_list()) || page >= shared_end || num_shared[page] == MOST_SHARED) {
        return false;
    }
    num_shared[page]++;
    return true;
}

bool pages_is_shared(const void* start) {
    uint64_t page = (uint64_t) start / PAGE_SIZE;

    return page < shared_end && num_shared[page] > 0;
}

void pages_release(void* start) {
    if (pages_is_shared(start)) {
        num_shared[(uint64_t) start / PAGE_SIZE]--;
    } else {
        pages_free(start, 1);
    }
}

uint64_t pages_total() {
    return total;
}

uint64_t pages_available() {
    return available;
}

uint64_t pages_available_for_kernel() {
    return available - kept_available;
}
