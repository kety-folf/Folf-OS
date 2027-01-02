#include "x.h"

// Memory that can be given back piece by piece. Small pieces of the same size come from lists.
// Big ones, mostly pictures, are blocks next to each other, which are joined when they are free.

#define SMALL_STEP 16
#define NUM_SMALL 64 // up to 1008 bytes
#define SLAB_SIZE 65536
#define BIG_STEP 64
#define GROW_SIZE (1024 * 1024)

struct Block {
    size_t size; // without this. The lowest bit says that it is used.
    struct Block* before; // the one next to it in memory, or NULL
};

#define USED 1
#define IS_SMALL 2

static uint8_t* small[NUM_SMALL]; // free ones. Each starts with the address of the next.
static uint8_t* slab;
static size_t slab_left;

static struct Block* first_block;
static struct Block* last_block; // always an empty one that is used, at the end

static struct Block* next_block(const struct Block* block) {
    return (struct Block*) ((uint8_t*) (block + 1) + (block->size & ~(size_t) (USED | IS_SMALL)));
}

static size_t block_size(const struct Block* block) {
    return block->size & ~(size_t) (USED | IS_SMALL);
}

static bool grow(size_t size) {
    size_t total = size + 2 * sizeof(struct Block);

    total = total < GROW_SIZE ? GROW_SIZE : (total + 4095) / 4096 * 4096;
    struct Block* block = memory_grow(total);
    if (block == NULL) {
        return false;
    }
    if (last_block != NULL && (uint8_t*) (last_block + 1) == (uint8_t*) block) {
        // it goes on where the old memory ended
        last_block->size = total - sizeof(struct Block);
        block = last_block;
        if (block->before != NULL && !(block->before->size & USED)) {
            block->before->size += sizeof(struct Block) + block->size;
            block = block->before;
        }
    } else {
        // what was there before stays in use, as one piece that nobody has
        block->before = NULL;
        block->size = total - 2 * sizeof(struct Block);
        first_block = first_block == NULL ? block : first_block;
        if (last_block != NULL) {
            last_block->size = ((uint8_t*) block - (uint8_t*) (last_block + 1)) | USED;
            block->before = last_block;
        }
    }
    last_block = next_block(block);
    last_block->size = USED;
    last_block->before = block;
    return true;
}

static void* take_big(size_t size) {
    size = (size + BIG_STEP - 1) / BIG_STEP * BIG_STEP + BIG_STEP - sizeof(struct Block);

    for (int tries = 0; tries < 2; tries++) {
        struct Block* best = NULL;

        for (struct Block* block = first_block; block != NULL && block != last_block; block = next_block(block)) {
            if (!(block->size & USED) && block->size >= size && (best == NULL || block->size < best->size)) {
                best = block;
            }
        }
        if (best != NULL) {
            if (best->size >= size + sizeof(struct Block) + SMALL_STEP * NUM_SMALL) {
                size_t left = best->size - size - sizeof(struct Block);

                best->size = size;
                struct Block* rest = next_block(best);
                rest->size = left;
                rest->before = best;
                next_block(rest)->before = rest;
            }
            best->size |= USED;
            return best + 1;
        }
        if (!grow(size)) {
            return NULL;
        }
    }
    return NULL;
}

static void* take_small(size_t size) {
    size_t number = (size + SMALL_STEP - 1) / SMALL_STEP;
    size_t whole = number * SMALL_STEP + sizeof(struct Block);
    uint8_t* data = small[number];

    if (data != NULL) {
        small[number] = *(uint8_t**) data;
        return data;
    }
    if (slab_left < whole) {
        slab = take_big(SLAB_SIZE);
        slab_left = slab != NULL ? SLAB_SIZE : 0;
        if (slab == NULL) {
            return NULL;
        }
    }
    struct Block* block = (struct Block*) slab;
    slab += whole;
    slab_left -= whole;
    block->size = number * SMALL_STEP | USED | IS_SMALL;
    return block + 1;
}

static void* take(size_t size) {
    size = size == 0 ? 1 : size;
    return size > (size_t) 1 << 40 ? NULL : size <= SMALL_STEP * (NUM_SMALL - 1) ? take_small(size) : take_big(size);
}

void* x_alloc(size_t size) {
    void* data = take(size);

    return data == NULL ? NULL : memset(data, 0, size);
}

void* x_need(size_t size) {
    void* data = x_alloc(size);

    if (data == NULL) {
        exit(1);
    }
    return data;
}

void x_free(void* memory) {
    if (memory == NULL) {
        return;
    }
    struct Block* block = (struct Block*) memory - 1;
    if (block->size & IS_SMALL) {
        size_t number = block_size(block) / SMALL_STEP;

        *(uint8_t**) memory = small[number];
        small[number] = memory;
        return;
    }
    block->size &= ~(size_t) USED;
    struct Block* next = next_block(block);
    if (!(next->size & USED)) {
        block->size += sizeof(struct Block) + next->size;
    }
    if (block->before != NULL && !(block->before->size & USED)) {
        block->before->size += sizeof(struct Block) + block->size;
        block = block->before;
    }
    next_block(block)->before = block;
}

void* x_resize(void* memory, size_t size) {
    size_t old = memory == NULL ? 0 : block_size((struct Block*) memory - 1);

    if (size <= old) {
        return memory;
    }
    void* data = take(size);
    if (data != NULL && memory != NULL) {
        memcpy(data, memory, old);
        x_free(memory);
    }
    return data;
}
