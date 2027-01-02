#pragma once

#include "fat.h"
#include "location.h"
#include "shared_files.h"

#include <stdbool.h>
#include <stdint.h>

// Where a program reads from and prints to, if that isn't the keyboard and the
// screen: a file, or a pipe, which gives one program what another one writes.
//
// Several programs can have the same stream. They share the position too, so that
// what they write comes one after the other.

#define PIPE_SIZE 65536
#define PIPE_WHOLE 4096 // up to this much is never mixed with what others write

enum StreamKind {
    STREAM_FILE,
    STREAM_PIPE_READER,
    STREAM_PIPE_WRITER,
    STREAM_NOTHING, // empty, and throws everything away
    STREAM_SOCKET, // see sockets.h
    STREAM_TERMINAL, // one that a program made, see terminals.h
};

struct Pipe; // see streams.c
struct Socket;
struct Terminal;

// Something that goes along with what is written to a pipe, such as open files for the
// program that reads it (see linux_sockets.c).
struct Gift {
    struct Gift* next;
    uint64_t start; // which bytes it belongs to, counted from the first one ever
    uint64_t end;
    void (*forget)(struct Gift* gift); // nobody will get it
};

struct Stream {
    enum StreamKind kind;
    int users;
    struct Pipe* pipe;
    struct Socket* socket;
    struct Terminal* terminal;
    int terminal_end;
    struct SharedFile* file;
    uint64_t position; // in the file
    bool is_adding; // always write at the end of the file
    bool is_writer; // the file was opened to change it
    enum FatResult problem; // the first one while writing
};

// Results below these are never used by fat.h, whose results are given as -result.
#define STREAM_NO_READER -100 // nobody will ever read what is written
#define STREAM_INTERRUPTED -101
#define STREAM_MUST_WAIT -102 // only if waiting isn't allowed
#define TERMINAL_NOT_YOURS -103 // or nobody has the other end
// Sockets have more of them.

// These return false or NULL if there is no memory.
bool stream_make_pipe(struct Stream** reader, struct Stream** writer);
struct Stream* stream_make_nothing();
struct Stream* stream_make_file(struct SharedFile* file); // takes over the file
void stream_tell(const struct Stream* stream, enum FatChange change); // something happened to its file
struct Stream* stream_make_socket(struct Socket* socket); // the same
struct Stream* stream_make_terminal(struct Terminal* terminal, int end); // the same

enum StreamUse {
    STREAM_READ,
    STREAM_REPLACE, // write a new file, or empty the old one
    STREAM_ADD, // write at the end, also in a new file
};

// Open a file with the permissions of the current user. Returns what is wrong, or
// NULL.
const char* stream_open(const struct Location* location, enum StreamUse use, struct Stream** stream);

struct Stream* stream_keep(struct Stream* stream); // for one more user. NULL is fine.
enum FatResult stream_release(struct Stream* stream); // the last one closes it

// Read what there is, but wait until there is something. 0 is the end.
int64_t stream_read(struct Stream* stream, uint8_t* data, uint64_t size, bool can_wait);

// Look at what is in a pipe, but leave it there. Never waits.
int64_t stream_peek(const struct Stream* stream, uint8_t* data, uint64_t size);

// The same, but never more than what belongs to one gift, and without leaving it out of sight:
// gift gets it or NULL, and left how much there still is of what belongs to it. After only
// looking, it stays in the pipe.
int64_t stream_read_gift(struct Stream* stream, uint8_t* data, uint64_t size, bool is_peek, struct Gift** gift, uint64_t* left);
const struct Gift* stream_first_gift(const struct Stream* stream); // or NULL

// Write everything. Less only if something went wrong halfway.
int64_t stream_write(struct Stream* stream, const uint8_t* data, uint64_t size, bool can_wait);

// The pipe gets this together with the last size bytes that were written.
void stream_give(struct Stream* stream, struct Gift* gift, uint64_t size);

// Messages stay in one piece, unlike bytes. Use only these for a pipe with messages, which never
// wait. What doesn't fit in size is lost, and whole_size says how much it was.
#define MESSAGE_MOST (PIPE_SIZE - 4)
int64_t stream_write_message(struct Stream* stream, const uint8_t* data, uint64_t size, struct Gift* gift); // gift can be NULL
int64_t stream_read_message(struct Stream* stream, uint8_t* data, uint64_t size, bool is_peek, struct Gift** gift, uint64_t* whole_size);
uint32_t stream_message_size(const struct Stream* stream); // of the next one, or 0

// Would these not wait?
bool stream_can_read(const struct Stream* stream);
bool stream_can_write(const struct Stream* stream);

// Is the other end of the pipe or socket gone?
bool stream_is_cut(const struct Stream* stream);

// Changes each time something happens that can be read, or that makes room for writing.
uint64_t stream_news(const struct Stream* stream);

uint32_t stream_waiting(const struct Stream* stream); // bytes that can be read from a pipe or socket
