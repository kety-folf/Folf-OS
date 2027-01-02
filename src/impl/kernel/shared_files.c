#include "shared_files.h"
#include "memory.h"
#include "string.h"

struct SharedFile {
    struct SharedFile* next; // in the list of all of them
    int users;
    struct Drive* drive;
    struct FatEntry entry; // as it is on the disk
    struct FatChain chain;
    uint64_t size;
    bool is_removed; // it has no name any more
    bool is_date_changed; // the one in entry isn't on the disk yet

    // The sector that was used last
    bool has_sector;
    bool is_sector_changed;
    uint64_t sector;
    uint8_t data[SECTOR_SIZE];
};

static struct SharedFile* first = NULL;
static void (*listener)(const struct SharedFile* file) = NULL;

void shared_files_use_listener(void (*function)(const struct SharedFile* file)) {
    listener = function;
}

static void tell(const struct SharedFile* file) {
    if (listener != NULL) {
        listener(file);
    }
}

static struct SharedFile* find(const struct Drive* drive, const struct FatEntry* entry) {
    struct SharedFile* file = first;

    // the place of a removed name may belong to another file by now
    while (file != NULL && (file->is_removed || file->drive != drive || !fat_is_same(&file->entry, entry))) {
        file = file->next;
    }

    return file;
}

static uint64_t count_sectors(uint64_t size) {
    return size / SECTOR_SIZE + (size % SECTOR_SIZE != 0);
}

struct SharedFile* shared_file_open(const struct Location* location, enum FatResult* result) {
    struct FatVolume* volume = &location->drive->volume;
    struct FatEntry entry;

    *result = fat_find(volume, location->path, &entry);
    if (*result == FAT_OK && entry.is_folder) {
        *result = FAT_IS_A_FOLDER;
    }
    if (*result != FAT_OK) {
        return NULL;
    }

    struct SharedFile* file = find(location->drive, &entry);
    if (file != NULL) {
        return shared_file_open_again(file);
    }

    file = memory_alloc(sizeof(*file));
    if (file != NULL) {
        file->users = 1;
        file->drive = location->drive;
        file->entry = entry;
        file->chain = fat_chain_start(volume, &entry);
        file->size = entry.size;
        file->next = first;
        first = file;
    }
    return file;
}

struct SharedFile* shared_file_open_again(struct SharedFile* file) {
    file->users++;
    return file;
}

static enum FatResult write_sector(struct SharedFile* file) {
    if (!file->is_sector_changed) {
        return FAT_OK;
    }

    file->is_sector_changed = false;
    return fat_chain_write(&file->chain, file->sector, file->data);
}

enum FatResult shared_file_save(struct SharedFile* file) {
    enum FatResult result = write_sector(file);

    if (result == FAT_OK && !file->is_removed
        && (file->is_date_changed || file->size != file->entry.size || file->chain.first_cluster != file->entry.cluster)) {
        file->entry.written = file->chain.written;
        result = fat_save_file(&file->drive->volume, &file->entry, file->chain.first_cluster, file->size);
        file->is_date_changed = result != FAT_OK;
    }
    return result;
}

enum FatResult shared_file_save_now(struct SharedFile* file) {
    struct FatVolume* volume = &file->drive->volume;
    enum FatResult result = shared_file_save(file);

    // the others don't keep anything back
    return result == FAT_OK && volume->other != NULL && !fat_set_clean(volume) ? FAT_DEVICE_ERROR : result;
}

static void set_date(struct SharedFile* file, uint32_t date) {
    file->entry.changed = date;
    file->is_date_changed = true;
}

enum FatResult shared_file_close(struct SharedFile* file) {
    enum FatResult result = FAT_OK;

    if (--file->users > 0) {
        return FAT_OK;
    }

    if (file->is_removed) {
        fat_chain_free(&file->chain);
    } else {
        result = shared_file_save(file);
    }

    struct SharedFile** place = &first;
    while (*place != file) {
        place = &(*place)->next;
    }
    *place = file->next;
    memory_free(file);
    return result;
}

uint64_t shared_file_size(const struct SharedFile* file) {
    return file->size;
}

const struct FatEntry* shared_file_entry(const struct SharedFile* file) {
    return &file->entry;
}

struct Drive* shared_file_drive(const struct SharedFile* file) {
    return file->drive;
}

bool shared_file_is_removed(const struct SharedFile* file) {
    return file->is_removed;
}

// Get a sector into file->data. One after the end is empty.
static enum FatResult load_sector(struct SharedFile* file, uint64_t sector) {
    if (file->has_sector && file->sector == sector) {
        return FAT_OK;
    }

    enum FatResult result = write_sector(file);
    if (result != FAT_OK) {
        return result;
    }

    file->has_sector = false;
    if (sector < count_sectors(file->size)) {
        result = fat_chain_read(&file->chain, sector, file->data);
        if (result != FAT_OK) {
            return result;
        }
    } else {
        memset(file->data, 0, SECTOR_SIZE);
    }
    file->sector = sector;
    file->has_sector = true;
    return FAT_OK;
}

