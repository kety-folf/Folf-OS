#include "acpi.h"
#include "boot_info.h"
#include "string.h"

#include <stdbool.h>
#include <stddef.h>

#define MEMORY_LIMIT (4ull * 1024 * 1024 * 1024) // what main.asm maps
#define MAX_TABLE_SIZE (1024 * 1024)

#define ENTRY_PROCESSOR 0
#define PROCESSOR_ENABLED 1

// Where to start. The last part only exists in version 2.
struct Pointer {
    char name[8];
    uint8_t checksum;
    char maker[6];
    uint8_t version;
    uint32_t list; // of 32-bit addresses
    uint32_t size;
    uint64_t long_list; // of 64-bit addresses
} __attribute__((packed));

struct Table {
    char name[4];
    uint32_t size;
    uint8_t other[28];
} __attribute__((packed));

struct ProcessorEntry {
    uint8_t type;
    uint8_t size;
    uint8_t number;
    uint8_t id;
    uint32_t flags;
} __attribute__((packed));

// Get a table if it is complete and has the right name.
static const struct Table* get_table(uint64_t address, const char* name) {
    const struct Table* table = (const struct Table*) address;
    uint8_t sum = 0;

    if (address < 4096 || address > MEMORY_LIMIT - MAX_TABLE_SIZE || memcmp(table->name, name, 4) != 0
        || table->size < sizeof(*table) || table->size > MAX_TABLE_SIZE) {
        return NULL;
    }
    for (uint32_t i = 0; i < table->size; i++) {
        sum += ((const uint8_t*) table)[i];
    }

    return sum == 0 ? table : NULL;
}

// Look through a list of tables for the one about processors.
static const struct Table* find_in_list(const struct Table* list, size_t address_size) {
    if (list == NULL) {
        return NULL;
    }

    for (uint32_t i = sizeof(*list); i + address_size <= list->size; i += address_size) {
        uint64_t address = 0;

        memcpy(&address, (const uint8_t*) list + i, address_size);
        const struct Table* table = get_table(address, "APIC");
        if (table != NULL) {
            return table;
        }
    }

    return NULL;
}

int acpi_find_processors(uint8_t* ids, int max) {
    const struct Pointer* pointer = boot_info_acpi();
    const struct Table* table = NULL;
    int count = 0;

    if (pointer == NULL) {
        return 0;
    }
    if (pointer->version >= 2) {
        table = find_in_list(get_table(pointer->long_list, "XSDT"), 8);
    }
    if (table == NULL) {
        table = find_in_list(get_table(pointer->list, "RSDT"), 4);
    }
    if (table == NULL) {
        return 0;
    }

    // after 8 more bytes there are entries of many types and sizes
    const uint8_t* data = (const uint8_t*) table;
    for (uint32_t i = sizeof(*table) + 8; i + 2 <= table->size && data[i + 1] >= 2; i += data[i + 1]) {
        const struct ProcessorEntry* entry = (const struct ProcessorEntry*) (data + i);

        if (entry->type == ENTRY_PROCESSOR && i + sizeof(*entry) <= table->size
            && (entry->flags & PROCESSOR_ENABLED) && count < max) {
            ids[count++] = entry->id;
        }
    }

    return count;
}
