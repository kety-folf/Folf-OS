#pragma once

#include "fat.h"

#include <stdint.h>

// How big the picture of the desktop is. Everyone on this computer has the same. It is
// in a file that the loader for UEFI reads too (see src/uefi/loader.c), because there
// the size can only change while the computer starts.
//
// A size is width | height << 16, and 0 is whatever seems best.
#define SCREEN_SIZE_PATH "/boot/screen.txt"

uint32_t screen_size_read(struct FatVolume* volume); // what the file says
enum FatResult screen_size_write(struct FatVolume* volume, uint32_t size);

// Call once if Folf-OS is installed, before asking for the size.
void screen_size_start(struct FatVolume* volume);
uint32_t screen_size_wanted();

// ---- System calls ----

// Get the sizes this screen can have. Returns how many there are.
int64_t screen_size_call_list(uint64_t address, uint64_t room);

// Use another size. SCREEN_TRY only changes it for a moment: unless SCREEN_KEEP follows
// for the same size, the old one comes back. Returns 1 if the computer has to restart
// first. Then only SCREEN_KEEP does something.
#define SCREEN_TRY 0
#define SCREEN_KEEP 1
#define SCREEN_BACK 2 // don't wait for the old one
int64_t screen_size_call_choose(uint64_t size, uint64_t how);
