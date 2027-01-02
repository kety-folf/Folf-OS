#include "streams.h"
#include "memory.h"
#include "open_files.h"
#include "permissions.h"
#include "sockets.h"
#include "string.h"
#include "tasks.h"
#include "terminals.h"
#include "timer.h"

#define BYTES_PER_TURN 16384

struct Pipe {
    int readers; // streams, not programs
    int writers;
    uint32_t start;
    uint32_t length;
    uint64_t written; // ever
    struct Gift* gifts; // in order
    uint8_t data[PIPE_SIZE];
};

// ---- Making and ending ----

static struct Stream* make(enum StreamKind kind) {
    struct Stream* stream = memory_alloc(sizeof(*stream));

    if (stream != NULL) {
        stream->kind = kind;
        stream->users = 1;
    }
    return stream;
}

bool stream_make_pipe(struct Stream** reader, struct Stream** writer) {
    struct Pipe* pipe = memory_alloc(sizeof(*pipe));

    *reader = make(STREAM_PIPE_READER);
    *writer = make(STREAM_PIPE_WRITER);
    if (pipe == NULL || *reader == NULL || *writer == NULL) {
        memory_free(pipe);
        memory_free(*reader);
        memory_free(*writer);
        return false;
    }

    pipe->readers = 1;
    pipe->writers = 1;
    (*reader)->pipe = pipe;
    (*writer)->pipe = pipe;
    return true;
}

struct Stream* stream_make_nothing() {
    return make(STREAM_NOTHING);
}

struct Stream* stream_make_file(struct SharedFile* file) {
    struct Stream* stream = make(STREAM_FILE);

    if (stream != NULL) {
        stream->file = file;
    }
    return stream;
}

void stream_tell(const struct Stream* stream, enum FatChange change) {
    fat_tell(&shared_file_drive(stream->file)->volume, shared_file_entry(stream->file), change);
}

struct Stream* stream_make_socket(struct Socket* socket) {
    struct Stream* stream = make(STREAM_SOCKET);

    if (stream != NULL) {
        stream->socket = socket;
    }
    return stream;
}

struct Stream* stream_make_terminal(struct Terminal* terminal, int end) {
    struct Stream* stream = make(STREAM_TERMINAL);

    if (stream != NULL) {
        stream->terminal = terminal;
        stream->terminal_end = end;
    }
    return stream;
}

const char* stream_open(const struct Location* location, enum StreamUse use, struct Stream** stream) {
    struct FatVolume* volume = &location->drive->volume;
    struct FatEntry entry;
    bool is_writing = use != STREAM_READ;
    enum FatResult result = permissions_check(location, is_writing ? ACCESS_WRITE : ACCESS_READ);

    if (result == FAT_OK) {
        result = fat_find(volume, location->path, &entry);
    }
    if (result == FAT_NOT_FOUND && is_writing) {
        result = fat_write_whole(volume, location->path, NULL, 0);
        if (result == FAT_OK) {
            result = fat_find(volume, location->path, &entry);
        }
    }
    if (result == FAT_OK && entry.is_folder) {
        result = FAT_IS_A_FOLDER;
    }
    if (result == FAT_OK && is_writing && entry.is_read_only) {
        result = FAT_READ_ONLY;
    }
    if (result != FAT_OK) {
        return fat_error(result);
    }
    // our own programs don't expect files to change while they read them
    if (is_writing && open_files_is_read(location, &entry)) {
        return problem_text(PROBLEM_IN_USE);
    }

    struct SharedFile* file = shared_file_open(location, &result);
    if (file == NULL) {
        return result == FAT_OK ? problem_text(PROBLEM_NO_MEMORY) : fat_error(result);
    }
    if (use == STREAM_REPLACE) {
        result = shared_file_cut(file, 0);
    }
    *stream = result == FAT_OK ? stream_make_file(file) : NULL;
    if (*stream == NULL) {
        shared_file_close(file);
        return result == FAT_OK ? problem_text(PROBLEM_NO_MEMORY) : fat_error(result);
    }
    // a new file too, because several programs can print to it
    (*stream)->is_adding = is_writing;
    (*stream)->is_writer = is_writing;
    stream_tell(*stream, FAT_WAS_OPENED);
    return NULL;
}

struct Stream* stream_keep(struct Stream* stream) {
    if (stream != NULL) {
        stream->users++;
    }
    return stream;
}

