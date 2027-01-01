#pragma once

#include "fat.h"

#include <stdint.h>

// An installed disk has room for two kernels, /boot/kernel.a and /boot/kernel.b.
// An update only changes the one that isn't running. This file tells GRUB which
// one to start (see installed.cfg).
#define BOOT_STATE_PATH "/boot/state.env"

struct BootState {
    char good; // 'a' or 'b': this one works
    char try; // start this one the next time, once. 0 is none.
    uint64_t new_number; // the version being tried, until it works. 0 is none.
};

// The path of a kernel
const char* boot_slot_path(char slot);
char boot_slot_other(char slot);

enum FatResult boot_state_read(struct FatVolume* volume, struct BootState* state);

// Changes everything in one step, so that it is never half done.
enum FatResult boot_state_write(struct FatVolume* volume, const struct BootState* state);

// Make room for a new kernel. Also makes sure that GRUB doesn't start it.
enum FatResult boot_slot_clear(struct FatVolume* volume, char slot);

// A new kernel is complete: protect it, and try it at the next start.
enum FatResult boot_slot_try(struct FatVolume* volume, char slot, uint64_t number);
