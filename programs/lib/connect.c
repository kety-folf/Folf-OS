#include "connect.h"

// These numbers are explained in src/impl/kernel/system_calls.c.

#define BAD_PORT -53 // "unknown system call"

int connect_to(const char* name, uint16_t port) {
    return port == 0 ? BAD_PORT : system_call(38, (uint64_t) name, port, 0);
}

int connect_to_program(const char* name) {
    return system_call(38, (uint64_t) name, 0, 0);
}

int server_open(uint16_t port) {
    return port == 0 ? BAD_PORT : system_call(39, 0, port, 0);
}

int server_open_here(uint16_t port) {
    return port == 0 ? BAD_PORT : system_call(39, (uint64_t) "localhost", port, 0);
}

int server_open_program(const char* name) {
    return system_call(39, (uint64_t) name, 0, 0);
}

int server_accept(int server) {
    return system_call(40, server, 0, 0);
}

int wait_for_any(const int* files, int count, int64_t time) {
    return system_call(41, (uint64_t) files, count, time);
}

bool file_can_read(int file) {
    return wait_for_any(&file, 1, 0) == 0;
}

int connection_end(int file) {
    return system_call(42, file, 0, 0);
}

int connection_who(int file, struct Who* who) {
    return system_call(43, file, (uint64_t) who, 0);
}
