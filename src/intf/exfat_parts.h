#pragma once

#include <stdbool.h>
#include <stdint.h>

// What exfat.c and drive_check.c share. Nobody else needs this.

// Entries in folders. The top bit says that it is used.
#define ENTRY_USED 0x80
#define ENTRY_BITMAP 0x81
#define ENTRY_CAPITALS 0x82
#define ENTRY_FILE 0x85
#define ENTRY_PLACE 0xC0
#define ENTRY_NAME 0xC1

#define HAS_PLACE 0x01
#define HAS_NO_CHAIN 0x02

#define LETTERS_PER_ENTRY 15
#define MOST_ENTRIES 19 // for one name
#define SET_SIZE (MOST_ENTRIES * ENTRY_SIZE)

// Does a name have everything that it needs? Each has several entries after each other.
bool exfat_is_good_set(const uint8_t* set, uint32_t count);
uint16_t exfat_checksum(const uint8_t* set, uint32_t count); // it goes into set[2] and set[3]
