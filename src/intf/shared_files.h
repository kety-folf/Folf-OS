#pragma once

#include "fat.h"
#include "location.h"

#include <stdbool.h>
#include <stdint.h>

// Files that can be changed in place, as Linux programs expect. Everyone who has
// the same file open shares one of these, so they all see every change at once.
struct SharedFile;

// The file must exist. Returns NULL if it can't be opened; if the result is
// FAT_OK then, there is no memory left.
struct SharedFile* shared_file_open(const struct Location* location, enum FatResult* result);
struct SharedFile* shared_file_open_again(struct SharedFile* file);

// The last one to close it also saves it.
enum FatResult shared_file_close(struct SharedFile* file);

// Make sure that everything is on the disk.
enum FatResult shared_file_save(struct SharedFile* file);

// The same, and after that not even a power cut can undo it.
enum FatResult shared_file_save_now(struct SharedFile* file);

// Call this each time before something in an open file changes.
void shared_files_use_listener(void (*function)(const struct SharedFile* file));

uint64_t shared_file_size(const struct SharedFile* file);
const struct FatEntry* shared_file_entry(const struct SharedFile* file);
struct Drive* shared_file_drive(const struct SharedFile* file);
bool shared_file_is_removed(const struct SharedFile* file); // it has no name any more

// *done is how much was read, less than size only at the end of the file.
enum FatResult shared_file_read(struct SharedFile* file, uint64_t position, uint8_t* data, uint32_t size, uint32_t* done);

// The position can't be after the end. If the disk gets full, *done says how much
// did fit.
enum FatResult shared_file_write(struct SharedFile* file, uint64_t position, const uint8_t* data, uint32_t size, uint32_t* done);

// Protect a file from being changed or removed, or not any more. Whoever has it open
// for writing already can still write.
enum FatResult shared_file_set_read_only(struct SharedFile* file, bool is_read_only);
enum FatResult shared_files_set_read_only(struct Drive* drive, const struct FatEntry* entry, bool is_read_only);

// ext4 and Btrfs only, as in fat.h
enum FatResult shared_file_set_mode(struct SharedFile* file, uint16_t mode);
enum FatResult shared_file_set_owner(struct SharedFile* file, uint32_t user, uint32_t group);
enum FatResult shared_files_set_mode(struct Drive* drive, const struct FatEntry* entry, uint16_t mode);
enum FatResult shared_files_set_owner(struct Drive* drive, const struct FatEntry* entry, uint32_t user, uint32_t group);
enum FatResult shared_files_add_name(struct Drive* drive, const struct FatEntry* entry, const char* path);

// Change its date. If it is open, later changes to it still give it a new one.
enum FatResult shared_files_set_date(struct Drive* drive, const struct FatEntry* entry, uint32_t date);

// Make it smaller.
enum FatResult shared_file_cut(struct SharedFile* file, uint64_t size);

// Does anyone have this file open?
bool shared_files_is_used(const struct Drive* drive, const struct FatEntry* entry);
bool shared_files_is_drive_used(const struct Drive* drive);

// Is there an open file with changes that its folder doesn't know yet?
bool shared_files_is_unsaved(const struct Drive* drive);

// Remove or rename a file, which may be open. Whoever still has a removed file
// open can keep using it. replaced is as in fat_rename.
enum FatResult shared_files_remove(struct Drive* drive, const struct FatEntry* entry);
enum FatResult shared_files_rename(struct Drive* drive, struct FatEntry* entry, const char* path, const struct FatEntry* replaced);
