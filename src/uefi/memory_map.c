#include "memory_map.h"
#include "info.h"
#include "kernel_file.h"

#define PAGE_SIZE 4096
#define MAP_SIZE 65536
#define TRIES 20

static struct BootServices* boot;
static uint8_t map[MAP_SIZE] __attribute__((aligned(8)));
static uint64_t map_size;
static uint64_t piece_size;

void memory_init(struct BootServices* boot_services) {
    boot = boot_services;
}

static void* take(uint64_t size, enum MemoryKind kind) {
    uint64_t num_pages = (size + PAGE_SIZE - 1) / PAGE_SIZE;

    num_pages += num_pages == 0;
    for (int i = 0; i < TRIES; i++) {
        uint64_t address = UINT32_MAX;

        if (boot->allocate_pages(ALLOCATE_BELOW, kind, num_pages, &address) != 0) {
            return NULL;
        }
        if (address >= KERNEL_MOST_END || address + num_pages * PAGE_SIZE <= KERNEL_START) {
            return (void*) address;
        }
        // where the kernel goes. Keep it, so that the next one is somewhere else.
    }
    return NULL;
}

void* memory_take(uint64_t size) {
    return take(size, MEMORY_LOADER_DATA);
}

void* memory_take_for_code(uint64_t size) {
    return take(size, MEMORY_LOADER_CODE);
}

static bool get_map(uint64_t* key) {
    uint32_t version;

    map_size = sizeof(map);
    return boot->get_memory_map(&map_size, map, key, &piece_size, &version) == 0;
}

static const struct MemoryPiece* get_piece(uint64_t number) {
    return number < map_size / piece_size ? (const struct MemoryPiece*) (map + number * piece_size) : NULL;
}

static bool is_ram(uint32_t kind) {
    return kind == MEMORY_FREE || (kind >= MEMORY_LOADER_CODE && kind <= MEMORY_BOOT_DATA);
}

bool memory_is_usable(uint64_t start, uint64_t end) {
    const struct MemoryPiece* piece;
    uint64_t key;
    uint64_t found = 0;

    if (!get_map(&key)) {
        return false;
    }
    for (uint64_t i = 0; (piece = get_piece(i)) != NULL; i++) {
        uint64_t piece_end = piece->start + piece->num_pages * PAGE_SIZE;
        uint64_t from = piece->start > start ? piece->start : start;
        uint64_t to = piece_end < end ? piece_end : end;

        if (is_ram(piece->kind) && from < to) {
            found += to - from;
        }
    }
    return found == end - start;
}

static uint32_t get_kind_for_kernel(uint32_t kind) {
    return is_ram(kind) ? 1 : kind == MEMORY_ACPI_TABLES ? 3 : kind == MEMORY_ACPI_KEEP ? 4 : 2;
}

bool memory_end_uefi(Handle image) {
    const struct MemoryPiece* piece;
    uint64_t key;

    // getting the map can change it, so it may take more than one try
    for (int i = 0; ; i++) {
        if (!get_map(&key) || i == TRIES) {
            return false;
        }
        if (boot->exit_boot_services(image, key) == 0) {
            break;
        }
    }
    for (uint64_t i = 0; (piece = get_piece(i)) != NULL; i++) {
        info_add_memory(piece->start, piece->num_pages * PAGE_SIZE, get_kind_for_kernel(piece->kind));
    }
    info_finish();
    return true;
}
