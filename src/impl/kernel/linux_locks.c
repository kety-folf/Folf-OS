#include "linux_calls.h"
#include "memory.h"
#include "shared_files.h"
#include "streams.h"
#include "string.h"
#include "timer.h"
#include "user_memory.h"

// Programs lock a file, or a part of it, so that others don't use it at the same time.
// A lock doesn't stop anyone who doesn't ask for one. There are two kinds:
//
//   A part of a file (fcntl). It belongs to the program, and is gone when the program
//   closes any number of that file. The newer form belongs to what was opened instead.
//   The whole file (flock). It belongs to what was opened, also when several programs
//   share that.
//
// The two kinds don't know about each other, as on Linux.

#define MOST_LOCKS 4096 // of all programs
#define LAST_BYTE INT64_MAX

struct Lock {
    struct Lock* next;
    bool is_whole;
    bool is_writing; // nobody else can have one then
    const void* owner; // a program, or what was opened
    int program; // its number, or -1
    const struct SharedFile* file; // for a part
    const struct LinuxFile* opened; // for the whole file, which can also be a folder
    int64_t start;
    int64_t end; // the last byte
};

// What waits for a lock of a program, to notice when programs wait for each other
struct Waiting {
    struct Waiting* next;
    const void* owner;
    const void* other;
};

static struct Lock* locks = NULL;
static int num_locks = 0;
static struct Waiting* waiting = NULL;

static struct Lock* make_lock() {
    struct Lock* lock = num_locks < MOST_LOCKS ? memory_alloc(sizeof(*lock)) : NULL;

    num_locks += lock != NULL;
    return lock;
}

static void free_lock(struct Lock* lock) {
    num_locks -= lock != NULL;
    memory_free(lock);
}

static void add_lock(struct Lock* lock) {
    lock->next = locks;
    locks = lock;
}

static struct Lock** remove_lock(struct Lock** place) {
    struct Lock* lock = *place;

    *place = lock->next;
    free_lock(lock);
    return place;
}

static bool is_same_file(const struct LinuxFile* a, const struct LinuxFile* b) {
    if (a == b) {
        return true;
    }
    if (a->kind != b->kind) {
        return false;
    }
    return (a->kind == LINUX_FILE && a->file == b->file)
        || (a->kind == LINUX_FOLDER && a->folder.drive == b->folder.drive && strcmp(a->folder.path, b->folder.path) == 0);
}

// The lock of somebody else that is in the way, or NULL
static const struct Lock* find_other(const struct Lock* wanted) {
    const struct Lock* found = NULL;

    for (const struct Lock* lock = locks; lock != NULL; lock = lock->next) {
        if (lock->is_whole != wanted->is_whole || lock->owner == wanted->owner || (!lock->is_writing && !wanted->is_writing)) {
            continue;
        }
        if (lock->is_whole) {
            if (is_same_file(lock->opened, wanted->opened)) {
                return lock;
            }
        } else if (lock->file == wanted->file && lock->start <= wanted->end && wanted->start <= lock->end
            && (found == NULL || lock->start < found->start)) {
            found = lock;
        }
    }
    return found;
}

// ---- Parts ----

// Give a part to its owner, or take it away. What the owner had there is replaced.
static bool set_part(const struct Lock* wanted, bool is_removing) {
    struct Lock* new = make_lock();
    struct Lock* rest = make_lock(); // if the middle of a lock goes, two are left

    if (new == NULL || rest == NULL) {
        free_lock(new);
        free_lock(rest);
        return false;
    }
    *new = *wanted;

    struct Lock** place = &locks;
    while (*place != NULL) {
        struct Lock* lock = *place;

        if (lock->is_whole || lock->owner != wanted->owner || lock->file != wanted->file) {
            place = &lock->next;
            continue;
        }
        if (!is_removing && lock->is_writing == wanted->is_writing) {
            // one lock for everything that touches, or there would be more and more
            bool is_before = lock->end < wanted->start && lock->end + 1 < wanted->start;
            bool is_after = lock->start > wanted->end && lock->start - 1 > wanted->end;

            if (is_before || is_after) {
                place = &lock->next;
                continue;
            }
            new->start = lock->start < new->start ? lock->start : new->start;
            new->end = lock->end > new->end ? lock->end : new->end;
            place = remove_lock(place);
            continue;
        }
        if (lock->end < wanted->start || lock->start > wanted->end) {
            place = &lock->next;
        } else if (lock->start >= wanted->start && lock->end <= wanted->end) {
            place = remove_lock(place);
        } else if (lock->start < wanted->start && lock->end > wanted->end) {
            *rest = *lock;
            rest->start = wanted->end + 1;
            lock->end = wanted->start - 1;
            add_lock(rest);
            rest = NULL;
            break; // nothing else of this owner can be there
        } else {
            if (lock->start < wanted->start) {
                lock->end = wanted->start - 1;
            } else {
                lock->start = wanted->end + 1;
            }
            place = &lock->next;
        }
    }

    free_lock(rest);
    if (is_removing) {
        free_lock(new);
    } else {
        add_lock(new);
    }
    return true;
}

