#include "memory.h"
#include "crash.h"
#include "pages.h"
#include "string.h"

#include <stdbool.h>

// Memory comes from "regions" of whole pages. Each region is divided into
// blocks, one after another with no gaps:
//
//   | header | memory | header | memory | ... |
//
// Allocating splits a free block, and freeing joins it with free neighbours. A
// region goes back to pages.c once nothing in it is used.

#define USED 0x4445535546464C4F
#define FREE 0x4545524646464C4F
#define GUARD 0x5AA5F00DF01FD06E
#define REGION_PAGES 16 // at least this many at a time
#define ALIGNMENT 16
#define MIN_SPLIT 32

struct Block {
    uint64_t state; // USED or FREE; anything else means it was overwritten
    size_t size; // of the memory after this header
    size_t asked; // how much of that was asked for
    struct Block* previous; // in the same region
    struct Block* next;
    uint64_t unused; // keeps the size a multiple of 16
};

struct Region {
    struct Region* previous;
    struct Region* next;
    uint64_t num_pages;
    uint64_t unused;
};

static struct Region* regions = NULL;
static uint64_t used = 0;
static uint64_t count = 0;

static struct Block* first_block(struct Region* region) {
    return (struct Block*) (region + 1);
}

static uint8_t* block_memory(struct Block* block) {
    return (uint8_t*) (block + 1);
}

static struct Block* find_free_block(size_t size) {
    for (struct Region* region = regions; region != NULL; region = region->next) {
        for (struct Block* block = first_block(region); block != NULL; block = block->next) {
            if (block->state != FREE && block->state != USED) {
                crash("Memory was overwritten (found by memory_alloc)");
            }
            if (block->state == FREE && block->size >= size) {
                return block;
            }
        }
    }

    return NULL;
}

static struct Block* add_region(size_t size) {
    uint64_t num_pages = (sizeof(struct Region) + sizeof(struct Block) + size + PAGE_SIZE - 1) / PAGE_SIZE;
    struct Region* region = num_pages < REGION_PAGES ? pages_alloc(REGION_PAGES) : NULL;

    if (region != NULL) {
        num_pages = REGION_PAGES;
    } else {
        region = pages_alloc(num_pages); // or only as many as needed
    }
    if (region == NULL) {
        return NULL;
    }

    region->num_pages = num_pages;
    region->previous = NULL;
    region->next = regions;
    if (regions != NULL) {
        regions->previous = region;
    }
    regions = region;

    struct Block* block = first_block(region);
    *block = (struct Block) {
        .state = FREE,
        .size = num_pages * PAGE_SIZE - sizeof(struct Region) - sizeof(struct Block),
    };
    return block;
}

static void remove_region(struct Region* region) {
    if (region->previous != NULL) {
        region->previous->next = region->next;
    } else {
        regions = region->next;
    }
    if (region->next != NULL) {
        region->next->previous = region->previous;
    }

    pages_free(region, region->num_pages);
}

// Leave the end of a block free if it is bigger than needed.
static void split_block(struct Block* block, size_t size) {
    if (block->size < size + sizeof(struct Block) + MIN_SPLIT) {
        return;
    }

    struct Block* rest = (struct Block*) (block_memory(block) + size);
    *rest = (struct Block) {
        .state = FREE,
        .size = block->size - size - sizeof(struct Block),
        .previous = block,
        .next = block->next,
    };
    if (rest->next != NULL) {
        rest->next->previous = rest;
    }
    block->next = rest;
    block->size = size;
}

static void join_with_next(struct Block* block) {
    struct Block* next = block->next;

    block->size += sizeof(struct Block) + next->size;
    block->next = next->next;
    if (block->next != NULL) {
        block->next->previous = block;
    }
    next->state = 0; // so that an old pointer to it is noticed
}

void* memory_alloc(size_t size) {
    uint64_t guard = GUARD;

    if (size == 0 || size > pages_total() * PAGE_SIZE) {
        return NULL;
    }

    // the guard goes right after the memory, to notice writing past the end
    size_t needed = (size + sizeof(guard) + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
    struct Block* block = find_free_block(needed);
    if (block == NULL) {
        block = add_region(needed);
    }
    if (block == NULL) {
        return NULL;
    }

    split_block(block, needed);
    block->state = USED;
    block->asked = size;
    used += size;
    count++;

    memset(block_memory(block), 0, size);
    memcpy(block_memory(block) + size, &guard, sizeof(guard));
    return block_memory(block);
}

void memory_free(void* memory) {
    uint64_t guard = GUARD;

    if (memory == NULL) {
        return;
    }

    struct Block* block = (struct Block*) memory - 1;
    if ((uint64_t) memory % ALIGNMENT != 0 || block->state == FREE || block->state == 0) {
        crash("memory_free was given memory that is not in use");
    }
    if (block->state != USED) {
        crash("Memory was overwritten, or memory_free was given a bad address");
    }
    if (memcmp((uint8_t*) memory + block->asked, &guard, sizeof(guard)) != 0) {
        crash("Something wrote past the end of its memory (found by memory_free)");
    }

    block->state = FREE;
    used -= block->asked;
    count--;

    if (block->next != NULL && block->next->state == FREE) {
        join_with_next(block);
    }
    if (block->previous != NULL && block->previous->state == FREE) {
        block = block->previous;
        join_with_next(block);
    }

    if (block->previous == NULL && block->next == NULL) {
        remove_region((struct Region*) block - 1);
    }
}

uint64_t memory_used() {
    return used;
}

uint64_t memory_count() {
    return count;
}