enum FatResult shared_file_read(struct SharedFile* file, uint64_t position, uint8_t* data, uint32_t size, uint32_t* done) {
    *done = 0;
    if (position >= file->size) {
        return FAT_OK;
    }
    if (size > file->size - position) {
        size = file->size - position;
    }

    while (*done < size) {
        uint32_t offset = (position + *done) % SECTOR_SIZE;
        uint32_t length = SECTOR_SIZE - offset < size - *done ? SECTOR_SIZE - offset : size - *done;
        uint64_t sector = (position + *done) / SECTOR_SIZE;
        enum FatResult result;

        if (offset == 0 && size - *done >= 2 * SECTOR_SIZE) {
            // whole sectors can go straight to where they are wanted
            length = (size - *done) / SECTOR_SIZE * SECTOR_SIZE;
            result = write_sector(file);
            if (result == FAT_OK) {
                result = fat_chain_read_many(&file->chain, sector, length / SECTOR_SIZE, data + *done);
            }
        } else {
            result = load_sector(file, sector);
            if (result == FAT_OK) {
                memcpy(data + *done, file->data + offset, length);
            }
        }

        if (result != FAT_OK) {
            return result;
        }
        *done += length;
    }

    return FAT_OK;
}

// Write whole sectors without going through file->data.
static enum FatResult write_whole(struct SharedFile* file, uint64_t sector, uint32_t count, const uint8_t* data) {
    enum FatResult result = write_sector(file);

    if (result == FAT_OK) {
        result = fat_chain_write_many(&file->chain, sector, count, data);
    }
    if (file->has_sector && file->sector >= sector && file->sector - sector < count) {
        file->has_sector = false;
    }
    return result;
}

enum FatResult shared_file_write(struct SharedFile* file, uint64_t position, const uint8_t* data, uint32_t size, uint32_t* done) {
    uint64_t most = fat_most_size(&file->drive->volume);

    *done = 0;
    if (position > most || size > most - position) {
        return FAT_TOO_BIG;
    }
    tell(file);

    while (*done < size) {
        uint64_t place = position + *done;
        uint32_t offset = place % SECTOR_SIZE;
        uint32_t length = SECTOR_SIZE - offset < size - *done ? SECTOR_SIZE - offset : size - *done;
        uint32_t whole = (size - *done) / SECTOR_SIZE;
        enum FatResult result;

        // if not all of it fits, go on with one at a time, until the disk is full
        if (offset == 0 && whole >= 2 && fat_chain_reserve(&file->chain, place / SECTOR_SIZE + whole - 1) == FAT_OK) {
            length = whole * SECTOR_SIZE;
            result = write_whole(file, place / SECTOR_SIZE, whole, data + *done);
        } else {
            result = load_sector(file, place / SECTOR_SIZE);
            // find out now if the disk is full, not when it is written later
            if (result == FAT_OK) {
                result = fat_chain_reserve(&file->chain, place / SECTOR_SIZE);
            }
            if (result == FAT_OK) {
                memcpy(file->data + offset, data + *done, length);
                file->is_sector_changed = true;
            }
        }
        if (result != FAT_OK) {
            return result;
        }
        set_date(file, fat_date_now());
        *done += length;
        if (place + length > file->size) {
            file->size = place + length;
        }
    }

    return FAT_OK;
}

enum FatResult shared_file_cut(struct SharedFile* file, uint64_t size) {
    if (size >= file->size) {
        return FAT_OK;
    }
    tell(file);

    enum FatResult result = write_sector(file);
    if (result != FAT_OK) {
        return result;
    }
    set_date(file, fat_date_now());

    // First the size on the disk, then free the rest: the other way around, a
    // power cut could leave a file with clusters that are free.
    if (!file->is_removed) {
        file->entry.written = file->chain.written;
        result = fat_save_file(&file->drive->volume, &file->entry, size == 0 ? 0 : file->chain.first_cluster, size);
        if (result != FAT_OK) {
            return result;
        }
        file->is_date_changed = false;
    }
    file->size = size;
    file->has_sector = false;
    return fat_chain_cut(&file->chain, count_sectors(size));
}

bool shared_files_is_used(const struct Drive* drive, const struct FatEntry* entry) {
    return find(drive, entry) != NULL;
}

bool shared_files_is_drive_used(const struct Drive* drive) {
    for (const struct SharedFile* file = first; file != NULL; file = file->next) {
        if (file->drive == drive) {
            return true;
        }
    }
    return false;
}

bool shared_files_is_unsaved(const struct Drive* drive) {
    for (const struct SharedFile* file = first; file != NULL; file = file->next) {
        if (file->drive == drive
            && (file->is_removed || file->size != file->entry.size || file->chain.first_cluster != file->entry.cluster)) {
            return true;
        }
    }
    return false;
}

