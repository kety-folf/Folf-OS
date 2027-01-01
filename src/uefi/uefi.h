#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The parts of UEFI that the loader needs. The names of what it can do are the same as
// in the UEFI specification. What we don't use is only there to fill its place.

#define UEFI_CALL __attribute__((ms_abi))

typedef uint64_t Status; // 0 if it worked
typedef void* Handle;

struct Guid {
    uint32_t a;
    uint16_t b;
    uint16_t c;
    uint8_t d[8];
};

#define GUID_LOADED_IMAGE { 0x5B1B31A1, 0x9562, 0x11D2, { 0x8E, 0x3F, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B } }
#define GUID_BLOCK_IO { 0x964E5B21, 0x6459, 0x11D2, { 0x8E, 0x39, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B } }
#define GUID_GRAPHICS { 0x9042A9DE, 0x23DC, 0x4A38, { 0x96, 0xFB, 0x7A, 0xDE, 0xD0, 0x80, 0x51, 0x6A } }
#define GUID_ACPI_NEW { 0x8868E871, 0xE4F1, 0x11D3, { 0xBC, 0x22, 0x00, 0x80, 0xC7, 0x3C, 0x88, 0x81 } }
#define GUID_ACPI_OLD { 0xEB9D2D30, 0x2D88, 0x11D3, { 0x9A, 0x16, 0x00, 0x90, 0x27, 0x3F, 0xC1, 0x4D } }

// ---- Memory ----

#define ALLOCATE_BELOW 1 // the address says how high the last byte can be
#define ALLOCATE_AT 2

enum MemoryKind {
    MEMORY_LOADER_CODE = 1,
    MEMORY_LOADER_DATA = 2,
    MEMORY_BOOT_CODE = 3, // free once UEFI has ended
    MEMORY_BOOT_DATA = 4,
    MEMORY_FREE = 7,
    MEMORY_ACPI_TABLES = 9,
    MEMORY_ACPI_KEEP = 10,
};

struct MemoryPiece {
    uint32_t kind;
    uint64_t start;
    uint64_t virtual_start;
    uint64_t num_pages;
    uint64_t flags;
};

// ---- Text ----

struct TextOutput {
    void* reset;
    Status (UEFI_CALL *output_string)(struct TextOutput* self, const uint16_t* text);
};

struct TextInput {
    void* reset;
    Status (UEFI_CALL *read_key)(struct TextInput* self, uint16_t key[2]);
    void* wait_event;
};

// ---- Disks ----

struct BlockMedia {
    uint32_t id;
    bool is_removable;
    bool is_present;
    bool is_partition;
    bool is_read_only;
    bool is_caching;
    uint32_t block_size;
    uint32_t alignment;
    uint64_t last_block;
};

struct BlockIo {
    uint64_t revision;
    struct BlockMedia* media;
    void* reset;
    Status (UEFI_CALL *read)(struct BlockIo* self, uint32_t media, uint64_t block, uint64_t size, void* data);
    Status (UEFI_CALL *write)(struct BlockIo* self, uint32_t media, uint64_t block, uint64_t size, const void* data);
    Status (UEFI_CALL *flush)(struct BlockIo* self);
};

// ---- The screen ----

#define PIXELS_BLUE_FIRST 1 // the same as 0xRRGGBB

struct ScreenMode {
    uint32_t version;
    uint32_t width;
    uint32_t height;
    uint32_t pixels;
    uint32_t masks[4];
    uint32_t row_length;
};

struct ScreenState {
    uint32_t num_modes;
    uint32_t mode;
    struct ScreenMode* info;
    uint64_t info_size;
    uint64_t address;
    uint64_t size;
};

struct Screen {
    Status (UEFI_CALL *query_mode)(struct Screen* self, uint32_t mode, uint64_t* size, struct ScreenMode** info);
    Status (UEFI_CALL *set_mode)(struct Screen* self, uint32_t mode);
    void* draw;
    struct ScreenState* state;
};

// ---- Everything else ----

struct LoadedImage {
    uint32_t revision;
    Handle parent;
    void* system;
    Handle device; // where this program comes from
};

struct BootServices {
    uint8_t header[24];
    void* unused1[2];
    Status (UEFI_CALL *allocate_pages)(int how, enum MemoryKind kind, uint64_t count, uint64_t* address);
    void* free_pages;
    Status (UEFI_CALL *get_memory_map)(uint64_t* size, void* map, uint64_t* key, uint64_t* piece_size, uint32_t* version);
    void* unused2[11];
    Status (UEFI_CALL *handle_protocol)(Handle handle, const struct Guid* guid, void** result);
    void* unused3[9];
    Status (UEFI_CALL *exit_boot_services)(Handle image, uint64_t key);
    void* unused4;
    Status (UEFI_CALL *stall)(uint64_t microseconds);
    Status (UEFI_CALL *set_watchdog_timer)(uint64_t seconds, uint64_t code, uint64_t size, void* data);
    void* unused5[7];
    Status (UEFI_CALL *locate_protocol)(const struct Guid* guid, void* registration, void** result);
};

struct Table {
    struct Guid guid;
    const void* data;
};

struct SystemTable {
    uint8_t header[24];
    void* maker;
    uint32_t revision;
    Handle input_handle;
    struct TextInput* input;
    Handle output_handle;
    struct TextOutput* output;
    void* unused[3];
    struct BootServices* boot;
    uint64_t num_tables;
    const struct Table* tables;
};

_Static_assert(offsetof(struct BootServices, get_memory_map) == 56 && offsetof(struct BootServices, handle_protocol) == 152
    && offsetof(struct BootServices, exit_boot_services) == 232 && offsetof(struct BootServices, stall) == 248
    && offsetof(struct BootServices, locate_protocol) == 320 && offsetof(struct SystemTable, boot) == 96, "UEFI decides these places");
