#pragma once

#include "folf.h"

// Talk to other computers, and to other programs on this one. This needs Folf-OS 1.5
// or newer.
//
// Each connection is a file: use file_read, file_write and file_close. file_read waits
// until there is something, and 0 means that the other side is done. It can give less
// than one file_write on the other side wrote, or more than one of them.
//
// Nothing here is encrypted. For https, use web_get() in window.h.

// Connect to another computer, by name or by address, or to "localhost". Returns the
// file, or a problem.
int connect_to(const char* name, uint16_t port);

// Let others connect to this program. Then take them one by one with server_accept,
// which waits for the next one.
int server_open(uint16_t port); // also for other computers
int server_open_here(uint16_t port); // only for programs on this computer
int server_accept(int server);

// The same between two programs on this computer, with any name instead of a port.
// No other computer can get there, and it is faster.
int connect_to_program(const char* name);
int server_open_program(const char* name);

// Say that nothing more comes from here. Reading still works.
int connection_end(int file);

// Who is on the other side? All zeros for a program on this computer with a name.
struct Who {
    uint8_t address[4];
    uint32_t port;
};
int connection_who(int file, struct Who* who);

// Wait until one of these files can be read without waiting, or a server has someone
// to accept. MY_INPUT is what is typed (or comes from "|"). time is in ms, or WAIT_FOREVER.
// Returns its place in the list, starting with 0, or count if the time is up.
#define MY_INPUT -1
#define WAIT_FOREVER -1
int wait_for_any(const int* files, int count, int64_t time);
bool file_can_read(int file); // right now