static void forget_gifts(struct Pipe* pipe) {
    while (pipe->gifts != NULL) {
        struct Gift* gift = pipe->gifts;

        pipe->gifts = gift->next;
        gift->forget(gift);
    }
}

enum FatResult stream_release(struct Stream* stream) {
    enum FatResult result = FAT_OK;

    if (stream == NULL || --stream->users > 0) {
        return FAT_OK;
    }

    if (stream->kind == STREAM_FILE) {
        stream_tell(stream, stream->is_writer ? FAT_WRITER_CLOSED : FAT_READER_CLOSED);
        result = shared_file_close(stream->file);
    } else if (stream->kind == STREAM_SOCKET) {
        socket_close(stream->socket);
    } else if (stream->kind == STREAM_TERMINAL) {
        terminal_close(stream->terminal, stream->terminal_end);
    } else if (stream->pipe != NULL) {
        struct Pipe* pipe = stream->pipe;

        *(stream->kind == STREAM_PIPE_READER ? &pipe->readers : &pipe->writers) -= 1;
        if (stream->kind == STREAM_PIPE_READER && pipe->readers == 0) {
            pipe->writers++; // it must stay until this is done
            forget_gifts(pipe);
            pipe->writers--;
        }
        if (pipe->readers == 0 && pipe->writers == 0) {
            memory_free(pipe);
        }
    }
    memory_free(stream);
    return result;
}

// ---- Pipes ----

static uint32_t copy_from_pipe(const struct Pipe* pipe, uint8_t* data, uint64_t size) {
    uint32_t length = size < pipe->length ? size : pipe->length;
    uint32_t first = length < PIPE_SIZE - pipe->start ? length : PIPE_SIZE - pipe->start;

    memcpy(data, pipe->data + pipe->start, first);
    memcpy(data + first, pipe->data, length - first);
    return length;
}

static int64_t read_pipe(struct Pipe* pipe, uint8_t* data, uint64_t size, bool can_wait) {
    while (pipe->length == 0) {
        if (pipe->writers == 0) {
            return 0;
        }
        if (!can_wait) {
            return STREAM_MUST_WAIT;
        }
        if (tasks_is_interrupted()) {
            return STREAM_INTERRUPTED;
        }
        timer_rest();
    }

    uint32_t length = copy_from_pipe(pipe, data, size);
    pipe->start = (pipe->start + length) % PIPE_SIZE;
    pipe->length -= length;
    return length;
}

static int64_t write_pipe(struct Pipe* pipe, const uint8_t* data, uint64_t size, bool can_wait) {
    uint64_t done = 0;

    while (done < size) {
        uint32_t room = PIPE_SIZE - pipe->length;
        bool is_enough = size <= PIPE_WHOLE ? room >= size : room > 0;

        if (pipe->readers == 0) {
            return done > 0 ? (int64_t) done : STREAM_NO_READER;
        }
        if (!is_enough) {
            if (!can_wait || tasks_is_interrupted()) {
                return done > 0 ? (int64_t) done : can_wait ? STREAM_INTERRUPTED : STREAM_MUST_WAIT;
            }
            timer_rest();
            continue;
        }

        uint32_t length = size - done < room ? size - done : room;
        uint32_t end = (pipe->start + pipe->length) % PIPE_SIZE;
        uint32_t first = length < PIPE_SIZE - end ? length : PIPE_SIZE - end;
        memcpy(pipe->data + end, data + done, first);
        memcpy(pipe->data, data + done + first, length - first);
        pipe->length += length;
        pipe->written += length;
        done += length;
    }

    return done;
}

// Its size comes before each message.
#define MESSAGE_START sizeof(uint32_t)

static void add_to_pipe(struct Pipe* pipe, const void* data, uint32_t size) {
    uint32_t end = (pipe->start + pipe->length) % PIPE_SIZE;
    uint32_t first = size < PIPE_SIZE - end ? size : PIPE_SIZE - end;

    memcpy(pipe->data + end, data, first);
    memcpy(pipe->data, (const uint8_t*) data + first, size - first);
    pipe->length += size;
    pipe->written += size;
}

static void skip_in_pipe(struct Pipe* pipe, uint32_t size) {
    pipe->start = (pipe->start + size) % PIPE_SIZE;
    pipe->length -= size;
}

