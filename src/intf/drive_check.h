#pragma once

#include "fat.h"

// Looks for mistakes on a FAT or exFAT drive, and repairs them. They come from a power cut, from
// pulling out a drive too early, or from a disk that is getting old. See docs/disks.md.

#define CHECK_NAMES 4
#define CHECK_NAME_SIZE 64

// Programs have this struct too (see programs/lib/disks.h). New things can only be added at the
// end.
struct DriveReport {
    uint32_t files;
    uint32_t folders;
    uint32_t was_open; // nobody said that it was complete, like after a power cut
    uint32_t mistakes; // that cost nothing
    uint32_t shortened; // files and folders that have lost their end, or everything
    uint32_t removed; // names that lead nowhere
    uint32_t left; // folders that can't be read, and that we leave alone
    uint32_t is_space_kept; // it may belong to something that is damaged, so it isn't freed yet
    uint64_t lost_space; // bytes that count as used, but belong to nothing
    char names[CHECK_NAMES][CHECK_NAME_SIZE]; // some of what is shortened, removed or left
};

// Nobody else may use the drive meanwhile. go_on is called often, and can let others run. If it
// returns false, the check ends early and the result is FAT_NOT_ALLOWED.
//
// If all is good in the end, the drive no longer says that it was open.
enum FatResult drive_check(struct FatVolume* volume, bool is_repairing, bool (*go_on)(), struct DriveReport* report);

bool drive_check_found(const struct DriveReport* report); // is there anything to repair?