// Would this owner wait for somebody who waits for it?
static bool is_circle(const void* owner, const void* other) {
    for (int i = 0; i < MAX_TASKS && other != NULL; i++) {
        const struct Waiting* next = waiting;

        if (other == owner) {
            return true;
        }
        while (next != NULL && next->owner != other) {
            next = next->next;
        }
        other = next != NULL ? next->other : NULL;
    }
    return false;
}

static int64_t wait_for_part(const struct Lock* wanted) {
    struct Waiting self = { .owner = wanted->owner };
    const struct Lock* other;
    int64_t result = 0;

    while ((other = find_other(wanted)) != NULL) {
        if (other->program >= 0 && wanted->program >= 0 && is_circle(wanted->owner, other->owner)) {
            return LINUX_DEADLOCK;
        }
        if (tasks_is_interrupted()) {
            return LINUX_INTERRUPTED;
        }
        self.other = other->owner;
        self.next = waiting;
        waiting = &self;
        timer_rest();

        struct Waiting** place = &waiting;
        while (*place != &self) {
            place = &(*place)->next;
        }
        *place = self.next;
    }
    return result;
}

// As programs give it
struct Part {
    int16_t kind;
    int16_t from;
    int64_t start;
    int64_t size;
    int32_t program;
};

#define KIND_READ 0
#define KIND_WRITE 1
#define KIND_NONE 2

static int64_t read_part(const struct LinuxFile* file, const struct Part* part, struct Lock* lock) {
    int64_t start = part->from == 1 ? (int64_t) file->stream->position : part->from == 2 ? (int64_t) shared_file_size(file->file) : 0;

    if (part->from < 0 || part->from > 2) {
        return LINUX_BAD_VALUE;
    }
    if (part->start > INT64_MAX - start) {
        return LINUX_NUMBER_TOO_BIG;
    }
    start += part->start;
    if (start < 0) {
        return LINUX_BAD_VALUE;
    }
    lock->start = start;
    lock->end = LAST_BYTE;
    if (part->size > 0) {
        if (part->size - 1 > INT64_MAX - start) {
            return LINUX_NUMBER_TOO_BIG;
        }
        lock->end = start + (part->size - 1);
    } else if (part->size < 0) {
        if (part->size < -start) {
            return LINUX_BAD_VALUE;
        }
        lock->start = start + part->size;
        lock->end = start - 1;
    }
    lock->is_writing = part->kind == KIND_WRITE;
    return part->kind < KIND_READ || part->kind > KIND_NONE ? LINUX_BAD_VALUE : 0;
}

#define NEW_FORM 31 // the numbers of the commands are that much higher
#define PART_GET 5
#define PART_SET 6
#define PART_SET_WAIT 7

