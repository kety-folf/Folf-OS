#include "buffer.h"
#include "../../lib/files.h"

#define STEP (1024 * 1024)
#define READ_SIZE (64 * 1024)
#define MOST_CHANGES 4000
#define LOG_SIZE (1024 * 1024)

uint8_t* buffer_text;
size_t buffer_size;
int buffer_lines;
static size_t room;

// Each change, with what it removed and added after each other in the log.
struct Change {
    size_t place;
    size_t removed;
    size_t added;
    size_t start; // in the log
};

static struct Change changes[MOST_CHANGES];
static int num_changes;
static int num_done; // the others were undone
static uint8_t log[LOG_SIZE];
static int saved; // num_done when it was saved, or -1 if we can't go back there
static bool is_step_over;

static void forget_changes() {
    num_changes = 0;
    num_done = 0;
    saved = -1;
    is_step_over = true;
}

static void clear() {
    buffer_size = 0;
    buffer_lines = 1;
    forget_changes();
    saved = 0;
}

bool buffer_start() {
    if (buffer_text == NULL) {
        buffer_text = memory_grow(STEP);
        room = buffer_text != NULL ? STEP : 0;
    }
    clear();
    return buffer_text != NULL;
}

bool buffer_make_room(size_t more) {
    while (room - buffer_size < more) {
        size_t missing = more - (room - buffer_size);
        size_t step = missing > STEP ? (missing + 4095) / 4096 * 4096 : STEP;

        if (memory_grow(step) == NULL) { // it comes right after the old
            return false;
        }
        room += step;
    }
    return true;
}

int buffer_count_lines(size_t start, size_t end) {
    int count = 0;

    for (; start < end; start++) {
        count += buffer_text[start] == '\n';
    }
    return count;
}

int64_t buffer_read(const char* path) {
    int file = file_open(path);
    int64_t length = READ_SIZE;

    clear();
    if (file < 0) {
        return file;
    }
    while (length == READ_SIZE) {
        if (buffer_size > BUFFER_MOST || !buffer_make_room(READ_SIZE)) {
            file_close(file);
            clear();
            return BUFFER_TOO_BIG;
        }
        length = file_read(file, buffer_text + buffer_size, READ_SIZE);
        buffer_size += length > 0 ? length : 0;
    }
    file_close(file);
    if (length < 0) {
        clear();
        return length;
    }
    buffer_lines = 1 + buffer_count_lines(0, buffer_size);
    return 0;
}

// ---- Changing ----

static void replace(size_t place, size_t removed, const uint8_t* added, size_t size) {
    buffer_lines -= buffer_count_lines(place, place + removed);
    memmove(buffer_text + place + size, buffer_text + place + removed, buffer_size - place - removed);
    memcpy(buffer_text + place, added, size);
    buffer_size = buffer_size - removed + size;
    buffer_lines += buffer_count_lines(place, place + size);
}

static size_t log_used() {
    const struct Change* last = &changes[num_changes > 0 ? num_changes - 1 : 0];

    return num_changes > 0 ? last->start + last->removed + last->added : 0;
}

static void forget_oldest(int count) {
    size_t start = count < num_changes ? changes[count].start : log_used();

    memmove(log, log + start, log_used() - start);
    memmove(changes, changes + count, (num_changes - count) * sizeof(changes[0]));
    num_changes -= count;
    num_done -= count;
    saved = saved >= count ? saved - count : -1;
    for (int i = 0; i < num_changes; i++) {
        changes[i].start -= start;
    }
}

// Letters that are typed or removed one after the other are one change.
static bool add_to_last(size_t place, size_t removed, const uint8_t* added, size_t size) {
    if (is_step_over || num_changes == 0 || log_used() + removed + size > LOG_SIZE) {
        return false;
    }
    struct Change* last = &changes[num_changes - 1];
    if (removed == 0 && last->added > 0 && place == last->place + last->added) {
        memcpy(log + log_used(), added, size);
        last->added += size;
        return true;
    }
    if (size == 0 && last->added == 0 && place + removed == last->place) { // with Backspace
        memmove(log + last->start + removed, log + last->start, last->removed);
        memcpy(log + last->start, buffer_text + place, removed);
        last->place = place;
        last->removed += removed;
        return true;
    }
    if (size == 0 && last->added == 0 && place == last->place) { // with Delete
        memcpy(log + log_used(), buffer_text + place, removed);
        last->removed += removed;
        return true;
    }
    return false;
}

static void write_down(size_t place, size_t removed, const uint8_t* added, size_t size) {
    if (num_done < num_changes) {
        num_changes = num_done; // what was undone is gone now
        saved = saved > num_done ? -1 : saved;
        is_step_over = true;
    }
    if (add_to_last(place, removed, added, size)) {
        return;
    }
    if (removed + size > LOG_SIZE) {
        forget_changes(); // too much to remember
        return;
    }
    if (num_changes == MOST_CHANGES) {
        forget_oldest(MOST_CHANGES / 4);
    }
    while (log_used() + removed + size > LOG_SIZE) {
        forget_oldest((num_changes + 3) / 4);
    }

    size_t start = log_used();
    memcpy(log + start, buffer_text + place, removed);
    memcpy(log + start + removed, added, size);
    changes[num_changes++] = (struct Change) { place, removed, size, start };
    num_done = num_changes;
    is_step_over = false;
}

bool buffer_change(size_t place, size_t removed, const uint8_t* added, size_t size) {
    if (removed == 0 && size == 0) {
        return true;
    }
    if (size > removed && (buffer_size + size - removed > BUFFER_MOST || !buffer_make_room(size - removed))) {
        return false;
    }
    write_down(place, removed, added, size);
    replace(place, removed, added, size);
    return true;
}

void buffer_end_step() {
    is_step_over = true;
}

bool buffer_can_undo() {
    return num_done > 0;
}

bool buffer_can_redo() {
    return num_done < num_changes;
}

int64_t buffer_undo() {
    const struct Change* change = &changes[num_done > 0 ? num_done - 1 : 0];

    if (num_done == 0 || (change->removed > change->added && !buffer_make_room(change->removed - change->added))) {
        return -1;
    }
    replace(change->place, change->added, log + change->start, change->removed);
    num_done--;
    is_step_over = true;
    return change->place + change->removed;
}

int64_t buffer_redo() {
    const struct Change* change = &changes[num_done];

    if (num_done == num_changes || (change->added > change->removed && !buffer_make_room(change->added - change->removed))) {
        return -1;
    }
    replace(change->place, change->removed, log + change->start + change->removed, change->added);
    num_done++;
    is_step_over = true;
    return change->place + change->added;
}

bool buffer_is_saved() {
    return saved == num_done;
}

void buffer_set_saved() {
    saved = num_done;
    is_step_over = true;
}
