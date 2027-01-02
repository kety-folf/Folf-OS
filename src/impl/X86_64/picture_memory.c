#include "picture_memory.h"
#include "layout.h"
#include "pages.h"
#include "paging.h"
#include "processors.h"
#include "string.h"
#include "user_memory.h"

#include <stdbool.h>
#include <stddef.h>

#define TABLE_SIZE 512
#define PAGE_PRESENT (1ull << 0)
#define PAGE_WRITABLE (1ull << 1)
#define ADDRESS_MASK 0x000FFFFFFFFFF000ull
#define PLACE (PAGING_MOST_MEMORY >> 30) // in the table where each entry is 1 GB
#define NUM_PAGES (TABLE_SIZE * TABLE_SIZE)

static uint64_t* tables = NULL; // where the others are

static uint64_t* make_table() {
    uint64_t* table = pages_alloc_single();

    if (table != NULL) {
        memset(table, 0, PAGE_SIZE);
    }
    return table;
}

// The entry of a page, or NULL if there is no table for it yet
static uint64_t* find_entry(uint64_t number) {
    uint64_t table = tables[number / TABLE_SIZE] & ADDRESS_MASK;

    return table != 0 ? (uint64_t*) table + number % TABLE_SIZE : NULL;
}

// Make the tables that are missing. They stay for the next time.
static bool make_tables(uint64_t first, uint64_t num_pages) {
    for (uint64_t i = first / TABLE_SIZE; i <= (first + num_pages - 1) / TABLE_SIZE; i++) {
        uint64_t* table = tables[i] == 0 ? make_table() : NULL;

        if (table != NULL) {
            tables[i] = (uint64_t) table | PAGE_PRESENT | PAGE_WRITABLE;
        } else if (tables[i] == 0) {
            return false;
        }
    }
    return true;
}

// Find addresses that are free. One after them stays free too, so that writing too far crashes.
static bool find_place(uint64_t num_pages, uint64_t* first) {
    uint64_t found = 0;

    for (uint64_t i = 0; i < NUM_PAGES; i++) {
        const uint64_t* entry = find_entry(i);

        found = entry == NULL || *entry == 0 ? found + 1 : 0;
        if (found == num_pages + 1) {
            *first = i - num_pages;
            return true;
        }
    }
    return false;
}

static void forget_pages() {
    uint32_t others = ((1ull << processors_count()) - 1) & ~(1ull << processors_current());
    uint64_t cr3;

    __asm__ volatile ("mov %%cr3, %0" : "=r"(cr3));
    __asm__ volatile ("mov %0, %%cr3" : : "r"(cr3) : "memory");
    if (others != 0) {
        processors_forget_pages(others);
    }
}

void* picture_memory_alloc(uint64_t num_pages, uint64_t keep_free) {
    uint64_t first;

    if (num_pages == 0 || num_pages >= NUM_PAGES || user_memory_room() <= num_pages + keep_free) {
        return NULL;
    }
    if (tables == NULL) {
        tables = make_table();
        if (tables == NULL) {
            return NULL;
        }
        page_table_l3[PLACE] = (uint64_t) tables | PAGE_PRESENT | PAGE_WRITABLE;
        user_memory_kernel_changed();
    }
    if (!find_place(num_pages, &first) || !make_tables(first, num_pages)) {
        return NULL;
    }

    uint8_t* memory = (uint8_t*) PAGING_MOST_MEMORY + first * PAGE_SIZE;
    for (uint64_t i = 0; i < num_pages; i++) {
        void* page = user_memory_take_page();

        if (page == NULL) {
            if (i > 0) {
                picture_memory_free(memory, i);
            }
            return NULL;
        }
        *find_entry(first + i) = (uint64_t) page | PAGE_PRESENT | PAGE_WRITABLE;
    }
    return memory;
}

void picture_memory_free(void* memory, uint64_t num_pages) {
    uint64_t first = ((uint64_t) memory - PAGING_MOST_MEMORY) / PAGE_SIZE;

    for (uint64_t i = 0; i < num_pages; i++) {
        *find_entry(first + i) &= ~PAGE_PRESENT;
    }
    forget_pages(); // before something else gets them
    for (uint64_t i = 0; i < num_pages; i++) {
        uint64_t* entry = find_entry(first + i);

        pages_free((void*) (*entry & ADDRESS_MASK), 1);
        *entry = 0;
    }
}