int64_t stream_write_message(struct Stream* stream, const uint8_t* data, uint64_t size, struct Gift* gift) {
    struct Pipe* pipe = stream->pipe;
    uint32_t start = size;

    if (pipe->readers == 0) {
        return STREAM_NO_READER;
    }
    if (size > MESSAGE_MOST) {
        return SOCKET_TOO_LONG;
    }
    if (PIPE_SIZE - pipe->length < MESSAGE_START + size) {
        return STREAM_MUST_WAIT;
    }
    add_to_pipe(pipe, &start, MESSAGE_START);
    add_to_pipe(pipe, data, size);
    if (gift != NULL) {
        stream_give(stream, gift, MESSAGE_START + size);
    }
    return size;
}

uint32_t stream_message_size(const struct Stream* stream) {
    uint32_t size = 0;

    copy_from_pipe(stream->pipe, (uint8_t*) &size, MESSAGE_START);
    return size;
}

int64_t stream_read_message(struct Stream* stream, uint8_t* data, uint64_t size, bool is_peek, struct Gift** gift, uint64_t* whole_size) {
    struct Pipe* pipe = stream->pipe;
    struct Gift* first = pipe->gifts;
    uint64_t position = pipe->written - pipe->length;

    *gift = NULL;
    *whole_size = 0;
    if (pipe->length == 0) {
        return pipe->writers == 0 ? 0 : STREAM_MUST_WAIT;
    }

    uint32_t whole = stream_message_size(stream);
    uint64_t length = size < whole ? size : whole;
    skip_in_pipe(pipe, MESSAGE_START);
    copy_from_pipe(pipe, data, length);
    if (is_peek) {
        pipe->start = (pipe->start + PIPE_SIZE - MESSAGE_START) % PIPE_SIZE;
        pipe->length += MESSAGE_START;
    } else {
        skip_in_pipe(pipe, whole);
    }
    if (first != NULL && first->start == position) {
        *gift = first;
        if (!is_peek) {
            pipe->gifts = first->next;
        }
    }
    *whole_size = whole;
    return length;
}

// ---- Files ----

static int64_t use_file(struct Stream* stream, uint8_t* to, const uint8_t* from, uint64_t size) {
    uint64_t total = 0;

    stream_tell(stream, to != NULL ? FAT_WAS_READ : FAT_WAS_WRITTEN);
    while (total < size) {
        uint64_t length = size - total < BYTES_PER_TURN ? size - total : BYTES_PER_TURN;
        uint32_t done = 0;
        enum FatResult result;

        if (to != NULL) {
            result = stream->position >= shared_file_size(stream->file) ? FAT_OK
                : shared_file_read(stream->file, stream->position, to + total, length, &done);
        } else {
            // someone else may have made it shorter meanwhile
            if (stream->is_adding || stream->position > shared_file_size(stream->file)) {
                stream->position = shared_file_size(stream->file);
            }
            result = shared_file_write(stream->file, stream->position, from + total, length, &done);
        }
        stream->position += done;
        total += done;
        if (result != FAT_OK) {
            if (from != NULL && stream->problem == FAT_OK) {
                stream->problem = result;
            }
            return total > 0 ? (int64_t) total : -(int64_t) result;
        }
        if (done < length || tasks_current()->is_stop_wanted) {
            break;
        }
        if (total < size) {
            tasks_yield();
        }
    }

    return total;
}

// ---- All of them ----

int64_t stream_read(struct Stream* stream, uint8_t* data, uint64_t size, bool can_wait) {
    if (size == 0 || stream->kind == STREAM_NOTHING) {
        return 0;
    }
    if (stream->kind == STREAM_SOCKET) {
        struct SocketRead how = { .can_wait = can_wait };
        return socket_read(stream->socket, data, size, &how);
    }
    if (stream->kind == STREAM_TERMINAL) {
        return terminal_read(stream->terminal, stream->terminal_end, data, size, can_wait);
    }
    return stream->kind == STREAM_FILE ? use_file(stream, data, NULL, size) : read_pipe(stream->pipe, data, size, can_wait);
}

int64_t stream_peek(const struct Stream* stream, uint8_t* data, uint64_t size) {
    if (size > 0 && stream->pipe->length == 0 && stream->pipe->writers > 0) {
        return STREAM_MUST_WAIT;
    }
    return size > 0 ? copy_from_pipe(stream->pipe, data, size) : 0;
}

