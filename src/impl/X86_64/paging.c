#include "paging.h"
#include "crash.h"
#include "layout.h"
#include "pages.h"
#include "string.h"
#include "user_memory.h"

#include <stddef.h>
#include <stdint.h>

#define LARGE_PAGE_SIZE 0x200000
#define PAGE_PRESENT (1 << 0)
#define PAGE_WRITABLE (1 << 1)
#define PAGE_LARGE (1 << 7)
#define TABLE_COVERS 0x40000000ull // 1 GB, by one table of large pages
#define TABLE_SIZE 512
#define FIRST_END 0x100000000ull // main.asm makes pages for the first 4 GB

// How memory is cached is a number from 0 to 7, and this list says what each
// means. We change number 1, which is for the screen.
#define CACHE_LIST 0x277
#define CACHE_LIST_WITH_SCREEN 0x0007040600070106ull // 01 is "write combining"
#define PAGE_CACHE_1 (1 << 3)
#define PAGE_NO_CACHE (1 << 3 | 1 << 4)
#define ADDRESS_MASK 0x000FFFFFFFFFF000

// main.asm uses 2 MB pages. To change a single 4 KB page, its large page is
// first split into 512 small ones, listed in one of these tables.
#define NUM_TABLES 6
static uint64_t tables[NUM_TABLES][512] __attribute__((aligned(PAGE_SIZE)));
static int num_tables = 0;

static uint64_t* get_page(uint64_t address) {
    uint64_t* large = &page_table_l2[address / LARGE_PAGE_SIZE];

    if (*large & PAGE_LARGE) {
        if (num_tables == NUM_TABLES) {
            crash("The kernel is too big for paging.c; raise NUM_TABLES");
        }

        uint64_t* table = tables[num_tables++];
        for (uint64_t i = 0; i < 512; i++) {
            table[i] = (address / LARGE_PAGE_SIZE * LARGE_PAGE_SIZE + i * PAGE_SIZE) | PAGE_PRESENT | PAGE_WRITABLE;
        }
        *large = (uint64_t) table | PAGE_PRESENT | PAGE_WRITABLE;
    }

    uint64_t* table = (uint64_t*) (*large & ADDRESS_MASK);
    return &table[address / PAGE_SIZE % 512];
}

// Find a large page, also above 4 GB. Missing tables are made. NULL if there is no
// memory, or if it is higher than we can reach.
static uint64_t* get_large_page(uint64_t address) {
    // the screen can be up there, and is needed before there is any memory
    static uint64_t early[2][TABLE_SIZE] __attribute__((aligned(PAGE_SIZE)));
    static int num_early = 0;
    uint64_t number = address / TABLE_COVERS;

    if (address >= PAGING_MOST_MEMORY) {
        return NULL;
    }
    if (!(page_table_l3[number] & PAGE_PRESENT)) {
        uint64_t* table = pages_available() == 0 && num_early < 2 ? early[num_early++] : pages_alloc(1);

        if (table == NULL) {
            return NULL;
        }
        memset(table, 0, PAGE_SIZE);
        page_table_l3[number] = (uint64_t) table | PAGE_PRESENT | PAGE_WRITABLE;
        user_memory_kernel_changed();
    }
    return (uint64_t*) (page_table_l3[number] & ADDRESS_MASK) + address / LARGE_PAGE_SIZE % TABLE_SIZE;
}

// Make the CPU forget the old pages.
static void reload_pages() {
    uint64_t cr3;
    __asm__ volatile ("mov %%cr3, %0" : "=r"(cr3));
    __asm__ volatile ("mov %0, %%cr3" : : "r"(cr3) : "memory");
}

void paging_forbid_page(uint64_t address) {
    *get_page(address) = 0;
    reload_pages();
}

void paging_init_processor() {
    // Without this setting, the kernel may write to read-only pages.
    uint64_t cr0;
    __asm__ volatile ("mov %%cr0, %0" : "=r"(cr0));
    __asm__ volatile ("mov %0, %%cr0" : : "r"(cr0 | 1 << 16) : "memory");

    uint32_t a = 1, b, c, d;
    __asm__ volatile ("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
    if (d & (1 << 16)) {
        __asm__ volatile ("wrmsr" : : "c"(CACHE_LIST), "a"((uint32_t) CACHE_LIST_WITH_SCREEN), "d"((uint32_t) (CACHE_LIST_WITH_SCREEN >> 32)));
    }
}

// Use large pages for something that isn't normal memory.
static bool add_pages(uint64_t address, uint64_t size, uint64_t flags) {
    for (uint64_t start = address / LARGE_PAGE_SIZE * LARGE_PAGE_SIZE; start < address + size; start += LARGE_PAGE_SIZE) {
        uint64_t* page = get_large_page(start);

        if (page == NULL) {
            return false;
        }
        if (*page == 0 || (*page & PAGE_LARGE)) {
            *page = start | PAGE_PRESENT | PAGE_WRITABLE | PAGE_LARGE | flags;
        }
    }
    reload_pages();
    return true;
}

bool paging_speed_up_screen(uint64_t address, uint64_t size) {
    return add_pages(address, size, PAGE_CACHE_1);
}

bool paging_add_device(uint64_t address, uint64_t size) {
    return add_pages(address, size, PAGE_NO_CACHE);
}

// Use one large page for memory. False if that isn't possible.
static bool use_large_page(uint64_t start, bool is_whole) {
    if (start < FIRST_END && !is_whole) {
        return false; // the rest of it may be a device, which must not be cached
    }

    uint64_t* page = get_large_page(start);
    if (page == NULL) {
        return false;
    }
    if (*page == 0 || (*page & PAGE_LARGE)) {
        *page = start | PAGE_PRESENT | PAGE_WRITABLE | PAGE_LARGE;
    }
    return true;
}

void paging_add_memory(uint64_t start, uint64_t end) {
    start = start > PAGES_FIRST_END ? start : PAGES_FIRST_END;
    while (start < end) {
        uint64_t large = start / LARGE_PAGE_SIZE * LARGE_PAGE_SIZE;
        uint64_t part_end = large + LARGE_PAGE_SIZE < end ? large + LARGE_PAGE_SIZE : end;

        if (use_large_page(large, start == large && part_end == large + LARGE_PAGE_SIZE)) {
            reload_pages();
            pages_add(start, part_end);
        }
        start = part_end;
    }
}

void paging_protect_kernel() {
    *get_page(0) = 0;
    *get_page((uint64_t) stack_guard) = 0;

    for (uint64_t address = (uint64_t) kernel_start; address < (uint64_t) read_only_end; address += PAGE_SIZE) {
        *get_page(address) &= ~(uint64_t) PAGE_WRITABLE;
    }

    paging_init_processor();
    reload_pages();
}
