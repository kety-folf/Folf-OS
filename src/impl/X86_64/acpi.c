#include "acpi.h"
#include "boot_info.h"
#include "string.h"

#include <stdbool.h>
#include <stddef.h>

#define MEMORY_LIMIT (4ull * 1024 * 1024 * 1024) // what main.asm maps
#define MAX_TABLE_SIZE (1024 * 1024)

#define ENTRY_PROCESSOR 0
#define ENTRY_IO_APIC 1
#define ENTRY_IRQ 2
#define PROCESSOR_ENABLED 1

// Places in the table about power ("FACP")
#define POWER_CODE 40 // the address of another table
#define POWER_ENABLE_PORT 48
#define POWER_ENABLE_VALUE 52
#define POWER_PORT_1 64
#define POWER_PORT_2 68
#define POWER_FLAGS 112
#define POWER_OTHER_WAY (1 << 20) // has no such ports
#define POWER_TABLE_SIZE 116

// And in the table about the newer timer ("HPET")
#define TIMER_ADDRESS_KIND 40 // 0 if it is in memory
#define TIMER_ADDRESS 44
#define TIMER_TABLE_SIZE 56

// That other table is code for a small computer language. We only need this.
#define CODE_NAME 0x08
#define CODE_PACKAGE 0x12
#define CODE_BYTE 0x0A
#define CODE_ZERO 0x00
#define CODE_ONE 0x01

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

struct IoApicEntry {
    uint8_t type;
    uint8_t size;
    uint8_t id;
    uint8_t reserved;
    uint32_t address;
    uint32_t first_line;
} __attribute__((packed));

// Only for old IRQs that are not on the line with the same number
struct IrqEntry {
    uint8_t type;
    uint8_t size;
    uint8_t bus;
    uint8_t irq;
    uint32_t line;
    uint16_t flags;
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

// Look through a list of tables for one of them.
static const struct Table* find_in_list(const struct Table* list, size_t address_size, const char* name) {
    if (list == NULL) {
        return NULL;
    }

    for (uint32_t i = sizeof(*list); i + address_size <= list->size; i += address_size) {
        uint64_t address = 0;

        memcpy(&address, (const uint8_t*) list + i, address_size);
        const struct Table* table = get_table(address, name);
        if (table != NULL) {
            return table;
        }
    }

    return NULL;
}

static const struct Table* find_table(const char* name) {
    const struct Pointer* pointer = boot_info_acpi();
    const struct Table* table = NULL;

    if (pointer == NULL) {
        return NULL;
    }
    if (pointer->version >= 2) {
        table = find_in_list(get_table(pointer->long_list, "XSDT"), 8, name);
    }
    return table != NULL ? table : find_in_list(get_table(pointer->list, "RSDT"), 4, name);
}

static void add_entry(struct AcpiMachine* machine, const uint8_t* data, uint8_t size) {
    if (data[0] == ENTRY_PROCESSOR && size >= sizeof(struct ProcessorEntry)) {
        const struct ProcessorEntry* entry = (const struct ProcessorEntry*) data;

        if ((entry->flags & PROCESSOR_ENABLED) && machine->num_processors < MAX_PROCESSORS) {
            machine->processors[machine->num_processors++] = entry->id;
        }
    } else if (data[0] == ENTRY_IO_APIC && size >= sizeof(struct IoApicEntry)) {
        const struct IoApicEntry* entry = (const struct IoApicEntry*) data;

        // big PCs have more, but the old IRQs are on the first
        if (entry->first_line == 0) {
            machine->io_apic = entry->address;
        }
    } else if (data[0] == ENTRY_IRQ && size >= sizeof(struct IrqEntry)) {
        const struct IrqEntry* entry = (const struct IrqEntry*) data;

        if (entry->irq < NUM_OLD_IRQS) {
            machine->irqs[entry->irq].line = entry->line;
            machine->irqs[entry->irq].is_low = (entry->flags & 3) == 3;
            machine->irqs[entry->irq].is_level = (entry->flags >> 2 & 3) == 3;
        }
    }
}

bool acpi_find(struct AcpiMachine* machine) {
    const struct Table* table = find_table("APIC");

    memset(machine, 0, sizeof(*machine));
    for (int i = 0; i < NUM_OLD_IRQS; i++) {
        machine->irqs[i].line = i; // unless an entry says otherwise
    }

    if (table == NULL) {
        return false;
    }

    // after 8 more bytes there are entries of many types and sizes
    const uint8_t* data = (const uint8_t*) table;
    for (uint32_t i = sizeof(*table) + 8; i + 2 <= table->size && data[i + 1] >= 2; i += data[i + 1]) {
        if (data[i + 1] <= table->size - i) {
            add_entry(machine, data + i, data[i + 1]);
        }
    }

    return true;
}

static uint32_t read32(const struct Table* table, uint32_t place) {
    uint32_t value;

    memcpy(&value, (const uint8_t*) table + place, sizeof(value));
    return value;
}

uint64_t acpi_find_other_timer() {
    const struct Table* table = find_table("HPET");

    // it is always with the other devices, in the last of the first 4 GB
    if (table == NULL || table->size < TIMER_TABLE_SIZE || ((const uint8_t*) table)[TIMER_ADDRESS_KIND] != 0
        || read32(table, TIMER_ADDRESS + 4) != 0 || read32(table, TIMER_ADDRESS) < 0xC0000000) {
        return 0;
    }
    return read32(table, TIMER_ADDRESS);
}

// Read a small number of the code. False if it is something else.
static bool read_code_number(const uint8_t* code, uint32_t size, uint32_t* place, uint8_t* value) {
    if (*place < size && (code[*place] == CODE_ZERO || code[*place] == CODE_ONE)) {
        *value = code[(*place)++];
        return true;
    }
    if (*place + 1 < size && code[*place] == CODE_BYTE) {
        *value = code[*place + 1];
        *place += 2;
        return true;
    }
    return false;
}

// "Off" is called state 5. It is a list of numbers with the name _S5_, and the
// first two are what to write to the ports.
static bool find_off_values(const uint8_t* code, uint32_t size, uint8_t values[2]) {
    for (uint32_t i = 1; i + 7 < size; i++) {
        if (memcmp(code + i, "_S5_", 4) != 0 || code[i + 4] != CODE_PACKAGE
            || (code[i - 1] != CODE_NAME && !(code[i - 1] == '\\' && i >= 2 && code[i - 2] == CODE_NAME))) {
            continue;
        }

        // its size takes 1 to 4 bytes, then comes how many there are
        uint32_t place = i + 5 + 1 + (code[i + 5] >> 6) + 1;
        if (read_code_number(code, size, &place, &values[0]) && read_code_number(code, size, &place, &values[1])) {
            return true;
        }
    }

    return false;
}

bool acpi_find_power_off(struct AcpiPowerOff* power_off) {
    const struct Table* table = find_table("FACP");

    if (table == NULL || table->size < POWER_TABLE_SIZE || (read32(table, POWER_FLAGS) & POWER_OTHER_WAY)) {
        return false;
    }
    const struct Table* code = get_table(read32(table, POWER_CODE), "DSDT");
    if (code == NULL || !find_off_values((const uint8_t*) code + sizeof(*code), code->size - sizeof(*code), power_off->values)) {
        return false;
    }

    power_off->ports[0] = read32(table, POWER_PORT_1);
    power_off->ports[1] = read32(table, POWER_PORT_2);
    power_off->enable_port = read32(table, POWER_ENABLE_PORT);
    power_off->enable_value = ((const uint8_t*) table)[POWER_ENABLE_VALUE];
    return power_off->ports[0] != 0;
}