int64_t stream_read_gift(struct Stream* stream, uint8_t* data, uint64_t size, bool is_peek, struct Gift** gift, uint64_t* left) {
    struct Pipe* pipe = stream->pipe;
    struct Gift* first = pipe->gifts;
    uint64_t position = pipe->written - pipe->length;

    *gift = NULL;
    *left = 0;
    if (first != NULL && first->end - position < size) {
        size = first->end - position;
    }

    int64_t result = is_peek ? stream_peek(stream, data, size) : stream_read(stream, data, size, false);
    // like on Linux, reading nothing gets it too, if it would be next
    if (first != NULL && result >= 0 && position + (result > 0 ? result : 1) > first->start) {
        *gift = first;
        *left = first->end - position - result;
        if (!is_peek) {
            pipe->gifts = first->next;
        }
    }
    return result;
}

const struct Gift* stream_first_gift(const struct Stream* stream) {
    return stream->pipe->gifts;
}

void stream_give(struct Stream* stream, struct Gift* gift, uint64_t size) {
    struct Gift** place = &stream->pipe->gifts;

    while (*place != NULL) {
        place = &(*place)->next;
    }
    gift->next = NULL;
    gift->end = stream->pipe->written;
    gift->start = gift->end - size;
    *place = gift;
}

int64_t stream_write(struct Stream* stream, const uint8_t* data, uint64_t size, bool can_wait) {
    if (stream->kind == STREAM_SOCKET) {
        return socket_write(stream->socket, data, size, NULL, can_wait); // can be an empty packet
    }
    if (size == 0 || stream->kind == STREAM_NOTHING) {
        return size;
    }
    if (stream->kind == STREAM_TERMINAL) {
        return terminal_write(stream->terminal, stream->terminal_end, data, size, can_wait);
    }
    return stream->kind == STREAM_FILE ? use_file(stream, NULL, data, size) : write_pipe(stream->pipe, data, size, can_wait);
}

static struct SocketState get_state(const struct Stream* stream) {
    struct SocketState state;

    socket_get_state(stream->socket, &state);
    return state;
}

bool stream_can_read(const struct Stream* stream) {
    if (stream->kind == STREAM_SOCKET) {
        return get_state(stream).can_read;
    }
    if (stream->kind == STREAM_TERMINAL) {
        return terminal_can_read(stream->terminal, stream->terminal_end);
    }
    return stream->kind != STREAM_PIPE_READER || stream->pipe->length > 0 || stream->pipe->writers == 0;
}

bool stream_can_write(const struct Stream* stream) {
    if (stream->kind == STREAM_SOCKET) {
        return get_state(stream).can_write;
    }
    if (stream->kind == STREAM_TERMINAL) {
        return terminal_can_write(stream->terminal, stream->terminal_end);
    }
    return stream->kind != STREAM_PIPE_WRITER || PIPE_SIZE - stream->pipe->length >= PIPE_WHOLE || stream->pipe->readers == 0;
}

bool stream_is_cut(const struct Stream* stream) {
    if (stream->kind == STREAM_SOCKET) {
        return get_state(stream).is_cut;
    }
    if (stream->kind == STREAM_TERMINAL) {
        return terminal_is_cut(stream->terminal, stream->terminal_end);
    }
    return (stream->kind == STREAM_PIPE_READER && stream->pipe->writers == 0)
        || (stream->kind == STREAM_PIPE_WRITER && stream->pipe->readers == 0);
}

uint64_t stream_news(const struct Stream* stream) {
    const struct Pipe* pipe = stream->pipe;

    switch (stream->kind) {
        case STREAM_SOCKET: return socket_news(stream->socket);
        case STREAM_TERMINAL: return terminal_news(stream->terminal);
        // the end is one more
        case STREAM_PIPE_READER: return pipe->written + (pipe->writers == 0);
        case STREAM_PIPE_WRITER: return pipe->written - pipe->length + (pipe->readers == 0);
        default: return 0;
    }
}

uint32_t stream_waiting(const struct Stream* stream) {
    return stream->kind == STREAM_SOCKET ? get_state(stream).waiting
        : stream->kind == STREAM_TERMINAL ? terminal_waiting(stream->terminal, stream->terminal_end) : stream->kind == STREAM_PIPE_READER ? stream->pipe->length : 0;
}