int64_t linux_lock_part(uint64_t number, int command, uint64_t address) {
    struct LinuxFile* file = linux_get_file(number);
    struct LinuxProgram* program = tasks_current()->linux_program;
    bool is_new_form = command > PART_SET_WAIT;
    struct Lock wanted = { 0 };
    struct Part part;

    command -= is_new_form ? NEW_FORM : 0;
    if (file == NULL) {
        return LINUX_BAD_FILE;
    }
    if (!user_memory_check(address, sizeof(part), command == PART_GET)) {
        return LINUX_BAD_ADDRESS;
    }
    memcpy(&part, (const void*) address, sizeof(part));
    if (command == PART_GET && part.kind != KIND_READ && part.kind != KIND_WRITE) {
        return LINUX_BAD_VALUE;
    }
    if (file->kind != LINUX_FILE) {
        return LINUX_BAD_VALUE; // nobody does that
    }
    int64_t problem = read_part(file, &part, &wanted);
    if (problem != 0) {
        return problem;
    }
    wanted.file = file->file;
    wanted.owner = is_new_form ? (const void*) file : (const void*) program;
    wanted.program = is_new_form ? -1 : tasks_number(tasks_program(tasks_current()));

    if (command != PART_GET && ((part.kind == KIND_READ && !linux_can_read(file)) || (part.kind == KIND_WRITE && !linux_can_write(file)))) {
        return LINUX_BAD_FILE;
    }
    if (is_new_form && part.program != 0) {
        return LINUX_BAD_VALUE;
    }
    if (command == PART_GET) {
        const struct Lock* other = find_other(&wanted);

        part.kind = other == NULL ? KIND_NONE : other->is_writing ? KIND_WRITE : KIND_READ;
        if (other != NULL) {
            part.from = 0;
            part.start = other->start;
            part.size = other->end == LAST_BYTE ? 0 : other->end - other->start + 1;
            part.program = other->program;
        }
        memcpy((void*) address, &part, sizeof(part));
        return 0;
    }

    if (part.kind != KIND_NONE && find_other(&wanted) != NULL) {
        problem = command == PART_SET_WAIT ? wait_for_part(&wanted) : LINUX_TRY_AGAIN;
    }
    if (problem != 0) {
        return problem;
    }
    if (linux_look_at_file(number) != file) {
        return LINUX_BAD_FILE; // another thread closed it meanwhile, so nobody would take the lock away
    }
    return set_part(&wanted, part.kind == KIND_NONE) ? 0 : LINUX_NO_LOCKS;
}

// ---- Whole files ----

#define WHOLE_READ 1
#define WHOLE_WRITE 2
#define WHOLE_DONT_WAIT 4
#define WHOLE_NONE 8

static void unlock_whole(const struct LinuxFile* file) {
    for (struct Lock** place = &locks; *place != NULL; place = &(*place)->next) {
        if ((*place)->is_whole && (*place)->owner == file) {
            remove_lock(place);
            return;
        }
    }
}

int64_t linux_lock_file(uint64_t number, int how) {
    struct LinuxFile* file = linux_get_file(number);
    int kind = how & ~WHOLE_DONT_WAIT;
    struct Lock wanted = { .is_whole = true, .is_writing = kind == WHOLE_WRITE, .owner = file, .program = -1, .opened = file };

    if (kind != WHOLE_READ && kind != WHOLE_WRITE && kind != WHOLE_NONE) {
        return LINUX_BAD_VALUE;
    }
    if (file == NULL) {
        return LINUX_BAD_FILE;
    }
    if (kind == WHOLE_NONE) {
        unlock_whole(file);
        return 0;
    }

    for (const struct Lock* lock = locks; lock != NULL; lock = lock->next) {
        if (lock->is_whole && lock->owner == file && lock->is_writing == wanted.is_writing) {
            return 0;
        }
    }
    unlock_whole(file); // changing it isn't one step on Linux either
    while (find_other(&wanted) != NULL) {
        if (how & WHOLE_DONT_WAIT) {
            return LINUX_TRY_AGAIN;
        }
        if (tasks_is_interrupted()) {
            return LINUX_INTERRUPTED;
        }
        timer_rest();
    }
    unlock_whole(file); // another thread may have been faster

    struct Lock* lock = make_lock();
    if (lock == NULL) {
        return LINUX_NO_LOCKS;
    }
    *lock = wanted;
    add_lock(lock);
    return 0;
}

// ---- Closing ----

void linux_forget_locks(const struct LinuxFile* file) {
    struct Lock** place = &locks;

    while (*place != NULL) {
        place = (*place)->owner == file ? remove_lock(place) : &(*place)->next;
    }
}

void linux_forget_program_locks(const struct LinuxProgram* program, const struct LinuxFile* file) {
    struct Lock** place = &locks;

    if (file->kind != LINUX_FILE) {
        return;
    }
    while (*place != NULL) {
        place = (*place)->owner == program && (*place)->file == file->file ? remove_lock(place) : &(*place)->next;
    }
}

void linux_move_locks(const struct LinuxProgram* to, const struct LinuxProgram* from) {
    for (struct Lock* lock = locks; lock != NULL; lock = lock->next) {
        if (lock->owner == from) {
            lock->owner = to;
        }
    }
}