enum FatResult shared_file_set_read_only(struct SharedFile* file, bool is_read_only) {
    // the place of a removed file could belong to another one now
    enum FatResult result = file->is_removed ? FAT_OK : fat_set_read_only(&file->drive->volume, &file->entry, is_read_only);

    if (result == FAT_OK) {
        file->entry.is_read_only = is_read_only;
    }
    return result;
}

enum FatResult shared_files_set_read_only(struct Drive* drive, const struct FatEntry* entry, bool is_read_only) {
    struct SharedFile* file = find(drive, entry);

    return file != NULL ? shared_file_set_read_only(file, is_read_only) : fat_set_read_only(&drive->volume, entry, is_read_only);
}

// On these drives, a file without a name can still change.
enum FatResult shared_file_set_mode(struct SharedFile* file, uint16_t mode) {
    enum FatResult result = fat_set_mode(&file->drive->volume, &file->entry, mode);

    if (result == FAT_OK) {
        file->entry.mode = mode;
        file->entry.is_read_only = (mode & 0222) == 0;
    }
    return result;
}

enum FatResult shared_files_set_mode(struct Drive* drive, const struct FatEntry* entry, uint16_t mode) {
    struct SharedFile* file = find(drive, entry);

    return file != NULL ? shared_file_set_mode(file, mode) : fat_set_mode(&drive->volume, entry, mode);
}

enum FatResult shared_file_set_owner(struct SharedFile* file, uint32_t user, uint32_t group) {
    enum FatResult result = fat_set_owner(&file->drive->volume, &file->entry, user, group);

    if (result == FAT_OK) {
        file->entry.user = user;
        file->entry.group = group;
        file->entry.mode &= ~06000; // as the drive does it
    }
    return result;
}

enum FatResult shared_files_set_owner(struct Drive* drive, const struct FatEntry* entry, uint32_t user, uint32_t group) {
    struct SharedFile* file = find(drive, entry);

    return file != NULL ? shared_file_set_owner(file, user, group) : fat_set_owner(&drive->volume, entry, user, group);
}

enum FatResult shared_files_add_name(struct Drive* drive, const struct FatEntry* entry, const char* path) {
    struct SharedFile* file = find(drive, entry);
    enum FatResult result = fat_add_name(&drive->volume, entry, path);

    if (result == FAT_OK && file != NULL) {
        file->entry.names++;
    }
    return result;
}

enum FatResult shared_files_set_date(struct Drive* drive, const struct FatEntry* entry, uint32_t date) {
    struct SharedFile* file = find(drive, entry);

    if (file == NULL) {
        return fat_set_date(&drive->volume, entry, date);
    }
    set_date(file, date);
    fat_tell(&drive->volume, entry, FAT_WAS_LABELLED);
    return shared_file_save(file);
}

// Another file can get the place where its name was.
static void lose_name(struct SharedFile* file) {
    if (file->entry.names > 1) {
        file->entry.names--; // it still has another one
        return;
    }
    file->is_removed = true;
    file->entry.last_index = UINT32_MAX;
}

enum FatResult shared_files_remove(struct Drive* drive, const struct FatEntry* entry) {
    struct SharedFile* file = find(drive, entry);

    if (file == NULL || entry->is_read_only) {
        return fat_remove(&drive->volume, entry);
    }

    enum FatResult result = fat_remove_name(&drive->volume, entry);
    if (result == FAT_OK) {
        file->entry.names = entry->names; // Linux may have known more than when it was opened
        lose_name(file);
    }
    return result;
}

enum FatResult shared_files_rename(struct Drive* drive, struct FatEntry* entry, const char* path, const struct FatEntry* replaced) {
    struct SharedFile* file = find(drive, entry);
    struct SharedFile* old = replaced != NULL ? find(drive, replaced) : NULL;
    enum FatResult result = FAT_OK;

    if (entry->is_read_only || (replaced != NULL && replaced->is_read_only)) {
        return FAT_READ_ONLY;
    }

    // what is on the disk must be up to date, since that gets copied
    if (file != NULL) {
        result = shared_file_save(file);
        entry->cluster = file->entry.cluster; // it may have been opened by another name
        entry->size = file->entry.size;
        entry->written = file->entry.written;
        entry->changed = file->entry.changed;
    }
    if (result == FAT_OK) {
        result = fat_rename(&drive->volume, entry, path, replaced);
    }
    if (result != FAT_OK) {
        return result;
    }

    if (old != NULL) {
        old->entry.names = replaced->names;
        lose_name(old);
    } else if (replaced != NULL) {
        struct FatChain chain = fat_chain_start(&drive->volume, replaced);
        result = fat_chain_free(&chain);
    }
    if (file != NULL) {
        file->entry = *entry;
        if (file->chain.first_cluster != entry->cluster) { // it is in another subvolume now
            file->chain = fat_chain_start(&drive->volume, entry);
        }
    }
    return result;
}
